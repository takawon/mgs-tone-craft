// SPDX-License-Identifier: AGPL-3.0-only

#include "plugin_processor.hpp"
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include "plugin_editor.hpp"
#include "plugin_editor_context.hpp"
#include "mgstc_editor_view.hpp"
#include "ui_layout.hpp"
#include "mgstc_look_and_feel.hpp"
#include "mgsc_preview_window.hpp"
#include "tone_library_session.hpp"
#include <rpc/server.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "mgstc/engine/chip_rack.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/composite_timbre_library.hpp"
#include "mgstc/engine/composite_envelope_compile.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/envelope_sequence.hpp"
#include "plugin_state.hpp"
#include "mgstc/engine/dc_blocker.hpp"
#include "mgstc/engine/engine_core.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/patchslide_timbre.hpp"
#include "mgstc/engine/register_write.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/scc_morph.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/sinc_rate_conv.hpp"
#include "realtime_engine_host_test_access.hpp"

struct LibraryManagerListTabTestAccess {
    static void run() {
        const auto check = [](bool ok, const char* message) {
            if (!ok) throw std::runtime_error(message);
        };
        mgstc::engine::TimbreLibrary timbres;
        mgstc::engine::TimbreLibraryEntry single;
        single.name = "Unrelated OPLL";
        single.category = mgstc::engine::TimbreCategory::Opll;
        single.favorite = true;
        single.tags = {"kept"};
        const auto opll = timbres.add(single, 1);
        single.name = "Unrelated SCC";
        single.category = mgstc::engine::TimbreCategory::Scc;
        single.favorite = false;
        single.tags = {"other"};
        const auto scc = timbres.add(single, 1);
        mgstc::engine::CompositeTimbreLibrary composites;
        auto sound = mgstc::engine::defaultCompositeTimbre();
        sound.name = "Unrelated Composite";
        sound.tags = {"kept"};
        const auto composite = composites.add(sound, 1);
        std::vector<mgstc::engine::ToneSetRecord> sets{
            {1, "Set name match"}, {2, "Destination"}, {3, "Other set"}};
        std::vector<mgstc::engine::ToneSetMemberRecord> members{
            {1, opll, 0, 0}, {1, scc, 0, 1}, {1, 0, composite, 2}};
        int saved{};
        LibraryManagerListTab tab(LibraryManagerKind::Scc,
            {}, {}, [] { return true; }, [] { return true; },
            [&] { return &timbres; }, [&] { return &composites; }, {}, {}, nullptr,
            [&] { return &sets; }, [&] { return &members; }, [&] { ++saved; return true; });
        check(!tab.replace_mode_ && !tab.replace_.isVisible(),
            "normal constructor keeps the replacement-only button hidden");
        const auto refresh = [&] { tab.refreshTable(false); };
        const auto header = [&](std::uint64_t id) -> LibraryManagerRow {
            for (const auto& row : tab.displayed_rows_)
                if (row.role == LibraryManagerRowRole::SetHeader && row.id == id) return row;
            throw std::runtime_error("expected set header");
        };
        const auto index = [&](LibraryManagerRowRole role, std::uint64_t set_id,
                               LibraryManagerKind kind, std::uint64_t id) {
            for (std::size_t i = 0; i < tab.displayed_rows_.size(); ++i) {
                const auto& row = tab.displayed_rows_[i];
                if (row.role == role && row.set_id == set_id
                    && (role == LibraryManagerRowRole::SetHeader || (row.kind == kind && row.id == id)))
                    return static_cast<int>(i);
            }
            throw std::runtime_error("expected library row");
        };
        for (const auto category : {1, 2, 3}) {
            tab.category_.setSelectedId(category, juce::dontSendNotification);
            refresh();
            const auto row = header(1);
            check(row.revision == 1 && row.total_members == 3 && row.show_total_members,
                "filtered set header shows current-kind count and total registration count");
            check(LibraryManagerTableModel::cellText(row, LibraryManagerTableModel::kTags)
                == juce::String::fromUTF8("1 件 / 全 3 件"), "filtered count text includes total");
            tab.expanded_sets_.clear();
            refresh();
            check(!header(1).expanded && header(1).revision == 1,
                "collapsed set count is filtered even though its members are not drawn");
        }
        tab.category_.setSelectedId(4, juce::dontSendNotification);
        refresh();
        check(header(1).revision == 3 && !header(1).show_total_members,
            "all categories retain the single registration count");
        tab.tree_mode_.setToggleState(false, juce::dontSendNotification);
        refresh();
        check(std::any_of(tab.displayed_rows_.begin(), tab.displayed_rows_.end(), [&](const auto& row) {
            return row.id == opll && row.kind == LibraryManagerKind::Opll;
        }), "flat All view retains the actual OPLL kind for editing and export");
        tab.tree_mode_.setToggleState(true, juce::dontSendNotification);
        refresh();
        tab.filter_.setText("name match", false);
        refresh();
        check(header(1).expanded && header(1).revision == 3,
            "set-name search reveals member sounds with unrelated names");
        check(std::count_if(tab.displayed_rows_.begin(), tab.displayed_rows_.end(), [](const auto& row) {
            return row.role == LibraryManagerRowRole::Member && row.set_id == 1;
        }) == 3, "matching set displays all its member kinds in All mode");
        for (const auto category : {1, 2, 3}) {
            tab.category_.setSelectedId(category, juce::dontSendNotification);
            refresh();
            check(header(1).revision == 1 && header(1).total_members == 3,
                "set-name matching still respects the selected kind");
        }
        tab.category_.setSelectedId(4, juce::dontSendNotification);
        tab.favorite_only_.setToggleState(true, juce::dontSendNotification);
        tab.selected_filter_tags_ = {"kept"};
        refresh();
        check(header(1).revision == 1 && header(1).total_members == 3,
            "matching set name keeps favorite and tag filters active");
        tab.favorite_only_.setToggleState(false, juce::dontSendNotification);
        refresh();
        check(header(1).revision == 2, "matching set name keeps the selected tag constraint");
        tab.selected_filter_tags_.clear();
        tab.filter_.setText({}, false);
        tab.category_.setSelectedId(4, juce::dontSendNotification);
        tab.expanded_sets_ = {1, 2, 3};
        refresh();
        const auto source = index(LibraryManagerRowRole::Member, 1, LibraryManagerKind::Opll, opll);
        juce::SparseSet<int> drag_rows;
        drag_rows.addRange({source, source + 1});
        const auto description = tab.table_model_.getDragSourceDescription(drag_rows);
        check(description.toString() == "mgstc-tone-membership" && tab.drag_items_.size() == 1,
            "JUCE child-row drag hook prepares the actual selected membership");
        check(!tab.table_model_.mayDragToExternalWindows(), "set membership drag stays in its own window");
        const auto target = index(LibraryManagerRowRole::SetHeader, 2, LibraryManagerKind::Scc, 0);
        tab.completeDrop(target, true);
        check(mgstc::app::librarySetContains(members, 1, false, opll)
            && mgstc::app::librarySetContains(members, 2, false, opll) && saved == 1,
            "Ctrl drop adds target membership and preserves source without duplicating the sound");
        check(timbres.entries().size() == 2, "Ctrl copy preserves the body library IDs");
        const auto move_source = index(LibraryManagerRowRole::Member, 1, LibraryManagerKind::Opll, opll);
        juce::SparseSet<int> move_rows;
        move_rows.addRange({move_source, move_source + 1});
        const auto move_description = tab.table_model_.getDragSourceDescription(move_rows);
        const auto move_target = index(LibraryManagerRowRole::SetHeader, 2, LibraryManagerKind::Scc, 0);
        tab.setSize(UiLayout::libraryManagerW, UiScale::sx(650));
        const auto position = tab.table_.getCellPosition(LibraryManagerTableModel::kName, move_target, true).getCentre();
        juce::DragAndDropTarget::SourceDetails own_drag(move_description, &tab.table_, position);
        check(tab.table_.isInterestedInDragSource(own_drag), "own table accepts the native row drag");
        const auto menu_anchor = tab.rowContextMenuAnchor(tab.displayed_rows_[static_cast<std::size_t>(move_target)]);
        check(menu_anchor == tab.table_.localAreaToGlobal(
            tab.table_.getCellPosition(LibraryManagerTableModel::kName, move_target, true)),
            "right-click and Shift-F10 anchor the menu to the selected item row");
        check(menu_anchor.getBottom() < tab.table_.getScreenBounds().getBottom(),
            "row menu anchor does not use the entire table bottom");
        auto stale_menu_row = tab.displayed_rows_[static_cast<std::size_t>(move_target)];
        stale_menu_row.id = stale_menu_row.set_id = 99999;
        check(tab.rowContextMenuAnchor(stale_menu_row).isEmpty(),
            "missing item cannot fall back to a menu at the window bottom");

        juce::Component foreign;
        juce::DragAndDropTarget::SourceDetails foreign_drag(move_description, &foreign, position);
        check(!tab.table_.isInterestedInDragSource(foreign_drag), "foreign drags cannot reuse stale membership state");
        tab.completeDrop(move_target, false);
        check(!mgstc::app::librarySetContains(members, 1, false, opll)
            && mgstc::app::librarySetContains(members, 2, false, opll) && saved == 2,
            "plain and Shift move remove only source membership, including an already populated destination");
        check(mgstc::app::librarySetContains(members, 1, false, scc)
            && mgstc::app::librarySetContains(members, 1, true, composite),
            "moving a sound leaves the other set members intact");
        std::vector<LibraryManagerRow> exported;
        tab.setExportHandler([&](const auto& rows) { exported = rows; });
        tab.table_.selectRow(index(LibraryManagerRowRole::SetHeader, 2, LibraryManagerKind::Scc, 0));
        tab.updateDetail();
        check(tab.export_button_.isEnabled(), "export button enables for a set selection");
        tab.export_button_.onClick();
        check(exported.size() == 1 && exported.front().role == LibraryManagerRowRole::SetHeader
            && exported.front().id == 2, "bottom export button forwards the selected set to the existing queue handler");
        const auto previous_scale = UiScale::active_percent;
        for (const int percent : {75, 100, 125}) {
            UiScale::setActivePercent(percent);
            tab.setSize(UiLayout::libraryManagerW, UiScale::sx(650));
            check(tab.export_button_.getRight() + UiLayout::panelGap <= tab.close_.getX(),
                "close button has the wider separation after export");
            check(tab.detail_toggle_.getRight() + UiLayout::controlGap <= tab.duplicate_.getX(),
                "footer controls remain nonoverlapping at each supported scale");
            for (const juce::Button* button : std::initializer_list<const juce::Button*>{&tab.tree_mode_, &tab.new_set_, &tab.detail_toggle_,
                    &tab.duplicate_, &tab.remove_, &tab.assign_tags_, &tab.load_edit_, &tab.export_button_, &tab.close_})
                check(tab.getLocalBounds().contains(button->getBounds()), "footer button stays inside the library window");
        }
        UiScale::setActivePercent(previous_scale);
        tab.setReplaceMode(LibraryManagerKind::Scc, [](auto) {});
        check(!tab.export_button_.isVisible(), "replacement picker keeps its established limited operation scope");
    }
};

namespace mgstc::app {

struct SatelliteEditorParityTestAccess {
    static PerformanceKeyboard& keyboard(SccEditorComponent& editor) { return editor.performance_keyboard_; }
    static PerformanceKeyboard& keyboard(OpllEditorComponent& editor) { return editor.performance_keyboard_; }
    static bool envelopeScopeControlsVisible(const PerformanceKeyboard& keyboard) {
        return keyboard.single_tone_.isVisible() && keyboard.whole_tone_.isVisible();
    }
    static void clickEnvelopeScope(PerformanceKeyboard& keyboard, bool whole) {
        if (whole) keyboard.whole_tone_.onClick(); else keyboard.single_tone_.onClick();
    }
    static juce::Rectangle<int> envelopeSingleBounds(const PerformanceKeyboard& keyboard) { return keyboard.single_tone_.getBounds(); }
    static juce::Rectangle<int> envelopeWholeBounds(const PerformanceKeyboard& keyboard) { return keyboard.whole_tone_.getBounds(); }
    static juce::Rectangle<int> polyModeBounds(const PerformanceKeyboard& keyboard) { return keyboard.mode_.getBounds(); }
    static bool wholeComposite(const PerformanceKeyboard& keyboard) { return keyboard.wholeComposite(); }
    static bool scopeUsesSegmentStyle(PerformanceKeyboard& keyboard) {
        juce::LookAndFeel_V4 host_style;
        keyboard.setLookAndFeel(&host_style);
        const bool matches = isSegmentButton(keyboard.single_tone_) && isSegmentButton(keyboard.whole_tone_)
            && dynamic_cast<MgstcLookAndFeel*>(&keyboard.single_tone_.getLookAndFeel())
            && dynamic_cast<MgstcLookAndFeel*>(&keyboard.whole_tone_.getLookAndFeel());
        keyboard.setLookAndFeel(nullptr);
        return matches;
    }
    static bool saveKeyboardRow(PerformanceKeyboard& keyboard, MgstcLookAndFeel& look_and_feel,
        const juce::File& file) {
        if (file.getParentDirectory().createDirectory().failed()) return false;
        auto stream = file.createOutputStream();
        if (!stream || !stream->openedOk()) return false;
        if (!stream->setPosition(0) || stream->truncate().failed()) return false;
        keyboard.setLookAndFeel(&look_and_feel);
        keyboard.sendLookAndFeelChange();
        const auto image = keyboard.createComponentSnapshot(keyboard.getLocalBounds());
        keyboard.setLookAndFeel(nullptr);
        keyboard.sendLookAndFeelChange();
        return juce::PNGImageFormat().writeImageToStream(image, *stream);
    }
    static void checkSccWav(SccEditorComponent& editor) {
        const auto check = [](bool value, const char* message) {
            if (!value) throw std::runtime_error(message);
        };
        const auto type = [&](const juce::String& text) {
            editor.finishNumericEdit();
            editor.numeric_input_.setText(text, false);
            editor.numeric_input_.setCaretPosition(4);
            editor.numericTextChanged();
            check(editor.numeric_input_.getText() == text && editor.numeric_input_.getCaretPosition() == 4,
                "live expression evaluation preserves input text and caret");
        };
        const auto previous_wave = editor.scc_wave_;
        const juce::String periodic_text("SCCWAV L=256 127<255>127<0>127");
        editor.pasteNumericText(periodic_text);
        const mgstc::engine::SccWaveform periodic_expected{
            -1,24,48,70,90,105,117,125,127,125,117,105,90,70,48,24,
            -1,-26,-50,-72,-91,-107,-118,-126,-128,-126,-118,-107,-91,-72,-50,-26};
        check(editor.scc_wave_ == periodic_expected && editor.graph_.waveform() == periodic_expected,
            "shared editor applies all 32 nonduplicated periodic samples");
        editor.numeric_copy_.onClick();
        check(juce::SystemClipboard::getTextFromClipboard() == periodic_text,
            "endpoint sampling preserves original shared expression");
        editor.undo();
        check(editor.scc_wave_ == previous_wave, "periodic paste undo preserves prior wave");
        editor.redo();
        check(editor.scc_wave_ == periodic_expected, "periodic paste redo preserves new endpoint policy");
        const auto wave = editor.scc_wave_;
        const auto cursor = editor.history_cursor_;
        type("SCCWAV L=16");
        check(editor.scc_wave_ == wave && editor.history_cursor_ == cursor
            && editor.numeric_resolution_.getSelectedId() == 16 && !editor.numeric_copy_.isEnabled(),
            "header-only input updates selector without waveform or history");
        editor.numeric_resolution_.setSelectedId(32, juce::sendNotificationSync);
        check(editor.numeric_input_.getText() == "SCCWAV L=32" && editor.scc_wave_ == wave,
            "incomplete header tracks resolution changes");
        editor.pasteNumericText("0 31");
        check(editor.numeric_state_.resolution == 32 && editor.scc_wave_.back() == 127,
            "bare dedicated paste uses header-only selector resolution");
        type("SCCWAV L=16 0>(15 0)");
        const auto cross = editor.scc_wave_;
        const auto cross_cursor = editor.history_cursor_;
        type("SCCWAV L=16 0(>15 0)");
        check(editor.scc_wave_ == cross && editor.history_cursor_ == cross_cursor + 1,
            "equivalent cross-boundary syntax records distinct expression history");
        editor.undo();
        check(editor.numeric_input_.getText() == "SCCWAV L=16 0>(15 0)",
            "undo restores original equivalent expression");
        editor.redo();
        check(editor.numeric_input_.getText() == "SCCWAV L=16 0(>15 0)",
            "redo restores parentheses and operator placement");
        editor.numeric_copy_.onClick();
        check(juce::SystemClipboard::getTextFromClipboard() == "SCCWAV L=16 0(>15 0)",
            "copy emits a single header and preserves expression");
        editor.numeric_resolution_.setSelectedId(256, juce::sendNotificationSync);
        check(editor.numeric_input_.getText() == "SCCWAV L=256 0(>255 0)",
            "requantization rewrites literals and header only");
        editor.undo();
        check(editor.numeric_resolution_.getSelectedId() == 16, "expression resolution undo restores selector");
        const auto valid = editor.scc_wave_;
        const auto valid_cursor = editor.history_cursor_;
        type("SCCWAV L=16 0>(>15 0)");
        check(editor.scc_wave_ == valid && editor.history_cursor_ == valid_cursor,
            "duplicate interpolation preserves committed wave and history");
        type("SCCWAV L=16 0 (15 0");
        check(editor.scc_wave_ == valid && editor.history_cursor_ == valid_cursor,
            "unfinished parentheses do not commit waveform");
        type("SCCWAV L=32 (");
        editor.numeric_resolution_.setSelectedId(64, juce::sendNotificationSync);
        check(editor.numeric_resolution_.getSelectedId() == 32
            && editor.numeric_input_.getText() == "SCCWAV L=32 (",
            "invalid expression retains header resolution and text when selector change is rejected");
        editor.pasteNumericText("SCCWAV L=16 0>(15-0)");
        check(editor.numeric_input_.getText() == "SCCWAV L=16 0>(15-0)",
            "dedicated paste preserves full expression");
        const auto pasted = editor.scc_wave_;
        editor.pasteNumericText("SCCNUM/1 L=16 0 15");
        check(editor.scc_wave_ == pasted, "obsolete sharing format is rejected");
        editor.numeric_input_.insertTextAtCaret("SCCWAV L=16 (0 8)(>15 0)");
        check(editor.numeric_input_.getText() == "SCCWAV L=16 (0 8)(>15 0)",
            "shared text insertion atomically replaces full input");
        for (const int percent : {75,100,125}) {
            editor.applyEditorUiScale(percent);
            const auto bounds = editor.numeric_input_.getBounds();
            editor.showNumericHelp();
            check(editor.numeric_help_->isVisible() && !editor.numeric_help_->isCurrentlyModal()
                && editor.numeric_input_.getBounds() == bounds, "help is a non-modal overlay without relayout");
            check(editor.numeric_help_button_.getRight() < editor.numeric_copy_.getX()
                && editor.numeric_help_button_.getX() > bounds.getRight(), "help fits between input and Copy");
            const auto image = editor.createComponentSnapshot(editor.getLocalBounds());
            auto output = juce::File::getCurrentWorkingDirectory().getChildFile(
                "sccwav-help-" + juce::String(percent) + ".png").createOutputStream();
            check(output != nullptr && juce::PNGImageFormat().writeImageToStream(image, *output),
                "SCCWAV help snapshot saved");
            check(editor.numeric_input_.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey))
                && !editor.numeric_help_->isVisible(), "Escape dismisses help from numeric editor");
            editor.showNumericHelp();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent outside(juce::Desktop::getInstance().getMainMouseSource(), {0.0F,0.0F},
                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                1.0F,0.0F,0.0F,0.0F,0.0F, &editor.numeric_copy_, &editor.numeric_copy_, now,
                {0.0F,0.0F}, now,1,false);
            editor.numeric_help_->mouseDown(outside);
            check(!editor.numeric_help_->isVisible(), "outside click dismisses non-modal help");
        }
        editor.applyEditorUiScale(100);
        {
            juce::DocumentWindow host("SCCWAV focus", juce::Colours::black, juce::DocumentWindow::allButtons);
            host.setContentNonOwned(&editor, true);
            host.setTopLeftPosition(-10000,-10000);
            host.setVisible(true);
            editor.numeric_input_.grabKeyboardFocus();
            const auto* focus = juce::Component::getCurrentlyFocusedComponent();
            const auto modal_count = juce::Component::getNumCurrentlyModalComponents();
            editor.showNumericHelp();
            check(focus == &editor.numeric_input_ && juce::Component::getCurrentlyFocusedComponent() == focus
                && juce::Component::getNumCurrentlyModalComponents() == modal_count,
                "help does not steal numeric focus or enter modal state");
            editor.closeNumericHelp();
            host.setVisible(false);
            host.clearContentComponent();
        }
    }
    static void checkNumeric(SccEditorComponent& editor) {
        const auto check = [](bool value, const char* message) {
            if (!value) throw std::runtime_error(message);
        };
        editor.immediate_audition_.setToggleState(false, juce::dontSendNotification);
        editor.pasteNumericText("SCCWAV L=16 0 15");
        check(editor.numeric_state_.resolution == 16 && editor.scc_wave_[0] == -128
            && editor.scc_wave_[16] == 127, "shared numeric paste applies waveform and resolution");
        const auto first = editor.history_cursor_;
        editor.numeric_input_.moveCaretToEnd();
        editor.numeric_input_.keyPressed(juce::KeyPress(' ', {}, ' '));
        editor.numeric_input_.keyPressed(juce::KeyPress('1', {}, '1'));
        editor.numeric_input_.keyPressed(juce::KeyPress('5', {}, '5'));
        check(editor.history_cursor_ == first + 1 && editor.numeric_state_.values.size() == 3
            && editor.numeric_state_.values.back() == 15, "multi-digit token is one live undo operation");
        editor.undo();
        check(editor.numeric_state_.values == std::vector<int>({0,15})
            && editor.numeric_state_.resolution == 16, "undo restores numeric sequence and resolution");
        editor.redo();
        check(editor.numeric_state_.values.size() == 3, "redo restores numeric token");
        editor.numeric_resolution_.setSelectedId(256, juce::sendNotificationSync);
        check(editor.numeric_state_.values == std::vector<int>({0,255,255}), "resolution change requantizes");
        editor.undo();
        check(editor.numeric_state_.resolution == 16, "resolution change is one undo operation");
        auto valid = editor.scc_wave_;
        auto cursor = editor.history_cursor_;
        editor.numeric_input_.setText("16 invalid", false);
        editor.numericTextChanged();
        check(editor.scc_wave_ == valid && editor.history_cursor_ == cursor
            && !editor.numeric_copy_.isEnabled(), "invalid text preserves wave and history");
        editor.pasteNumericText("SCCNUM/2 L=16 0 15");
        check(editor.scc_wave_ == valid && editor.numeric_input_.getText() == "16 invalid",
            "failed dedicated paste preserves text and waveform");
        editor.pasteNumericText("SCCWAV L=16 0 15");
        editor.commitWave(editor.scc_wave_);
        check(editor.numeric_state_.resolution == 16 && editor.numeric_state_.values.size() == 2,
            "identical external wave does not reset numeric state");
        editor.performLoadImportedScc(editor.scc_wave_, "Numeric reload", false);
        check(editor.numeric_state_.resolution == 16 && editor.numeric_state_.values.size() == 2,
            "identical imported wave preserves numeric resolution and source sequence");
        auto other = editor.scc_wave_;
        other[0] = 1;
        editor.commitWave(other);
        check(editor.numeric_state_.resolution == 256 && editor.numeric_state_.values.size() == 32
            && editor.numeric_state_.values.front() == 129, "external edit synchronizes signed samples exactly");
        editor.undo();
        check(editor.numeric_state_.resolution == 16 && editor.numeric_state_.values.size() == 2,
            "mixed external and numeric history restores compact sequence");
        editor.numeric_copy_.onClick();
        check(juce::SystemClipboard::getTextFromClipboard() == "SCCWAV L=16 0 15",
            "copy preserves compact numeric source");
        const auto first_value = editor.numeric_input_.getText().lastIndexOf("0 15");
        editor.numeric_input_.setHighlightedRegion({first_value,first_value+1});
        juce::SystemClipboard::copyTextToClipboard("15");
        editor.numeric_input_.keyPressed(juce::KeyPress('V', juce::ModifierKeys::ctrlModifier, 0));
        check(editor.numeric_state_.values == std::vector<int>({15,15}), "ordinary paste replaces selection");
        editor.undo();
        check(editor.numeric_state_.values == std::vector<int>({0,15}), "batch paste undo is atomic");
        for (const int percent : {75,100,125}) {
            editor.applyEditorUiScale(percent);
            check(!editor.random_reroll_.isVisible(), "canvas preserves hidden non-Random control");
            for (auto* button : {&editor.numeric_copy_, &editor.numeric_paste_}) {
                check(button->getStyle() == juce::DrawableButton::ImageOnButtonBackground,
                    "SCCWAV clipboard controls retain a visible button background");
                check(button->getWidth() == UiLayout::fieldH && button->getHeight() == UiLayout::fieldH,
                    "SCCWAV clipboard buttons fit within the numeric row");
                auto* hit = editor.waveform_content_.getComponentAt(button->getBounds().getCentre());
                check(hit == button || button->isParentOf(hit),
                    "SCCWAV clipboard buttons must receive clicks above the graph");
            }
            const auto graph = editor.graph_.graphBounds();
            check(graph.getHeight() >= 256, "scaled graph retains 256 mouse positions");
            const auto row = editor.numeric_input_.getBounds();
            check(row.getWidth() > 100 && editor.numeric_resolution_.getX() == editor.graph_.getX() + graph.getX()
                && editor.numeric_paste_.getRight() == editor.graph_.getX() + graph.getRight(),
                "numeric controls fit graph width at every scale");
            for (const int height : {256,384,graph.getHeight()}) {
                const juce::Rectangle<int> bounds(30,26,640,height);
                std::array<bool,256> reachable{};
                for (int y=bounds.getY(); y<bounds.getBottom(); ++y)
                    reachable[static_cast<int>(SccWaveGraph::sampleValueAtY(static_cast<float>(y),bounds)) + 128] = true;
                check(std::all_of(reachable.begin(),reachable.end(),[](bool v) { return v; }),
                    "all 256 signed values reachable inside graph");
                for (int value=-128; value<=127; ++value) {
                    const auto y = SccWaveGraph::sampleY(static_cast<std::int8_t>(value), bounds);
                    check(SccWaveGraph::sampleValueAtY(y,bounds) == value, "draw and edit amplitude scales agree");
                }
            }
            const auto image = editor.createComponentSnapshot(editor.getLocalBounds());
            auto output = juce::File::getCurrentWorkingDirectory().getChildFile(
                "scc-numeric-" + juce::String(percent) + ".png").createOutputStream();
            check(output != nullptr && juce::PNGImageFormat().writeImageToStream(image, *output),
                "numeric editor snapshot saved");
            {
                juce::DocumentWindow host("SCC numeric layout", juce::Colours::black,
                    juce::DocumentWindow::allButtons);
                host.setContentNonOwned(&editor, false);
                host.setSize(UiScale::sx(1280), 800);
                editor.resized();
                check(editor.graph_.graphBounds().getHeight() >= 256,
                    "host-clamped editor preserves full mouse resolution via viewport");
                check(editor.ab_audition_.getWidth() == UiScale::sx(52),
                    "small host preserves existing preset controls through horizontal scrolling");
                editor.waveform_viewport_.setViewPosition(0,
                    editor.waveform_content_.getHeight());
                check(editor.waveform_viewport_.getViewArea().contains(editor.numeric_input_.getBounds()),
                    "numeric input row remains reachable when host is small");
                check(editor.waveform_content_.getWidth() == editor.waveform_viewport_.getMaximumVisibleWidth(),
                    "scrollbar transition keeps Paste inside content width");
                host.setTopLeftPosition(-10000, -10000);
                host.setVisible(true);
                editor.editor_viewport_.setViewPosition(0,0);
                editor.numeric_input_.grabKeyboardFocus();
                editor.editor_viewport_.focusOfChildComponentChanged(juce::Component::focusChangedDirectly);
                const auto focused_bounds = editor.editor_canvas_.getLocalArea(
                    &editor.numeric_input_, editor.numeric_input_.getLocalBounds());
                check(editor.editor_viewport_.getViewArea().contains(focused_bounds),
                    "keyboard focus reveals numeric input in clamped editor");
                host.setSize(UiLayout::editorWindowW, UiLayout::editorWindowH + UiScale::sx(180));
                check(editor.waveform_content_.getWidth() == editor.waveform_viewport_.getMaximumVisibleWidth(),
                    "expansion reconciles waveform content width");
                host.setVisible(false);
                host.clearContentComponent();
            }
        }
        editor.applyEditorUiScale(100);
    }
    template<class Editor>
    static const std::optional<mgstc::engine::SavedTimbreReference>&
    ownedSnapshot(const Editor& editor) {
        return editor.owned_edit_snapshot_;
    }
    template<class Editor>
    static void activationRefresh(Editor& editor) {
        editor.engine_ready_ = true;
        editor.refreshExternalState();
    }
    static void editOwned(SccEditorComponent& editor) {
        editor.saveSccImmediateAuditionSetting(false);
        editor.name_.setText("Edited SCC A", juce::dontSendNotification);
        auto waveform = editor.scc_wave_;
        waveform[3] = static_cast<std::int8_t>(waveform[3] ^ 0x3f);
        editor.commitWave(waveform);
    }
    static void editOwned(OpllEditorComponent& editor) {
        editor.saveOpllImmediateAuditionSetting(false);
        editor.name_.setText("Edited OPLL A", juce::dontSendNotification);
        auto registers = mgstc::engine::encodeOpllPatch(editor.patch_);
        registers[3] ^= 0x07;
        editor.commitPatch(mgstc::engine::decodeOpllPatch(registers));
    }
    static bool check(SccEditorComponent& scc, OpllEditorComponent& opll) {
        scc.saveSccImmediateAuditionSetting(false);
        opll.saveOpllImmediateAuditionSetting(false);
        scc.saveLastAuditionNoteSetting(73);
        for (int i = 0; i < 60; ++i) { scc.timerCallback(); opll.timerCallback(); }
        return !scc.immediate_audition_.getToggleState()
            && !opll.immediate_audition_.getToggleState()
            && scc.last_audition_note_ == 73 && opll.last_audition_note_ == 73;
    }
};

struct CompositeEditorComponentTestAccess {
    static juce::ToggleButton* scopeScaleButton(CompositeEditorComponent& editor, bool common) {
        const auto wanted = juce::String::fromUTF8(common ? "\xE5\x85\xB1\xE9\x80\x9A" : "\xE8\x87\xAA\xE5\x8B\x95");
        const auto find = [&](const auto& self, juce::Component& parent) -> juce::ToggleButton* {
            for (int index = 0; index < parent.getNumChildComponents(); ++index) {
                auto* child = parent.getChildComponent(index);
                auto* button = dynamic_cast<juce::ToggleButton*>(child);
                if (button != nullptr && button->getRadioGroupId() == 0x5343
                    && button->getButtonText() == wanted) return button;
                if (auto* found = self(self, *child)) return found;
            }
            return nullptr;
        };
        return find(find, editor.timeline_);
    }
    static juce::Image scopeTimelineSnapshot(CompositeEditorComponent& editor) {
        return editor.timeline_.createComponentSnapshot(editor.timeline_.getLocalBounds());
    }
    static int scopeControlsBottomInTimeline(CompositeEditorComponent& editor) {
        auto* automatic = scopeScaleButton(editor, false);
        auto* common = scopeScaleButton(editor, true);
        if (automatic == nullptr || common == nullptr) return -1;
        const auto automatic_bounds = editor.timeline_.getLocalArea(automatic, automatic->getLocalBounds());
        const auto common_bounds = editor.timeline_.getLocalArea(common, common->getLocalBounds());
        return juce::jmax(automatic_bounds.getBottom(), common_bounds.getBottom());
    }
    static void updateScopeDisplay(CompositeEditorComponent& editor) {
        editor.updateScopeDisplay();
    }
    static void setMasterVolume(CompositeEditorComponent& editor, int percent) {
        editor.master_volume_.setValue(percent, juce::sendNotificationSync);
    }
    static int auditionRowGap(CompositeEditorComponent& editor) {
        auto* implementation = editor.timeline_.getChildComponent(0);
        if (implementation == nullptr) return -1;
        for (auto* child : implementation->getChildren()) {
            if (auto* scroll = dynamic_cast<juce::ScrollBar*>(child);
                scroll != nullptr && !scroll->isVertical()) {
                return editor.audition_.getY()
                    - editor.getLocalArea(scroll, scroll->getLocalBounds()).getBottom();
            }
        }
        return -1;
    }
    static bool dawScopeRecoversAfterRejectedClear(CompositeEditorComponent& editor) {
        editor.clearScopeSelection();
        const auto plan = mgstc::engine::buildCompositePlaybackPlan(editor.workingTimbre());
        if (plan.audible_layers.empty()) return false;
        const auto& binding = plan.audible_layers.front();
        const auto track = plan.physicalTrack(binding, 0);
        auto frame = std::make_unique<mgstc::engine::OpllScopeFrame>();
        frame->selection_context = (std::uint64_t{1} << 63) | 42;
        frame->program_generation = 1;
        frame->layer_tracks[binding.layer_index] = static_cast<std::int8_t>(track);
        frame->track_note_generation[track] = 1;
        frame->captured_track_mask = 1U << track;
        frame->physical_samples[track].fill(0.2F);
        return editor.timeline_.appendScopeFrame(*frame, 60);
    }
    static void setOwnedCompositeScope(CompositeEditorComponent& editor, bool whole) { editor.setOwnedEditWholeComposite(whole); }
    static std::optional<std::size_t> ownedMonoLayer(const CompositeEditorComponent& editor) { return editor.ownedEditAuditionLayer(); }
    static void auditionOwnedNote(CompositeEditorComponent& editor, std::uint8_t note) { editor.ownedEditNoteOn(note); }
    static void releaseOwnedNote(CompositeEditorComponent& editor, std::uint8_t note) { editor.ownedEditNoteOff(note); }
    static std::vector<std::size_t> scheduledAuditionLayers(const CompositeEditorComponent& editor) {
        const auto plan = mgstc::engine::buildCompositePlaybackPlan(editor.workingTimbre());
        std::vector<std::size_t> result;
        for (const auto& scheduled : editor.scheduled_layer_notes_) {
            for (const auto& binding : plan.audible_layers) {
                if (plan.physicalTrack(binding, scheduled.voice) == scheduled.track) {
                    result.push_back(binding.layer_index);
                    break;
                }
            }
        }
        std::sort(result.begin(), result.end());
        return result;
    }
    static void bindOwnedScopeTarget(CompositeEditorComponent& editor,
        const mgstc::engine::SavedTimbreReference& target, std::size_t layer) {
        editor.owned_edit_layer_ = layer;
        editor.link_.owned_target = target;
        editor.link_.owned_published = target;
    }
    static void previewEnvelopeOriginal(CompositeEditorComponent& editor, bool whole) {
        editor.previewEnvelopePatchSlideOriginal(editor.envelope_patchslide_session_, whole, false);
    }
    static std::optional<mgstc::engine::CompositeTimbre> envelopeQuerySource(
        const CompositeEditorComponent& editor, std::size_t index) {
        return editor.envelopePatchSlideQuerySource(editor.envelope_patchslide_session_->original, index);
    }
    static void showEnvelopePatchSlide(CompositeEditorComponent& editor, std::size_t index) {
        const auto* directory = std::getenv("MGSTC_PATCHSLIDE_TEST_DB_DIR");
        editor.showEnvelopePatchSlide(index, directory ? std::filesystem::path(directory) : std::filesystem::path{});
    }
    static bool hasEnvelopePatchSlideWindow(const CompositeEditorComponent& editor) {
        return editor.envelope_patchslide_window_ != nullptr;
    }
    static bool envelopeLoopConfirmationPending(const CompositeEditorComponent& editor) {
        return editor.envelope_patchslide_session_ && editor.envelope_patchslide_session_->confirmation_pending;
    }
    static void beginEnvelopePatchSlide(CompositeEditorComponent& editor, std::size_t index) {
        auto state = std::make_shared<CompositeEditorComponent::EnvelopePatchSlideSession>();
        state->original = editor.workingTimbre(); state->layer_index = index;
        state->generation = editor.host_restore_generation_;
        editor.envelope_patchslide_session_ = std::move(state);
    }
    static void envelopePatchSlide(CompositeEditorComponent& editor,
        const mgstc::engine::PatchSlideCandidate& candidate, bool whole, bool one_second = false, bool commit = false) {
        editor.useEnvelopePatchSlide(editor.envelope_patchslide_session_, candidate, whole, one_second, commit);
    }
    static void approveEnvelopeLoop(CompositeEditorComponent& editor,
        const mgstc::engine::PatchSlideCandidate& candidate) {
        const auto& state = editor.envelope_patchslide_session_;
        const auto prepared = mgstc::engine::preparePatchSlideEnvelopeApply(state->original, state->layer_index, candidate);
        if (!prepared.loop_conflict) throw std::runtime_error("expected a PatchSlide loop conflict");
        state->approved_candidate = candidate.candidate_id;
        state->approved_timeline = prepared.loop_conflict->proposed_timeline;
    }
    static void finishEnvelopePatchSlide(CompositeEditorComponent& editor) { editor.finishEnvelopePatchSlide(editor.envelope_patchslide_session_); }
    static bool envelopeCurrent(const CompositeEditorComponent& editor) { return editor.envelopePatchSlideCurrent(editor.envelope_patchslide_session_); }
    static juce::String patchSlideStatus(const CompositeEditorComponent& editor) { return editor.status_.getText(); }
    static const juce::String title(const CompositeEditorComponent& editor) {
        return editor.title_.getText();
    }
    static void pickerPreview(CompositeEditorComponent& editor,
        const mgstc::engine::CompositeTimbre& sound) {
        editor.manual_y_preview_timbre_ = sound;
    }
    static bool hasPickerPreview(const CompositeEditorComponent& editor) {
        return editor.manual_y_preview_timbre_.has_value();
    }
    static void commitTimelineSound(CompositeEditorComponent& editor,
        const mgstc::engine::CompositeTimbre& sound) {
        // Stage edited settings, then use the real timeline commit callback.
        editor.timeline_.setTimbre(sound);
        editor.timeline_.clearLoop(0);
    }
    static bool previewPending(const CompositeEditorComponent& editor) {
        return editor.timeline_preview_pending_;
    }
    static void fireTimelinePreview(CompositeEditorComponent& editor) {
        editor.timeline_preview_due_ms_ = 0;
        editor.timerCallback();
    }
    static void size(CompositeEditorComponent& editor, int width, int height) {
        editor.setSize(width, height);
    }
    static void immediate(CompositeEditorComponent& editor, bool enabled) {
        editor.immediate_audition_.setToggleState(enabled, juce::dontSendNotification);
        editor.saveCompositeImmediateAuditionSetting(enabled);
    }
    static bool immediate(const CompositeEditorComponent& editor) {
        return editor.immediate_audition_.getToggleState();
    }
    static void note(CompositeEditorComponent& editor, std::uint8_t note) {
        editor.saveLastAuditionNoteSetting(note);
    }
    static std::uint8_t note(const CompositeEditorComponent& editor) {
        return editor.last_audition_note_;
    }
    static const mgstc::engine::CompositeTimbre& sound(const CompositeEditorComponent& editor) { return editor.timbre_; }
    static juce::ComboBox* originalAllocationCombo(
        CompositeEditorComponent& editor, int item_count) {
        const auto find = [item_count](const auto& self, juce::Component& parent) -> juce::ComboBox* {
            for (int index = 0; index < parent.getNumChildComponents(); ++index) {
                auto* child = parent.getChildComponent(index);
                auto* combo = dynamic_cast<juce::ComboBox*>(child);
                if (combo != nullptr && combo->getNumItems() == item_count
                    && combo->getItemText(0) == (item_count == 32 ? "@0" : "@16")
                    && combo->getItemText(item_count - 1) == "@31") return combo;
                if (auto* found = self(self, *child)) return found;
            }
            return nullptr;
        };
        return find(find, editor.timeline_);
    }
    static void setOriginalAllocationStart(
        CompositeEditorComponent& editor, int item_count, int number) {
        auto* combo = originalAllocationCombo(editor, item_count);
        if (combo == nullptr)
            throw std::runtime_error("original allocation selector is missing");
        combo->setSelectedId(number + 1, juce::sendNotificationSync);
    }
    static int originalAllocationStart(
        CompositeEditorComponent& editor, int item_count) {
        auto* combo = originalAllocationCombo(editor, item_count);
        return combo == nullptr ? -1 : combo->getSelectedId() - 1;
    }
    static bool setLoopStart(CompositeEditorComponent& editor, std::size_t layer,
                             int count) {
        return editor.timeline_.setLoopStart(layer, count);
    }
    static void clearLoop(CompositeEditorComponent& editor, std::size_t layer) {
        editor.timeline_.clearLoop(layer);
    }
    static bool wavEnabled(const CompositeEditorComponent& editor) { return editor.import_wave_.isEnabled(); }
    static bool hasWaveConversionCaption(const CompositeEditorComponent& editor) {
        return editor.import_wave_.getButtonText() == juce::String::fromUTF8("WAV変換");
    }
    static std::size_t historySize(const CompositeEditorComponent& editor) { return editor.history_.size(); }
    static std::size_t historyCursor(const CompositeEditorComponent& editor) { return editor.history_cursor_; }
    static void applyWave(CompositeEditorComponent& editor, const mgstc::engine::CompositeTimbre& sound) { editor.applyWaveConversion(sound); }
    static void bindWaveAudition(CompositeEditorComponent& editor, CompositeWavConversionContent& content) {
        editor.bindWaveConversionAudition(content);
    }
    static bool hasWavePreview(const CompositeEditorComponent& editor) { return editor.wave_conversion_preview_.has_value(); }
    static bool waveAuditionPending(const CompositeEditorComponent& editor) { return editor.wave_preview_audition_pending_; }
    static const mgstc::engine::CompositeTimbre& wavePreview(const CompositeEditorComponent& editor) { return *editor.wave_conversion_preview_; }
    static void undo(CompositeEditorComponent& editor) { editor.undo(); }
    static void redo(CompositeEditorComponent& editor) { editor.redo(); }
    static void restoreHostState(CompositeEditorComponent& editor,
        const mgstc::engine::CompositeTimbre& sound) {
        editor.restoreHostState(sound);
    }
    static void recordHistory(CompositeEditorComponent& editor) {
        editor.recordHistory();
    }
    static bool matches(const CompositeEditorComponent& editor, const mgstc::engine::CompositeTimbre& snapshot) {
        return editor.waveConversionSnapshotMatches(snapshot, {});
    }
    static void editName(CompositeEditorComponent& editor, const std::string& name) { editor.timbre_.name = name; }
    static void pollOwned(CompositeEditorComponent& editor) { editor.timerCallback(); }
    static void loadComposite(CompositeEditorComponent& editor, mgstc::engine::CompositeTimbre sound) {
        editor.applyLoadedCompositeProgram(std::move(sound), "loaded");
    }
    static std::function<void()> requestLoad(CompositeEditorComponent& editor,
                                              mgstc::engine::CompositeTimbre sound) {
        std::function<void()> pending;
        editor.requestLoadCompositeProgram(std::move(sound), "loaded", false,
            [&](juce::Component*, const juce::String&, std::function<void()> action) {
                pending = std::move(action);
            });
        return pending;
    }
    static bool missingBaseNotice(CompositeEditorComponent& editor) {
        return editor.status_.getText().contains("@2 Piano");
    }
    static void assignBase(CompositeEditorComponent& editor, std::size_t layer,
        std::optional<std::uint64_t> id) { editor.assignLayerLibraryId(layer, id); }
    static void start(CompositeEditorComponent& editor, std::uint8_t note,
        bool one_second = false) {
        editor.startCompositeNote(note, one_second);
    }
    static void release(CompositeEditorComponent& editor, std::uint8_t note,
        double time) {
        editor.releaseCompositeNote(note, time);
    }
    static void dispatch(CompositeEditorComponent& editor, double time) {
        editor.dispatchScheduledLayerNotes(time);
    }
    static double onset(const CompositeEditorComponent& editor) {
        return editor.scheduled_layer_notes_.front().start_time_ms
            - editor.scheduled_layer_notes_.front().delay_ms;
    }
    static std::size_t scheduled(const CompositeEditorComponent& editor) {
        return editor.scheduled_layer_notes_.size();
    }
    static std::uint8_t latestScheduledVoice(const CompositeEditorComponent& editor) {
        if (editor.scheduled_layer_notes_.empty()) return 0xff;
        return editor.scheduled_layer_notes_.back().voice;
    }
    static std::size_t sounding(const CompositeEditorComponent& editor) {
        return editor.sounding_tracks_.size();
    }
    static std::size_t voices(const CompositeEditorComponent& editor) {
        return editor.voice_allocator_.activeVoiceCount();
    }
    static void stop(CompositeEditorComponent& editor) {
        editor.silenceAuditionNotes();
    }
    static int scopeDisplayTimerInterval(const CompositeEditorComponent& editor) {
        return editor.scope_display_timer_.getTimerInterval();
    }
    static bool scopeDisplayTimerRunning(const CompositeEditorComponent& editor) {
        return editor.scope_display_timer_.isTimerRunning();
    }
    static int auditionTimerInterval(const CompositeEditorComponent& editor) {
        return editor.getTimerInterval();
    }
    static bool rebuild(CompositeEditorComponent& editor) {
        return editor.configureEngine();
    }
    static bool managerPreview(CompositeEditorComponent& editor,
        const mgstc::engine::CompositeTimbre& preview) {
        editor.library_manager_saved_timbre_ = editor.timbre_;
        editor.timbre_ = preview;
        editor.composite_program_stale_ = true;
        return editor.configureEngine();
    }
    static void setPolyphonic(CompositeEditorComponent& editor, bool enabled) {
        editor.performance_keyboard_.setPolyphonic(enabled);
    }
    static bool startsAndStopsShiftedEqually(
        const CompositeEditorComponent& editor, double hold_ms) {
        const auto origin = onset(editor);
        return std::all_of(editor.scheduled_layer_notes_.begin(),
            editor.scheduled_layer_notes_.end(),
            [origin, hold_ms](const auto& layer) {
                return layer.stop_time_ms
                    && std::fabs(layer.start_time_ms - origin - layer.delay_ms)
                        < 1.0e-6
                    && std::fabs(*layer.stop_time_ms - layer.start_time_ms
                            - hold_ms) < 1.0e-6;
            });
    }
    static bool containsNote(const CompositeEditorComponent& editor,
        std::uint8_t note) {
        return std::any_of(editor.scheduled_layer_notes_.begin(),
            editor.scheduled_layer_notes_.end(),
            [note](const auto& layer) { return layer.base_note == note; });
    }
};

struct CompositeWavConversionTestAccess {
    static bool accept(CompositeWavConversionContent& content,
        mgstc::engine::CompositeWavConversionResult result,
        std::shared_ptr<const mgstc::engine::SourcePcm> pcm, bool cancelled = false) {
        return content.acceptCompletedConversion(std::move(result), std::move(pcm), cancelled, 0.5f, 0.25f);
    }
    static const std::optional<mgstc::engine::CompositeWavConversionResult>& result(const CompositeWavConversionContent& content) { return content.result_; }
    static void source(CompositeWavConversionContent& content, std::shared_ptr<const mgstc::engine::SourcePcm> pcm) {
        content.source_ = std::move(pcm); content.analysis_.reset(); content.analysis_summary_.clear();
        content.range_.setSource(content.source_); content.syncRange(); content.refreshEnabled();
    }
    static void load(CompositeWavConversionContent& content,
        std::function<mgstc::platform::AudacityWaveImportResult()> loader) {
        content.loadWaveSource(std::move(loader), "Audacity selection", "Acquiring audio");
    }
    static bool loading(const CompositeWavConversionContent& content) { return content.busy_dialog_ != nullptr; }
    static std::shared_ptr<const mgstc::engine::SourcePcm> source(const CompositeWavConversionContent& content) { return content.source_; }
    static auto selection(const CompositeWavConversionContent& content) { return content.range_.selection(); }
    static void cancelLoad(CompositeWavConversionContent& content) { content.analysis_cancel_->store(true); }
    static void seedAnalysis(CompositeWavConversionContent& content,
        std::shared_ptr<const mgstc::engine::SourceAnalysis> analysis) { content.analysis_ = std::move(analysis); }
    static std::shared_ptr<const mgstc::engine::SourceAnalysis> analysis(const CompositeWavConversionContent& content) { return content.analysis_; }
    static bool analysisMatches(const CompositeWavConversionContent& content) { return content.analysisMatchesInputs(); }
    static void setPitch(CompositeWavConversionContent& content, const juce::String& pitch) {
        content.pitch_.setText(pitch, true);
        // TextEditor posts textChangeMessageId instead of invoking onTextChange inline.
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    }
    static void setKeyOff(CompositeWavConversionContent& content, const juce::String& keyoff) { content.key_off_.setText(keyoff, true); }
    static void setConfiguration(CompositeWavConversionContent& content, int id) {
        content.configuration_.setSelectedId(id, juce::sendNotificationSync);
    }
    static int configurationCount(const CompositeWavConversionContent& content) { return content.configuration_.getNumItems(); }
    static juce::String configurationLabel(const CompositeWavConversionContent& content, int id) { return content.configuration_.getItemText(id - 1); }
    static void setStrategy(CompositeWavConversionContent& content, int id) { content.strategy_.setSelectedId(id, juce::sendNotificationSync); }
    static int strategy(const CompositeWavConversionContent& content) { return content.strategy_.getSelectedId(); }
    static bool strategiesEnabled(const CompositeWavConversionContent& content) { return content.strategy_.isEnabled() && content.strategy_.getNumItems() == 5; }
    static void setPreference(CompositeWavConversionContent& content, int id) { content.preference_.setSelectedId(id, juce::sendNotificationSync); }
    static bool sccControlsMatch(const CompositeWavConversionContent& content, bool enabled) {
        return content.budget_.isEnabled() == enabled && content.source_budget_.isEnabled() == enabled
            && content.wave_method_.isEnabled() == enabled && content.labels_[4].isEnabled() == enabled
            && content.labels_[5].isEnabled() == enabled && content.labels_[11].isEnabled() == enabled
            && (enabled || (content.labels_[4].getText().contains(juce::String::fromUTF8("該当なし"))
                && content.labels_[5].getText().contains(juce::String::fromUTF8("該当なし"))
                && content.labels_[11].getText().contains(juce::String::fromUTF8("該当なし"))));
    }
    static juce::String budgetText(const CompositeWavConversionContent& content) { return content.budget_.getText(); }
    static bool longConfigurationLayout(CompositeWavConversionContent& content) {
        return content.getLocalBounds().contains(content.configuration_.getBounds())
            && content.configuration_.getWidth() >= UiLayout::compositeInspectorLabelW * 3
            && content.configuration_.getTooltip() == content.configuration_.getText();
    }
    static void setBudget(CompositeWavConversionContent& content, int count) { content.budget_.setText(juce::String(count), false); }
    static void setSourceBudget(CompositeWavConversionContent& content, int count) { content.source_budget_.setSelectedId(count + 1, juce::sendNotificationSync); }
    static int sourceBudget(const CompositeWavConversionContent& content) { return content.source_budget_.getSelectedId() - 1; }
    static void clickAnalyze(CompositeWavConversionContent& content) { content.analyze_.onClick(); }
    static void clickConvert(CompositeWavConversionContent& content) { content.convert_.onClick(); }
    static void clickApply(CompositeWavConversionContent& content) { content.apply_.onClick(); }
    static void clickCancel(CompositeWavConversionContent& content) { content.cancel_.onClick(); }
    static void selectCandidate(CompositeWavConversionContent& content, int row) { content.candidates_.selectRow(row); }
    static int selectedCandidate(const CompositeWavConversionContent& content) { return content.selected_candidate_; }
    static auto selectedTone(const CompositeWavConversionContent& content) { return content.selectedCandidate()->tone; }
    static void previewSelected(CompositeWavConversionContent& content) { content.previewResult(); }
    static void previewSource(CompositeWavConversionContent& content) { content.previewSource(); }
    static void releaseRangeHandle(CompositeWavConversionContent& content, bool start) { content.range_.changed(start); }
    static void stopPreview(CompositeWavConversionContent& content) { content.stop_.onClick(); }
    static bool moveCandidate(CompositeWavConversionContent& content, int key) { return content.candidates_.keyPressed(juce::KeyPress(key)); }
    static bool previewPending(const CompositeWavConversionContent& content) { return content.preview_dialog_ != nullptr; }
    static auto alternatePcm(const CompositeWavConversionContent& content) { return content.alternate_pcm_; }
    static bool candidateLayout(const CompositeWavConversionContent& content) {
        const auto right = content.candidates_.getBounds(); const auto left = content.status_.getBounds();
        const auto width = left.getWidth() + right.getWidth();
        std::array<const juce::Component*, 12> controls{&content.begin_, &content.end_, &content.pitch_, &content.key_off_, &content.budget_, &content.source_budget_,
            &content.configuration_, &content.strategy_, &content.fixed_tone_, &content.preference_, &content.sustain_, &content.wave_method_};
        for (std::size_t i = 0; i < controls.size(); ++i) {
            const auto label = content.labels_[i].getBounds(); const auto field = controls[i]->getBounds();
            if (label.getY() != field.getY() || label.getHeight() != UiLayout::fieldH
                || field.getHeight() != UiLayout::fieldH || label.getRight() + UiLayout::controlGap != field.getX()) return false;
        }
        return content.level_match_.getX() == content.stop_.getRight() + UiLayout::controlGap
            && content.level_match_.getY() == content.stop_.getY()
            && !content.level_match_.getBounds().intersects(content.zoom_in_.getBounds())
            && content.begin_.getY() == content.stop_.getBottom() + UiLayout::sm
            && content.source_budget_.getX() == content.budget_.getX()
            && content.source_budget_.getY() == content.budget_.getBottom() + UiLayout::sm
            && left.getY() - content.source_budget_.getBottom() >= UiLayout::panelGap
            && content.candidates_.getRowHeight() == UiLayout::fieldH + UiLayout::xs * 2
            && left.getHeight() >= UiScale::sx(100) && right.getHeight() > 0
            && content.getLocalBounds().contains(right) && !left.intersects(right)
            && right.getX() == left.getRight() + UiLayout::panelGap
            && std::abs(right.getWidth() - width * 35 / 100) <= 1;
    }
    static bool candidatesEmpty(const CompositeWavConversionContent& content) { return content.candidates_empty_.isVisible(); }
    static int waveMethod(const CompositeWavConversionContent& content) { return content.wave_method_.getSelectedId(); }
    static void setWaveMethod(CompositeWavConversionContent& content, int id) { content.wave_method_.setSelectedId(id, juce::sendNotificationSync); }
    static bool hasAudacityBesideLoad(const CompositeWavConversionContent& content) {
        return content.load_.getButtonText() == juce::String::fromUTF8("WAVを開く…")
            && content.audacity_.getButtonText() == juce::String::fromUTF8("Audacityから変換")
            && content.audacity_.isEnabled()
            && content.audacity_.getX() == content.load_.getRight() + UiLayout::controlGap
            && content.audacity_.getY() == content.load_.getY()
            && content.getLocalBounds().contains(content.audacity_.getBounds())
            && content.metadata_.getX() == content.audacity_.getRight() + UiLayout::controlGap;
    }
    static bool hasComparisonButtonsWithoutAb(const CompositeWavConversionContent& content) {
        bool original = false, converted = false, stop = false;
        for (auto* child : content.getChildren()) {
            if (auto* button = dynamic_cast<juce::TextButton*>(child)) {
                const auto label = button->getButtonText();
                if (label.contains("A/B")) return false;
                original |= label == juce::String::fromUTF8("原音 ▶");
                converted |= label == juce::String::fromUTF8("変換音 ▶");
                stop |= label == juce::String::fromUTF8("停止");
            }
        }
        return original && converted && stop;
    }
    static bool hasResult(const CompositeWavConversionContent& content) { return content.result_.has_value(); }
    static juce::String status(const CompositeWavConversionContent& content) { return content.status_.getText(); }
    static void setSelection(CompositeWavConversionContent& content, std::size_t begin, std::size_t end) {
        content.range_.setSelection(begin, end);
        if (content.range_.changed) content.range_.changed(true);
    }
    static void tab(CompositeWavRange& range) { range.active_start_ = !range.active_start_; }
    static bool matchOn(const CompositeWavConversionContent& content) { return content.level_match_.getToggleState(); }
    static bool buttonsInside(const CompositeWavConversionContent& content) {
        return content.getLocalBounds().contains(content.level_match_.getBounds())
            && content.level_match_.getWidth() >= UiScale::sx(250)
            && content.getLocalBounds().contains(content.wave_method_.getBounds())
            && !content.wave_method_.getBounds().intersects(content.level_match_.getBounds())
            && content.wave_method_.getWidth() >= UiScale::sx(180)
            && content.getLocalBounds().contains(content.analyze_.getBounds())
            && content.status_.getHeight() >= UiScale::sx(100)
            && content.getLocalBounds().contains(content.apply_.getBounds());
    }
};

}  // namespace mgstc::app

namespace mgstc::plugin {

struct MgstcAudioProcessorTestAccess {
    static void publishSequenceFaultFixture(MgstcAudioProcessor& processor,
        const mgstc::engine::CompositeTimbre& sound) {
        using namespace mgstc::engine;
        auto edit = processor.engine_.beginProgramEdit();
        CompositePlaybackPlan plan;
        if (!edit.valid() || !compileCompositeProgram(*edit.engine, sound, {}, &plan)) {
            throw std::runtime_error("could not compile sequence fault fixture");
        }
        // Inject the waitless loop after authoring validation, then use the
        // actual processor publication path for the resulting Program.
        const auto track = plan.physicalTrack(0, 0);
        if (!edit.engine->session().setSequenceEnvelope(track, {0x40, 0x60})) {
            throw std::runtime_error("could not install waitless loop in the PSG track");
        }
        const auto slot = processor.queuePlaybackPlan(
            edit, std::move(plan), processor.next_silence_epoch_,
            processor.editorMasterVolumePercent());
        if (slot == 0xff) throw std::runtime_error("could not queue sequence fault fixture");
        processor.publishPlaybackPlan(slot);
    }

    static std::uint64_t programNoteDrops(const MgstcAudioProcessor& p) { return p.program_note_drops_.load(); }
    static int appliedProgramIndex(const MgstcAudioProcessor& p) { return p.applied_program_index_; }
    static std::uint64_t programFailureCount(const MgstcAudioProcessor& p) { return p.program_failure_count_.load(); }
    static std::mutex& programCommitMutex(MgstcAudioProcessor& p) { return p.state_commit_mu_; }
    static std::uint64_t programRequest(const MgstcAudioProcessor& p) { return p.program_request_.load(); }
    static std::optional<mgstc::app::HardwareControlResult> hardwareResult(const MgstcAudioProcessor& processor) {
        return processor.hardware_last_result_;
    }
    static std::optional<mgstc::app::HardwareControlResult> drainHardware(MgstcAudioProcessor& processor) {
        return processor.hardware_control_.shutdown();
    }

    static void notifyStateRestored(MgstcAudioProcessor& processor) {
        processor.notifyEditorStateRestored();
    }
    static std::uint64_t frame(const MgstcAudioProcessor& processor) {
        return processor.engine_frame_position_;
    }

    static const LayerDelayScheduler& scheduler(
        const MgstcAudioProcessor& processor) {
        return processor.scheduler_;
    }

    static const mgstc::engine::CompositePlaybackPlan& plan(
        const MgstcAudioProcessor& processor) {
        return processor.activePlan();
    }

    static std::size_t noteOnCount(const MgstcAudioProcessor& processor) {
        return processor.note_on_log_size_;
    }

    static std::uint64_t hostFrame(const MgstcAudioProcessor& processor) {
        return processor.host_frame_position_;
    }

    static std::uint32_t hostRate(const MgstcAudioProcessor& processor) {
        return processor.host_rate_hz_;
    }

    static bool usesSrc(const MgstcAudioProcessor& processor) {
        return processor.use_src_;
    }

    static bool logHas(
        const MgstcAudioProcessor& processor,
        std::uint64_t frame,
        std::uint8_t track) {
        for (std::size_t index = 0; index < processor.note_on_log_size_;
             ++index) {
            const auto& entry = processor.note_on_log_[index];
            if (entry.frame == frame && entry.physical_track == track) {
                return true;
            }
        }
        return false;
    }

    static bool logHasTrack(
        const MgstcAudioProcessor& processor,
        std::uint8_t track) {
        for (std::size_t index = 0; index < processor.note_on_log_size_;
             ++index) {
            if (processor.note_on_log_[index].physical_track == track) {
                return true;
            }
        }
        return false;
    }

    static bool isInactive(
        const MgstcAudioProcessor& processor,
        std::uint8_t track) {
        return processor.track_state_[track]
            == MgstcAudioProcessor::TrackLayerState::Inactive;
    }

    static bool isActive(
        const MgstcAudioProcessor& processor,
        std::uint8_t track) {
        return processor.track_state_[track]
            == MgstcAudioProcessor::TrackLayerState::Active;
    }

    static std::uint32_t srcCallbacks(const MgstcAudioProcessor& processor) {
        return processor.src_callbacks_;
    }

    static std::uint32_t srcFillIters(const MgstcAudioProcessor& processor) {
        return processor.src_fill_iters_;
    }

    static std::uint32_t srcZeroProgress(const MgstcAudioProcessor& processor) {
        return processor.src_zero_progress_;
    }

    static std::uint32_t srcKnownEndRejects(
        const MgstcAudioProcessor& processor) {
        return processor.src_known_end_rejects_;
    }

    static std::uint32_t srcWatchdogTrips(
        const MgstcAudioProcessor& processor) {
        return processor.src_watchdog_trips_;
    }

    static std::uint64_t srcStallEngine(const MgstcAudioProcessor& processor) {
        return processor.src_stall_engine_;
    }

    static std::uint64_t srcStallMapped(const MgstcAudioProcessor& processor) {
        return processor.src_stall_mapped_;
    }

    static std::uint64_t srcStallKnownEnd(
        const MgstcAudioProcessor& processor) {
        return processor.src_stall_known_end_;
    }

    static std::uint64_t knownEngineEnd(
        const MgstcAudioProcessor& processor) {
        return processor.known_engine_end_;
    }

    static std::uint64_t srcProcessNs(const MgstcAudioProcessor& processor) {
        return processor.src_process_ns_;
    }

    static std::uint64_t srcFillNs(const MgstcAudioProcessor& processor) {
        return processor.src_fill_ns_;
    }

    static std::uint64_t srcRenderNs(const MgstcAudioProcessor& processor) {
        return processor.src_render_ns_;
    }

    static std::uint64_t copyNs(const MgstcAudioProcessor& processor) {
        return processor.copy_ns_;
    }

    static std::uint32_t renderAudioCalls(
        const MgstcAudioProcessor& processor) {
        return processor.render_audio_calls_;
    }

    static bool pluginQuiescent(const MgstcAudioProcessor& processor) {
        return processor.pluginQuiescent();
    }

    static bool hasRealtimeWork(const MgstcAudioProcessor& processor) {
        return processor.engine_.hasRealtimeWork();
    }

    static std::uint64_t processBlockCount(
        const MgstcAudioProcessor& processor) {
        return processor.diag_process_block_.load(std::memory_order_relaxed);
    }

    static std::uint64_t prepareToPlayCount(
        const MgstcAudioProcessor& processor) {
        return processor.diag_prepare_to_play_.load(std::memory_order_relaxed);
    }

    static std::uint64_t releaseResourcesCount(
        const MgstcAudioProcessor& processor) {
        return processor.diag_release_resources_.load(
            std::memory_order_relaxed);
    }

    static std::uint64_t resetCount(const MgstcAudioProcessor& processor) {
        return processor.diag_reset_.load(std::memory_order_relaxed);
    }

    static std::uint64_t latencyCalls(const MgstcAudioProcessor& processor) {
        return processor.diag_latency_calls_.load(std::memory_order_relaxed);
    }

    static std::uint64_t latencySame(const MgstcAudioProcessor& processor) {
        return processor.diag_latency_same_.load(std::memory_order_relaxed);
    }

    static std::uint64_t latencyChanged(const MgstcAudioProcessor& processor) {
        return processor.diag_latency_changed_.load(std::memory_order_relaxed);
    }

    static std::uint64_t latencyFromProcess(
        const MgstcAudioProcessor& processor) {
        return processor.diag_latency_from_process_.load(
            std::memory_order_relaxed);
    }

    static std::uint32_t lastNumSamples(const MgstcAudioProcessor& processor) {
        return processor.diag_last_num_samples_.load(
            std::memory_order_relaxed);
    }

    static std::uint32_t lastBufferChannels(
        const MgstcAudioProcessor& processor) {
        return processor.diag_last_buffer_channels_.load(
            std::memory_order_relaxed);
    }

    static std::uint32_t lastMidiEvents(const MgstcAudioProcessor& processor) {
        return processor.diag_last_midi_events_.load(
            std::memory_order_relaxed);
    }

    static std::uint32_t processSampleRateHz(
        const MgstcAudioProcessor& processor) {
        return processor.diag_process_sample_rate_hz_.load(
            std::memory_order_relaxed);
    }

    static std::uint64_t sampleRateChangesInProcess(
        const MgstcAudioProcessor& processor) {
        return processor.diag_sample_rate_changes_in_process_.load(
            std::memory_order_relaxed);
    }

    static constexpr int diagnosticMode() {
        return kVst3DiagMode;
    }

    static void setEngineFrame(
        MgstcAudioProcessor& processor,
        std::uint64_t frame) {
        processor.engine_frame_position_ = frame;
    }

    static std::size_t mappedIndex(const MgstcAudioProcessor& processor) {
        return processor.mapped_index_;
    }

    static std::size_t mappedCount(const MgstcAudioProcessor& processor) {
        return processor.mapped_count_;
    }

    static void resetMapped(MgstcAudioProcessor& processor) {
        processor.mapped_count_ = 0;
        processor.mapped_index_ = 0;
    }

    static bool plantMapped(
        MgstcAudioProcessor& processor,
        std::uint64_t frame,
        MgstcAudioProcessor::MappedMidiType type,
        std::uint8_t note) {
        if (processor.mapped_count_ >= processor.mapped_events_.size()) {
            return false;
        }
        auto& event = processor.mapped_events_[processor.mapped_count_++];
        event.engine_frame = frame;
        event.type = type;
        event.midi_note = note;
        return true;
    }

    static bool plantNoteOn(
        MgstcAudioProcessor& processor,
        std::uint64_t frame,
        std::uint8_t note) {
        return plantMapped(
            processor, frame, MgstcAudioProcessor::MappedMidiType::NoteOn, note);
    }

    static bool plantNoteOff(
        MgstcAudioProcessor& processor,
        std::uint64_t frame,
        std::uint8_t note) {
        return plantMapped(
            processor,
            frame,
            MgstcAudioProcessor::MappedMidiType::NoteOff,
            note);
    }

    static bool plantAllNotesOff(
        MgstcAudioProcessor& processor,
        std::uint64_t frame) {
        return plantMapped(
            processor,
            frame,
            MgstcAudioProcessor::MappedMidiType::AllNotesOff,
            0);
    }

    static bool plantAllSoundOff(
        MgstcAudioProcessor& processor,
        std::uint64_t frame) {
        return plantMapped(
            processor,
            frame,
            MgstcAudioProcessor::MappedMidiType::AllSoundOff,
            0);
    }

    static void processEventsAt(
        MgstcAudioProcessor& processor,
        std::uint64_t frame) {
        processor.engine_frame_position_ = frame;
        processor.processEventsAt(frame);
    }

    static void bindMidiIterator(
        MgstcAudioProcessor& processor,
        juce::MidiBuffer& midi,
        std::uint64_t host_block_start,
        int host_block_samples) {
        processor.mapped_count_ = 0;
        processor.mapped_index_ = 0;
        processor.midi_it_ = midi.begin();
        processor.midi_end_ = midi.end();
        processor.src_host_block_start_ = host_block_start;
        processor.src_host_block_samples_ = host_block_samples;
        processor.use_src_ = false;
    }

    static void clearMidiIterator(MgstcAudioProcessor& processor) {
        processor.midi_it_ = {};
        processor.midi_end_ = {};
    }

    static void renderDirect(
        MgstcAudioProcessor& processor,
        juce::AudioBuffer<float>& buffer,
        std::uint64_t block_start) {
        processor.engine_frame_position_ = block_start;
        processor.known_engine_end_ =
            block_start + static_cast<std::uint64_t>(buffer.getNumSamples());
        processor.resetBlockDiagnostics();
        processor.renderDirectSpan(buffer, block_start);
    }

    static std::size_t logSize(const MgstcAudioProcessor& processor) {
        return processor.note_on_log_size_;
    }

    static std::uint64_t logFrame(
        const MgstcAudioProcessor& processor,
        std::size_t index) {
        return processor.note_on_log_[index].frame;
    }

    static std::uint8_t logTrack(
        const MgstcAudioProcessor& processor,
        std::size_t index) {
        return processor.note_on_log_[index].physical_track;
    }

    static std::uint8_t logNote(
        const MgstcAudioProcessor& processor,
        std::size_t index) {
        return processor.note_on_log_[index].midi_note;
    }

    static std::uint64_t blockedBackendCalls(
        const MgstcAudioProcessor& processor) {
        return processor.editor_blocked_backend_calls_;
    }

    static bool scopeEnabled(const MgstcAudioProcessor& processor) {
        return processor.engine_.opllScopeEnabled();
    }
    static void keyoffSeconds(MgstcAudioProcessor& processor, int seconds) {
        processor.opll_keyoff_silence_seconds_.store(seconds);
    }
    static std::uint64_t keyoffDue(const MgstcAudioProcessor& processor,
        std::uint8_t track) {
        return processor.opll_silence_due_[track];
    }

    static void setBankStateMasterForSaveTest(MgstcAudioProcessor& processor, std::uint32_t percent) {
        std::lock_guard lock(processor.state_mu_);
        processor.bank_state_->master_volume_percent = percent;
        processor.master_target_.store(percent, std::memory_order_release);
    }

    static std::uint64_t stateCompileCount(
        const MgstcAudioProcessor& processor) {
        return processor.state_compile_count_.load(std::memory_order_relaxed);
    }

    static std::uint64_t stateAudioRejectCount(
        const MgstcAudioProcessor& processor) {
        return processor.state_audio_reject_count_.load(
            std::memory_order_relaxed);
    }

    static void poseAsAudioThread(MgstcAudioProcessor& processor) {
        processor.poseAsAudioThreadForTest();
    }

    static void clearAudioThread(MgstcAudioProcessor& processor) {
        processor.clearAudioThreadForTest();
    }
};

}  // namespace mgstc::plugin

namespace {

using Access = mgstc::plugin::MgstcAudioProcessorTestAccess;
using mgstc::plugin::delayMillisecondsToEngineFrames;
using mgstc::plugin::hostFrameToEngineFrame;
using mgstc::plugin::kVst3DiagOff;
using mgstc::plugin::MgstcAudioProcessor;
using mgstc::plugin::PluginEditorContext;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

double channelPeak(
    const juce::AudioBuffer<float>& buffer,
    int start,
    int count) {
    double peak = 0.0;
    const int end = std::min(start + count, buffer.getNumSamples());
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
        const auto* samples = buffer.getReadPointer(channel);
        for (int i = start; i < end; ++i) {
            peak = std::max(peak, static_cast<double>(std::fabs(samples[i])));
        }
    }
    return peak;
}

void prime(MgstcAudioProcessor& processor, int block) {
    processor.prepareToPlay(48'000.0, block);
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    processor.processBlock(buffer, midi);
}

const mgstc::engine::CompositePlaybackLayer* layerOf(
    const mgstc::engine::CompositePlaybackPlan& plan,
    mgstc::engine::TimbreSource source) {
    for (const auto& layer : plan.audible_layers) {
        if (layer.source == source) {
            return &layer;
        }
    }
    return nullptr;
}

void processEmpty(MgstcAudioProcessor& processor, int frames) {
    while (frames > 0) {
        const int chunk = std::min(frames, 512);
        juce::AudioBuffer<float> buffer(2, chunk);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
        frames -= chunk;
    }
}

void loadDelayedThreeLayerProgram(MgstcAudioProcessor& processor) {
    mgstc::plugin::PluginStateDocument document;
    document.sound = mgstc::engine::defaultCompositeTimbre();
    // Keep this scheduler fixture at 200/400 ms as r% follows tempo.
    document.sound.layers[1].start_delay_form =
        mgstc::engine::StartDelayForm::NoteLength;
    document.sound.layers[1].start_delay_value = 10;
    document.sound.layers[2].start_delay_form =
        mgstc::engine::StartDelayForm::NoteLength;
    document.sound.layers[2].start_delay_value = 5;
    require(
        processor.replacePluginState(std::move(document)),
        "load delayed three-layer composite");
}

void processUntilEngine(
    MgstcAudioProcessor& processor,
    std::uint64_t target,
    int host_block = 512) {
    while (Access::frame(processor) < target) {
        juce::AudioBuffer<float> buffer(2, host_block);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
    }
}

void processUntilFrame(MgstcAudioProcessor& processor, std::uint64_t target) {
    while (Access::frame(processor) < target) {
        const auto remaining = target - Access::frame(processor);
        const int chunk = static_cast<int>(
            std::min<std::uint64_t>(remaining, 512));
        juce::AudioBuffer<float> buffer(2, chunk);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
    }
}

void testNoteOnAtSample128DoesNotAffectPrefix() {
    MgstcAudioProcessor processor;
    constexpr int kBlock = 2048;
    prime(processor, kBlock);

    juce::AudioBuffer<float> buffer(2, kBlock);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        128);
    processor.processBlock(buffer, midi);
    require(
        channelPeak(buffer, 0, 128) < 0.001,
        "samples before MIDI note on were not silent");

    double later = channelPeak(buffer, 128, kBlock - 128);
    if (later <= 0.001) {
        juce::AudioBuffer<float> more(2, kBlock);
        juce::MidiBuffer empty;
        processor.processBlock(more, empty);
        later = channelPeak(more, 0, kBlock);
    }
    require(later > 0.001, "note on at sample 128 produced no audio");
}

void processSilence(
    MgstcAudioProcessor& processor,
    int host_frames,
    int block) {
    while (host_frames > 0) {
        const int n = std::min(host_frames, block);
        juce::AudioBuffer<float> buffer(2, n);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
        host_frames -= n;
    }
}

std::string srcDiag(const MgstcAudioProcessor& processor) {
    char line[768];
    std::snprintf(
        line,
        sizeof(line),
        "rate=%u host=%llu engine=%llu cb=%u fill_iters=%u zero_progress=%u "
        "known_end_rej=%u watchdog=%u stall_engine=%llu stall_mapped=%llu "
        "stall_known_end=%llu",
        Access::hostRate(processor),
        static_cast<unsigned long long>(Access::hostFrame(processor)),
        static_cast<unsigned long long>(Access::frame(processor)),
        Access::srcCallbacks(processor),
        Access::srcFillIters(processor),
        Access::srcZeroProgress(processor),
        Access::srcKnownEndRejects(processor),
        Access::srcWatchdogTrips(processor),
        static_cast<unsigned long long>(Access::srcStallEngine(processor)),
        static_cast<unsigned long long>(Access::srcStallMapped(processor)),
        static_cast<unsigned long long>(Access::srcStallKnownEnd(processor)));
    return line;
}

void testCubaseSilenceThenFirstNoteOn(
    double rate,
    int block,
    int silence_host,
    int note_offset = 0) {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(rate, block);
    processSilence(processor, silence_host, block);

    const int offset = std::clamp(note_offset, 0, std::max(block - 1, 0));
    const auto host_before = Access::hostFrame(processor);
    const auto engine_before = Access::frame(processor);
    const auto mapped_host = host_before + static_cast<std::uint64_t>(offset);
    const auto mapped_note = hostFrameToEngineFrame(
        mapped_host, Access::hostRate(processor));

    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        offset);
    const auto started = std::chrono::steady_clock::now();
    processor.processBlock(buffer, midi);
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started)
            .count();

    std::fprintf(
        stderr,
        "Cubase first-note rate=%.1f block=%d silence=%d offset=%d "
        "host_before=%llu engine_before=%llu mapped=%llu "
        "known_end=%llu elapsed_ms=%.3f %s\n",
        rate,
        block,
        silence_host,
        offset,
        static_cast<unsigned long long>(host_before),
        static_cast<unsigned long long>(engine_before),
        static_cast<unsigned long long>(mapped_note),
        static_cast<unsigned long long>(Access::knownEngineEnd(processor)),
        elapsed_ms,
        srcDiag(processor).c_str());

    require(
        elapsed_ms < 250.0,
        "first Note On processBlock did not return in bounded time");
    if (Access::srcWatchdogTrips(processor) != 0) {
        throw std::runtime_error(
            std::string("SRC zero-progress infinite loop at first Note On: ")
            + srcDiag(processor));
    }
    const auto fill = Access::srcFillIters(processor);
    require(
        fill < 64,
        "source generation iterated excessively at first Note On");
    const auto* psg =
        layerOf(Access::plan(processor), mgstc::engine::TimbreSource::Psg);
    require(psg != nullptr, "PSG layer");
    const auto track = Access::plan(processor).physicalTrack(*psg, 0);
    require(
        Access::logHasTrack(processor, track),
        "first Note On after silence must dispatch PSG");
}

void measureSilenceVersusNoteOnLoad(double rate, int block) {
    MgstcAudioProcessor silent;
    silent.prepareToPlay(rate, block);
    juce::AudioBuffer<float> silence_buf(2, block);
    juce::MidiBuffer empty;
    const auto silence_started = std::chrono::steady_clock::now();
    silent.processBlock(silence_buf, empty);
    const auto silence_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - silence_started)
            .count();
    const auto silence_cb = Access::srcCallbacks(silent);

    MgstcAudioProcessor sounding;
    sounding.prepareToPlay(rate, block);
    juce::AudioBuffer<float> note_buf(2, block);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    const auto note_started = std::chrono::steady_clock::now();
    sounding.processBlock(note_buf, on);
    const auto note_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - note_started)
            .count();
    const auto note_cb = Access::srcCallbacks(sounding);

    std::fprintf(
        stderr,
        "SRC load rate=%.1f block=%d silence_ms=%.3f silence_cb=%u "
        "note_ms=%.3f note_cb=%u zero_progress=%u watchdog=%u\n",
        rate,
        block,
        silence_ms,
        silence_cb,
        note_ms,
        note_cb,
        Access::srcZeroProgress(sounding),
        Access::srcWatchdogTrips(sounding));

    require(note_cb <= silence_cb + 2, "first Note On must not explode SRC callbacks");
    require(
        Access::srcWatchdogTrips(sounding) == 0,
        "first Note On load probe tripped zero-progress watchdog");
}

void testCubaseFirstNoteOnAfterSilence() {
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 0);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 512, 0);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 64, 44'100);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 44'100);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 64, 96'000);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 512, 96'000);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 0, 1);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 0, 7);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 0, 128);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 512, 0, 511);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 512, 0, 1);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 512, 0, 511);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 1, 0, 0);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 1, 0, 0);
    testCubaseSilenceThenFirstNoteOn(44'100.0, 32, 0, 0);
    testCubaseSilenceThenFirstNoteOn(96'000.0, 32, 0, 0);
    measureSilenceVersusNoteOnLoad(44'100.0, 512);
    measureSilenceVersusNoteOnLoad(96'000.0, 512);
    measureSilenceVersusNoteOnLoad(48'000.0, 512);
}

void testEngineNeverLeadsHostMapping() {
    constexpr std::array rates{44'100.0, 88'200.0, 96'000.0};
    for (const auto rate : rates) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, 512);
        const auto host_rate = Access::hostRate(processor);
        int remaining = static_cast<int>(rate);
        std::uint32_t rejects = 0;
        while (remaining > 0) {
            const int n = std::min(remaining, 512);
            juce::AudioBuffer<float> buffer(2, n);
            juce::MidiBuffer midi;
            processor.processBlock(buffer, midi);
            remaining -= n;
            rejects += Access::srcKnownEndRejects(processor);
            const auto host = Access::hostFrame(processor);
            const auto engine = Access::frame(processor);
            const auto mapped = hostFrameToEngineFrame(host, host_rate);
            if (engine > mapped) {
                throw std::runtime_error(
                    "engine lead host mapping: rate="
                    + std::to_string(rate)
                    + " host=" + std::to_string(host)
                    + " engine=" + std::to_string(engine)
                    + " mapped=" + std::to_string(mapped));
            }
        }
        std::fprintf(
            stderr,
            "SRC known_end cap rate=%.1f host=%llu engine=%llu mapped=%llu "
            "rejects=%u\n",
            rate,
            static_cast<unsigned long long>(Access::hostFrame(processor)),
            static_cast<unsigned long long>(Access::frame(processor)),
            static_cast<unsigned long long>(hostFrameToEngineFrame(
                Access::hostFrame(processor), host_rate)),
            rejects);
    }
}

enum class RtLoad {
    Idle,
    OneVoice,
    Poly,
    Release,
};

const char* rtLoadName(RtLoad load) {
    switch (load) {
    case RtLoad::Idle:
        return "idle";
    case RtLoad::OneVoice:
        return "1voice";
    case RtLoad::Poly:
        return "poly";
    case RtLoad::Release:
        return "release";
    }
    return "unknown";
}

void reportRealtimeDeadlineCost(
    double rate,
    int block,
    RtLoad load) {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(rate, block);

    constexpr int kWarmup = 16;
    constexpr int kMeasure = 64;
    processSilence(processor, kWarmup * block, block);

    if (load == RtLoad::OneVoice || load == RtLoad::Release) {
        juce::AudioBuffer<float> on_buf(2, block);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(on_buf, on);
        processSilence(processor, 8 * block, block);
    } else if (load == RtLoad::Poly) {
        juce::AudioBuffer<float> on_buf(2, block);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        on.addEvent(
            juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(100)),
            1);
        on.addEvent(
            juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(100)),
            2);
        processor.processBlock(on_buf, on);
        processSilence(processor, 8 * block, block);
    }
    if (load == RtLoad::Release) {
        juce::AudioBuffer<float> off_buf(2, block);
        juce::MidiBuffer off;
        off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        processor.processBlock(off_buf, off);
    }

    double process_sum_ms = 0.0;
    double process_max_ms = 0.0;
    double src_sum_ms = 0.0;
    double fill_sum_ms = 0.0;
    double render_sum_ms = 0.0;
    double copy_sum_ms = 0.0;
    std::uint32_t cb_sum = 0;
    std::uint32_t render_sum = 0;
    for (int i = 0; i < kMeasure; ++i) {
        juce::AudioBuffer<float> buffer(2, block);
        juce::MidiBuffer midi;
        const auto started = std::chrono::steady_clock::now();
        processor.processBlock(buffer, midi);
        const auto elapsed_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started)
                .count();
        process_sum_ms += elapsed_ms;
        process_max_ms = std::max(process_max_ms, elapsed_ms);
        src_sum_ms += static_cast<double>(Access::srcProcessNs(processor))
            / 1.0e6;
        fill_sum_ms += static_cast<double>(Access::srcFillNs(processor))
            / 1.0e6;
        render_sum_ms += static_cast<double>(Access::srcRenderNs(processor))
            / 1.0e6;
        copy_sum_ms += static_cast<double>(Access::copyNs(processor))
            / 1.0e6;
        cb_sum += Access::srcCallbacks(processor);
        render_sum += Access::renderAudioCalls(processor);
    }

    const double deadline_ms =
        1.0e3 * static_cast<double>(block) / rate;
    const double process_mean = process_sum_ms / kMeasure;
    const double src_mean = src_sum_ms / kMeasure;
    const double fill_mean = fill_sum_ms / kMeasure;
    const double render_mean = render_sum_ms / kMeasure;
    const double sinc_mean = std::max(0.0, src_mean - fill_mean);
    const double fill_overhead = std::max(0.0, fill_mean - render_mean);
    const double copy_mean = copy_sum_ms / kMeasure;
#ifdef NDEBUG
    const char* config = "Release";
#else
    const char* config = "Debug";
#endif
    std::fprintf(
        stderr,
        "RT cost config=%s rate=%.1f block=%d load=%s path=%s "
        "deadline_ms=%.3f process_mean_ms=%.3f process_max_ms=%.3f "
        "ratio_mean=%.3f ratio_max=%.3f src_ms=%.3f fill_ms=%.3f "
        "render_ms=%.3f copy_ms=%.3f sinc_ms=%.3f fill_overhead_ms=%.3f "
        "cb_mean=%.1f render_calls_mean=%.1f\n",
        config,
        rate,
        block,
        rtLoadName(load),
        Access::usesSrc(processor) ? "src-batch" : "direct-48k",
        deadline_ms,
        process_mean,
        process_max_ms,
        process_mean / deadline_ms,
        process_max_ms / deadline_ms,
        src_mean,
        fill_mean,
        render_mean,
        copy_mean,
        sinc_mean,
        fill_overhead,
        static_cast<double>(cb_sum) / kMeasure,
        static_cast<double>(render_sum) / kMeasure);
}

void testRealtimeDeadlineCost() {
    constexpr std::array blocks{64, 128, 256, 512, 1024};
    constexpr std::array loads{
        RtLoad::Idle,
        RtLoad::OneVoice,
        RtLoad::Poly,
        RtLoad::Release,
    };
    for (const auto block : blocks) {
        for (const auto load : loads) {
            reportRealtimeDeadlineCost(48'000.0, block, load);
        }
    }
    reportRealtimeDeadlineCost(44'100.0, 512, RtLoad::Idle);
    reportRealtimeDeadlineCost(44'100.0, 512, RtLoad::OneVoice);
    reportRealtimeDeadlineCost(44'100.0, 256, RtLoad::Idle);
    reportRealtimeDeadlineCost(44'100.0, 256, RtLoad::OneVoice);
    reportRealtimeDeadlineCost(96'000.0, 512, RtLoad::Idle);
    reportRealtimeDeadlineCost(96'000.0, 512, RtLoad::OneVoice);
    reportRealtimeDeadlineCost(96'000.0, 256, RtLoad::Idle);
    reportRealtimeDeadlineCost(96'000.0, 256, RtLoad::OneVoice);
}

void testInvalidSampleRateIsSilentAndDoesNotAdvanceEngine() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(0.0, 512);
    require(Access::frame(processor) == 0, "prepare at 0 Hz must not run");
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, midi);
    require(channelPeak(buffer, 0, 512) < 0.001, "0 Hz output was not silent");
    require(
        Access::frame(processor) == 0,
        "invalid rate must not advance engine timeline");
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "invalid rate must not schedule delayed layers");

    processor.prepareToPlay(
        std::numeric_limits<double>::quiet_NaN(), 512);
    juce::AudioBuffer<float> nan_buf(2, 512);
    juce::MidiBuffer nan_midi;
    nan_midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(nan_buf, nan_midi);
    require(channelPeak(nan_buf, 0, 512) < 0.001, "NaN rate must stay silent");
    require(Access::frame(processor) == 0, "NaN rate must not advance engine");
}

double playPeakAtRate(double rate, int block) {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(rate, block);
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, on);
    double peak = channelPeak(buffer, 0, block);
    if (peak <= 0.001) {
        juce::AudioBuffer<float> more(2, block);
        juce::MidiBuffer empty;
        processor.processBlock(more, empty);
        peak = channelPeak(more, 0, block);
    }
    return peak;
}

void testNon48kHzProducesAudio() {
    require(playPeakAtRate(44'100.0, 512) > 0.001, "44.1kHz produced silence");
    require(playPeakAtRate(48'000.0, 512) > 0.001, "48kHz produced silence");
    require(playPeakAtRate(88'200.0, 512) > 0.001, "88.2kHz produced silence");
    require(playPeakAtRate(96'000.0, 512) > 0.001, "96kHz produced silence");
}

void test48kHzBypassesSrcAndHasZeroLatency() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    require(!Access::usesSrc(processor), "48kHz must stay on the direct path");
    require(processor.getLatencySamples() == 0, "48kHz latency must be 0");
    require(Access::hostRate(processor) == 48'000, "48kHz host rate");

    processor.prepareToPlay(44'100.0, 512);
    require(processor.getLatencySamples() == 7, "44.1kHz latency is 7");
    processor.prepareToPlay(88'200.0, 512);
    require(processor.getLatencySamples() == 15, "88.2kHz latency is 15");
    processor.prepareToPlay(96'000.0, 512);
    require(processor.getLatencySamples() == 16, "96kHz latency is 16");
}

void testHostEngineMapping() {
    require(
        hostFrameToEngineFrame(0, 44'100) == 0, "host 0 -> engine 0");
    require(
        hostFrameToEngineFrame(441, 44'100) == 480,
        "10 ms at 44.1kHz is 480 engine frames");
    require(
        hostFrameToEngineFrame(512, 96'000) == 256,
        "512 host frames at 96kHz are 256 engine frames");
    require(
        hostFrameToEngineFrame(8820, 44'100) == 9'600,
        "200 ms at 44.1kHz is 9600 engine frames");
    require(
        hostFrameToEngineFrame(2'646'000, 44'100) == 2'880'000,
        "60 s at 44.1kHz maps without drift");
    require(
        hostFrameToEngineFrame(128, 48'000) == 128,
        "48kHz mapping is identity");
}

void test44100MidiOffsetMapsToEngine480() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(44'100.0, 512);
    const auto* psg =
        layerOf(Access::plan(processor), mgstc::engine::TimbreSource::Psg);
    require(psg != nullptr, "smoke program has PSG");
    const auto track = Access::plan(processor).physicalTrack(*psg, 0);

    juce::AudioBuffer<float> first(2, 440);
    juce::MidiBuffer empty;
    processor.processBlock(first, empty);
    require(
        Access::noteOnCount(processor) == 0,
        "no MIDI yet, so no NoteOn");
    require(
        Access::frame(processor) < 480,
        "440 host samples must not reach engine frame 480");

    juce::AudioBuffer<float> second(2, 72);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        1);
    processor.processBlock(second, midi);
    require(
        Access::logHas(processor, 480, track),
        "441 host samples at 44.1kHz must NoteOn at engine 480");
    require(
        !Access::logHas(processor, 479, track),
        "must not apply the note before engine frame 480");
}

void testLayerDelayIs9600EngineFramesAtEveryHostRate() {
    constexpr std::array rates{44'100.0, 48'000.0, 88'200.0, 96'000.0};
    for (const auto rate : rates) {
        MgstcAudioProcessor processor;
        loadDelayedThreeLayerProgram(processor);
        processor.prepareToPlay(rate, 512);
        const auto& plan = Access::plan(processor);
        const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
        require(scc != nullptr, "SCC layer");
        require(
            delayMillisecondsToEngineFrames(scc->start_delay_ms) == 9'600,
            "200 ms is 9600 engine frames");
        const auto scc_track = plan.physicalTrack(*scc, 0);

        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, on);
        processUntilEngine(processor, 9'600);
        require(
            Access::logHas(processor, 9'600, scc_track),
            "delayed SCC must fire at engine 9600 at every host rate");
    }
}

void testCancellationAt44100() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(44'100.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 100);
    processor.processBlock(buffer, midi);
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "note off before due cancels pending at 44.1kHz");
    processUntilEngine(processor, 9'664);
    require(
        !Access::logHasTrack(processor, scc_track),
        "cancelled delayed layer must never NoteOn at 44.1kHz");
}

void testSameFrameCancelAt44100() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(44'100.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);

    juce::AudioBuffer<float> buffer(2, 9'000);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 8'820);
    processor.processBlock(buffer, midi);
    require(
        !Access::logHasTrack(processor, scc_track),
        "same-frame NoteOff at host 8820 must prevent SCC at engine 9600");
}

void testVoiceStealAndAllNotesOffAt44100() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(44'100.0, 512);
    const auto& plan = Access::plan(processor);
    require(plan.voice_capacity == 3, "smoke polyphony is 3");
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto scc_delay =
        delayMillisecondsToEngineFrames(scc->start_delay_ms);

    juce::AudioBuffer<float> steal_buf(2, 512);
    juce::MidiBuffer steal;
    steal.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    steal.addEvent(
        juce::MidiMessage::noteOn(1, 61, static_cast<juce::uint8>(100)), 1);
    steal.addEvent(
        juce::MidiMessage::noteOn(1, 62, static_cast<juce::uint8>(100)), 2);
    steal.addEvent(
        juce::MidiMessage::noteOn(1, 63, static_cast<juce::uint8>(100)), 3);
    processor.processBlock(steal_buf, steal);
    const auto* event = Access::scheduler(processor).event(scc_track);
    require(event != nullptr, "stolen voice still has delayed SCC");
    require(event->midi_note == 63, "stolen voice carries the new note");
    const auto due_host3 = hostFrameToEngineFrame(3, 44'100) + scc_delay;
    require(event->due_frame == due_host3, "due uses mapped steal sample");

    MgstcAudioProcessor off_proc;
    loadDelayedThreeLayerProgram(off_proc);
    off_proc.prepareToPlay(44'100.0, 512);
    const auto* scc_off = layerOf(
        Access::plan(off_proc), mgstc::engine::TimbreSource::Scc);
    require(scc_off != nullptr, "SCC layer");
    const auto scc_off_track = Access::plan(off_proc).physicalTrack(*scc_off, 0);
    juce::AudioBuffer<float> off_buf(2, 512);
    juce::MidiBuffer off;
    off.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    off.addEvent(juce::MidiMessage::allNotesOff(1), 64);
    off_proc.processBlock(off_buf, off);
    require(
        Access::scheduler(off_proc).pendingCount() == 0,
        "All Notes Off cancels pending at 44.1kHz");
    processUntilEngine(off_proc, 10'000);
    require(
        !Access::logHasTrack(off_proc, scc_off_track),
        "All Notes Off must not let delayed layers start later at 44.1kHz");
}

void feedMidiTimeline(
    MgstcAudioProcessor& processor,
    int block,
    const juce::MidiMessage& message,
    int host_offset,
    int total_host_frames) {
    int pos = 0;
    while (pos < total_host_frames) {
        const int n = std::min(block, total_host_frames - pos);
        juce::AudioBuffer<float> buffer(2, n);
        juce::MidiBuffer midi;
        if (host_offset >= pos && host_offset < pos + n) {
            midi.addEvent(message, host_offset - pos);
        }
        processor.processBlock(buffer, midi);
        pos += n;
    }
}

void testBlockSizeInvarianceAt44100() {
    const auto message =
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100));
    MgstcAudioProcessor small_blocks;
    MgstcAudioProcessor large_blocks;
    small_blocks.prepareToPlay(44'100.0, 64);
    large_blocks.prepareToPlay(44'100.0, 512);
    const auto* psg =
        layerOf(Access::plan(small_blocks), mgstc::engine::TimbreSource::Psg);
    require(psg != nullptr, "PSG layer");
    const auto track = Access::plan(small_blocks).physicalTrack(*psg, 0);

    feedMidiTimeline(small_blocks, 64, message, 441, 1'024);
    feedMidiTimeline(large_blocks, 512, message, 441, 1'024);
    require(
        Access::logHas(small_blocks, 480, track)
            && Access::logHas(large_blocks, 480, track),
        "block size must not change mapped MIDI engine time");
}

void testLongRunDriftAt44100() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(44'100.0, 512);
    constexpr int kSeconds = 60;
    constexpr int kHost = 44'100 * kSeconds;
    int remaining = kHost;
    while (remaining > 0) {
        const int n = std::min(remaining, 512);
        juce::AudioBuffer<float> buffer(2, n);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
        remaining -= n;
    }
    require(Access::hostFrame(processor) == static_cast<std::uint64_t>(kHost),
        "host timeline must advance by 60 s");
    const auto mapped = hostFrameToEngineFrame(
        static_cast<std::uint64_t>(kHost), 44'100);
    const auto engine = Access::frame(processor);
    const auto delta = engine > mapped ? engine - mapped : mapped - engine;
    require(delta <= 1, "60 s at 44.1kHz must not accumulate timeline drift");
    require(
        engine <= mapped,
        "engine must not lead ceil host mapping after 60 s");

    juce::AudioBuffer<float> note_buf(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    const auto started = std::chrono::steady_clock::now();
    processor.processBlock(note_buf, on);
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started)
            .count();
    std::fprintf(
        stderr,
        "Cubase first-note after 60s 44100 elapsed_ms=%.3f %s\n",
        elapsed_ms,
        srcDiag(processor).c_str());
    require(elapsed_ms < 250.0, "first Note On after 60 s must return");
    require(
        Access::srcWatchdogTrips(processor) == 0,
        "first Note On after 60 s must not spin in fillSrcSource");
}

void testRateChangeResetsSrcTimelineAndLatency() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(44'100.0, 512);
    require(Access::usesSrc(processor), "44.1kHz uses SRC");
    require(processor.getLatencySamples() == 7, "44.1kHz SRC latency is 7");
    juce::AudioBuffer<float> on_buf(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(on_buf, on);
    require(Access::scheduler(processor).pendingCount() > 0, "had pending");
    require(Access::frame(processor) > 0, "44.1kHz advanced engine");

    processor.prepareToPlay(96'000.0, 512);
    require(Access::usesSrc(processor), "96kHz uses SRC");
    require(processor.getLatencySamples() == 16, "96kHz SRC latency is 16");
    require(Access::frame(processor) == 0, "rate change resets engine");
    require(Access::hostFrame(processor) == 0, "rate change resets host");
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "rate change drops pending delay");
    require(Access::noteOnCount(processor) == 0, "rate change drops log");

    juce::AudioBuffer<float> silent(2, 512);
    juce::MidiBuffer empty;
    processor.processBlock(silent, empty);
    require(
        channelPeak(silent, 0, 512) < 0.001,
        "no stale audio after 96kHz prepare");

    processor.prepareToPlay(48'000.0, 512);
    require(!Access::usesSrc(processor), "48kHz returns to direct path");
    require(processor.getLatencySamples() == 0, "48kHz latency returns to 0");
    juce::AudioBuffer<float> live(2, 2'048);
    juce::MidiBuffer live_on;
    live_on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(live, live_on);
    double peak = channelPeak(live, 0, 2'048);
    if (peak <= 0.001) {
        juce::AudioBuffer<float> more(2, 2'048);
        juce::MidiBuffer rest;
        processor.processBlock(more, rest);
        peak = channelPeak(more, 0, 2'048);
    }
    require(peak > 0.001, "returning to 48kHz should play");
}

void testTwoProcessorsDoNotShareSrcState() {
    MgstcAudioProcessor a;
    MgstcAudioProcessor b;
    loadDelayedThreeLayerProgram(a);
    a.prepareToPlay(44'100.0, 512);
    b.prepareToPlay(44'100.0, 512);

    juce::AudioBuffer<float> buffer_a(2, 2'048);
    juce::AudioBuffer<float> buffer_b(2, 2'048);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    juce::MidiBuffer empty;
    a.processBlock(buffer_a, on);
    b.processBlock(buffer_b, empty);

    double peak_a = channelPeak(buffer_a, 0, 2'048);
    if (peak_a <= 0.001) {
        juce::AudioBuffer<float> more(2, 2'048);
        juce::MidiBuffer rest;
        a.processBlock(more, rest);
        peak_a = channelPeak(more, 0, 2'048);
    }
    require(peak_a > 0.001, "processor A should sound at 44.1kHz");
    require(
        channelPeak(buffer_b, 0, 2'048) < 0.001,
        "processor B should stay silent");
    require(
        Access::scheduler(a).pendingCount() > 0,
        "processor A should own delayed slots");
    require(
        Access::scheduler(b).pendingCount() == 0,
        "processor B scheduler must stay empty");
}

double estimateHz(
    const juce::AudioBuffer<float>& buffer,
    int start,
    int count,
    double sample_rate) {
    const auto* samples = buffer.getReadPointer(0);
    const int end = std::min(start + count, buffer.getNumSamples());
    int crossings = 0;
    for (int i = start + 1; i < end; ++i) {
        if (samples[i - 1] <= 0.0F && samples[i] > 0.0F) {
            ++crossings;
        }
    }
    const double seconds = static_cast<double>(end - start) / sample_rate;
    require(seconds > 0.0 && crossings > 4, "not enough pitch cycles");
    return static_cast<double>(crossings) / seconds;
}

double pitchAtRate(double rate) {
    MgstcAudioProcessor processor;
    const int frames = std::max(8'192, static_cast<int>(rate * 0.18));
    processor.prepareToPlay(rate, frames);
    juce::AudioBuffer<float> buffer(2, frames);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, midi);
    const int start = static_cast<int>(rate * 0.04);
    const int count = static_cast<int>(rate * 0.10);
    return estimateHz(buffer, start, count, rate);
}

void testPitchIndependentOfHostRate() {
    const auto hz48 = pitchAtRate(48'000.0);
    const auto hz441 = pitchAtRate(44'100.0);
    const auto hz882 = pitchAtRate(88'200.0);
    const auto hz96 = pitchAtRate(96'000.0);
    require(std::abs(hz441 - hz48) / hz48 < 0.03, "44.1kHz pitch drifted");
    require(std::abs(hz882 - hz48) / hz48 < 0.03, "88.2kHz pitch drifted");
    require(std::abs(hz96 - hz48) / hz48 < 0.03, "96kHz pitch drifted");
}

void testDurationIndependentOfHostRate() {
    constexpr std::array rates{44'100.0, 48'000.0, 88'200.0, 96'000.0};
    for (const auto rate : rates) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, 512);
        const auto host_rate = Access::hostRate(processor);
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, on);
        processUntilEngine(processor, 9'600);
        const auto host_seconds = static_cast<double>(Access::hostFrame(processor))
            / static_cast<double>(host_rate);
        require(
            std::abs(host_seconds - 0.2) < 0.02,
            "200 ms delay must stay 200 ms in host time");
        require(
            Access::frame(processor) >= 9'600,
            "engine must reach the 200 ms due frame");
    }
}

void testAllSoundOffAt44100() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(44'100.0, 512);
    const auto* scc = layerOf(
        Access::plan(processor), mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = Access::plan(processor).physicalTrack(*scc, 0);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::allSoundOff(1), 32);
    processor.processBlock(buffer, midi);
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "All Sound Off cancels pending at 44.1kHz");
    processUntilEngine(processor, 10'000);
    require(
        !Access::logHasTrack(processor, scc_track),
        "All Sound Off must not let delayed layers start later at 44.1kHz");
}

void testTwoProcessorsDoNotShareVoiceState() {
    MgstcAudioProcessor a;
    MgstcAudioProcessor b;
    loadDelayedThreeLayerProgram(a);
    prime(a, 512);
    prime(b, 512);

    juce::AudioBuffer<float> buffer_a(2, 2048);
    juce::AudioBuffer<float> buffer_b(2, 2048);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    juce::MidiBuffer empty;
    a.processBlock(buffer_a, on);
    b.processBlock(buffer_b, empty);

    double peak_a = channelPeak(buffer_a, 0, 2048);
    if (peak_a <= 0.001) {
        juce::AudioBuffer<float> more(2, 2048);
        juce::MidiBuffer rest;
        a.processBlock(more, rest);
        peak_a = channelPeak(more, 0, 2048);
    }
    require(peak_a > 0.001, "processor A should sound");
    require(
        channelPeak(buffer_b, 0, 2048) < 0.001,
        "processor B should stay silent");
    require(
        Access::scheduler(a).pendingCount() > 0,
        "processor A should own delayed slots");
    require(
        Access::scheduler(b).pendingCount() == 0,
        "processor B scheduler must stay empty");
}

void testZeroDelayFiresAtMidiFrame() {
    MgstcAudioProcessor processor;
    prime(processor, 512);
    const auto* psg = layerOf(Access::plan(processor), mgstc::engine::TimbreSource::Psg);
    require(psg != nullptr, "smoke program has PSG");
    require(
        delayMillisecondsToEngineFrames(psg->start_delay_ms) == 0,
        "PSG layer must stay zero-delay");

    const auto block_start = Access::frame(processor);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        128);
    processor.processBlock(buffer, midi);

    const auto track = Access::plan(processor).physicalTrack(*psg, 0);
    require(
        Access::logHas(processor, block_start + 128, track),
        "zero-delay layer must NoteOn at the MIDI sample");
    require(
        channelPeak(buffer, 0, 128) < 0.001,
        "zero-delay audio must not start before MIDI");
}

void testDelayedLayersFireAtExactDueAndAcrossBlocks() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    const auto* opll = layerOf(plan, mgstc::engine::TimbreSource::Opll);
    require(scc != nullptr && opll != nullptr, "smoke has SCC and OPLL");
    const auto scc_delay =
        delayMillisecondsToEngineFrames(scc->start_delay_ms);
    const auto opll_delay =
        delayMillisecondsToEngineFrames(opll->start_delay_ms);
    require(scc_delay == 9600, "SCC smoke delay is 200 ms");
    require(opll_delay == 19200, "OPLL smoke delay is 400 ms");

    juce::AudioBuffer<float> first(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        400);
    processor.processBlock(first, on);

    const auto note_frame = static_cast<std::uint64_t>(400);
    const auto scc_due = note_frame + scc_delay;
    const auto opll_due = note_frame + opll_delay;
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto opll_track = plan.physicalTrack(*opll, 0);

    require(Access::scheduler(processor).isPending(scc_track), "SCC pending");
    require(Access::scheduler(processor).isPending(opll_track), "OPLL pending");
    require(
        Access::scheduler(processor).event(scc_track)->due_frame == scc_due,
        "SCC due is absolute note+delay");
    require(
        !Access::logHasTrack(processor, scc_track),
        "SCC must not fire in the first block");

    processUntilFrame(processor, scc_due);
    require(Access::frame(processor) == scc_due, "landed on SCC due");
    require(
        Access::logHas(processor, scc_due, scc_track),
        "SCC fires at exact due frame");
    require(
        !Access::logHasTrack(processor, opll_track),
        "OPLL must still be waiting");

    processUntilFrame(processor, opll_due);
    require(
        Access::logHas(processor, opll_due, opll_track),
        "OPLL fires at exact due frame");
    require(Access::scheduler(processor).pendingCount() == 0, "all due consumed");
}

void testNoteOffBeforeDueCancelsDelayedLayers() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto scc_due =
        delayMillisecondsToEngineFrames(scc->start_delay_ms);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 100);
    processor.processBlock(buffer, midi);

    require(
        Access::scheduler(processor).pendingCount() == 0,
        "note off before due cancels pending");
    require(
        Access::isInactive(processor, scc_track),
        "cancelled layer is inactive");

    processUntilFrame(processor, scc_due + 64);
    require(
        !Access::logHasTrack(processor, scc_track),
        "cancelled delayed layer must never NoteOn");
}

void testNoteOffAfterDueLeavesReleasePath() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto scc_due =
        delayMillisecondsToEngineFrames(scc->start_delay_ms);

    juce::AudioBuffer<float> on_buf(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(on_buf, on);
    processUntilFrame(processor, scc_due);
    require(Access::logHas(processor, scc_due, scc_track), "delayed layer sounded");
    require(
        Access::isActive(processor, scc_track),
        "sounded layer is Active");

    juce::AudioBuffer<float> off_buf(2, 512);
    juce::MidiBuffer off;
    off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    processor.processBlock(off_buf, off);
    require(
        Access::isInactive(processor, scc_track),
        "note off after due clears Active");
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "no pending after sounding note off");
}

void testSameFrameNoteOffCancelsDueEvent() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const int due = static_cast<int>(
        delayMillisecondsToEngineFrames(scc->start_delay_ms));

    juce::AudioBuffer<float> buffer(2, due + 64);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), due);
    processor.processBlock(buffer, midi);

    require(
        !Access::logHasTrack(processor, scc_track),
        "same-frame NoteOff must prevent delayed NoteOn");
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "same-frame cancel leaves no pending");
}

void testVoiceStealCancelsOldPending() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    require(plan.voice_capacity == 3, "smoke polyphony is 3");
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto scc_delay =
        delayMillisecondsToEngineFrames(scc->start_delay_ms);

    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 61, static_cast<juce::uint8>(100)), 1);
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 62, static_cast<juce::uint8>(100)), 2);
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 63, static_cast<juce::uint8>(100)), 3);
    processor.processBlock(buffer, midi);

    const auto* event = Access::scheduler(processor).event(scc_track);
    require(event != nullptr, "voice 0 still has a delayed SCC");
    require(event->midi_note == 63, "stolen voice carries the new note");
    require(
        event->due_frame == 3 + scc_delay,
        "new reservation uses the steal sample");

    processUntilFrame(processor, scc_delay);
    require(
        !Access::logHas(processor, scc_delay, scc_track),
        "stolen note's original due must not fire");
    processUntilFrame(processor, 3 + scc_delay);
    require(
        Access::logHas(processor, 3 + scc_delay, scc_track),
        "new note's delayed layer fires at its due");
}

void testAllNotesOffCancelsPending() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::allNotesOff(1), 64);
    processor.processBlock(buffer, midi);
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "All Notes Off cancels pending");

    const auto* scc = layerOf(
        Access::plan(processor), mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = Access::plan(processor).physicalTrack(*scc, 0);
    processEmpty(processor, 10000);
    require(
        !Access::logHasTrack(processor, scc_track),
        "All Notes Off must not let delayed layers start later");
}

void testAllSoundOffCancelsPending() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(juce::MidiMessage::allSoundOff(1), 32);
    processor.processBlock(buffer, midi);
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "All Sound Off cancels pending");

    const auto* scc = layerOf(
        Access::plan(processor), mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = Access::plan(processor).physicalTrack(*scc, 0);
    processEmpty(processor, 10000);
    require(
        !Access::logHasTrack(processor, scc_track),
        "All Sound Off must not let delayed layers start later");
}

void testLifecycleResetDropsPending() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, on);
    require(Access::scheduler(processor).pendingCount() > 0, "had pending");

    processor.releaseResources();
    require(Access::scheduler(processor).pendingCount() == 0, "release clears");
    require(Access::frame(processor) == 0, "release resets timeline");

    processor.prepareToPlay(48'000.0, 512);
    require(Access::scheduler(processor).pendingCount() == 0, "prepare clears");
    processEmpty(processor, 20000);
    require(
        Access::noteOnCount(processor) == 0,
        "old reservations must not fire after prepareToPlay");
}

void waitForCurrentProgram(MgstcAudioProcessor& processor, int expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (processor.getCurrentProgram() != expected
        && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(processor.getCurrentProgram() == expected, "valid PC reaches its confirmed playing address");
}

void testProgramChangeDropsPending() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, on);
    require(Access::scheduler(processor).pendingCount() == 2,
        "old program has two reservations before switching");
    processor.setCurrentProgram(127);
    waitForCurrentProgram(processor, 127);
    processEmpty(processor, 512);
    require(Access::scheduler(processor).pendingCount() == 0,
        "changing to an empty address cancels pending reservations");
    processEmpty(processor, 20000);
    require(Access::noteOnCount(processor) == 0,
        "old reservations never fire after a program change");
}

std::uint64_t fnvMix(std::uint64_t hash, float sample) {
    const auto bits = static_cast<std::uint32_t>(
        std::bit_cast<std::uint32_t>(sample));
    hash ^= bits;
    hash *= 1099511628211ULL;
    return hash;
}

template <typename Render>
double timeFrames(int frames, Render&& render, std::uint64_t* hash) {
    std::uint64_t mixed = 14695981039346656037ULL;
    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        mixed = fnvMix(mixed, render());
    }
    if (hash != nullptr) {
        *hash = mixed;
    }
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - started)
        .count();
}

// Pre-ring SincRateConv: linear history shift, std::abs / std::min lookup.
// The ring buffer must match this sample for sample, including channel taps.
class LinearShiftSinc {
public:
    static constexpr std::size_t kTapCount = 16;
    static constexpr std::size_t kTableReso = 256;

    LinearShiftSinc(double input_hz, double output_hz)
        : input_hz_(input_hz)
        , output_hz_(output_hz)
        , ratio_(input_hz / output_hz) {
        constexpr double half_taps = static_cast<double>(kTapCount) / 2.0;
        const bool downsample = output_hz < input_hz;
        for (std::size_t i = 0; i < sinc_table_.size(); ++i) {
            const double x =
                static_cast<double>(i) / static_cast<double>(kTableReso);
            const double kernel = downsample
                ? windowed(x / ratio_, half_taps) / ratio_
                : windowed(x, half_taps);
            sinc_table_[i] = static_cast<float>(kernel);
        }
    }

    template <typename Generate>
    float next(Generate&& generate, std::span<float> channels = {}) noexcept {
        if (!channels.empty() && !tracking_) {
            channel_history_ = {};
        }
        tracking_ = !channels.empty();
        while (input_hz_ > time_) {
            time_ += output_hz_;
            push(static_cast<float>(generate()));
            for (std::size_t ch = 0; ch < channels.size(); ++ch) {
                auto& history = channel_history_[ch];
                for (std::size_t k = 1; k < kTapCount; ++k) {
                    history[k - 1] = history[k];
                }
                history.back() = channels[ch];
            }
        }
        time_ -= input_hz_;
        const float mixed = interpolate();
        constexpr double center = static_cast<double>(kTapCount) / 2.0 - 1.0;
        std::array<float, kTapCount> coefficients{};
        if (!channels.empty()) {
            for (std::size_t k = 0; k < kTapCount; ++k) {
                coefficients[k] = lookup(static_cast<double>(k) - center - frac_);
            }
        }
        for (std::size_t ch = 0; ch < channels.size(); ++ch) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kTapCount; ++k) {
                sum += static_cast<double>(channel_history_[ch][k])
                    * static_cast<double>(coefficients[k]);
            }
            channels[ch] = static_cast<float>(sum);
        }
        return mixed;
    }

    void reset() noexcept {
        history_.fill(0.0F);
        channel_history_ = {};
        tracking_ = false;
        time_ = 0.0;
        frac_ = 0.0;
    }

private:
    static double windowed(double x, double half_taps) noexcept {
        constexpr double pi = std::numbers::pi_v<double>;
        const double window = 0.42
            - 0.5 * std::cos(2.0 * pi * (0.5 + 0.5 * x / half_taps))
            + 0.08 * std::cos(4.0 * pi * (0.5 + 0.5 * x / half_taps));
        if (x == 0.0) {
            return window;
        }
        return window * (std::sin(pi * x) / (pi * x));
    }

    void push(float sample) noexcept {
        for (std::size_t i = 0; i + 1 < history_.size(); ++i) {
            history_[i] = history_[i + 1];
        }
        history_.back() = sample;
    }

    float lookup(double x) const noexcept {
        const auto index = static_cast<int>(
            std::abs(x) * static_cast<double>(kTableReso));
        const auto clamped = std::min(
            static_cast<int>(sinc_table_.size()) - 1,
            index);
        return sinc_table_[static_cast<std::size_t>(clamped)];
    }

    float interpolate() noexcept {
        frac_ += ratio_;
        frac_ -= std::floor(frac_);
        double sum = 0.0;
        constexpr double center = static_cast<double>(kTapCount) / 2.0 - 1.0;
        for (std::size_t k = 0; k < history_.size(); ++k) {
            const double x = static_cast<double>(k) - center - frac_;
            sum += static_cast<double>(history_[k])
                * static_cast<double>(lookup(x));
        }
        return static_cast<float>(sum);
    }

    double input_hz_{};
    double output_hz_{};
    double ratio_{};
    double time_{};
    double frac_{};
    std::array<float, kTapCount> history_{};
    std::array<std::array<float, kTapCount>, 14> channel_history_{};
    bool tracking_{};
    std::array<float, kTableReso * kTapCount / 2> sinc_table_{};
};

void requireSameBits(float left, float right, const char* label) {
    require(
        std::bit_cast<std::uint32_t>(left) == std::bit_cast<std::uint32_t>(right),
        label);
}

double sincSource(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return static_cast<double>(static_cast<std::int32_t>(state >> 16) - 32768)
        / 32768.0;
}

void compareSincSpans(
    double input_hz,
    int frames,
    int channel_count,
    bool reset_midway) {
    mgstc::engine::SincRateConv ring(input_hz, 48'000.0);
    LinearShiftSinc linear(input_hz, 48'000.0);
    std::uint32_t ring_state = 1;
    std::uint32_t linear_state = 1;
    int ring_calls = 0;
    int linear_calls = 0;
    std::array<float, 3> ring_channels{};
    std::array<float, 3> linear_channels{};
    for (int frame = 0; frame < frames; ++frame) {
        if (reset_midway && frame == frames / 2) {
            ring.reset();
            linear.reset();
        }
        const int active = (frame % 5 == 0) ? 0 : channel_count;
        for (int ch = 0; ch < active; ++ch) {
            const float sample = static_cast<float>(frame * 3 + ch) * 0.001F;
            ring_channels[static_cast<std::size_t>(ch)] = sample;
            linear_channels[static_cast<std::size_t>(ch)] = sample;
        }
        const auto ring_span = std::span<float>(
            ring_channels.data(), static_cast<std::size_t>(active));
        const auto linear_span = std::span<float>(
            linear_channels.data(), static_cast<std::size_t>(active));
        const float ring_mixed = ring.next(
            [&] {
                ++ring_calls;
                return sincSource(ring_state);
            },
            ring_span);
        const float linear_mixed = linear.next(
            [&] {
                ++linear_calls;
                return sincSource(linear_state);
            },
            linear_span);
        requireSameBits(ring_mixed, linear_mixed, "sinc ring mono");
        for (int ch = 0; ch < active; ++ch) {
            requireSameBits(
                ring_channels[static_cast<std::size_t>(ch)],
                linear_channels[static_cast<std::size_t>(ch)],
                "sinc ring channel");
        }
    }
    require(ring_calls == linear_calls, "sinc generate count");
}

void testSincRingMatchesLinearShift() {
    constexpr std::array rates{3'579'545.0 / 16.0, 3'579'545.0 / 72.0};
    for (const double rate : rates) {
        compareSincSpans(rate, 4'800, 0, false);
        compareSincSpans(rate, 4'800, 3, false);
        compareSincSpans(rate, 800, 3, true);
    }
}

void profileEngineIdleBreakdown() {
    constexpr int kFrames = 48'000;
    mgstc::engine::ChipRack rack;
    require(rack.valid(), "ChipRack must construct");
    std::uint64_t rack_hash = 0;
    const auto chip_ms = timeFrames(
        kFrames,
        [&] { return rack.renderSample().psg; },
        &rack_hash);

    std::array<float, 1024> pcm{};
    auto render_core = [&](bool scope) {
        mgstc::engine::EngineCore core;
        core.setOpllScopeEnabled(scope);
        const auto started = std::chrono::steady_clock::now();
        int remain = kFrames;
        while (remain > 0) {
            const int n = std::min(remain, 512);
            static_cast<void>(core.render(
                std::span<float>(pcm.data(), static_cast<std::size_t>(n) * 2)));
            remain -= n;
        }
        return std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - started)
            .count();
    };
    const auto core_scope_ms = render_core(true);
    const auto core_noscope_ms = render_core(false);

    mgstc::engine::DcBlocker blocker(48'000.0F, 3.4F);
    const auto mix_ms = timeFrames(
        kFrames,
        [&] {
            return std::clamp(blocker.process(0.0F), -1.0F, 1.0F);
        },
        nullptr);

    std::fprintf(
        stderr,
        "Idle breakdown 48k/1s ChipRack_ms=%.3f EngineCore_scope_ms=%.3f "
        "EngineCore_noscope_ms=%.3f mix_dc_ms=%.3f rack_hash=%llx\n",
        chip_ms,
        core_scope_ms,
        core_noscope_ms,
        mix_ms,
        static_cast<unsigned long long>(rack_hash));

#ifdef NDEBUG
    using mgstc::engine::ChipId;
    using mgstc::engine::WriteReason;
    constexpr double kPsgNative = 3'579'545.0 / 16.0;
    constexpr double kOpllNative = 3'579'545.0 / 72.0;
    auto time_sinc = [](double input_hz) {
        mgstc::engine::SincRateConv conv(input_hz, 48'000.0);
        std::uint32_t state = 1;
        return timeFrames(
            kFrames,
            [&] {
                return conv.next([&] {
                    state = state * 1664525U + 1013904223U;
                    return static_cast<float>(
                               static_cast<int>(state >> 16) - 32768)
                        / 32768.0F;
                });
            },
            nullptr);
    };

    mgstc::engine::Ym2149Adapter psg;
    mgstc::engine::SccAdapter scc;
    mgstc::engine::Ym2413Adapter opll;
    require(psg.valid() && scc.valid() && opll.valid(), "adapters construct");
    std::uint64_t psg_idle_hash = 0;
    std::uint64_t scc_idle_hash = 0;
    std::uint64_t opll_idle_hash = 0;
    const auto psg_idle = timeFrames(
        kFrames, [&] { return psg.renderSample(); }, &psg_idle_hash);
    const auto scc_idle = timeFrames(
        kFrames, [&] { return scc.renderSample(); }, &scc_idle_hash);
    const auto opll_idle = timeFrames(
        kFrames, [&] { return opll.renderSample(); }, &opll_idle_hash);

    mgstc::engine::Ym2149Adapter psg_tone;
    require(psg_tone.write(0, 0xAB), "psg period lo");
    require(psg_tone.write(1, 0x01), "psg period hi");
    require(psg_tone.write(7, 0xBE), "psg mixer");
    require(psg_tone.write(8, 0x0F), "psg volume");
    std::uint64_t psg_tone_hash = 0;
    const auto psg_tone_ms = timeFrames(
        kFrames, [&] { return psg_tone.renderSample(); }, &psg_tone_hash);

    mgstc::engine::SccAdapter scc_tone;
    for (std::uint8_t index = 0; index < 32; ++index) {
        require(
            scc_tone.write(
                0,
                index,
                static_cast<std::uint8_t>(index < 16 ? 0x7F : 0x80)),
            "scc wave");
    }
    require(scc_tone.write(1, 0, 0xAB), "scc freq lo");
    require(scc_tone.write(1, 1, 0x01), "scc freq hi");
    require(scc_tone.write(2, 0, 0x0F), "scc volume");
    require(scc_tone.write(3, 0, 0x01), "scc key");
    std::uint64_t scc_tone_hash = 0;
    const auto scc_tone_ms = timeFrames(
        kFrames, [&] { return scc_tone.renderSample(); }, &scc_tone_hash);

    mgstc::engine::Ym2413Adapter opll_tone;
    const std::array<std::uint8_t, 8> original_patch{
        0x21, 0x21, 0x00, 0x00, 0xF0, 0xF0, 0x00, 0x00,
    };
    for (std::uint8_t address = 0; address < original_patch.size(); ++address) {
        require(
            opll_tone.write(address, original_patch[address]),
            "opll patch");
    }
    require(opll_tone.write(0x30, 0x00), "opll inst");
    require(opll_tone.write(0x20, 0x16), "opll key");
    require(opll_tone.write(0x10, 0xAC), "opll freq");
    std::uint64_t opll_tone_hash = 0;
    const auto opll_tone_ms = timeFrames(
        kFrames, [&] { return opll_tone.renderSample(); }, &opll_tone_hash);

    mgstc::engine::ChipRack sounding;
    const std::array<mgstc::engine::RegisterWrite, 4> psg_setup{{
        {0, 0, ChipId::Psg, 0, 0, 0xAB, 0, WriteReason::Frequency},
        {0, 1, ChipId::Psg, 0, 1, 0x01, 0, WriteReason::Frequency},
        {0, 2, ChipId::Psg, 0, 7, 0xBE, 0, WriteReason::Patch},
        {0, 3, ChipId::Psg, 0, 8, 0x0F, 0, WriteReason::Volume},
    }};
    require(sounding.apply(psg_setup), "sounding psg");
    std::uint32_t sequence = 4;
    for (std::uint8_t index = 0; index < 32; ++index) {
        require(
            sounding.apply({
                0,
                sequence++,
                ChipId::Scc,
                0,
                index,
                static_cast<std::uint8_t>(index < 16 ? 0x7F : 0x80),
                3,
                WriteReason::Patch,
            }),
            "sounding scc wave");
    }
    const std::array<mgstc::engine::RegisterWrite, 7> rest_setup{{
        {0, sequence++, ChipId::Scc, 1, 0, 0xAB, 3, WriteReason::Frequency},
        {0, sequence++, ChipId::Scc, 1, 1, 0x01, 3, WriteReason::Frequency},
        {0, sequence++, ChipId::Scc, 2, 0, 0x0F, 3, WriteReason::Volume},
        {0, sequence++, ChipId::Scc, 3, 0, 0x01, 3, WriteReason::KeyOn},
        {0, sequence++, ChipId::Opll, 0, 0x30, 0x10, 8, WriteReason::Patch},
        {0, sequence++, ChipId::Opll, 0, 0x20, 0x16, 8, WriteReason::KeyOn},
        {0, sequence++, ChipId::Opll, 0, 0x10, 0xAC, 8, WriteReason::Frequency},
    }};
    require(sounding.apply(rest_setup), "sounding scc/opll");
    const auto rack_sound_ms = timeFrames(
        kFrames, [&] { return sounding.renderSample().psg; }, nullptr);
    const auto rack_capture_ms = timeFrames(
        kFrames,
        [&] { return sounding.renderSample(true).psg; },
        nullptr);
    mgstc::engine::ChipRack warm;
    require(warm.valid(), "warm ChipRack");
    const auto rack_warm_ms = timeFrames(
        kFrames, [&] { return warm.renderSample().psg; }, nullptr);

    std::fprintf(
        stderr,
        "Chip split 48k/1s PSG_idle_ms=%.3f PSG_tone_ms=%.3f "
        "SCC_idle_ms=%.3f SCC_tone_ms=%.3f OPLL_idle_ms=%.3f "
        "OPLL_tone_ms=%.3f sinc_psg_ratio_ms=%.3f sinc_opll_ratio_ms=%.3f "
        "rack_sound_ms=%.3f rack_capture_ms=%.3f rack_warm_ms=%.3f\n",
        psg_idle,
        psg_tone_ms,
        scc_idle,
        scc_tone_ms,
        opll_idle,
        opll_tone_ms,
        time_sinc(kPsgNative),
        time_sinc(kOpllNative),
        rack_sound_ms,
        rack_capture_ms,
        rack_warm_ms);
    auto hash_fresh = [](auto construct, int frames) {
        auto chip = construct();
        std::uint64_t hash = 0;
        static_cast<void>(timeFrames(
            frames, [&] { return chip.renderSample(); }, &hash));
        return hash;
    };
    const auto psg_10 = hash_fresh(
        [] { return mgstc::engine::Ym2149Adapter(); }, kFrames * 10);
    const auto opll_10 = hash_fresh(
        [] { return mgstc::engine::Ym2413Adapter(); }, kFrames * 10);
    const auto psg_60 = hash_fresh(
        [] { return mgstc::engine::Ym2149Adapter(); }, kFrames * 60);
    const auto opll_60 = hash_fresh(
        [] { return mgstc::engine::Ym2413Adapter(); }, kFrames * 60);
    auto hash_psg_after_idle = [](int idle) {
        mgstc::engine::Ym2149Adapter chip;
        for (int i = 0; i < idle; ++i) {
            static_cast<void>(chip.renderSample());
        }
        require(chip.write(0, 0xAB) && chip.write(1, 0x01)
                    && chip.write(7, 0xBE) && chip.write(8, 0x0F),
            "psg after idle");
        std::uint64_t hash = 0;
        static_cast<void>(timeFrames(
            kFrames, [&] { return chip.renderSample(); }, &hash));
        return hash;
    };
    auto hash_opll_after_idle = [](int idle) {
        mgstc::engine::Ym2413Adapter chip;
        for (int i = 0; i < idle; ++i) {
            static_cast<void>(chip.renderSample());
        }
        const std::array<std::uint8_t, 8> patch{
            0x21, 0x21, 0x00, 0x00, 0xF0, 0xF0, 0x00, 0x00,
        };
        for (std::uint8_t address = 0; address < patch.size(); ++address) {
            require(chip.write(address, patch[address]), "opll after idle");
        }
        require(chip.write(0x30, 0x00) && chip.write(0x20, 0x16)
                    && chip.write(0x10, 0xAC),
            "opll key after idle");
        std::uint64_t hash = 0;
        static_cast<void>(timeFrames(
            kFrames, [&] { return chip.renderSample(); }, &hash));
        return hash;
    };
    const auto psg_note0 = hash_psg_after_idle(0);
    const auto psg_note1 = hash_psg_after_idle(kFrames);
    const auto psg_note10 = hash_psg_after_idle(kFrames * 10);
    const auto psg_note60 = hash_psg_after_idle(kFrames * 60);
    const auto opll_note0 = hash_opll_after_idle(0);
    const auto opll_note1 = hash_opll_after_idle(kFrames);
    const auto opll_note10 = hash_opll_after_idle(kFrames * 10);
    const auto opll_note60 = hash_opll_after_idle(kFrames * 60);
    std::fprintf(
        stderr,
        "PCM hash psg_idle_1s=%016llx scc_idle_1s=%016llx opll_idle_1s=%016llx "
        "psg_tone_1s=%016llx scc_tone_1s=%016llx opll_tone_1s=%016llx "
        "psg_idle_10s=%016llx opll_idle_10s=%016llx "
        "psg_idle_60s=%016llx opll_idle_60s=%016llx "
        "psg_note_after_0=%016llx psg_note_after_1s=%016llx "
        "psg_note_after_10s=%016llx psg_note_after_60s=%016llx "
        "opll_note_after_0=%016llx opll_note_after_1s=%016llx "
        "opll_note_after_10s=%016llx opll_note_after_60s=%016llx\n",
        static_cast<unsigned long long>(psg_idle_hash),
        static_cast<unsigned long long>(scc_idle_hash),
        static_cast<unsigned long long>(opll_idle_hash),
        static_cast<unsigned long long>(psg_tone_hash),
        static_cast<unsigned long long>(scc_tone_hash),
        static_cast<unsigned long long>(opll_tone_hash),
        static_cast<unsigned long long>(psg_10),
        static_cast<unsigned long long>(opll_10),
        static_cast<unsigned long long>(psg_60),
        static_cast<unsigned long long>(opll_60),
        static_cast<unsigned long long>(psg_note0),
        static_cast<unsigned long long>(psg_note1),
        static_cast<unsigned long long>(psg_note10),
        static_cast<unsigned long long>(psg_note60),
        static_cast<unsigned long long>(opll_note0),
        static_cast<unsigned long long>(opll_note1),
        static_cast<unsigned long long>(opll_note10),
        static_cast<unsigned long long>(opll_note60));
    require(psg_tone_hash == 0x87fb8b985f6f522bULL, "psg tone pcm");
    require(scc_tone_hash == 0xb5847d925273a925ULL, "scc tone pcm");
    require(opll_tone_hash == 0x19aafbc80013f191ULL, "opll tone pcm");
    require(psg_note0 == 0x87fb8b985f6f522bULL, "psg note after 0");
    require(psg_note1 == 0x37becf2600dcf147ULL, "psg note after 1s");
    require(psg_note10 == 0xa98dcd45456d8911ULL, "psg note after 10s");
    require(psg_note60 == 0x098def64738b3ff5ULL, "psg note after 60s");
    require(opll_note0 == 0x19aafbc80013f191ULL, "opll note after 0");
    require(opll_note1 == 0x2a9082c034cdd2d0ULL, "opll note after 1s");
    require(opll_note10 == 0x0b3d8c04f8a70453ULL, "opll note after 10s");
    require(opll_note60 == 0xebfa32d4a20a4aeaULL, "opll note after 60s");
#else
    std::fprintf(stderr, "Chip split skipped in Debug\n");
#endif
}

std::vector<float> captureNotePcmAfterSilence(int silence_frames) {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    processSilence(processor, silence_frames, 512);
    juce::AudioBuffer<float> on_buf(2, 2048);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(on_buf, on);
    std::vector<float> pcm(
        static_cast<std::size_t>(on_buf.getNumSamples()));
    const auto* left = on_buf.getReadPointer(0);
    for (int i = 0; i < on_buf.getNumSamples(); ++i) {
        pcm[static_cast<std::size_t>(i)] = left[i];
    }
    return pcm;
}

double maxAbsDiff(
    const std::vector<float>& a,
    const std::vector<float>& b) {
    require(a.size() == b.size(), "PCM compare size");
    double peak = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        peak = std::max(
            peak,
            static_cast<double>(std::fabs(a[i] - b[i])));
    }
    return peak;
}

std::uint64_t hashPcm(const std::vector<float>& pcm) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const float sample : pcm) {
        hash = fnvMix(hash, sample);
    }
    return hash;
}

void testIdleDurationChangesNextNotePcm() {
    const auto pcm0 = captureNotePcmAfterSilence(0);
    const auto pcm1s = captureNotePcmAfterSilence(48'000);
#ifdef NDEBUG
    const auto pcm10s = captureNotePcmAfterSilence(480'000);
    const auto pcm60s = captureNotePcmAfterSilence(2'880'000);
#else
    const auto pcm10s = pcm1s;
    const auto pcm60s = pcm1s;
#endif
    const auto d1 = maxAbsDiff(pcm0, pcm1s);
    const auto d10 = maxAbsDiff(pcm0, pcm10s);
    std::fprintf(
        stderr,
        "Idle PCM next-note maxdiff 0vs1s=%.6g 0vs10s=%.6g "
        "hash0=%016llx hash1s=%016llx hash10s=%016llx hash60s=%016llx\n",
        d1,
        d10,
        static_cast<unsigned long long>(hashPcm(pcm0)),
        static_cast<unsigned long long>(hashPcm(pcm1s)),
        static_cast<unsigned long long>(hashPcm(pcm10s)),
        static_cast<unsigned long long>(hashPcm(pcm60s)));
    // Chip clocks keep running while silent. Skipping them would not match
    // full render, so idle synthesis is not skipped.
#ifdef NDEBUG
    require(hashPcm(pcm0) == 0xdf5a02060aa6e92bULL, "next note after 0");
    require(hashPcm(pcm1s) == 0x2b87be7c9976c757ULL, "next note after 1s");
    require(hashPcm(pcm10s) == 0xe55be4bed683f0aeULL, "next note after 10s");
    require(hashPcm(pcm60s) == 0xf311345bfc9d6f71ULL, "next note after 60s");
#endif
}

void testNeverPlayedIsQuiescentAndReleaseStillSounds() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    processSilence(processor, 512, 512);
    require(
        Access::pluginQuiescent(processor),
        "never-played silence must be plugin-quiescent");
    require(
        !Access::hasRealtimeWork(processor),
        "never-played session has no software envelope work");

    juce::AudioBuffer<float> on_buf(2, 512);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(on_buf, on);
    require(
        !Access::pluginQuiescent(processor),
        "active/pending layers are not quiescent");

    processEmpty(processor, 20'000);
    juce::AudioBuffer<float> off_buf(2, 512);
    juce::MidiBuffer off;
    off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    processor.processBlock(off_buf, off);
    juce::AudioBuffer<float> tail(2, 512);
    juce::MidiBuffer empty;
    processor.processBlock(tail, empty);
    require(
        channelPeak(tail, 0, 512) > 0.0001,
        "release tail must keep rendering after Note Off");
}

void testBatchSourceRenderCallCount() {
    auto measure = [](double rate, int block, bool sounding) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, block);
        processSilence(processor, 8 * block, block);
        if (sounding) {
            juce::AudioBuffer<float> on_buf(2, block);
            juce::MidiBuffer on;
            on.addEvent(
                juce::MidiMessage::noteOn(
                    1, 60, static_cast<juce::uint8>(100)),
                block / 2);
            processor.processBlock(on_buf, on);
            const auto calls = Access::renderAudioCalls(processor);
            const auto cb = Access::srcCallbacks(processor);
            std::fprintf(
                stderr,
                "Batch calls rate=%.1f block=%d sounding=1 "
                "renderAudio=%u src_cb=%u fill_iters=%u\n",
                rate,
                block,
                calls,
                cb,
                Access::srcFillIters(processor));
            require(
                calls < static_cast<std::uint32_t>(block),
                "sounding block must not renderAudio per host sample");
            if (Access::usesSrc(processor)) {
                require(
                    cb <= 8,
                    "SRC must pull batched source, not one frame per callback");
            }
            return;
        }
        juce::AudioBuffer<float> buffer(2, block);
        juce::MidiBuffer midi;
        processor.processBlock(buffer, midi);
        const auto calls = Access::renderAudioCalls(processor);
        const auto cb = Access::srcCallbacks(processor);
        std::fprintf(
            stderr,
            "Batch calls rate=%.1f block=%d sounding=0 "
            "renderAudio=%u src_cb=%u fill_iters=%u\n",
            rate,
            block,
            calls,
            cb,
            Access::srcFillIters(processor));
        require(calls <= 4, "idle batch should be a handful of renderAudio calls");
        if (Access::usesSrc(processor)) {
            require(cb <= 4, "idle SRC callbacks should be buffer bounds, not 1-frame");
        }
    };
    measure(44'100.0, 512, false);
    measure(44'100.0, 512, true);
    measure(96'000.0, 512, false);
    measure(48'000.0, 512, false);
}

void testMidBlockNoteIsNotRoundedToBatchStart() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(44'100.0, 512);
    const auto* psg =
        layerOf(Access::plan(processor), mgstc::engine::TimbreSource::Psg);
    require(psg != nullptr, "PSG layer");
    const auto track = Access::plan(processor).physicalTrack(*psg, 0);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        256);
    processor.processBlock(buffer, midi);
    const auto expected = hostFrameToEngineFrame(256, 44'100);
    require(
        Access::logHas(processor, expected, track),
        "mid-block MIDI must keep its mapped engine frame");
    require(
        !Access::logHas(processor, 0, track),
        "batch source must not snap MIDI to the block start");
}

bool bufferAllFinite(const juce::AudioBuffer<float>& buffer) {
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
        const auto* samples = buffer.getReadPointer(channel);
        const int count = buffer.getNumSamples();
        for (int i = 0; i < count; ++i) {
            if (!std::isfinite(samples[i])) {
                return false;
            }
        }
    }
    return true;
}

void testNon48kHzOutputIsFinite() {
    constexpr std::array rates{44'100.0, 48'000.0, 88'200.0, 96'000.0};
    for (const auto rate : rates) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, 512);
        for (int block = 0; block < 8; ++block) {
            juce::AudioBuffer<float> buffer(2, 512);
            juce::MidiBuffer midi;
            if (block == 0) {
                midi.addEvent(
                    juce::MidiMessage::noteOn(
                        1, 60, static_cast<juce::uint8>(100)),
                    0);
            } else if (block == 4) {
                midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            }
            processor.processBlock(buffer, midi);
            require(
                bufferAllFinite(buffer),
                "non-48kHz path produced NaN or Inf");
        }
    }
}

void testLatencyReportedOnlyFromPrepareAndRelease() {
    require(
        Access::diagnosticMode() == kVst3DiagOff,
        "normal processor tests must compile with diagnostic OFF");
    require(
        !MgstcAudioProcessor::kProcessBlockUsesScopedNoDenormals,
        "fact: processBlock has no ScopedNoDenormals");

    MgstcAudioProcessor processor;
    require(Access::latencyCalls(processor) == 0, "no latency before prepare");
    processor.prepareToPlay(44'100.0, 512);
    require(
        Access::prepareToPlayCount(processor) == 1, "one prepareToPlay");
    require(
        Access::latencyCalls(processor) == 1,
        "44.1kHz prepare reports the final SRC group delay once");
    require(
        Access::latencyChanged(processor) == 1,
        "first 44.1kHz prepare notifies once (0 -> 7)");
    require(
        Access::latencySame(processor) == 0,
        "first 44.1kHz prepare must not bounce through 0");
    require(processor.getLatencySamples() == 7, "44.1kHz latency is 7");

    const auto after_prepare = Access::latencyCalls(processor);
    for (int i = 0; i < 64; ++i) {
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        if (i == 0) {
            midi.addEvent(
                juce::MidiMessage::noteOn(
                    1, 60, static_cast<juce::uint8>(100)),
                0);
        }
        processor.processBlock(buffer, midi);
        require(
            Access::lastNumSamples(processor) == 512,
            "host block size should stay 512 in this harness");
        require(
            Access::lastBufferChannels(processor) == 2,
            "host channel count should stay stereo in this harness");
        require(
            Access::processSampleRateHz(processor) == 44'100,
            "processBlock sample rate should stay 44100");
    }
    require(
        Access::processBlockCount(processor) == 64,
        "processBlock counter should track calls");
    require(
        Access::latencyCalls(processor) == after_prepare,
        "processBlock must not call setLatencySamples");
    require(
        Access::latencyFromProcess(processor) == 0,
        "Audio Thread must not notify latency");
    require(
        Access::sampleRateChangesInProcess(processor) == 0,
        "sample rate must not change per block");

    processor.prepareToPlay(48'000.0, 512);
    require(
        Access::prepareToPlayCount(processor) == 2, "second prepareToPlay");
    require(
        Access::latencyCalls(processor) == after_prepare + 1,
        "48kHz prepare reports final latency 0 once");
    require(processor.getLatencySamples() == 0, "48kHz latency returns to 0");
    juce::AudioBuffer<float> live(2, 512);
    juce::MidiBuffer empty;
    processor.processBlock(live, empty);
    require(
        Access::processSampleRateHz(processor) == 48'000,
        "48kHz processBlock should report 48000");

    const auto after_48 = Access::latencyCalls(processor);
    processor.releaseResources();
    require(
        Access::releaseResourcesCount(processor) == 1,
        "releaseResources counter");
    require(
        Access::latencyCalls(processor) == after_48,
        "releaseResources must not call setLatencySamples");
    require(
        processor.getLatencySamples() == 0,
        "release must leave the last reported latency");

    MgstcAudioProcessor bounce;
    bounce.prepareToPlay(44'100.0, 512);
    require(bounce.getLatencySamples() == 7, "re-prepare fixture starts at 7");
    const auto first_changed = Access::latencyChanged(bounce);
    const auto first_calls = Access::latencyCalls(bounce);
    bounce.releaseResources();
    require(
        bounce.getLatencySamples() == 7,
        "release at 44.1kHz must not bounce latency to 0");
    require(
        Access::latencyCalls(bounce) == first_calls,
        "release must not notify Host");
    bounce.prepareToPlay(44'100.0, 512);
    require(bounce.getLatencySamples() == 7, "second 44.1kHz prepare stays 7");
    require(
        Access::latencyChanged(bounce) == first_changed,
        "re-prepare at the same rate must not send kLatencyChanged");
}

void testHostBufferContractAcrossRates() {
    MgstcAudioProcessor processor;
    constexpr std::array rates{44'100.0, 48'000.0, 96'000.0};
    for (const auto rate : rates) {
        processor.prepareToPlay(rate, 512);
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, midi);
        require(
            Access::lastNumSamples(processor) == 512, "numSamples 512");
        require(
            Access::lastBufferChannels(processor) == 2, "stereo buffer");
        require(
            Access::lastMidiEvents(processor) == 1, "one MIDI event");
        require(
            Access::sampleRateChangesInProcess(processor) == 0,
            "no per-block sample-rate rewrite");
    }
}

const mgstc::engine::CompositePlaybackLayer* psgLayer(
    const MgstcAudioProcessor& processor) {
    return layerOf(
        Access::plan(processor), mgstc::engine::TimbreSource::Psg);
}

void requireLoggedNote(
    const MgstcAudioProcessor& processor,
    std::size_t index,
    std::uint64_t frame,
    std::uint8_t note) {
    require(index < Access::logSize(processor), "log index");
    require(Access::logFrame(processor, index) == frame, "log frame");
    require(Access::logNote(processor, index) == note, "log note");
}

void testOverdueMappedEventsKeepOrderAndDoNotStick() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    const auto* psg = psgLayer(processor);
    require(psg != nullptr, "PSG layer");
    Access::resetMapped(processor);
    require(Access::plantNoteOn(processor, 100, 60), "plant 100");
    require(Access::plantNoteOn(processor, 101, 61), "plant 101");
    require(Access::plantNoteOn(processor, 102, 62), "plant 102");
    Access::processEventsAt(processor, 105);
    require(Access::mappedIndex(processor) == 3, "all overdue events consumed");
    require(Access::logSize(processor) == 3, "three immediate PSG notes");
    requireLoggedNote(processor, 0, 105, 60);
    requireLoggedNote(processor, 1, 105, 61);
    requireLoggedNote(processor, 2, 105, 62);
    require(Access::frame(processor) == 105, "timeline does not rewind");
    const auto logged = Access::logSize(processor);
    Access::processEventsAt(processor, 105);
    require(Access::logSize(processor) == logged, "second pass adds nothing");
    require(Access::mappedIndex(processor) == 3, "cursor stays past the queue");
}

void testExactFrameStillConsumedAndFutureStaysQueued() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    Access::resetMapped(processor);
    require(Access::plantNoteOn(processor, 80, 60), "plant exact");
    require(Access::plantNoteOn(processor, 80, 64), "plant same frame");
    require(Access::plantNoteOn(processor, 90, 67), "plant future");
    Access::processEventsAt(processor, 80);
    require(Access::mappedIndex(processor) == 2, "same-frame pair consumed");
    require(Access::logSize(processor) == 2, "two notes at the exact frame");
    requireLoggedNote(processor, 0, 80, 60);
    requireLoggedNote(processor, 1, 80, 64);
    Access::processEventsAt(processor, 80);
    require(Access::logSize(processor) == 2, "future event stays queued");
    Access::processEventsAt(processor, 90);
    require(Access::mappedIndex(processor) == 3, "future event consumed later");
    requireLoggedNote(processor, 2, 90, 67);
}

void testOverdueThenSameFrameKeepsQueueOrder() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    Access::resetMapped(processor);
    require(Access::plantNoteOn(processor, 90, 60), "plant overdue");
    require(Access::plantNoteOn(processor, 105, 61), "plant same a");
    require(Access::plantNoteOn(processor, 105, 62), "plant same b");
    Access::processEventsAt(processor, 105);
    require(Access::logSize(processor) == 3, "overdue and same-frame together");
    requireLoggedNote(processor, 0, 105, 60);
    requireLoggedNote(processor, 1, 105, 61);
    requireLoggedNote(processor, 2, 105, 62);
}

void testOverdueNoteOffCancelsDueLayer() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    juce::AudioBuffer<float> buffer(2, 64);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, on);
    require(Access::scheduler(processor).isPending(scc_track), "SCC pending");

    Access::resetMapped(processor);
    require(Access::plantNoteOff(processor, 9'500, 60), "plant overdue note off");
    Access::processEventsAt(processor, 9'600);
    require(
        Access::scheduler(processor).pendingCount() == 0,
        "overdue NoteOff cancels the due layer");
    require(
        !Access::logHasTrack(processor, scc_track),
        "cancelled due layer must not NoteOn");
    require(Access::frame(processor) == 9'600, "cancel does not rewind");
}

void testOverdueVoiceStealReplacesDueLayer() {
    MgstcAudioProcessor processor;
    loadDelayedThreeLayerProgram(processor);
    processor.prepareToPlay(48'000.0, 512);
    const auto& plan = Access::plan(processor);
    require(plan.voice_capacity == 3, "smoke polyphony is 3");
    const auto* scc = layerOf(plan, mgstc::engine::TimbreSource::Scc);
    require(scc != nullptr, "SCC layer");
    const auto scc_track = plan.physicalTrack(*scc, 0);
    const auto delay = delayMillisecondsToEngineFrames(scc->start_delay_ms);
    Access::resetMapped(processor);
    require(Access::plantNoteOn(processor, 100, 60), "plant 60");
    require(Access::plantNoteOn(processor, 101, 61), "plant 61");
    require(Access::plantNoteOn(processor, 102, 62), "plant 62");
    require(Access::plantNoteOn(processor, 103, 63), "plant steal");
    Access::processEventsAt(processor, 105);
    const auto* event = Access::scheduler(processor).event(scc_track);
    require(event != nullptr, "stolen voice keeps a delayed SCC");
    require(event->midi_note == 63, "overdue steal keeps the newest note");
    require(
        event->due_frame == 105 + delay,
        "delay is measured from the frame that applied the note");
}

void testOverdueAllNotesOffAndAllSoundOff() {
    {
        MgstcAudioProcessor processor;
        loadDelayedThreeLayerProgram(processor);
        processor.prepareToPlay(48'000.0, 512);
        const auto* scc = layerOf(
            Access::plan(processor), mgstc::engine::TimbreSource::Scc);
        require(scc != nullptr, "SCC layer");
        const auto scc_track = Access::plan(processor).physicalTrack(*scc, 0);
        juce::AudioBuffer<float> buffer(2, 32);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, on);
        Access::resetMapped(processor);
        require(Access::plantAllNotesOff(processor, 10), "plant all notes off");
        Access::processEventsAt(processor, 40);
        require(
            Access::scheduler(processor).pendingCount() == 0,
            "overdue All Notes Off clears pending");
        processEmpty(processor, 10'000);
        require(
            !Access::logHasTrack(processor, scc_track),
            "overdue All Notes Off must not start the delayed layer");
    }
    {
        MgstcAudioProcessor processor;
        loadDelayedThreeLayerProgram(processor);
        processor.prepareToPlay(48'000.0, 512);
        const auto* scc = layerOf(
            Access::plan(processor), mgstc::engine::TimbreSource::Scc);
        require(scc != nullptr, "SCC layer");
        const auto scc_track = Access::plan(processor).physicalTrack(*scc, 0);
        juce::AudioBuffer<float> buffer(2, 32);
        juce::MidiBuffer on;
        on.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, on);
        Access::resetMapped(processor);
        require(Access::plantAllSoundOff(processor, 8), "plant all sound off");
        Access::processEventsAt(processor, 40);
        require(
            Access::scheduler(processor).pendingCount() == 0,
            "overdue All Sound Off clears pending");
        require(
            Access::isInactive(processor, scc_track),
            "overdue All Sound Off leaves the layer inactive");
        processEmpty(processor, 10'000);
        require(
            !Access::logHasTrack(processor, scc_track),
            "overdue All Sound Off must not start the delayed layer");
    }
}

void testDirectSpanConsumesOverdueWithoutStalling() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 128);
    const auto* psg = psgLayer(processor);
    require(psg != nullptr, "PSG layer");
    Access::resetMapped(processor);
    require(Access::plantNoteOn(processor, 100, 60), "plant overdue");
    require(Access::plantNoteOn(processor, 140, 64), "plant inside the span");
    constexpr int kBlock = 128;
    constexpr std::uint64_t kStart = 105;
    juce::AudioBuffer<float> buffer(2, kBlock);
    Access::renderDirect(processor, buffer, kStart);
    require(
        Access::frame(processor) == kStart + static_cast<std::uint64_t>(kBlock),
        "direct span reaches the block end");
    require(Access::srcWatchdogTrips(processor) == 0, "no watchdog");
    require(Access::mappedIndex(processor) == 2, "both events consumed");
    requireLoggedNote(processor, 0, kStart, 60);
    requireLoggedNote(processor, 1, 140, 64);
    require(bufferAllFinite(buffer), "direct span PCM is finite");
}

void testIteratorOverdueIsConsumedInOrder() {
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(100)),
        2);
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 64);
    Access::bindMidiIterator(processor, midi, 100, 64);
    Access::processEventsAt(processor, 105);
    require(Access::logSize(processor) == 2, "iterator overdue notes fire");
    requireLoggedNote(processor, 0, 105, 60);
    requireLoggedNote(processor, 1, 105, 64);
    Access::clearMidiIterator(processor);

    juce::MidiBuffer later;
    later.addEvent(
        juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(100)),
        0);
    MgstcAudioProcessor span;
    span.prepareToPlay(48'000.0, 64);
    Access::bindMidiIterator(span, later, 100, 64);
    juce::AudioBuffer<float> buffer(2, 32);
    Access::renderDirect(span, buffer, 105);
    require(
        Access::frame(span) == 137,
        "iterator overdue does not stall the direct span");
    requireLoggedNote(span, 0, 105, 67);
    Access::clearMidiIterator(span);
}

void testBlockBoundaryMidiStaysOnItsFrame() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    const auto* psg = psgLayer(processor);
    require(psg != nullptr, "PSG layer");
    const auto track = Access::plan(processor).physicalTrack(*psg, 0);
    juce::AudioBuffer<float> tail(2, 512);
    juce::MidiBuffer end_midi;
    end_midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        511);
    processor.processBlock(tail, end_midi);
    require(Access::logHas(processor, 511, track), "last sample of the block");
    juce::AudioBuffer<float> next(2, 512);
    juce::MidiBuffer start_midi;
    start_midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    processor.processBlock(next, start_midi);
    require(Access::frame(processor) == 1'024, "next block continues");
    require(
        Access::isInactive(processor, track),
        "NoteOff at the next block start releases the voice");
}

void testHostRateOverdueNoteIsAppliedNow() {
    constexpr std::array rates{44'100.0, 96'000.0};
    for (const auto rate : rates) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, 512);
        const auto latency_calls = Access::latencyCalls(processor);
        const auto latency = processor.getLatencySamples();
        const auto* psg = psgLayer(processor);
        require(psg != nullptr, "PSG layer");
        const auto track = Access::plan(processor).physicalTrack(*psg, 0);
        Access::setEngineFrame(processor, 40);
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(
            juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
            0);
        processor.processBlock(buffer, midi);
        require(
            Access::logHas(processor, 40, track),
            "host-mapped frame 0 is applied at the current engine frame");
        require(
            !Access::logHas(processor, 0, track),
            "overdue note must not rewind to frame 0");
        require(Access::frame(processor) > 40, "engine keeps moving forward");
        require(Access::srcWatchdogTrips(processor) == 0, "SRC watchdog quiet");
        require(
            Access::latencyCalls(processor) == latency_calls,
            "overdue handling must not notify latency");
        require(
            processor.getLatencySamples() == latency,
            "plugin latency stays at the prepared value");
        require(bufferAllFinite(buffer), "overdue host block is finite");
    }
}

juce::MemoryBlock stateBytes(MgstcAudioProcessor& processor) {
    juce::MemoryBlock block;
    processor.getStateInformation(block);
    return block;
}

bool sameBlock(const juce::MemoryBlock& left, const juce::MemoryBlock& right) {
    if (left.getSize() != right.getSize()) {
        return false;
    }
    const auto* a = static_cast<const std::uint8_t*>(left.getData());
    const auto* b = static_cast<const std::uint8_t*>(right.getData());
    return std::equal(a, a + left.getSize(), b);
}

bool sameBuffer(
    const juce::AudioBuffer<float>& left,
    const juce::AudioBuffer<float>& right) {
    if (left.getNumChannels() != right.getNumChannels()
        || left.getNumSamples() != right.getNumSamples()) {
        return false;
    }
    for (int channel = 0; channel < left.getNumChannels(); ++channel) {
        const auto* a = left.getReadPointer(channel);
        const auto* b = right.getReadPointer(channel);
        if (!std::equal(a, a + left.getNumSamples(), b)) {
            return false;
        }
    }
    return true;
}

void renderMidiNote(
    MgstcAudioProcessor& processor,
    juce::AudioBuffer<float>& out) {
    processor.prepareToPlay(48'000.0, 256);
    juce::AudioBuffer<float> warm(2, 256);
    juce::MidiBuffer empty;
    processor.processBlock(warm, empty);
    juce::MidiBuffer on;
    on.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    out.setSize(2, 256);
    processor.processBlock(out, on);
}

struct ParameterProbeListener final : juce::AudioProcessorParameter::Listener {
    void parameterValueChanged(int, float value) override {
        last_value.store(value, std::memory_order_relaxed);
        value_changes.fetch_add(1, std::memory_order_relaxed);
    }
    void parameterGestureChanged(int, bool starting) override {
        if (starting) starts.fetch_add(1, std::memory_order_relaxed);
        else ends.fetch_add(1, std::memory_order_relaxed);
    }
    std::atomic<float> last_value{0.0F};
    std::atomic<int> value_changes{0};
    std::atomic<int> starts{0};
    std::atomic<int> ends{0};
};

void testProgramAutomationTechnicalProbes() {
    // A test-only JUCE parameter attached to a fixture processor, so JUCE
    // supplies a valid parameter index for gesture notifications. This does
    // not verify the VST3 wrapper/controller or Cubase behavior.
    MgstcAudioProcessor parameter_fixture;
    parameter_fixture.addParameter(new juce::AudioParameterFloat(
        juce::ParameterID{"mgstc_probe_gain", 1}, "Probe Gain",
        juce::NormalisableRange<float>{0.0F, 2.0F}, 1.0F));
    auto* parameter = dynamic_cast<juce::AudioParameterFloat*>(
        parameter_fixture.getParameters()[0]);
    require(parameter != nullptr, "JUCE fixture owns the fixed-ID float parameter");
    ParameterProbeListener listener;
    parameter->addListener(&listener);
    require(std::abs(static_cast<juce::AudioProcessorParameter&>(*parameter).getValue()
                         - 0.5F) < 0.0001F,
        "JUCE probe default normalized value");
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(0.25F);
    parameter->endChangeGesture();
    require(std::abs(parameter->get() - 0.5F) < 0.0001F,
        "JUCE probe normalized-to-plain mapping");
    require(listener.starts.load() == 1 && listener.ends.load() == 1
        && listener.value_changes.load() == 1,
        "JUCE probe listener receives gesture and value notifications");
    require(std::abs(listener.last_value.load() - 0.25F) < 0.0001F,
        "JUCE probe listener receives normalized value");
    std::atomic<bool> reading{true};
    std::atomic<bool> invalid_read{false};
    std::atomic<bool> reader_ready{false};
    std::atomic<int> read_count{0};
    std::thread audio_reader([&] {
        while (reading.load(std::memory_order_relaxed)) {
            const auto value = parameter->get();
            read_count.fetch_add(1, std::memory_order_relaxed);
            if (!std::isfinite(value) || value < 0.0F || value > 2.0F)
                invalid_read.store(true, std::memory_order_relaxed);
            reader_ready.store(true, std::memory_order_release);
        }
    });
    while (!reader_ready.load(std::memory_order_acquire))
        std::this_thread::yield();
    for (int i = 0; i < 1000; ++i)
        parameter->setValueNotifyingHost(static_cast<float>(i % 101) / 100.0F);
    reading.store(false, std::memory_order_relaxed);
    audio_reader.join();
    require(read_count.load() > 0 && !invalid_read.load(),
        "JUCE parameter plain value remains readable during concurrent updates");
    parameter->removeListener(&listener);

    MgstcAudioProcessor current_processor;
    require(current_processor.getNumPrograms() == 128
        && current_processor.getCurrentProgram() == 0
        && current_processor.getProgramName(0).startsWith("P001")
        && current_processor.getProgramName(127).startsWith("P128"),
        "product JUCE program API exposes 128 fixed addresses and starts at P001");
    require(current_processor.getParameters().size() == 0,
        "current product processor exposes no JUCE parameters");

    using namespace mgstc::engine;
    auto one_layer = defaultCompositeTimbre();
    one_layer.layers = {one_layer.layers.front()};
    auto seventeen_layers = one_layer;
    seventeen_layers.layers.clear();
    constexpr std::array<TimbreSource, 3> sources{
        TimbreSource::Psg, TimbreSource::Scc, TimbreSource::Opll};
    std::array<int, 3> used{};
    for (int i = 0; i < 17; ++i) {
        auto layer = one_layer.layers.front();
        const auto kind = static_cast<std::size_t>(i < 3 ? 0 : (i < 8 ? 1 : 2));
        layer.source = sources[kind];
        layer.channel = static_cast<std::uint8_t>(used[kind]++);
        layer.name = "Probe layer " + std::to_string(i);
        seedDefaultLayerTimbre(layer);
        seventeen_layers.layers.push_back(std::move(layer));
    }
    const auto measure_compile = [](const CompositeTimbre& timbre) {
        auto core = std::make_unique<EngineCore>();
        CompositePlaybackPlan plan;
        const auto start = std::chrono::steady_clock::now();
        const bool ok = compileCompositeProgram(*core, timbre, {}, &plan);
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        return std::pair{ok, elapsed};
    };
    const auto one_result = measure_compile(one_layer);
    const auto seventeen_result = measure_compile(seventeen_layers);
    std::printf("TECH-PROBE compile layers=1 ok=%d ms=%.3f sizeof(EngineCore)=%zu sizeof(CompositePlaybackPlan)=%zu\n",
        one_result.first ? 1 : 0, one_result.second,
        sizeof(EngineCore), sizeof(CompositePlaybackPlan));
    std::printf("TECH-PROBE compile layers=17 ok=%d ms=%.3f\n",
        seventeen_result.first ? 1 : 0, seventeen_result.second);
    require(one_result.first, "one-layer compile timing probe compiles");
    require(seventeen_result.first, "seventeen-layer compile timing probe compiles");

    auto sound_a = defaultCompositeTimbre();
    auto sound_b = sound_a;
    sound_b.layers.front().volume = 7;
    const auto render_with_message = [](const CompositeTimbre& sound, bool pc) {
        MgstcAudioProcessor processor;
        mgstc::plugin::PluginStateDocument document;
        document.sound = sound;
        require(processor.replacePluginState(std::move(document)),
            "load distinct program-change probe composite");
        constexpr int block_size = 2048;
        processor.prepareToPlay(48'000.0, block_size);
        juce::AudioBuffer<float> warm(2, block_size);
        juce::MidiBuffer empty;
        processor.processBlock(warm, empty);
        juce::MidiBuffer midi;
        if (pc) midi.addEvent(juce::MidiMessage::programChange(1, 1), 0);
        midi.addEvent(juce::MidiMessage::noteOn(1, 60,
            static_cast<juce::uint8>(100)), 0);
        juce::AudioBuffer<float> rendered(2, block_size);
        processor.processBlock(rendered, midi);
        return rendered;
    };
    for (const auto* sound : {&sound_a, &sound_b}) {
        const auto control = render_with_message(*sound, false);
        const auto with_pc = render_with_message(*sound, true);
        require(bufferAllFinite(control) && bufferAllFinite(with_pc),
            "raw Program Change probe renders finite PCM");
        require(std::any_of(control.getReadPointer(0),
                            control.getReadPointer(0) + control.getNumSamples(),
                            [](float sample) { return std::abs(sample) > 1.0e-7F; }),
            "raw Program Change probe Note On produces audible nonzero PCM");
        require(sameBuffer(control, with_pc),
            "raw MIDI Program Change is ignored for this current composite");
    }
    require(!sameBuffer(render_with_message(sound_a, false),
                        render_with_message(sound_b, false)),
        "two probe composites produce distinguishable PCM");
}

juce::AudioBuffer<float> renderEngineCoreMidiNote(
    const mgstc::engine::CompositeTimbre& timbre,
    int total_frames) {
    using namespace mgstc::engine;
    constexpr int block_frames = 256;
    require(total_frames > 0 && total_frames % block_frames == 0,
        "direct EngineCore frame count uses whole blocks");
    EngineCore core;
    CompositePlaybackPlan plan;
    require(compileCompositeProgram(core, timbre, {}, &plan),
        "direct EngineCore compiles the same composite program");
    core.hardReset();
    core.session().gateUntilNoteOn();

    std::array<float, block_frames * 2> interleaved{};
    require(core.render(interleaved).ok(), "EngineCore warmup renders");
    const auto layer = std::find_if(
        plan.audible_layers.begin(), plan.audible_layers.end(),
        [](const auto& binding) { return binding.layer_index == 0; });
    require(layer != plan.audible_layers.end(), "EngineCore test layer is audible");
    const auto note = transposedMidiNote(60, layer->relative_semitones);
    require(note.has_value(), "EngineCore test note remains in range after transpose");
    require(core.session().queueNoteOn(plan.physicalTrack(*layer, 0), *note),
        "EngineCore accepts the matching MIDI note");
    juce::AudioBuffer<float> out(2, total_frames);
    for (int block = 0; block < total_frames / block_frames; ++block) {
        interleaved.fill(0.0F);
        require(core.render(interleaved).ok(), "EngineCore note block renders");
        const auto block_start = block * block_frames;
        for (int frame = 0; frame < block_frames; ++frame) {
            const auto source = static_cast<std::size_t>(frame) * 2;
            out.setSample(0, block_start + frame, interleaved[source]);
            out.setSample(1, block_start + frame, interleaved[source + 1]);
        }
    }
    return out;
}

std::string soundBytes(const mgstc::engine::CompositeTimbre& timbre) {
    return mgstc::engine::serializeCompositeSoundPayload(timbre);
}

// Author-state restoration must retain every sound/metadata field, while
// allocation starts belong to the current editor and are never saved.
bool sameAuthoringSound(mgstc::engine::CompositeTimbre left,
                       mgstc::engine::CompositeTimbre right) {
    left.original_timbre_allocation_starts.reset();
    right.original_timbre_allocation_starts.reset();
    return left == right;
}

mgstc::engine::CompositeTimbre psgOnlyTimbre() {
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    timbre.name = "PSG only";
    timbre.memo = "psg";
    timbre.tags = {"psg"};
    timbre.favorite = false;
    timbre.layers = {timbre.layers[0]};
    timbre.layers[0].volume = 11;
    timbre.layers[0].relative_semitones = -2;
    mgstc::engine::EnvelopeEvent pitch;
    pitch.kind = mgstc::engine::EnvelopeEventKind::Pitch;
    pitch.value = -3;
    pitch.count = 4;
    timbre.layers[0].pitch_envelope.events.push_back(pitch);
    return timbre;
}

mgstc::engine::CompositeTimbre sccOnlyTimbre() {
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    auto layer = timbre.layers[1];
    mgstc::engine::seedDefaultLayerTimbre(timbre, layer);
    for (std::size_t index = 0; index < layer.base_timbre->scc_waveform.size();
         ++index) {
        layer.base_timbre->scc_waveform[index] =
            static_cast<std::uint8_t>(index * 3U + 1U);
    }
    layer.relative_semitones = 3;
    layer.volume = 12;
    layer.start_delay_form = mgstc::engine::StartDelayForm::AbsoluteTicks;
    layer.start_delay_value = 6;
    layer.software_lfo.enabled = true;
    layer.software_lfo.delay = 1;
    layer.software_lfo.depth = 4;
    layer.software_lfo.speed = 2;
    timbre.name = "SCC only";
    timbre.layers = {std::move(layer)};
    return timbre;
}

mgstc::engine::CompositeTimbre opllOnlyTimbre() {
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    auto layer = timbre.layers[2];
    layer.base_opll_rom = std::uint8_t{4};
    layer.volume = 10;
    layer.relative_semitones = -5;
    layer.opll_sustain = true;
    layer.start_delay_form = mgstc::engine::StartDelayForm::AbsoluteTicks;
    layer.start_delay_value = 12;
    mgstc::engine::EnvelopeEvent slide;
    slide.kind = mgstc::engine::EnvelopeEventKind::Timbre;
    slide.timbre_pick = mgstc::engine::TimbrePick::OpllRom;
    slide.value = 8;
    slide.count = 24;
    layer.timbre_automation.push_back(slide);
    timbre.name = "OPLL only";
    timbre.favorite = true;
    timbre.layers = {std::move(layer)};
    return timbre;
}

mgstc::engine::CompositeTimbre compositeTimbre() {
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    timbre.name = "Stage E Snapshot";
    timbre.memo = "self-contained";
    timbre.tags = {"lead", "stage-e"};
    timbre.favorite = true;
    auto scc = sccOnlyTimbre().layers[0];
    auto opll = opllOnlyTimbre().layers[0];
    timbre.layers[0] = psgOnlyTimbre().layers[0];
    timbre.layers[1] = std::move(scc);
    timbre.layers[2] = std::move(opll);
    return timbre;
}

mgstc::plugin::PluginStateDocument documentFrom(
    mgstc::engine::CompositeTimbre timbre,
    std::uint64_t library_id,
    mgstc::plugin::PluginEditorState editor) {
    mgstc::plugin::PluginStateDocument document;
    document.sound = std::move(timbre);
    document.library_id = library_id;
    document.editor = editor;
    return document;
}

void testPluginBankStateWire() {
    using namespace mgstc::plugin;
    using namespace mgstc::engine;
    // Independently specified empty sparse Bank header (schema 3, 60 bytes).
    const std::vector<std::uint8_t> empty{
        'M', 'G', 'S', 'T', 'C', 'P', 'S', '1', 3, 0, 0, 0, 60, 0, 0, 0,
        0, 0, 0, 0, 50, 0, 0, 0, 127, 3, 16, 0, 0, 0, 1, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    PluginBankStateDocument empty_bank;
    empty_bank.bank.playing = 127;
    empty_bank.bank.editing = 3;
    empty_bank.master_volume_percent = 50;
    require(serializePluginState(empty_bank) == empty, "exact empty bank header");
    const auto from_empty = parsePluginBankState(empty.data(), empty.size());
    require(from_empty.status == PluginStateStatus::Ok
        && from_empty.document.bank.playing == 127
        && from_empty.document.bank.editing == 3
        && !from_empty.document.bank.entries[127], "empty selectors do not fall back");

    auto sparse = empty_bank;
    sparse.bank.entries[0] = BankProgram::fromSound(CompositeTimbre{});
    sparse.bank.entries[127] = BankProgram::fromSound(compositeTimbre(), 33);
    sparse.bank.editing = 127;
    auto& program = *sparse.bank.entries[127];
    program.display_name = "Program";
    program.layer_id_high_water = 100;
    program.automation[9] = {AutomationSlotKind::Tombstone, 99};
    sparse.selected_layer_hint = program.layer_ids[1];
    sparse.editor_tab_hint = 2;
    const auto encoded = serializePluginState(sparse);
    require(encoded.size() > empty.size(), "sparse bank produced entries");
    const auto restored = parsePluginBankState(encoded.data(), encoded.size());
    require(restored.status == PluginStateStatus::Ok, "sparse bank parses");
    require(restored.document.bank.entries[0]
        && restored.document.bank.entries[0]->sound.layers.empty()
        && !restored.document.bank.entries[3], "occupied zero-layer entry is distinct");
    const auto& copy = *restored.document.bank.entries[127];
    require(copy.display_name == "Program" && copy.sound.name == program.sound.name
        && copy.sound.memo == program.sound.memo && copy.sound.tags == program.sound.tags
        && copy.sound.favorite && copy.provenance_library_id == 33
        && soundBytes(copy.sound) == soundBytes(program.sound), "bank retains metadata and sound");
    require(copy.layer_ids == program.layer_ids && copy.layer_id_high_water == 100
        && copy.automation[9].kind == AutomationSlotKind::Tombstone
        && copy.automation[9].layer == 99, "bank retains live IDs, tombstone and high water");
    require(restored.document.selected_layer_hint == sparse.selected_layer_hint
        && restored.document.editor_tab_hint == 2
        && serializePluginState(restored.document) == encoded, "canonical v3 reserialization");

    auto malformed = empty;
    malformed[31] = 1;
    require(parsePluginBankState(malformed.data(), malformed.size()).status
        == PluginStateStatus::InvalidContent, "reserved header byte rejected");
    malformed = empty;
    malformed[30] = 2;
    require(parsePluginBankState(malformed.data(), malformed.size()).status
        == PluginStateStatus::UnsupportedVersion, "unknown sparse encoding rejected");
    malformed = empty;
    malformed[32] = 1;
    require(parsePluginBankState(malformed.data(), malformed.size()).status
        == PluginStateStatus::InvalidContent, "bitmap and count mismatch rejected");
    malformed = empty;
    malformed[48] = 1;
    require(parsePluginBankState(malformed.data(), malformed.size()).status
        == PluginStateStatus::InvalidContent, "absent hint with nonzero ID rejected");

    program.display_name.assign(1024, 'x');
    require(!serializePluginState(sparse).empty(), "1024-byte program name");
    program.display_name.push_back('x');
    require(serializePluginState(sparse).empty(), "1025-byte program name rejected");
    program.display_name = "Program";
    program.automation[9] = {AutomationSlotKind::Tombstone, program.layer_ids[0]};
    require(serializePluginState(sparse).empty(), "live ID invalid in tombstone");

    auto legacy = documentFrom(compositeTimbre(), 22, {true, 1, 2});
    legacy.master_volume_percent = 65;
    legacy.sound.name = std::string("a\0b", 3);
    legacy.sound.tags = {std::string(1, static_cast<char>(0xff))};
    const auto old = serializePluginState(legacy);
    const auto migrated = parsePluginBankState(old.data(), old.size());
    require(migrated.status == PluginStateStatus::Ok && migrated.document.bank.entries[0]
        && !migrated.document.bank.entries[127] && migrated.document.master_volume_percent == 65
        && migrated.document.selected_layer_hint == 2, "schema2 migrates to P001");
    const auto v3 = serializePluginState(migrated.document);
    const auto reread = parsePluginBankState(v3.data(), v3.size());
    require(reread.status == PluginStateStatus::Ok
        && reread.document.bank.entries[0]->legacy_metadata
        && reread.document.bank.entries[0]->sound.name == legacy.sound.name,
        "old metadata bytes survive migration and next save");
    auto processor = std::make_unique<MgstcAudioProcessor>();
    processor->setStateInformation(old.data(), static_cast<int>(old.size()));
    const auto before_open = stateBytes(*processor);
    const auto placeholder = juce::String::fromUTF8("\xef\xbf\xbd");
    require(authorTextFromUtf8(legacy.sound.name) == placeholder
        && tagSelectionSummary(legacy.sound.tags, {}) == placeholder,
        "legacy invalid name and tag have a safe display");
    const std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    require(editor && sameBlock(before_open, stateBytes(*processor))
        && processor->copyPluginState().sound.tags == legacy.sound.tags,
        "opening the editor does not replace the original metadata");
}

void requireSoundRoundTrip(const mgstc::plugin::PluginStateDocument& document) {
    const auto bytes = mgstc::plugin::serializePluginState(document);
    require(!bytes.empty(), "plugin state serializes");
    const auto parsed = mgstc::plugin::parsePluginState(
        bytes.data(), bytes.size());
    require(
        parsed.status == mgstc::plugin::PluginStateStatus::Ok,
        "plugin state parses");
    require(
        soundBytes(parsed.document.sound) == soundBytes(document.sound),
        "sound payload round-trip");
    require(parsed.document.sound.name == document.sound.name, "name");
    require(parsed.document.sound.memo == document.sound.memo, "memo");
    require(parsed.document.sound.tags == document.sound.tags, "tags");
    require(
        parsed.document.sound.favorite == document.sound.favorite,
        "favorite");
    require(parsed.document.library_id == document.library_id, "library id");
    require(
        parsed.document.master_volume_percent
            == document.master_volume_percent,
        "master volume");
    require(parsed.document.editor == document.editor, "editor state");
}

std::size_t sourceByteIndex(const mgstc::engine::CompositeTimbre& timbre) {
    return 2U + 4U + 4U + timbre.layers[0].name.size();
}

std::vector<std::uint8_t> toBytes(std::string_view text) {
    std::vector<std::uint8_t> out(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        out[index] = static_cast<std::uint8_t>(
            static_cast<unsigned char>(text[index]));
    }
    return out;
}

std::vector<std::uint8_t> replacePayload(
    std::vector<std::uint8_t> blob,
    const std::vector<std::uint8_t>& original,
    const std::vector<std::uint8_t>& replacement) {
    const auto found = std::search(
        blob.begin(), blob.end(), original.begin(), original.end());
    require(found != blob.end(), "sound payload is inside the plugin state");
    const auto at = static_cast<std::size_t>(std::distance(blob.begin(), found));
    require(at >= 4, "payload size prefix");
    const auto new_size = static_cast<std::uint32_t>(replacement.size());
    blob[at - 4] = static_cast<std::uint8_t>(new_size & 0xFFU);
    blob[at - 3] = static_cast<std::uint8_t>((new_size >> 8U) & 0xFFU);
    blob[at - 2] = static_cast<std::uint8_t>((new_size >> 16U) & 0xFFU);
    blob[at - 1] = static_cast<std::uint8_t>((new_size >> 24U) & 0xFFU);
    blob.erase(
        blob.begin() + static_cast<std::ptrdiff_t>(at),
        blob.begin() + static_cast<std::ptrdiff_t>(at + original.size()));
    blob.insert(
        blob.begin() + static_cast<std::ptrdiff_t>(at),
        replacement.begin(),
        replacement.end());
    return blob;
}

void requireRejected(
    MgstcAudioProcessor& processor,
    const std::vector<std::uint8_t>& bytes) {
    const auto before = stateBytes(processor);
    const auto compiles = Access::stateCompileCount(processor);
    processor.setStateInformation(
        bytes.empty() ? nullptr : bytes.data(),
        static_cast<int>(bytes.size()));
    require(
        Access::stateCompileCount(processor) == compiles,
        "rejected state does not compile");
    require(sameBlock(before, stateBytes(processor)), "rejected state keeps the previous snapshot");
}

void testPluginConflictedStatePreservesAuthoringAndSilencesProgram() {
    using namespace mgstc::engine;
    auto legacy = documentFrom(psgOnlyTimbre(), 74,
        {.has_selected_layer = true, .selected_layer = 0, .editor_tab = 2});
    legacy.sound.name = "Legacy duplicate commands";
    legacy.sound.memo = "Preserve this authoring document";
    legacy.sound.tags = {"state", "legacy"};
    auto& layer = legacy.sound.layers.front();
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
    layer.envelope_timeline = {.length_counts = 32};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Noise, .value = 2, .count = 0},
        {.kind = EnvelopeEventKind::Noise, .value = 3, .count = 0},
    };
    require(mgsCompositeHasOnlyCommandConflicts(legacy.sound), "fixture has only the acknowledged duplicate restriction");
    const auto encoded = mgstc::plugin::serializePluginState(legacy);
    require(!encoded.empty(), "legacy raw State remains serializable despite restricted output");
    const auto expected_v3 = mgstc::plugin::serializePluginState(
        mgstc::plugin::migratePluginStateDocument(legacy));
    const juce::MemoryBlock expected(expected_v3.data(), expected_v3.size());

    auto unresolved = legacy;
    auto missing_wave = sccOnlyTimbre().layers.front();
    missing_wave.envelope_number = 1;
    missing_wave.scc_output_allocation = SccOutputAllocationMode::LegacyBank;
    missing_wave.base_timbre.reset();
    missing_wave.timbre_automation = {{.kind = EnvelopeEventKind::Timbre,
        .value = 0, .count = 1, .target_library_id = 9999,
        .timbre_pick = TimbrePick::Library}};
    unresolved.sound.layers.push_back(missing_wave);
    unresolved.sound.embedded_timbres.clear();
    require(!mgsCompositeHasOnlyCommandConflicts(unresolved.sound),
        "duplicate-only State exception requires every Library snapshot to resolve");
    const auto unresolved_bytes = mgstc::plugin::serializePluginState(unresolved);
    require(!unresolved_bytes.empty(), "unresolved Library fixture reaches the actual State boundary");

    for (const double sample_rate : {48000.0, 44100.0}) {
        auto owner = std::make_unique<MgstcAudioProcessor>();
        auto& processor = *owner;
        require(processor.replacePluginState(documentFrom(psgOnlyTimbre(), 0, {})), "load audible baseline");
        processor.prepareToPlay(sample_rate, 128);
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
        double prior_peak = 0;
        for (int block = 0; block < 16; ++block) {
            processor.processBlock(buffer, midi);
            prior_peak = std::max(prior_peak, channelPeak(buffer, 0, 128));
        }
        require(prior_peak > 0.001, "baseline genuinely produces audio before conflicting State is restored");
        processor.setStateInformation(encoded.data(), static_cast<int>(encoded.size()));
        require(sameBlock(expected, stateBytes(processor)), "actual getStateInformation preserves the raw restored State");
        require(soundBytes(processor.copyPluginState().sound) == soundBytes(legacy.sound),
            "restored model retains both conflicting commands in their original order");
        require(!processor.editorProgramReady(), "Editor reports authoring conflict rather than a playable program");
        mgstc::app::EditorSnapshot warning;
        processor.editorPopulateOutputSnapshot(warning);
        require(warning.output_status.find("作者データに未解決の出力制約") != std::string::npos
            && warning.output_status.find("ct 0") != std::string::npos,
            "State restore exposes its conflict warning and count diagnostic");
        processor.setStateInformation(unresolved_bytes.data(), static_cast<int>(unresolved_bytes.size()));
        mgstc::app::EditorSnapshot rejected_warning;
        processor.editorPopulateOutputSnapshot(rejected_warning);
        require(sameBlock(expected, stateBytes(processor)) && !processor.editorProgramReady()
            && rejected_warning.output_status == warning.output_status,
            "unresolved Library State preserves the prior raw document, blocked flag and warning");
        for (int block = 0; block < 8; ++block) {
            midi.addEvent(juce::MidiMessage::noteOn(1, 61, static_cast<juce::uint8>(110)), 0);
            processor.processBlock(buffer, midi);
            require(channelPeak(buffer, 0, 128) == 0,
                "conflicting State stops existing audio and new DAW notes including residual SRC PCM");
        }
        require(Access::plan(processor).audible_layers.empty(), "the published derived program has no audible layers");
        require(!processor.editorNoteOn(0, 64), "Editor cannot bypass the conflict with direct Note On");
        std::uint8_t capacity = 0;
        require(!processor.previewEditorComposite(psgOnlyTimbre(), true, capacity),
            "temporary audition cannot bypass the unresolved authoring conflict");
        auto pcm = std::make_shared<SourcePcm>();
        pcm->sample_rate = 48000; pcm->channels = 1;
        pcm->mono_samples.assign(512, 0.25f);
        require(!processor.editorPlayPcmPreview(pcm, 0, 512, 1),
            "PCM preview cannot bypass the unresolved authoring conflict");
        require(!formatMgsComposite(processor.copyPluginState().sound).valid(),
            "normal MGSC export remains strict for the retained raw model");
        require(mgsCompositeCommandConflict(processor.copyPluginState().sound).has_value(),
            "normal file/library save preflight still rejects the retained conflict");

        auto roundtrip = std::make_unique<MgstcAudioProcessor>();
        const auto saved = stateBytes(processor);
        roundtrip->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        require(sameBlock(expected, stateBytes(*roundtrip)), "a second actual Processor restores and saves the same raw document");
        if (sample_rate == 48000) {
            std::unique_ptr<juce::AudioProcessorEditor> view(roundtrip->createEditor());
            auto* shared_view = dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(view.get());
            require(shared_view != nullptr && soundBytes(shared_view->copyWorkingComposite()) == soundBytes(legacy.sound),
                "a regenerated Editor receives the raw conflict for repair");
        }

        auto partial = legacy.sound;
        partial.memo += " / unfinished repair";
        partial.layers.front().timbre_automation.back().value = 4;
        require(processor.replaceEditorComposite(partial, true, capacity, processor.editorStateRestoreRevision()),
            "an already-blocked document retains an unfinished duplicate-only repair");
        require(!processor.editorProgramReady(), "unfinished repair remains silent");
        const auto partial_saved = stateBytes(processor);
        require(soundBytes(processor.copyPluginState().sound) == soundBytes(partial),
            "unfinished repair updates the raw authoring model instead of keeping stale commands");
        roundtrip->setStateInformation(partial_saved.getData(), static_cast<int>(partial_saved.getSize()));
        require(soundBytes(roundtrip->copyPluginState().sound) == soundBytes(partial)
            && !roundtrip->editorProgramReady(), "actual State save/reload retains the unfinished repair and its silence");
        auto invalid_partial = partial;
        invalid_partial.layers.front().volume_envelope.events.front().value = 99;
        require(!processor.replaceEditorComposite(invalid_partial, true, capacity, processor.editorStateRestoreRevision()),
            "blocked editing does not accept an unrelated invalid volume");
        require(sameBlock(partial_saved, stateBytes(processor)), "rejected unrelated invalid edit preserves the current raw repair");

        auto repaired = partial;
        repaired.layers.front().timbre_automation.pop_back();
        require(processor.replaceEditorComposite(repaired, true, capacity, processor.editorStateRestoreRevision()),
            "a valid authoring repair commits through the original atomic path");
        require(processor.editorProgramReady(), "successful repair releases the authoring playback restriction");
        double repaired_peak = 0;
        midi.addEvent(juce::MidiMessage::noteOn(1, 65, static_cast<juce::uint8>(110)), 0);
        for (int block = 0; block < 16; ++block) {
            processor.processBlock(buffer, midi);
            repaired_peak = std::max(repaired_peak, channelPeak(buffer, 0, 128));
        }
        require(repaired_peak > 0.001, "repaired State resumes actual DAW audio");
        processor.editorPopulateOutputSnapshot(warning);
        require(warning.output_status.find("作者データに未解決の出力制約") == std::string::npos,
            "repair clears the State conflict notice");
    }

    auto guarded = std::make_unique<MgstcAudioProcessor>();
    const auto original = stateBytes(*guarded);
    std::uint8_t rejected_capacity = 0;
    require(!guarded->replaceEditorComposite(legacy.sound, true, rejected_capacity)
        && sameBlock(original, stateBytes(*guarded)) && guarded->editorProgramReady(),
        "ordinary editing cannot newly enter the legacy-State duplicate exception");
    auto invalid = legacy;
    invalid.sound.layers.front().envelope_timeline.loop_start_count = 1;
    invalid.sound.layers.front().envelope_timeline.loop_end_count.reset();
    require(!mgsCompositeHasOnlyCommandConflicts(invalid.sound), "duplicate exception excludes an unrelated incomplete loop");
    const auto invalid_bytes = mgstc::plugin::serializePluginState(invalid);
    require(!invalid_bytes.empty(), "mixed-invalid fixture reaches the actual State restore boundary");
    guarded->setStateInformation(invalid_bytes.data(), static_cast<int>(invalid_bytes.size()));
    require(sameBlock(original, stateBytes(*guarded)), "mixed-invalid State remains rejected instead of entering the duplicate exception");
    guarded->setStateInformation(unresolved_bytes.data(), static_cast<int>(unresolved_bytes.size()));
    mgstc::app::EditorSnapshot valid_warning;
    guarded->editorPopulateOutputSnapshot(valid_warning);
    require(sameBlock(original, stateBytes(*guarded)) && guarded->editorProgramReady()
        && valid_warning.output_status.find("作者データに未解決の出力制約") == std::string::npos,
        "unresolved Library State also preserves a valid document and its unblocked flag");

    guarded->prepareToPlay(48000, 128);
    processEmpty(*guarded, 128);
    auto& engine = guarded->editorEngineForAnalysis();
    const auto free_slots = engine.freeProgramSlotCount();
    for (std::size_t index = 0; index < RealtimeEngineHost::kCommandCapacity; ++index)
        static_cast<void>(engine.submit(EngineCommand::stop()));
    require(!engine.submit(EngineCommand::stop()), "rollback fixture fills the bounded command queue");
    const auto before_failed_commit = stateBytes(*guarded);
    guarded->setStateInformation(encoded.data(), static_cast<int>(encoded.size()));
    require(sameBlock(before_failed_commit, stateBytes(*guarded)) && guarded->editorProgramReady(),
        "failed program submission rolls back the raw model and leaves its conflict flag unchanged");
    require(engine.freeProgramSlotCount() == free_slots, "failed State submission returns its prepared program slot");

    processEmpty(*guarded, 128);
    guarded->setStateInformation(encoded.data(), static_cast<int>(encoded.size()));
    processEmpty(*guarded, 128);
    require(!guarded->editorProgramReady(), "reverse rollback starts with an acknowledged blocked State");
    const auto blocked_before = stateBytes(*guarded);
    mgstc::app::EditorSnapshot blocked_warning;
    guarded->editorPopulateOutputSnapshot(blocked_warning);
    const auto blocked_free_slots = engine.freeProgramSlotCount();
    for (std::size_t index = 0; index < RealtimeEngineHost::kCommandCapacity; ++index)
        static_cast<void>(engine.submit(EngineCommand::stop()));
    require(!engine.submit(EngineCommand::stop()), "reverse rollback fills the bounded command queue");
    auto rejected_repair = legacy.sound;
    rejected_repair.layers.front().timbre_automation.pop_back();
    require(!guarded->replaceEditorComposite(rejected_repair, true, rejected_capacity),
        "a valid repair reports failed program submission");
    mgstc::app::EditorSnapshot rollback_warning;
    guarded->editorPopulateOutputSnapshot(rollback_warning);
    require(sameBlock(blocked_before, stateBytes(*guarded)) && !guarded->editorProgramReady()
        && rollback_warning.output_status == blocked_warning.output_status,
        "failed repair retains the blocked raw authoring and its exact warning");
    require(engine.freeProgramSlotCount() == blocked_free_slots,
        "failed repair returns its prepared program slot");

    auto skipped = std::make_unique<MgstcAudioProcessor>();
    require(skipped->replacePluginState(documentFrom(psgOnlyTimbre(), 0, {})),
        "load baseline for skipped-silent-plan SRC regression");
    skipped->prepareToPlay(44100, 128);
    juce::AudioBuffer<float> skipped_buffer(2, 128);
    juce::MidiBuffer skipped_midi;
    skipped_midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    for (int block = 0; block < 16; ++block) skipped->processBlock(skipped_buffer, skipped_midi);
    require(channelPeak(skipped_buffer, 0, 128) > 0.001,
        "44.1kHz SRC has actual old-note PCM immediately before the State boundary");
    skipped->setStateInformation(encoded.data(), static_cast<int>(encoded.size()));
    require(!skipped->editorProgramReady(), "skipped silent plan is committed without an Audio callback");
    auto immediate_repair = legacy.sound;
    immediate_repair.layers.front().timbre_automation.pop_back();
    require(skipped->replaceEditorComposite(immediate_repair, true, rejected_capacity),
        "repair can follow the conflict with zero intervening Audio blocks");
    require(skipped->editorProgramReady(), "immediate repair unblocks the authored program");
    skipped_midi.clear();
    skipped->processBlock(skipped_buffer, skipped_midi);
    require(channelPeak(skipped_buffer, 0, 128) == 0 && channelPeak(skipped_buffer, 1, 128) == 0,
        "first repaired block cannot replay old SRC PCM when the silent plan was skipped");
    skipped_midi.addEvent(juce::MidiMessage::noteOn(1, 65, static_cast<juce::uint8>(110)), 0);
    double resumed_peak = 0;
    for (int block = 0; block < 16; ++block) {
        skipped->processBlock(skipped_buffer, skipped_midi);
        resumed_peak = std::max(resumed_peak, channelPeak(skipped_buffer, 0, 128));
    }
    require(resumed_peak > 0.001, "immediate repair still allows new DAW notes after discarding old SRC PCM");
}

void testPluginLegacyImportedTimingPreservesAuthoring() {
    using namespace mgstc::engine;
    auto legacy = documentFrom(psgOnlyTimbre(), 0, {});
    auto& layer = legacy.sound.layers.front();
    layer.envelope_timeline = {.length_counts = 32};
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 0, .secondary = 2,
         .count = 1, .automatic = true}};
    layer.timbre_automation.clear();
    layer.pitch_envelope.events.clear();
    require(mgsCompositeHasOnlyRepairableAuthoringIssues(legacy.sound),
        "legacy zero marker is a recoverable authoring issue, not a playable ramp");
    const auto encoded = mgstc::plugin::serializePluginState(legacy);
    require(!encoded.empty(), "raw legacy import authoring remains serializable");
    const auto expected_v3 = mgstc::plugin::serializePluginState(
        mgstc::plugin::migratePluginStateDocument(legacy));
    const juce::MemoryBlock expected(expected_v3.data(), expected_v3.size());
    auto processor = std::make_unique<MgstcAudioProcessor>();
    processor->prepareToPlay(44100, 128);
    processor->setStateInformation(encoded.data(), static_cast<int>(encoded.size()));
    require(sameBlock(expected, stateBytes(*processor)),
        "actual Processor preserves legacy marker without guessing its lost timing");
    require(!processor->editorProgramReady(), "legacy timing issue blocks audition until repaired");
    juce::AudioBuffer<float> buffer(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(110)), 0);
    for (int block = 0; block < 8; ++block) {
        processor->processBlock(buffer, midi);
        require(channelPeak(buffer, 0, 128) == 0 && channelPeak(buffer, 1, 128) == 0,
            "retained legacy authoring cannot emit ambiguous audio");
        midi.clear();
    }
    auto roundtrip = std::make_unique<MgstcAudioProcessor>();
    const auto saved = stateBytes(*processor);
    roundtrip->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    require(sameBlock(expected, stateBytes(*roundtrip)) && !roundtrip->editorProgramReady(),
        "actual host State roundtrip retains legacy timing and its warning state");
    auto repaired = legacy.sound;
    repaired.layers.front().volume_envelope.events.back().automatic = false;
    repaired.layers.front().volume_envelope.events.back().secondary = 0;
    std::uint8_t capacity = 0;
    require(processor->replaceEditorComposite(repaired, true, capacity),
        "explicit user replacement of the ambiguous step is accepted");
    require(processor->editorProgramReady() && !mgsCompositeAuthoringIssue(processor->copyPluginState().sound),
        "valid repair releases the output restriction without keeping a hidden marker");
}

void testPluginStateFoundation() {
    // Hosts heap-own processors; keep this multi-instance fixture off the bounded test stack.
    require(std::make_unique<MgstcAudioProcessor>()->hasEditor(), "plugin exposes the shared editor");

    auto original_owner = std::make_unique<MgstcAudioProcessor>();
    auto& original = *original_owner;
    const auto original_bytes = stateBytes(original);
    require(!original_bytes.isEmpty(), "default state is not empty");
    auto restored_owner = std::make_unique<MgstcAudioProcessor>();
    auto& restored = *restored_owner;
    restored.setStateInformation(
        original_bytes.getData(),
        static_cast<int>(original_bytes.getSize()));
    require(sameBlock(original_bytes, stateBytes(restored)), "default round-trip");
    const auto smoke = restored.copyPluginState().sound;
    require(smoke.layers.size() == 1, "plugin default composite is PSG x1");
    require(
        smoke.layers[0].source == mgstc::engine::TimbreSource::Psg,
        "plugin default layer is PSG");
    require(
        smoke.layers[0].start_delay_value == 0,
        "plugin default PSG has no start delay");

    const mgstc::plugin::PluginEditorState editor{
        .has_selected_layer = true,
        .selected_layer = 1,
        .editor_tab = 3,
    };
    auto psg = documentFrom(psgOnlyTimbre(), 0, {});
    psg.sound.layers[0].volume_envelope.rate.tone_mode = 1;
    psg.sound.layers[0].volume_envelope.rate.noise = 6;
    psg.sound.layers[0].timbre_automation = {
        {.kind = mgstc::engine::EnvelopeEventKind::ToneNoiseMode, .value = 3, .count = 2},
        {.kind = mgstc::engine::EnvelopeEventKind::Noise, .value = 31, .count = 4},
    };
    psg.sound.layers[0].psg_noise_auto = {
        .mode = mgstc::engine::OpllRegisterAutoMode::FreeCurve,
        .start_count = 5, .free_curve = {0, 15, 31}};
    psg.sound.layers[0].psg_noise_modulation = {
        .enabled = true, .mode = mgstc::engine::ModulationMode::Oscillate,
        .delay = 1, .depth = 3, .speed = 2, .roughness = -1};
    const auto scc = documentFrom(sccOnlyTimbre(), 0, editor);
    const auto opll = documentFrom(opllOnlyTimbre(), 382, editor);
    auto composite = documentFrom(compositeTimbre(), 382, editor);
    requireSoundRoundTrip(psg);
    requireSoundRoundTrip(scc);
    requireSoundRoundTrip(opll);
    requireSoundRoundTrip(composite);

    const auto scc_parsed = mgstc::plugin::parsePluginState(
        mgstc::plugin::serializePluginState(scc).data(),
        mgstc::plugin::serializePluginState(scc).size());
    require(
        scc_parsed.document.sound.layers[0].base_timbre->scc_waveform
            == scc.sound.layers[0].base_timbre->scc_waveform,
        "SCC waveform snapshot");
    require(
        scc_parsed.document.sound.layers[0].software_lfo.enabled
            && scc_parsed.document.sound.layers[0].software_lfo.depth == 4,
        "LFO snapshot");
    require(
        scc_parsed.document.sound.layers[0].start_delay_value == 6,
        "layer delay snapshot");
    const auto opll_parsed = mgstc::plugin::parsePluginState(
        mgstc::plugin::serializePluginState(opll).data(),
        mgstc::plugin::serializePluginState(opll).size());
    require(
        mgstc::engine::layerEnvelopeHasPatchSlide(
            opll_parsed.document.sound.layers[0], nullptr),
        "patch slide snapshot");
    require(
        !opll_parsed.document.sound.layers[0].pitch_envelope.events.empty()
            || opll_parsed.document.sound.layers[0].volume_envelope.events.size()
                > 0,
        "envelope snapshot");
    require(
        psg.sound.layers[0].pitch_envelope.events.back().value == -3,
        "pitch envelope value");

    auto player_a_owner = std::make_unique<MgstcAudioProcessor>();
    auto& player_a = *player_a_owner;
    require(player_a.replacePluginState(composite), "commit composite");
    const auto committed = stateBytes(player_a);
    auto player_b_owner = std::make_unique<MgstcAudioProcessor>();
    auto& player_b = *player_b_owner;
    player_b.setStateInformation(
        committed.getData(), static_cast<int>(committed.getSize()));
    juce::AudioBuffer<float> pcm_a;
    juce::AudioBuffer<float> pcm_b;
    renderMidiNote(player_a, pcm_a);
    renderMidiNote(player_b, pcm_b);
    require(sameBuffer(pcm_a, pcm_b), "restored program matches PCM");
    require(bufferAllFinite(pcm_a), "restored PCM is finite");

    auto library_a = composite;
    library_a.library_id = 0;
    auto library_b = composite;
    library_b.library_id = 382;
    require(
        soundBytes(library_a.sound) == soundBytes(library_b.sound),
        "library id is not part of the sound payload");
    auto lib_left_owner = std::make_unique<MgstcAudioProcessor>();
    auto& lib_left = *lib_left_owner;
    auto lib_right_owner = std::make_unique<MgstcAudioProcessor>();
    auto& lib_right = *lib_right_owner;
    require(lib_left.replacePluginState(library_a), "library 0");
    require(lib_right.replacePluginState(library_b), "library 382");
    require(lib_right.copyPluginState().library_id == 382, "library metadata");
    juce::AudioBuffer<float> lib_pcm_a;
    juce::AudioBuffer<float> lib_pcm_b;
    renderMidiNote(lib_left, lib_pcm_a);
    renderMidiNote(lib_right, lib_pcm_b);
    require(sameBuffer(lib_pcm_a, lib_pcm_b), "library id does not change PCM");

    auto instance_a_owner = std::make_unique<MgstcAudioProcessor>();
    auto& instance_a = *instance_a_owner;
    auto instance_b_owner = std::make_unique<MgstcAudioProcessor>();
    auto& instance_b = *instance_b_owner;
    require(instance_a.replacePluginState(psg), "instance A");
    require(instance_b.replacePluginState(opll), "instance B");
    const auto instance_b_bytes = stateBytes(instance_b);
    require(instance_a.replacePluginState(scc), "instance A changes");
    require(
        sameBlock(instance_b_bytes, stateBytes(instance_b)),
        "instance B is unchanged");
    require(
        instance_a.copyPluginState().sound.name
            != instance_b.copyPluginState().sound.name,
        "instances keep different programs");

    const auto valid = mgstc::plugin::serializePluginState(psg);
    require(
        mgstc::plugin::parsePluginState(nullptr, 0).status
            == mgstc::plugin::PluginStateStatus::Empty,
        "empty");
    require(
        mgstc::plugin::parsePluginState(valid.data(), 4).status
            == mgstc::plugin::PluginStateStatus::Truncated,
        "truncated header");
    std::vector<std::uint8_t> bad_magic(8, static_cast<std::uint8_t>('X'));
    require(
        mgstc::plugin::parsePluginState(bad_magic.data(), bad_magic.size()).status
            == mgstc::plugin::PluginStateStatus::BadMagic,
        "bad magic");
    auto unknown = valid;
    unknown[8] = 3;
    require(
        mgstc::plugin::parsePluginState(unknown.data(), unknown.size()).status
            == mgstc::plugin::PluginStateStatus::UnsupportedVersion,
        "unknown version");
    auto trailing = valid;
    trailing.push_back(0);
    require(
        mgstc::plugin::parsePluginState(trailing.data(), trailing.size()).status
            == mgstc::plugin::PluginStateStatus::BrokenPayload,
        "trailing bytes");

    auto payload = toBytes(soundBytes(psg.sound));
    const auto source_at = sourceByteIndex(psg.sound);
    require(payload.size() > source_at + 1, "payload has a source byte");
    require(
        payload[source_at]
            == static_cast<std::uint8_t>(psg.sound.layers[0].source),
        "source byte layout");
    auto invalid_enum = payload;
    invalid_enum[source_at] = 9;
    auto oversized = payload;
    oversized[2] = 0xFF;
    oversized[3] = 0xFF;
    auto bad_channel = payload;
    bad_channel[source_at + 1] = 255;
    auto short_wave = payload;
    short_wave.resize(short_wave.size() - 8);

    auto guard_owner = std::make_unique<MgstcAudioProcessor>();
    auto& guard = *guard_owner;
    requireRejected(guard, {});
    requireRejected(guard, std::vector<std::uint8_t>(valid.begin(), valid.begin() + 12));
    requireRejected(guard, bad_magic);
    requireRejected(guard, unknown);
    requireRejected(guard, trailing);
    requireRejected(guard, replacePayload(valid, payload, invalid_enum));
    requireRejected(guard, replacePayload(valid, payload, oversized));
    requireRejected(guard, replacePayload(valid, payload, bad_channel));
    requireRejected(guard, replacePayload(valid, payload, short_wave));

    auto corrupt = guard.copyPluginState();
    corrupt.sound.layers[0].channel = 255;
    const auto compiles = Access::stateCompileCount(guard);
    const auto before_direct = stateBytes(guard);
    require(!guard.replacePluginState(corrupt), "invalid channel is rejected");
    require(Access::stateCompileCount(guard) == compiles, "invalid channel does not compile");
    require(sameBlock(before_direct, stateBytes(guard)), "direct reject keeps state");

    auto audio_guard_owner = std::make_unique<MgstcAudioProcessor>();
    auto& audio_guard = *audio_guard_owner;
    const auto audio_before = stateBytes(audio_guard);
    const auto audio_compiles = Access::stateCompileCount(audio_guard);
    Access::poseAsAudioThread(audio_guard);
    audio_guard.setStateInformation(valid.data(), static_cast<int>(valid.size()));
    require(
        Access::stateAudioRejectCount(audio_guard) == 1,
        "audio thread rejects state");
    require(
        Access::stateCompileCount(audio_guard) == audio_compiles,
        "audio thread does not compile");
    Access::clearAudioThread(audio_guard);
    require(sameBlock(audio_before, stateBytes(audio_guard)), "audio-thread reject keeps state");

    auto timed_owner = std::make_unique<MgstcAudioProcessor>();
    auto& timed = *timed_owner;
    loadDelayedThreeLayerProgram(timed);
    timed.prepareToPlay(44'100.0, 128);
    juce::AudioBuffer<float> attack(2, 128);
    juce::MidiBuffer note;
    note.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    timed.processBlock(attack, note);
    require(Access::noteOnCount(timed) > 0, "note is sounding");
    require(Access::scheduler(timed).pendingCount() > 0, "delayed layer is pending");
    require(timed.replacePluginState(psg), "replace while prepared");
    processEmpty(timed, 48'000);
    require(layerOf(Access::plan(timed), mgstc::engine::TimbreSource::Psg) != nullptr, "PSG remains");
    require(layerOf(Access::plan(timed), mgstc::engine::TimbreSource::Scc) == nullptr, "old SCC delay is gone");
    require(layerOf(Access::plan(timed), mgstc::engine::TimbreSource::Opll) == nullptr, "old OPLL delay is gone");
    require(Access::scheduler(timed).pendingCount() == 0, "old pending layers are dropped");

    auto rates_owner = std::make_unique<MgstcAudioProcessor>();
    auto& rates = *rates_owner;
    require(rates.replacePluginState(psg), "program before rate changes");
    rates.prepareToPlay(44'100.0, 512);
    const auto latency_calls = Access::latencyCalls(rates);
    const auto latency = rates.getLatencySamples();
    require(latency == 7, "44.1 kHz latency stays 7");
    require(rates.replacePluginState(scc), "restore does not touch latency");
    processEmpty(rates, 512);
    require(Access::latencyCalls(rates) == latency_calls, "setState does not report latency");
    require(rates.getLatencySamples() == latency, "latency value unchanged by setState");
    const auto at_441 = stateBytes(rates);
    rates.prepareToPlay(48'000.0, 512);
    require(rates.getLatencySamples() == 0, "48 kHz latency is still 0");
    require(sameBlock(at_441, stateBytes(rates)), "48 kHz keeps the sound snapshot");
    rates.prepareToPlay(96'000.0, 256);
    require(sameBlock(at_441, stateBytes(rates)), "96 kHz keeps the sound snapshot");
    rates.prepareToPlay(88'200.0, 256);
    require(sameBlock(at_441, stateBytes(rates)), "88.2 kHz keeps the sound snapshot");
    require(rates.getLatencySamples() == 15, "88.2 kHz latency is unchanged by state");

    auto audible_owner = std::make_unique<MgstcAudioProcessor>();
    auto& audible = *audible_owner;
    audible.setStateInformation(valid.data(), static_cast<int>(valid.size()));
    audible.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> heard(2, 512);
    juce::MidiBuffer heard_midi;
    heard_midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    audible.processBlock(heard, heard_midi);
    double peak = channelPeak(heard, 0, 512);
    if (peak <= 0.001) {
        juce::AudioBuffer<float> more(2, 512);
        juce::MidiBuffer empty;
        audible.processBlock(more, empty);
        peak = channelPeak(more, 0, 512);
    }
    require(peak > 0.001, "restored PSG is audible at 48 kHz");
    audible.prepareToPlay(44'100.0, 512);
    juce::AudioBuffer<float> heard_44(2, 512);
    juce::MidiBuffer midi_44;
    midi_44.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    audible.processBlock(heard_44, midi_44);
    peak = channelPeak(heard_44, 0, 512);
    if (peak <= 0.001) {
        juce::AudioBuffer<float> more(2, 512);
        juce::MidiBuffer empty;
        audible.processBlock(more, empty);
        peak = channelPeak(more, 0, 512);
    }
    require(peak > 0.001, "restored PSG is audible at 44.1 kHz");
}

void testWideSoftwareLfoMatchesDirectEngineCoreWithPitchEnvelope() {
    using namespace mgstc::engine;
    constexpr int block_frames = 256;
    constexpr int rendered_frames = 12'288;
    for (const auto source : {TimbreSource::Psg, TimbreSource::Scc}) {
        auto timbre = source == TimbreSource::Psg
            ? psgOnlyTimbre()
            : sccOnlyTimbre();
        auto& layer = timbre.layers.front();
        // This test drives the shared EngineCore directly after key-on; layer
        // delay scheduling has separate coverage and is not part of @p parity.
        layer.start_delay_form = StartDelayForm::AbsoluteTicks;
        layer.start_delay_value = 0;
        layer.pitch_envelope.events.clear();
        EnvelopeEvent pitch;
        pitch.kind = EnvelopeEventKind::Pitch;
        pitch.value = -3;
        pitch.count = 8;
        layer.pitch_envelope.events.push_back(pitch);
        layer.software_lfo.enabled = true;
        layer.software_lfo.delay = 0;
        layer.software_lfo.depth = 20;
        layer.software_lfo.speed = 1;
        layer.software_lfo.roughness = 0;
        layer.software_lfo.extra_roughness = 5;

        MgstcAudioProcessor processor;
        require(processor.replacePluginState(documentFrom(timbre, 0, {})),
            "plugin applies the composite program carrying ENV pitch and @p");
        processor.prepareToPlay(48'000.0, block_frames);
        juce::AudioBuffer<float> warm(2, block_frames);
        juce::MidiBuffer empty;
        processor.processBlock(warm, empty);

        juce::AudioBuffer<float> plugin_pcm(2, rendered_frames);
        for (int block = 0; block < rendered_frames / block_frames; ++block) {
            juce::AudioBuffer<float> chunk(2, block_frames);
            juce::MidiBuffer midi;
            if (block == 0) {
                midi.addEvent(
                    juce::MidiMessage::noteOn(
                        1, 60, static_cast<juce::uint8>(100)),
                    0);
            }
            processor.processBlock(chunk, midi);
            plugin_pcm.copyFrom(0, block * block_frames, chunk, 0, 0, block_frames);
            plugin_pcm.copyFrom(1, block * block_frames, chunk, 1, 0, block_frames);
        }

        const auto core_pcm = renderEngineCoreMidiNote(timbre, rendered_frames);
        require(bufferAllFinite(plugin_pcm), "@p processor output is finite");
        require(channelPeak(plugin_pcm, 0, rendered_frames) > 0.001,
            "@p processor output remains audible through the first update");
        if (!sameBuffer(plugin_pcm, core_pcm)) {
            float max_difference = 0.0F;
            int first_difference = -1;
            for (int frame = 0; frame < rendered_frames; ++frame) {
                const auto difference = std::abs(
                    plugin_pcm.getSample(0, frame)
                    - core_pcm.getSample(0, frame));
                if (difference > 0.0F && first_difference < 0) {
                    first_difference = frame;
                }
                max_difference = std::max(max_difference, difference);
            }
            std::fprintf(stderr,
                "@p PCM mismatch source=%s first_frame=%d max_abs_diff=%.9g "
                "plugin_peak=%.9g engine_peak=%.9g\n",
                source == TimbreSource::Psg ? "PSG" : "SCC",
                first_difference,
                static_cast<double>(max_difference),
                channelPeak(plugin_pcm, 0, rendered_frames),
                channelPeak(core_pcm, 0, rendered_frames));
        }
        require(sameBuffer(plugin_pcm, core_pcm),
            source == TimbreSource::Psg
                ? "PSG DAW MIDI @p+ENV output matches direct EngineCore"
                : "SCC DAW MIDI @p+ENV output matches direct EngineCore");
    }
}

void testSccMorphPluginStateCompatibility() {
    using namespace mgstc::engine;
    auto document = documentFrom(sccOnlyTimbre(), 0, {});
    document.sound.scc_morph_algorithm_version = 2;
    auto& layer = document.sound.layers.front();
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.pitch_modulation = {};
    layer.volume_modulation = {};
    layer.opll_tl_modulation = {};
    layer.opll_fb_modulation = {};
    document.sound.embedded_timbres.clear();
    // One event-free layer: v24 adds three empty profile/placement vector
    // counts before the embedded count; v22 adds two allocation bytes there.
    // No manual start or event fields are present in this legacy-mode fixture.
    layer.scc_output_allocation = SccOutputAllocationMode::LegacyBank;
    layer.scc_output_start.reset();
    const auto original = toBytes(soundBytes(document.sound));
    const auto framed = mgstc::plugin::serializePluginState(document);
    // v21 adds only the five global morph bytes.
    // v20 adds four six-byte modulation settings before the embedded count.
    for (const std::uint8_t version : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{4}, std::uint8_t{5}, std::uint8_t{6}, std::uint8_t{7}}) {
        auto legacy = original;
        require(legacy.size() >= 64, "legacy sound fixture tail exists");
        require(legacy[legacy.size() - 11] == 0 && legacy[legacy.size() - 10] == 0,
            "legacy fixture has unset track PSG settings");
        legacy.erase(legacy.end() - 11, legacy.end() - 9);
        std::vector<std::uint8_t> unset_noise(19, 0);
        unset_noise[6] = 1;
        unset_noise[7] = 1;
        if (version <= 6) {
            require(std::equal(unset_noise.begin(), unset_noise.end(), legacy.end() - 42),
                "legacy fixture has the unset v25 Noise auto/modulation addition");
            legacy.erase(legacy.end() - 42, legacy.end() - 23);
        }
        if (version <= 5) legacy.erase(legacy.end() - 21, legacy.end() - 9);
        if (version <= 3) legacy.erase(legacy.end() - 11, legacy.end() - 9);
        if (version <= 2) legacy.resize(legacy.size() - 5);
        if (version == 1) {
            legacy.erase(legacy.end() - 28, legacy.end() - 4);
        }
        std::string legacy_error;
        const auto legacy_sound = deserializeCompositeSoundPayload(
            std::string(legacy.begin(), legacy.end()), version, &legacy_error);
        if (!legacy_sound) {
            std::fprintf(stderr, "legacy sound payload v%u fixture: %s\n",
                static_cast<unsigned>(version), legacy_error.c_str());
        }
        require(legacy_sound.has_value(), "legacy sound payload fixture is valid");
        auto blob = replacePayload(framed, original, legacy);
        const auto found = std::search(blob.begin(), blob.end(), legacy.begin(), legacy.end());
        require(found != blob.end(), "legacy payload framed");
        const auto at = static_cast<std::size_t>(std::distance(blob.begin(), found));
        require(at >= 8, "legacy payload version prefix");
        blob[at - 8] = version;
        blob[at - 7] = blob[at - 6] = blob[at - 5] = 0;
        const auto parsed = mgstc::plugin::parsePluginState(blob.data(), blob.size());
        if (parsed.status != mgstc::plugin::PluginStateStatus::Ok) {
            std::fprintf(stderr, "legacy plugin sound payload v%u status=%u\n",
                static_cast<unsigned>(version), static_cast<unsigned>(parsed.status));
        }
        require(parsed.status == mgstc::plugin::PluginStateStatus::Ok,
                "legacy v1/v2/v3/v4/v5/v6/v7 plugin sound payload readable");
        auto expected_legacy_sound = document.sound;
        if (version <= 2) expected_legacy_sound.scc_morph_algorithm_version = 1;
        require(soundBytes(parsed.document.sound) == soundBytes(expected_legacy_sound),
                "legacy plugin payload defaults preserve sound");
        const auto upgraded = mgstc::plugin::parsePluginBankState(blob.data(), blob.size());
        require(upgraded.status == mgstc::plugin::PluginStateStatus::Ok,
                "legacy payload migrates to a Bank");
        const auto upgraded_bytes = mgstc::plugin::serializePluginState(upgraded.document);
        const auto replayed = mgstc::plugin::parsePluginBankState(upgraded_bytes.data(), upgraded_bytes.size());
        require(replayed.status == mgstc::plugin::PluginStateStatus::Ok
            && replayed.document.bank.entries[0]
            && soundBytes(replayed.document.bank.entries[0]->sound) == soundBytes(expected_legacy_sound),
            "v3 save and reload preserves the migrated author data");
    }
    auto arrival = *layer.base_timbre;
    arrival.library_id = allocateCompositeOwnedTimbreId(document.sound);
    arrival.name = "Morph destination";
    for (std::size_t i = 0; i < arrival.scc_waveform.size(); ++i) {
        arrival.scc_waveform[i] = static_cast<std::uint8_t>(i < 16 ? 64 : -64);
    }
    document.sound.embedded_timbres.push_back(arrival);
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Timbre, .count = 0,
         .target_library_id = layer.base_timbre->library_id},
        {.kind = EnvelopeEventKind::Timbre, .count = 20,
         .target_library_id = arrival.library_id,
         .scc_morph = {.enabled = true, .intermediate_count = 3, .curve = 2.0}},
    };
    document.sound.scc_morph_bank_base = 16;
    layer.scc_output_allocation = SccOutputAllocationMode::Contiguous;
    layer.scc_output_start = 20;
    layer.timbre_automation.back().scc_morph.curve = 0.5;
    document.sound.scc_morph_algorithm_version = 3;
    const SccMorphDistributionMode modes[] = {
        SccMorphDistributionMode::AdaptiveDistribution,
        SccMorphDistributionMode::TimeDistribution,
        SccMorphDistributionMode::ToneDistribution};
    for (const auto mode : modes) {
        layer.timbre_automation.back().scc_morph.distribution_mode = mode;
        requireSoundRoundTrip(document);
    }
    layer.timbre_automation.back().scc_morph.distribution_mode =
        SccMorphDistributionMode::AdaptiveDistribution;
    layer.timbre_automation.back().scc_morph.explicit_plan =
        SccMorphPlan{{{0.0, 0}, {0.1, 2}, {0.3, 7}, {0.8, 13}, {1.0, 20}}};
    requireSoundRoundTrip(document);
    const auto rejects = [&](const mgstc::plugin::PluginStateDocument& invalid) {
        return !mgstc::plugin::validatePluginSoundSnapshot(invalid.sound)
            && mgstc::plugin::serializePluginState(invalid).empty();
    };
    auto invalid = document;
    invalid.sound.layers.front().timbre_automation.back().scc_morph.distribution_mode =
        static_cast<SccMorphDistributionMode>(255);
    require(rejects(invalid), "plugin state rejects unknown distribution mode");
    invalid = document;
    invalid.sound.layers.front().timbre_automation.back().scc_morph.explicit_plan->points[1].morph_position =
        std::numeric_limits<double>::infinity();
    require(rejects(invalid), "plugin state rejects non-finite explicit plan");
    invalid = document;
    invalid.sound.layers.front().timbre_automation.back().scc_morph.explicit_plan->points[1].event_count = 0;
    require(rejects(invalid), "plugin state rejects duplicate explicit counts");
    MgstcAudioProcessor processor;
    require(processor.replacePluginState(document), "morph plugin state compiles");
    requireSoundRoundTrip(processor.copyPluginState());
    require(processor.copyPluginState().sound.embedded_timbres.size() == 1,
            "plugin state keeps sources without generated bank snapshots");
}

std::vector<float> captureHostNotePcm(
    MgstcAudioProcessor& processor,
    int frames = 2048) {
    juce::AudioBuffer<float> buffer(2, frames);
    juce::MidiBuffer midi;
    midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    processor.processBlock(buffer, midi);
    std::vector<float> pcm(static_cast<std::size_t>(frames));
    const auto* left = buffer.getReadPointer(0);
    for (int index = 0; index < frames; ++index) {
        pcm[static_cast<std::size_t>(index)] = left[index];
    }
    return pcm;
}

// DAW input reclaims the committed program. Compare candidate audio using
// editor attacks on the same physical tracks and with the same transposition.
std::vector<float> captureAuditionPcm(MgstcAudioProcessor& processor, int frames) {
    const auto& plan = Access::plan(processor);
    for (const auto& layer : plan.audible_layers) {
        const auto note = mgstc::engine::transposedMidiNote(60, layer.relative_semitones);
        require(note && processor.editorNoteOn(plan.physicalTrack(layer, 0), *note),
            "editor audition reaches the selected layer");
    }
    juce::AudioBuffer<float> buffer(2, frames);
    juce::MidiBuffer midi;
    processor.processBlock(buffer, midi);
    for (const auto& layer : plan.audible_layers)
        require(processor.editorNoteOff(plan.physicalTrack(layer, 0)), "editor release reaches the selected layer");
    return {buffer.getReadPointer(0), buffer.getReadPointer(0) + frames};
}

double peakOf(const std::vector<float>& pcm) {
    double peak = 0.0;
    for (const auto sample : pcm) {
        peak = std::max(peak, static_cast<double>(std::fabs(sample)));
    }
    return peak;
}

void requireWorkingCompositeMatchesProcessor(
    juce::AudioProcessorEditor* editor,
    MgstcAudioProcessor& processor,
    const char* message) {
    auto* plugin_editor =
        dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(editor);
    require(plugin_editor != nullptr, "plugin editor type");
    require(
        soundBytes(plugin_editor->copyWorkingComposite())
            == soundBytes(processor.copyPluginState().sound),
        message);
}

std::vector<std::uint8_t> asLegacyV1(std::vector<std::uint8_t> v2) {
    require(v2.size() > 36, "v2 blob has master volume field");
    require(v2[8] == 2, "current serializer writes schema v2");
    v2[8] = 1;
    v2.erase(v2.begin() + 32, v2.begin() + 36);
    return v2;
}

void testHostBankStateKeepsPlayingAndEditingIndependent() {
    using namespace mgstc::plugin;
    using namespace mgstc::engine;
    auto state = std::make_unique<PluginBankStateDocument>();
    state->bank.playing = 127;
    state->bank.editing = 3;
    state->master_volume_percent = 71;
    auto edited = psgOnlyTimbre();
    edited.name = "Editing slot only";
    state->bank.entries[3] = BankProgram::fromSound(edited, 15);

    auto host = std::make_unique<MgstcAudioProcessor>();
    host->prepareToPlay(48000, 512);
    auto bytes = serializePluginState(*state);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    const auto after_empty = stateBytes(*host);
    require(sameBlock(juce::MemoryBlock(bytes.data(), bytes.size()), after_empty),
        "host writes the sparse v3 Bank including empty playing selection");
    require(host->copyPluginState().sound.name == edited.name
        && host->editorMasterVolumePercent() == 71, "editor and instance master restored");
    require(peakOf(captureHostNotePcm(*host, 4096)) == 0,
        "empty playing slot is silent, with no fallback to an occupied slot");

    state->bank.entries[127] = BankProgram::fromSound(psgOnlyTimbre());
    bytes = serializePluginState(*state);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    require(peakOf(captureHostNotePcm(*host, 4096)) > 0.001 && host->copyPluginState().sound.name == edited.name,
        "occupied playing slot sounds independently of the editing slot");
    const auto compile_count = Access::stateCompileCount(*host);
    edited.name = "Updated editing slot";
    std::uint8_t capacity{};
    require(host->replaceEditorComposite(edited, true, capacity), "edit the non-playing slot");
    require(Access::stateCompileCount(*host) == compile_count, "non-playing edit did not compile audio");
    const auto after_edit = stateBytes(*host);
    const auto parsed = parsePluginBankState(after_edit.getData(), after_edit.getSize());
    require(parsed.status == PluginStateStatus::Ok && parsed.document.bank.playing == 127
        && parsed.document.bank.editing == 3 && parsed.document.bank.entries[3]->sound.name == edited.name
        && soundBytes(parsed.document.bank.entries[127]->sound) == soundBytes(state->bank.entries[127]->sound),
        "author edit updates only its bank entry");
    bytes[32] ^= 1;
    requireRejected(*host, bytes);
    require(sameBlock(after_edit, stateBytes(*host)), "invalid bank keeps all entries and selections");

    auto needs_repair = psgOnlyTimbre();
    auto& broken_layer = needs_repair.layers.front();
    broken_layer.volume_envelope.kind = EnvelopeKind::Sequence;
    broken_layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
    broken_layer.envelope_timeline = {.length_counts = 32};
    broken_layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Noise, .value = 2, .count = 0},
        {.kind = EnvelopeEventKind::Noise, .value = 3, .count = 0},
    };
    require(mgsCompositeHasOnlyCommandConflicts(needs_repair), "independent repair fixture");
    state->bank.entries[3] = BankProgram::fromSound(needs_repair);
    bytes = serializePluginState(*state);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    require(!host->editorProgramReady(), "editing reports the conflict at its address");
    require(peakOf(captureHostNotePcm(*host, 4096)) > 0.001,
        "repair at edit address preserves valid playing address PCM");

    state->bank.entries[3] = BankProgram::fromSound(edited);
    state->bank.entries[127] = BankProgram::fromSound(needs_repair);
    bytes = serializePluginState(*state);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    mgstc::app::EditorSnapshot warning;
    host->editorPopulateOutputSnapshot(warning);
    require(host->editorProgramReady() && warning.output_status.find("128") != std::string::npos,
        "playing address repair is diagnosed without blocking valid editing");
    require(peakOf(captureHostNotePcm(*host, 4096)) == 0,
        "playing address and previous PCM are silent until repair");
}

void testMissingOpllBaseStateRestore() {
    using namespace mgstc::engine;
    using namespace mgstc::plugin;
    using Notice = MgstcAudioProcessor::StateNoticeKind;
    struct DirtyListener final : juce::AudioProcessorListener {
        int changed{};
        void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details) override {
            if (details.nonParameterStateChanged) ++changed;
        }
    };
    auto explicit_piano = opllOnlyTimbre();
    explicit_piano.layers.front().base_opll_rom = 2;
    explicit_piano.layers.front().start_delay_value = 0;
    auto missing = explicit_piano;
    missing.layers.front().base_opll_rom.reset();
    require(!missing.layers.front().base_timbre, "OPLL fixture lacks both base choices");

    auto source = std::make_unique<PluginBankStateDocument>();
    source->bank.playing = 3;
    source->bank.editing = 40;
    source->bank.entries[3] = BankProgram::fromSound(missing);
    source->bank.entries[127] = BankProgram::fromSound(missing);
    auto existing = explicit_piano;
    existing.layers.front().base_opll_rom = 0;
    source->bank.entries[40] = BankProgram::fromSound(existing);
    source->selected_layer_hint = source->bank.entries[40]->layer_ids.front();
    source->editor_tab_hint = 2;
    const auto bytes = serializePluginState(*source);
    require(!bytes.empty() && verifySavedPluginState(*source, bytes),
        "State serialization self-verification preserves authored missing base");
    const auto raw = parsePluginBankState(bytes.data(), bytes.size());
    require(raw.status == PluginStateStatus::Ok && !raw.document.bank.entries[3]->sound.layers.front().base_opll_rom,
        "wire decoder preserves authored absence for self-verification");

    DirtyListener listener;
    auto host = std::make_unique<MgstcAudioProcessor>();
    host->addListener(&listener);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    auto saved = host->copyPluginBankState();
    require(saved->bank.playing == 3 && saved->bank.editing == 40
        && saved->selected_layer_hint == source->selected_layer_hint && saved->editor_tab_hint == 2
        && !saved->bank.entries[0], "State completion preserves selected and empty addresses");
    for (const std::size_t address : {3, 127}) {
        const auto& before = *source->bank.entries[address];
        const auto& after = *saved->bank.entries[address];
        require(after.sound.layers.front().base_opll_rom == 2
            && after.layer_ids == before.layer_ids && after.layer_id_high_water == before.layer_id_high_water
            && after.sound.layers.front().timbre_automation == before.sound.layers.front().timbre_automation,
            "playing and unselected Programs complete the base and preserve identity and events");
    }
    require(saved->bank.entries[40]->sound.layers.front().base_opll_rom == 0,
        "explicit @0 survives State restore");
    const auto notice = host->pendingStateNotice();
    require(notice && notice->kind == Notice::OpllBaseCompleted && notice->missing.count() == 2
        && notice->missing.test(3) && notice->missing.test(127),
        "completion warning retains affected addresses without an editor");
    require(listener.changed == 1, "host marked modified after successful State completion");
    const auto stored = stateBytes(*host);
    const auto restored = parsePluginBankState(stored.getData(), stored.getSize());
    require(restored.status == PluginStateStatus::Ok
        && restored.document.bank.entries[3]->sound.layers.front().base_opll_rom == 2,
        "next explicit State save contains the completed base");
    host->acknowledgeStateNotice(notice->kind, notice->generation);
    host->setStateInformation(stored.getData(), static_cast<int>(stored.getSize()));
    require(listener.changed == 1 && !host->pendingStateNotice(),
        "restoring already completed State does not mark modified or warn again");
    host->removeListener(&listener);

    auto reference = std::make_unique<MgstcAudioProcessor>();
    require(reference->replacePluginState(documentFrom(explicit_piano, 0, {})), "explicit Piano reference");
    host->prepareToPlay(48000, 512);
    reference->prepareToPlay(48000, 512);
    const auto completed_pcm = captureHostNotePcm(*host, 4096);
    require(peakOf(completed_pcm) > 0.001 && completed_pcm == captureHostNotePcm(*reference, 4096),
        "completed State plays explicit @2 Piano even without an editor");

    auto legacy = serializePluginState(documentFrom(missing, 0, {}));
    require(!legacy.empty(), "legacy sound with missing base is readable");
    for (const auto& old : {asLegacyV1(legacy), legacy}) {
        auto migrated = std::make_unique<MgstcAudioProcessor>();
        migrated->setStateInformation(old.data(), static_cast<int>(old.size()));
        require(migrated->copyPluginState().sound.layers.front().base_opll_rom == 2
            && migrated->pendingStateNotice()->kind == Notice::OpllBaseCompleted,
            "v1/v2 restore completes the migrated Program and reports the change");
    }
}

void testBankRestoreRecoversMissingSnapshotsByProgram() {
    using namespace mgstc::engine;
    using namespace mgstc::plugin;
    using Notice = MgstcAudioProcessor::StateNoticeKind;
    auto source = std::make_unique<PluginBankStateDocument>();
    source->bank.playing = 0;
    source->bank.editing = 42;
    source->master_volume_percent = 68;
    source->bank.entries[0] = BankProgram::fromSound(psgOnlyTimbre());

    CompositeTimbre missing;
    CompositeLayer layer;
    layer.source = TimbreSource::Scc;
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
    layer.envelope_timeline = {.length_counts = 32};
    layer.timbre_automation = {{.kind = EnvelopeEventKind::Timbre,
        .count = 1, .target_library_id = 9999, .timbre_pick = TimbrePick::Library}};
    missing.layers.push_back(layer);
    source->bank.entries[42] = BankProgram::fromSound(missing);
    source->bank.entries[127] = BankProgram::fromSound(missing);
    source->selected_layer_hint = 1;
    source->editor_tab_hint = 2;

    auto host = std::make_unique<MgstcAudioProcessor>();
    host->prepareToPlay(48000, 512);
    const auto send = [&] {
        const auto bytes = serializePluginState(*source);
        require(!bytes.empty(), "test State has a readable wire representation");
        host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    };
    send();
    auto saved = host->copyPluginBankState();
    require(saved->bank.entries[0] && !saved->bank.entries[42] && !saved->bank.entries[127]
        && saved->bank.playing == 0 && saved->bank.editing == 42
        && saved->master_volume_percent == 68 && saved->selected_layer_hint == 0 && saved->editor_tab_hint == 0,
        "missing references clear their programs and invalidate only missing edit hints");
    require(peakOf(captureHostNotePcm(*host, 4096)) > 0.001, "other programs keep playing");
    const auto first = host->pendingStateNotice();
    require(first && first->kind == Notice::Partial && first->missing.count() == 2
        && first->missing.test(42) && first->missing.test(127), "both missing addresses retained without an editor");
    source->bank.playing = 127;
    send();
    require(host->copyPluginBankState()->bank.playing == 127
        && peakOf(captureHostNotePcm(*host, 4096)) == 0, "missing playing slot remains selected and silent");
    host->acknowledgeStateNotice(first->kind, first->generation);
    const auto partial = host->pendingStateNotice();
    require(partial && partial->count == 2, "old dialog acknowledgement preserves a newer notice");
    host->acknowledgeStateNotice(partial->kind, partial->generation);
    require(!host->pendingStateNotice(), "confirmed notice is consumed");

    auto wrong = *sccOnlyTimbre().layers.front().base_timbre;
    wrong.library_id = 9999;
    wrong.source = TimbreSource::Opll;
    source->bank.entries[42]->sound.embedded_timbres.push_back(wrong);
    const auto retained = stateBytes(*host);
    const auto revision = host->editorStateRestoreRevision();
    send();
    require(sameBlock(retained, stateBytes(*host)) && host->editorStateRestoreRevision() == revision,
        "wrong-source reference rejects the Bank even alongside a missing address");
    const auto rejected = host->pendingStateNotice();
    require(rejected && rejected->kind == Notice::Rejected, "wrong-source rejection is reported");
    host->acknowledgeStateNotice(rejected->kind, rejected->generation);
    host->setStateInformation(nullptr, 0);
    require(sameBlock(retained, stateBytes(*host)) && host->editorStateRestoreRevision() == revision,
        "empty author bytes keep the prior Bank and generation");
    require(host->pendingStateNotice()->kind == Notice::MissingData, "empty product State has its own notice");
}

void testStateNoticeAppearsWhenEditorIsOpened() {
    auto processor = std::make_unique<MgstcAudioProcessor>();
    processor->setStateInformation(nullptr, 0);
    auto* messages = juce::MessageManager::getInstance();
    const auto pumpUntil = [&](auto ready) {
        for (int n = 0; n < 30 && !ready(); ++n) messages->runDispatchLoopUntil(25);
        return ready();
    };
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
    messages->runDispatchLoopUntil(30);
    require(processor->pendingStateNotice().has_value(), "hidden editor cannot consume a restore notice");
    editor.reset();

    auto& look = juce::LookAndFeel::getDefaultLookAndFeel();
    struct RestoreNativeAlerts {
        juce::LookAndFeel& look;
        bool native;
        ~RestoreNativeAlerts() { look.setUsingNativeAlertWindows(native); }
    } restore{look, look.isUsingNativeAlertWindows()};
    look.setUsingNativeAlertWindows(false);
    juce::Component window;
    window.setSize(900, 680);
    window.addToDesktop(0);
    window.setVisible(true);
    const auto alert = [] {
        auto* box = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
        return box && box->getName() == juce::String::fromUTF8("MGSTC プロジェクト状態") ? box : nullptr;
    };
    editor.reset(processor->createEditor());
    window.addAndMakeVisible(editor.get());
    require(pumpUntil([&] { return alert() != nullptr; }), "deferred warning appears in the reopened editor");
    window.removeChildComponent(editor.get());
    editor.reset();
    require(pumpUntil([&] { return alert() == nullptr; }), "editor close dismisses its dialog");
    require(processor->pendingStateNotice().has_value(), "unconfirmed warning survives editor close");

    editor.reset(processor->createEditor());
    window.addAndMakeVisible(editor.get());
    require(pumpUntil([&] { return alert() != nullptr; }), "unconfirmed warning reappears");
    alert()->triggerButtonClick("OK");
    require(pumpUntil([&] { return !processor->pendingStateNotice(); }), "OK acknowledges displayed warning");
}

void testBankSaveSelfVerifiesWithoutChangingLiveState() {
    using namespace mgstc::plugin;
    auto host = std::make_unique<MgstcAudioProcessor>();
    const auto saved = host->copyPluginBankState();
    auto bytes = serializePluginState(*saved);
    require(verifySavedPluginState(*saved, bytes), "valid saved Bank verifies against captured author state");
    bytes[20] = 30;
    require(!verifySavedPluginState(*saved, bytes), "valid but different saved Bank must not verify");
    const auto revision = host->editorStateRestoreRevision();
    Access::setBankStateMasterForSaveTest(*host, 101);
    require(stateBytes(*host).isEmpty(), "serialization failure produces no product bytes");
    const auto failed = host->pendingStateNotice();
    require(failed && failed->kind == MgstcAudioProcessor::StateNoticeKind::SaveFailed
        && host->copyPluginBankState()->bank.entries[0] && host->editorStateRestoreRevision() == revision,
        "save failure enqueues a warning and preserves the Bank");
    Access::setBankStateMasterForSaveTest(*host, 100);
    require(!stateBytes(*host).isEmpty() && host->pendingStateNotice()->generation == failed->generation,
        "successful save retains an unread warning");
}

void testHostLayerIdsFollowExplicitEditorHistory() {
    using namespace mgstc::plugin;
    using namespace mgstc::engine;
    auto state = std::make_unique<PluginBankStateDocument>();
    state->bank.playing = 127; // exercise author edits without a live audition
    auto timbre = psgOnlyTimbre();
    auto second = timbre.layers[0];
    second.channel = 1;
    timbre.layers.push_back(second);
    state->bank.entries[0] = BankProgram::fromSound(timbre);
    auto host = std::make_unique<MgstcAudioProcessor>();
    const auto bytes = serializePluginState(*state);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    auto history = host->copyPluginState().sound;
    require(history.editor_layer_ids == std::optional(std::vector<std::uint64_t>{1, 2}),
        "editor receives original layer IDs");
    auto edited = history;
    require(removeCompositeLayer(edited, 0), "delete first layer");
    std::uint8_t capacity{};
    require(host->replaceEditorComposite(edited, true, capacity), "delete editor layer");
    auto saved = host->copyPluginBankState();
    const auto& removed = *saved->bank.entries[0];
    require(removed.layer_ids == std::vector<LayerId>{2}
        && removed.automation[0].kind == AutomationSlotKind::Tombstone
        && removed.automation[1].kind == AutomationSlotKind::Live, "delete keeps second layer's slot");
    require(host->replaceEditorComposite(history, true, capacity), "restore historical identity");
    saved = host->copyPluginBankState();
    const auto& restored = *saved->bank.entries[0];
    require(restored.layer_ids == std::vector<LayerId>{1, 2}
        && restored.automation[0].kind == AutomationSlotKind::Live
        && restored.layer_id_high_water == 2, "restoring history revives the original ID and mapping");
    auto replaced = history;
    replaced.editor_layer_ids.emplace(); // a whole author snapshot imported from elsewhere
    require(host->replaceEditorComposite(replaced, true, capacity), "import identical sound");
    saved = host->copyPluginBankState();
    const auto& imported = *saved->bank.entries[0];
    require(imported.layer_ids == std::vector<LayerId>{3, 4}
        && imported.automation[0].kind == AutomationSlotKind::Tombstone
        && imported.automation[2].kind == AutomationSlotKind::Live
        && imported.layer_id_high_water == 4, "import gets fresh IDs even if author values match");
}

void testInitialEditingUndoReturnsToEmpty() {
    using namespace mgstc::plugin;
    auto bank = std::make_unique<PluginBankStateDocument>();
    bank->bank.editing = 7;
    auto host = std::make_unique<MgstcAudioProcessor>();
    const auto bytes = serializePluginState(*bank);
    host->setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    const auto blank = host->copyPluginState().sound;
    require(blank.editor_empty_program && blank.layers.empty(), "empty editing address starts with no layers");
    std::uint8_t capacity{};
    require(host->replaceEditorComposite(blank, true, capacity)
        && !host->copyPluginBankState()->bank.entries[7], "unchanged draft does not enroll the slot");
    auto added = blank;
    added.layers.push_back(psgOnlyTimbre().layers.front());
    require(host->replaceEditorComposite(added, true, capacity), "first authoring enrolls slot");
    const auto recorded = host->copyPluginState().sound;
    require(!recorded.editor_empty_program && recorded.editor_layer_ids
        && recorded.editor_layer_ids->front() == 1, "history can capture the new layer identity");
    require(host->replaceEditorComposite(blank, true, capacity)
        && !host->copyPluginBankState()->bank.entries[7], "Undo returns the slot to Empty");
    require(host->replaceEditorComposite(recorded, true, capacity)
        && host->copyPluginBankState()->bank.entries[7]->layer_ids == *recorded.editor_layer_ids,
        "Redo uses the original identifier");
    require(host->replaceEditorComposite(blank, true, capacity), "Undo again");
    require(host->replaceEditorComposite(added, true, capacity)
        && host->copyPluginBankState()->bank.entries[7]->layer_ids.front() == 2,
        "a new branch cannot reuse the undone identifier");
}

void testBankContentOperationsKeepFixedAddresses() {
    using namespace mgstc::engine;
    ProgramBank bank;
    bank.playing = 4;
    bank.editing = 8;
    bank.entries[4] = BankProgram::fromSound(psgOnlyTimbre(), 20);
    bank.entries[4]->layer_id_high_water = 20;
    bank.entries[4]->automation[3] = {AutomationSlotKind::Tombstone, 15};

    const auto copy = applyBankOperation(bank, BankOperation::Copy, 4, 8);
    require(copy.changed && !copy.playing_changed && copy.editing_changed,
        "copying from playing address leaves playback alone");
    require(bank.entries[8]->layer_ids == std::vector<LayerId>{1}
        && bank.entries[8]->layer_id_high_water == 1
        && bank.entries[8]->automation[3].kind == AutomationSlotKind::Virgin,
        "copy owns independent identities and does not inherit source tombstones");

    const auto exchange = applyBankOperation(bank, BankOperation::Exchange, 4, 8);
    require(exchange.changed && exchange.playing_changed && exchange.editing_changed
        && bank.playing == 4 && bank.editing == 8
        && bank.entries[8]->layer_id_high_water == 20
        && bank.entries[8]->automation[3].layer == 15, "exchange preserves positions and moves mappings");

    const auto move = applyBankOperation(bank, BankOperation::Move, 4, 127);
    require(move.playing_changed && !move.editing_changed && !bank.entries[4]
        && bank.entries[127] && bank.playing == 4,
        "move away from playing address selects the silent slot at the same address");
    const auto overwrite = applyBankOperation(bank, BankOperation::Overwrite, 0, 4,
        BankProgram::fromSound(CompositeTimbre{}));
    require(overwrite.playing_changed && bank.entries[4] && bank.entries[4]->sound.layers.empty(),
        "overwriting playing address with occupied zero-layer content requires publication");
    const auto clear = applyBankOperation(bank, BankOperation::Clear, 0, 4);
    require(clear.playing_changed && !bank.entries[4]
        && !applyBankOperation(bank, BankOperation::Clear, 0, 4).changed,
        "clear playing address marks Empty; clearing Empty has no effect");
}

void testHostProgramChangeSelectsOnlyPlayingAddress() {
    using namespace mgstc::plugin;
    using namespace mgstc::engine;
    auto state = std::make_unique<PluginBankStateDocument>();
    state->bank.editing = 3;
    state->master_volume_percent = 71;
    state->bank.entries[0] = BankProgram::fromSound(psgOnlyTimbre(), 11);
    state->bank.entries[3] = BankProgram::fromSound(opllOnlyTimbre(), 22);
    state->bank.entries[127] = BankProgram::fromSound(sccOnlyTimbre(), 33);
    state->bank.entries[3]->display_name = "Shared";
    state->bank.entries[127]->display_name = "Shared";
    const auto original = serializePluginState(*state);

    MgstcAudioProcessor processor;
    MgstcAudioProcessor other_instance;
    processor.setStateInformation(original.data(), static_cast<int>(original.size()));
    for (int index = 0; index < 128; ++index) {
        const auto prefix = juce::String("P") + juce::String(index + 1).paddedLeft('0', 3);
        require(processor.getProgramName(index).startsWith(prefix),
            "program list keeps every fixed address in order, including empty entries");
    }
    require(processor.getProgramName(3).contains("Shared")
        && processor.getProgramName(127).contains("Shared")
        && processor.getProgramName(-1).isEmpty() && processor.getProgramName(128).isEmpty(),
        "duplicate display names retain their addresses; invalid indices have no name");

    processor.setCurrentProgram(127);
    processor.setCurrentProgram(-1);
    processor.setCurrentProgram(128);
    waitForCurrentProgram(processor, 127);
    require(other_instance.getCurrentProgram() == 0, "another instance keeps its initial program");
    state->bank.playing = 127;
    const auto selected = serializePluginState(*state);
    require(sameBlock(stateBytes(processor), juce::MemoryBlock(selected.data(), selected.size())),
        "PC saves the new playing address and preserves all authoring, edit selection and master data");
    require(processor.copyPluginState().sound.name == state->bank.entries[3]->sound.name,
        "PC keeps the editor's view on the independently selected program");

    processor.prepareToPlay(48'000.0, 512);
    processEmpty(processor, 512);
    const auto before_note = Access::frame(processor);
    const auto prefix_pcm = captureHostNotePcm(processor, 512);
    require(peakOf(prefix_pcm) == 0 && Access::scheduler(processor).pendingCount() == 1,
        "first note after prepare reserves the selected SCC sound at its own delay");
    processEmpty(processor, 4800);
    // r%6 at 120 BPM = 6/48 of a quarter note, or 3000 engine frames.
    require(Access::logHas(processor, before_note + 3000, 3),
        "selected program starts the SCC track after its authored six-step delay");

    const auto compile_count = Access::stateCompileCount(processor);
    processor.changeProgramName(127, "Renamed");
    require(processor.getProgramName(127).startsWith("P128")
        && processor.getProgramName(127).contains("Renamed")
        && Access::stateCompileCount(processor) == compile_count,
        "renaming changes the display label without recompiling the playing sound");
    const auto renamed = processor.copyPluginBankState();
    require(renamed->bank.entries[127]->sound.name == state->bank.entries[127]->sound.name
        && renamed->bank.entries[3]->display_name == "Shared"
        && renamed->bank.editing == 3 && renamed->bank.playing == 127,
        "display label changes only the addressed program metadata");

    processor.setCurrentProgram(0);
    waitForCurrentProgram(processor, 0);
    processEmpty(processor, 512);
    require(layerOf(Access::plan(processor), TimbreSource::Psg) != nullptr
        && layerOf(Access::plan(processor), TimbreSource::Scc) == nullptr,
        "returning to P001 restores its PSG playback plan");
    require(peakOf(captureHostNotePcm(processor, 512)) > 0.001,
        "P001 plays again without restoring state or opening an editor");
}

void testProgramSwitchPressureAndReleases() {
    for (const int channel : {1, 2}) {
        MgstcAudioProcessor processor;
        auto state = processor.copyPluginBankState();
        state->bank.entries[1] = mgstc::engine::BankProgram::fromSound(sccOnlyTimbre(), 33);
        auto bytes = serializePluginState(*state);
        processor.setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
        processor.prepareToPlay(48000, 256);
        juce::AudioBuffer<float> buffer(2, 256);
        juce::MidiBuffer midi;
        auto send = [&](juce::MidiMessage message) {
            midi.addEvent(message, 0);
            processor.processBlock(buffer, midi);
        };
        send(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)));
        processor.setCurrentProgram(1);
        waitForCurrentProgram(processor, 1);
        send(juce::MidiMessage::noteOn(channel, 60, static_cast<juce::uint8>(100)));
        require(Access::scheduler(processor).pendingCount() == 1, "new attack reserved");
        if (channel == 1) {
            send(juce::MidiMessage::noteOff(1, 60));
            require(Access::scheduler(processor).pendingCount() == 1, "old release preserves new attack");
        }
        send(juce::MidiMessage::noteOff(channel, 60));
        require(Access::scheduler(processor).pendingCount() == 0, "new release cancels new attack");
        for (int index : {2, 3}) {
            processor.setCurrentProgram(index);
            waitForCurrentProgram(processor, index);
        }
        processor.setCurrentProgram(4);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        processEmpty(processor, 256);
        waitForCurrentProgram(processor, 4);
        processEmpty(processor, 256);
        require(Access::appliedProgramIndex(processor) == 4, "consumer progress releases pressure");
    }
}

void testHostProgramChangePreservesClocksAndLatency() {
    struct RateCase { int rate; int block_size; int latency; };
    constexpr std::array rates{
        RateCase{44'100, 137, 7}, RateCase{48'000, 512, 0},
        RateCase{88'200, 251, 15}, RateCase{96'000, 256, 16},
    };
    for (const auto [rate, block_size, latency] : rates) {
        MgstcAudioProcessor processor;
        processor.prepareToPlay(rate, block_size);
        processEmpty(processor, block_size);
        const auto calls = Access::latencyCalls(processor);
        for (const int index : {127, 0}) {
            processor.setCurrentProgram(index);
            waitForCurrentProgram(processor, index);
            const auto host_before = Access::hostFrame(processor);
            const auto engine_before = Access::frame(processor);
            processEmpty(processor, block_size);
            require(Access::hostFrame(processor) == host_before + static_cast<std::uint64_t>(block_size)
                && Access::frame(processor) > engine_before,
                "PC keeps the host and engine clocks running across the block boundary");
            require(processor.getLatencySamples() == latency && Access::latencyCalls(processor) == calls,
                "PC preserves the negotiated host latency without notifying a change");
            require(Access::plan(processor).audible_layers.size() == (index == 0 ? 1U : 0U),
                "each host rate applies its confirmed program at the next block");
        }
    }
}

void testBankOperationsApplyToPlayingProgram() {
    using namespace mgstc::engine;
    using namespace mgstc::plugin;
    constexpr auto playing = 4;
    constexpr auto editing = 8;
    constexpr auto spare = 127;
    auto fixture = std::make_unique<PluginBankStateDocument>();
    fixture->bank.playing = playing;
    fixture->bank.editing = editing;
    fixture->bank.entries[playing] = BankProgram::fromSound(psgOnlyTimbre());
    auto alternate = sccOnlyTimbre();
    alternate.layers.front().start_delay_value = 0;
    fixture->bank.entries[editing] = BankProgram::fromSound(alternate, 22);
    fixture->bank.entries[editing]->display_name = "Alternate";
    fixture->bank.entries[editing]->layer_id_high_water = 20;
    fixture->bank.entries[editing]->automation[3] = {AutomationSlotKind::Tombstone, 15};
    const auto bytes = serializePluginState(*fixture);

    struct PlayHead final : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    };
    for (int transport : {-1, 0, 1}) {
        PlayHead play_head;
        play_head.position.setIsPlaying(transport == 1);
        MgstcAudioProcessor processor;
        if (transport >= 0) processor.setPlayHead(&play_head);
        processor.setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
        processor.prepareToPlay(48'000.0, 512);
        std::int64_t host_position = 0;
        auto render = [&](bool note_on = false) {
            play_head.position.setTimeInSamples(host_position);
            juce::AudioBuffer<float> buffer(2, 512);
            juce::MidiBuffer midi;
            if (note_on)
                midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
            processor.processBlock(buffer, midi);
            host_position += 512;
            return channelPeak(buffer, 0, 512);
        };
        require(render(true) > 0.001, "Bank operation fixture has a sounding voice");
        const auto compiles = Access::stateCompileCount(processor);
        const auto before_invalid = stateBytes(processor);
        require(!processor.applyProgramBankOperation(BankOperation::Move, playing, 128)
            && !processor.applyProgramBankOperation(BankOperation::Overwrite, 0, playing),
            "invalid destination and missing replacement are rejected");
        (void)processor.applyProgramBankOperation(BankOperation::Exchange, playing, playing);
        (void)processor.applyProgramBankOperation(BankOperation::Clear, 0, spare);
        require(sameBlock(before_invalid, stateBytes(processor))
            && Access::stateCompileCount(processor) == compiles && render() > 0.001,
            "invalid and no-op operations preserve all saved data and the sounding voice");
        require(processor.applyProgramBankOperation(BankOperation::Copy, playing, spare)
            && processor.copyPluginBankState()->bank.entries[spare]
            && Access::stateCompileCount(processor) == compiles && render() > 0.001,
            "copying from the playing address changes only its destination");

        require(processor.applyProgramBankOperation(BankOperation::Exchange, editing, playing),
            "exchange the playing and editing contents");
        auto after = processor.copyPluginBankState();
        require(processor.getCurrentProgram() == playing && after->bank.playing == playing
            && after->bank.editing == editing
            && after->bank.entries[playing]->layer_id_high_water == 20
            && after->bank.entries[playing]->automation[3].layer == 15
            && after->bank.entries[playing]->display_name == "Alternate"
            && processor.copyPluginState().sound.name == fixture->bank.entries[playing]->sound.name,
            "exchange preserves the selected addresses and moves author identities and edit content");
        render();
        require(Access::stateCompileCount(processor) == compiles + 1
            && Access::noteOnCount(processor) == 0,
            "exchange recompiles exactly once and discards the old voice at the next block");
        require(render(true) > 0.001
            && layerOf(Access::plan(processor), TimbreSource::Scc) != nullptr,
            "next note plays the exchanged SCC program in every transport state");

        require(processor.applyProgramBankOperation(BankOperation::Move, playing, spare),
            "move the playing program away");
        render();
        require(!processor.copyPluginBankState()->bank.entries[playing]
            && processor.getCurrentProgram() == playing && render(true) == 0,
            "move away leaves the fixed playing address empty and silent");

        require(processor.applyProgramBankOperation(BankOperation::Move, spare, playing)
            && render(true) > 0.001,
            "move into the playing address immediately restores its sound");
        require(processor.applyProgramBankOperation(BankOperation::Copy, editing, playing)
            && render(true) > 0.001
            && layerOf(Access::plan(processor), TimbreSource::Psg) != nullptr,
            "copy into the playing address selects the new PSG contents");

        require(processor.applyProgramBankOperation(BankOperation::Overwrite, 0, playing,
                    BankProgram::fromSound(CompositeTimbre{})),
            "overwrite playing address with an occupied zero-layer program");
        render();
        after = processor.copyPluginBankState();
        require(after->bank.entries[playing] && after->bank.entries[playing]->sound.layers.empty()
            && render(true) == 0, "zero-layer overwrite remains occupied and plays silence");
        require(processor.applyProgramBankOperation(BankOperation::Clear, 0, playing),
            "clear the occupied playing address");
        require(!processor.copyPluginBankState()->bank.entries[playing]
            && processor.getCurrentProgram() == playing && render(true) == 0,
            "clear leaves the selected address empty and silent");
    }
}

void testBankStateFullOccupancyAndAutomationCapacity() {
    using namespace mgstc::plugin;
    using namespace mgstc::engine;
    auto state = std::make_unique<PluginBankStateDocument>();
    state->bank.playing = 127;
    state->bank.editing = 1;
    for (auto& entry : state->bank.entries) entry = BankProgram::fromSound(psgOnlyTimbre());
    const std::array<std::size_t, 4> layer_counts{
        kProbeAutomationSlots - 1, kProbeAutomationSlots, kProbeAutomationSlots + 1, 1024};
    for (std::size_t index = 0; index < layer_counts.size(); ++index) {
        auto sound = psgOnlyTimbre();
        const auto prototype = sound.layers.front();
        sound.layers.resize(layer_counts[index], prototype);
        state->bank.entries[index] = BankProgram::fromSound(std::move(sound));
    }
    auto& tombstones = *state->bank.entries[126];
    tombstones.layer_id_high_water = 2048;
    for (std::size_t index = 1; index < tombstones.automation.size(); ++index)
        tombstones.automation[index] = {AutomationSlotKind::Tombstone, 1000 + index};

    const auto before = std::chrono::steady_clock::now();
    const auto bytes = serializePluginState(*state);
    const auto written = std::chrono::steady_clock::now();
    const auto restored = parsePluginBankState(bytes.data(), bytes.size());
    const auto read = std::chrono::steady_clock::now();
    require(restored.status == PluginStateStatus::Ok && restored.document.bank.playing == 127
        && restored.document.bank.editing == 1
        && std::all_of(restored.document.bank.entries.begin(), restored.document.bank.entries.end(),
            [](const auto& entry) { return entry.has_value(); }),
        "full occupancy preserves all 128 fixed addresses and both selections");
    for (std::size_t index = 0; index < layer_counts.size(); ++index) {
        const auto& entry = *restored.document.bank.entries[index];
        require(entry.sound.layers.size() == layer_counts[index]
            && entry.layer_ids.size() == layer_counts[index]
            && entry.layer_id_high_water == layer_counts[index],
            "automation frame capacity never truncates authored layers");
        const auto live = std::count_if(entry.automation.begin(), entry.automation.end(),
            [](const auto& slot) { return slot.kind == AutomationSlotKind::Live; });
        require(static_cast<std::size_t>(live) == std::min(layer_counts[index], kProbeAutomationSlots),
            "only layers within the provisional frame count receive a mapping");
    }
    require(serializePluginState(restored.document) == bytes, "dense Bank and tombstones have stable bytes");
    const auto milliseconds = [](auto duration) {
        return std::chrono::duration<double, std::milli>(duration).count();
    };
    std::printf("State v3 full 128 entries with 15/16/17/1024 layers: bytes=%zu write_ms=%.3f read_ms=%.3f\n",
        bytes.size(), milliseconds(written - before), milliseconds(read - written));
}

void testPluginProjectRestore() {
    auto composite = documentFrom(compositeTimbre(), 7, {});
    composite.master_volume_percent = 40;
    composite.sound.layers[1].enabled = false;
    requireSoundRoundTrip(composite);

    MgstcAudioProcessor saved;
    require(saved.replacePluginState(composite), "commit E4 composite");
    require(saved.editorMasterVolumePercent() == 40, "processor stores master 40");
    const auto blob = stateBytes(saved);

    MgstcAudioProcessor before_prepare;
    before_prepare.setStateInformation(
        blob.getData(), static_cast<int>(blob.getSize()));
    require(
        before_prepare.editorMasterVolumePercent() == 40,
        "restore before prepareToPlay keeps master volume");
    require(
        soundBytes(before_prepare.copyPluginState().sound)
            == soundBytes(composite.sound),
        "restore before prepareToPlay keeps sound");
    require(
        !before_prepare.copyPluginState().sound.layers[1].enabled,
        "disabled SCC layer round-trips");
    before_prepare.prepareToPlay(48'000.0, 512);
    const auto restored_pcm = captureHostNotePcm(before_prepare);
    require(peakOf(restored_pcm) > 0.001, "editor-less restore is audible");

    MgstcAudioProcessor after_prepare;
    after_prepare.prepareToPlay(48'000.0, 512);
    after_prepare.setStateInformation(
        blob.getData(), static_cast<int>(blob.getSize()));
    require(
        after_prepare.editorMasterVolumePercent() == 40,
        "restore after prepareToPlay keeps master volume");
    processEmpty(after_prepare, 512);
    processEmpty(after_prepare, 512);
    const auto live_pcm = captureHostNotePcm(after_prepare);
    require(peakOf(live_pcm) > 0.001, "restore after prepareToPlay is audible");

    MgstcAudioProcessor reference;
    require(reference.replacePluginState(composite), "reference 40%");
    reference.prepareToPlay(48'000.0, 512);
    const auto reference_pcm = captureHostNotePcm(reference);
    require(
        std::abs(peakOf(restored_pcm) / peakOf(reference_pcm) - 1.0) < 0.05,
        "restored master volume matches a fresh processor");

    MgstcAudioProcessor hydrate;
    hydrate.setStateInformation(
        blob.getData(), static_cast<int>(blob.getSize()));
    const auto compiles = Access::stateCompileCount(hydrate);
    auto* editor = hydrate.createEditor();
    requireWorkingCompositeMatchesProcessor(
        editor,
        hydrate,
        "createEditor after restore hydrates Processor composite");
    require(
        hydrate.copyPluginState().sound.name == composite.sound.name,
        "editor open does not replace restored sound");
    require(
        hydrate.editorMasterVolumePercent() == 40,
        "editor open does not reset restored master volume");
    require(
        Access::stateCompileCount(hydrate) == compiles,
        "editor open after restore does not compile");
    delete editor;

    const auto v1 = asLegacyV1(
        mgstc::plugin::serializePluginState(composite));
    const auto v1_parsed = mgstc::plugin::parsePluginState(
        v1.data(), v1.size());
    require(
        v1_parsed.status == mgstc::plugin::PluginStateStatus::Ok,
        "schema v1 still parses");
    require(
        v1_parsed.document.master_volume_percent == 100,
        "schema v1 restores master volume as 100");
    require(
        soundBytes(v1_parsed.document.sound) == soundBytes(composite.sound),
        "schema v1 keeps the sound payload");

    MgstcAudioProcessor v1_host;
    v1_host.editorSetMasterVolumePercent(25);
    v1_host.setStateInformation(v1.data(), static_cast<int>(v1.size()));
    require(
        v1_host.editorMasterVolumePercent() == 100,
        "v1 project restore applies default master 100");

    const auto* blob_begin =
        static_cast<const std::uint8_t*>(blob.getData());
    auto future = std::vector<std::uint8_t>(
        blob_begin, blob_begin + blob.getSize());
    future[8] = 4;
    requireRejected(saved, future);

    auto impossible = future;
    impossible[8] = 3;
    impossible[20] = 101;
    require(
        saved.editorMasterVolumePercent() == 40, "guard still at 40");
    requireRejected(saved, impossible);
    require(
        saved.editorMasterVolumePercent() == 40,
        "impossible master volume does not partial-apply");

    // Keep all instances alive together without exhausting the Debug test stack.
    auto instance_a_owner = std::make_unique<MgstcAudioProcessor>();
    auto& instance_a = *instance_a_owner;
    auto instance_b_owner = std::make_unique<MgstcAudioProcessor>();
    auto& instance_b = *instance_b_owner;
    auto left = documentFrom(psgOnlyTimbre(), 0, {});
    left.master_volume_percent = 30;
    auto right = documentFrom(opllOnlyTimbre(), 0, {});
    right.master_volume_percent = 70;
    require(instance_a.replacePluginState(left), "instance A E4");
    require(instance_b.replacePluginState(right), "instance B E4");
    const auto a_bytes = stateBytes(instance_a);
    const auto b_bytes = stateBytes(instance_b);
    auto restore_a_owner = std::make_unique<MgstcAudioProcessor>();
    auto& restore_a = *restore_a_owner;
    auto restore_b_owner = std::make_unique<MgstcAudioProcessor>();
    auto& restore_b = *restore_b_owner;
    restore_a.setStateInformation(
        a_bytes.getData(), static_cast<int>(a_bytes.getSize()));
    restore_b.setStateInformation(
        b_bytes.getData(), static_cast<int>(b_bytes.getSize()));
    require(
        restore_a.editorMasterVolumePercent() == 30
            && restore_b.editorMasterVolumePercent() == 70,
        "multi-instance master volumes stay independent");
    require(
        restore_a.copyPluginState().sound.name
            != restore_b.copyPluginState().sound.name,
        "multi-instance composites stay independent");

    MgstcAudioProcessor at_441;
    at_441.setStateInformation(
        blob.getData(), static_cast<int>(blob.getSize()));
    at_441.prepareToPlay(44'100.0, 512);
    require(
        peakOf(captureHostNotePcm(at_441)) > 0.001,
        "44.1 kHz restore is audible");
    require(
        at_441.getLatencySamples() == 7,
        "44.1 kHz restore does not touch latency");
}

// Reproduce Standalone's ordering: the composite posts target B, window
// activation refreshes the old editor A, then requestLibraryEntry loads B.
// Plugin uses the same satellite components, with no SQLite fallback available.
void testOwnedEditorPendingTargetKeepsSnapshot() {
    using Access = mgstc::app::SatelliteEditorParityTestAccess;
    using mgstc::engine::SavedTimbreReference;
    using mgstc::engine::TimbreSource;
    MgstcAudioProcessor processor;
    MgstcLookAndFeel screenshotLookAndFeel;
    processor.prepareToPlay(48'000.0, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    const auto open = [](const juce::String&, std::optional<std::uint64_t>) {};
    mgstc::app::SccEditorComponent scc(context, link, open, [] {},
        [](mgstc::engine::SccWaveform, std::uint8_t) {},
        [](juce::Component*) {}, true, [] {});
    mgstc::app::OpllEditorComponent opll(context, link, open, [] {},
        [](juce::Component*) {}, true, [] {});
    mgstc::app::SccEditorComponent standalone_scc(context, link, open, [] {},
        [](mgstc::engine::SccWaveform, std::uint8_t) {},
        [](juce::Component*) {}, false, [] {});
    mgstc::app::OpllEditorComponent standalone_opll(context, link, open, [] {},
        [](juce::Component*) {}, false, [] {});
    require(!Access::envelopeScopeControlsVisible(Access::keyboard(standalone_scc))
        && !Access::envelopeScopeControlsVisible(Access::keyboard(standalone_opll)),
        "standalone SCC and OPLL editing windows hide the composite-scope controls");
    std::size_t synced = 0;
    link.owned_audition = {
        [&] {
            require(link.owned_published.has_value(), "owned sync has snapshot");
            require(mgstc::engine::replaceOwnedTimbreSnapshot(
                timbre, *link.owned_published), "owned snapshot remains in composite");
            ++synced;
        }, [] {}, [](std::uint8_t) {}, [](std::uint8_t) {}, [] {}};
    const auto exercise = [&](auto& editor, TimbreSource source,
                              std::size_t layer_index) {
        SavedTimbreReference a;
        a.library_id = 0xff00000000000000ULL + layer_index * 2;
        a.revision = 7;
        a.name = source == TimbreSource::Scc ? "SCC A" : "OPLL A";
        a.source = source;
        a.number_mode = mgstc::engine::TimbreNumberMode::Manual;
        a.manual_number = 23;
        a.opll_registers = {0x71, 0x61, 0x1e, 0x17, 0xd0, 0x78, 0, 0x17};
        for (std::size_t i = 0; i < a.scc_waveform.size(); ++i)
            a.scc_waveform[i] = static_cast<std::uint8_t>(i * 3 + 1);
        auto b = a;
        ++b.library_id;
        b.revision = 11;
        b.name = source == TimbreSource::Scc ? "SCC B" : "OPLL B";
        b.manual_number = 24;
        b.opll_registers[3] ^= 0x04;
        b.scc_waveform[3] ^= 0x7f;
        timbre.layers[layer_index].base_opll_rom.reset();
        timbre.layers[layer_index].base_timbre = a;
        timbre.embedded_timbres.push_back(b);
        link.owned_target = a;
        editor.requestLibraryEntry(a.library_id);
        Access::editOwned(editor);
        require(link.owned_published.has_value(), "edit publishes owned A");
        const auto edited_a = *link.owned_published;
        require(edited_a.name != a.name
            && edited_a.library_id == a.library_id
            && edited_a.number_mode == a.number_mode
            && edited_a.manual_number == a.manual_number
            && edited_a.revision == a.revision,
            "editing preserves A assignment metadata");
        require(a.name == (source == TimbreSource::Scc ? "SCC A" : "OPLL A")
            && a.opll_registers[3] == 0x17 && a.scc_waveform[3] == 10,
            "owned editing preserves original source A");
        link.owned_target = b;
        const auto before_refresh = synced;
        Access::activationRefresh(editor);
        require(synced > before_refresh, "activation refresh publishes current owned tone");
        require(link.owned_target == b,
            "activation of A preserves pending embedded B request");
        require(link.owned_published == edited_a,
            "activation keeps A payload and assignment metadata");
        editor.requestLibraryEntry(b.library_id);
        require(Access::ownedSnapshot(editor) == b,
            "same-channel switch loads embedded B without library fallback");
        require(*mgstc::engine::findEmbeddedTimbreSnapshot(timbre, b.library_id) == b,
            "switch preserves original B payload and assignment");
        link.owned_target = edited_a;
        Access::activationRefresh(editor);
        require(link.owned_target == edited_a,
            "activation of B preserves pending edited A request");
        editor.requestLibraryEntry(a.library_id);
        require(Access::ownedSnapshot(editor) == edited_a,
            "A to B to A retains edited waveform or patch and name");
        require(*mgstc::engine::findEmbeddedTimbreSnapshot(timbre, b.library_id) == b,
            "reopening A leaves B unchanged");
    };
    exercise(scc, TimbreSource::Scc, 1);
    exercise(opll, TimbreSource::Opll, 2);
    link.owned_audition = {};
    require(Access::envelopeScopeControlsVisible(Access::keyboard(scc))
        && Access::envelopeScopeControlsVisible(Access::keyboard(opll)),
        "composite-owned SCC and OPLL editor windows expose the audition-scope toggle");
    require(Access::wholeComposite(Access::keyboard(scc))
        && Access::wholeComposite(Access::keyboard(opll)),
        "audition scope defaults to the whole composite in both editors");
    require(Access::scopeUsesSegmentStyle(Access::keyboard(scc))
        && Access::scopeUsesSegmentStyle(Access::keyboard(opll)),
        "SCC/OPLL audition toggles reuse the reference segment design even in a default host theme");
    for (const int percent : {75, 100, 125}) {
        const int previousScale = UiScale::active_percent;
        UiScale::setActivePercent(percent);
        for (auto* editor : {static_cast<juce::Component*>(&scc), static_cast<juce::Component*>(&opll)}) {
            editor->setSize(UiScale::sx(UiLayout::editorWindowW), UiScale::sx(UiLayout::editorWindowH));
            editor->resized();
        }
        for (auto* keyboard : {&Access::keyboard(scc), &Access::keyboard(opll)}) {
            const auto single = Access::envelopeSingleBounds(*keyboard);
            const auto whole = Access::envelopeWholeBounds(*keyboard);
            const auto poly = Access::polyModeBounds(*keyboard);
            require(single.getHeight() == poly.getHeight() && whole.getHeight() == poly.getHeight()
                && single.getRight() <= whole.getX() && whole.getRight() <= poly.getX()
                && keyboard->getLocalBounds().contains(single) && keyboard->getLocalBounds().contains(whole),
                "scope toggle sits to the left of Poly/Mono at the same height and fits all three scales");
        }
        if (const auto* screenshots = std::getenv("MGSTC_PATCHSLIDE_SCREENSHOTS")) {
            const juce::File directory(juce::String::fromUTF8(screenshots));
            require(Access::saveKeyboardRow(Access::keyboard(scc), screenshotLookAndFeel, directory.getChildFile(
                    "patchslide-envelope-scc-" + juce::String(percent) + ".png"))
                && Access::saveKeyboardRow(Access::keyboard(opll), screenshotLookAndFeel, directory.getChildFile(
                    "patchslide-envelope-opll-" + juce::String(percent) + ".png")),
                "SCC/OPLL composite-scope keyboard row images render at every UI scale");
        }
        UiScale::setActivePercent(previousScale);
    }
    Access::clickEnvelopeScope(Access::keyboard(scc), false);
    require(!Access::wholeComposite(Access::keyboard(scc)), "Mono selection reaches the owned-editor callback state");
    Access::clickEnvelopeScope(Access::keyboard(scc), true);
    require(Access::wholeComposite(Access::keyboard(scc)), "Poly/whole-composite selection restores the default scope");
}

void testEditorParityCorrections() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    MgstcAudioProcessor other;
    auto original = mgstc::engine::defaultCompositeTimbre();
    require(processor.replacePluginState(documentFrom(original, 0, {})), "parity seed");
    original.layers.at(2).base_opll_rom = 2;
    require(sameAuthoringSound(processor.copyPluginState().sound, original),
        "parity seed completes only the missing OPLL base before conversion");
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent component(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {}, [](std::uint8_t) {},
        [](juce::Component*) {}, [] {}, original);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto bytes = stateBytes(processor);
    EditorAccess::immediate(component, false);
    EditorAccess::note(component, 73);
    for (int i = 0; i < 60; ++i) EditorAccess::pollOwned(component);
    require(!EditorAccess::immediate(component) && EditorAccess::note(component) == 73,
        "timer retains plugin immediate OFF and last audition note");
    require(sameBlock(bytes, stateBytes(processor)), "UI audition preferences do not change sound state");
    require(other.editorAuditionPreferences().composite_immediate
        && other.editorAuditionPreferences().last_note == 60, "audition preferences are per instance");
    {
        mgstc::plugin::PluginEditorContext reopened(processor);
        require(!reopened.auditionPreferences().composite_immediate
            && reopened.auditionPreferences().last_note == 73, "editor reopen retains audition preferences");
    }
    const auto history = EditorAccess::historySize(component);
    const auto scc = EditorAccess::sound(component).layers[1];
    auto patch = mgstc::engine::decodeOpllPatch(std::array<std::uint8_t, 8>{0x71,0x61,0x1e,0x17,0xd0,0x78,0,0x17});
    require(component.applyOpllConversionCandidate(patch), "conversion candidate applies");
    require(processor.copyPluginState().sound == EditorAccess::sound(component),
        "conversion candidate reflects into processor sound authority");
    require(EditorAccess::sound(component).layers[1] == scc, "SCC candidate source is preserved");
    require(EditorAccess::sound(component).layers[2].base_timbre->opll_registers
        == mgstc::engine::encodeOpllPatch(patch), "OPLL destination gets converted bytes");
    require(EditorAccess::historySize(component) == history + 1, "conversion is one undo transaction");
    EditorAccess::undo(component);
    require(sameAuthoringSound(EditorAccess::sound(component), original), "conversion undo restores original");
    auto no_opll = sccOnlyTimbre();
    no_opll.layers[0].envelope_number = 2;
    component.restoreHostState(no_opll);
    require(component.applyOpllConversionCandidate(patch), "conversion adds missing OPLL destination");
    require(processor.copyPluginState().sound == EditorAccess::sound(component),
        "added OPLL conversion reflects into processor sound authority");
    require(EditorAccess::sound(component).layers.size() == no_opll.layers.size() + 1
        && EditorAccess::sound(component).layers[0] == no_opll.layers[0], "add preserves SCC channel");
    require(EditorAccess::sound(component).layers.back().envelope_number != 2,
        "added OPLL channel uses a free envelope number");
    require(EditorAccess::historySize(component) == 2, "add and candidate replacement are one undo transaction");
    EditorAccess::undo(component);
    require(sameAuthoringSound(EditorAccess::sound(component), no_opll), "one undo removes added OPLL channel");
    {
        const auto open = [](const juce::String&, std::optional<std::uint64_t>) {};
        mgstc::app::SccEditorComponent scc_editor(context, link, open, [] {},
            [](mgstc::engine::SccWaveform, std::uint8_t) {}, [](juce::Component*) {}, true, [] {});
        mgstc::app::SatelliteEditorParityTestAccess::checkNumeric(scc_editor);
        mgstc::app::SatelliteEditorParityTestAccess::checkSccWav(scc_editor);
        mgstc::app::OpllEditorComponent opll_editor(context, link, open, [] {},
            [](juce::Component*) {}, true, [] {});
        require(mgstc::app::SatelliteEditorParityTestAccess::check(scc_editor, opll_editor),
            "owned SCC and OPLL timers retain immediate OFF and shared instance note");
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    auto restored = original;
    restored.name = "Host restore while editor open";
    restored.layers[1].enabled = false;
    const auto compiles = Access::stateCompileCount(processor);
    MgstcAudioProcessor source;
    require(source.replacePluginState(documentFrom(restored, 0, {})), "restore source");
    const auto blob = stateBytes(source);
    processor.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
    requireWorkingCompositeMatchesProcessor(editor.get(), processor, "host restore hydrates existing editor");
    require(Access::stateCompileCount(processor) == compiles + 1,
        "host hydration does not compile or resubmit old sound");
    const auto revision = processor.editorStateRestoreRevision();
    processor.setStateInformation("invalid", 7);
    require(processor.editorStateRestoreRevision() == revision, "invalid state does not notify UI");
    requireWorkingCompositeMatchesProcessor(editor.get(), processor, "invalid state leaves UI intact");
    const auto old_revision = processor.editorStateRestoreRevision();
    context.acknowledgeStateRestore(old_revision);
    restored.name = "Background host restore";
    require(source.replacePluginState(documentFrom(restored, 0, {})), "background restore source");
    const auto background_blob = stateBytes(source);
    std::thread restore_thread([&] {
        processor.setStateInformation(background_blob.getData(), static_cast<int>(background_blob.getSize()));
    });
    restore_thread.join();
    std::uint8_t capacity{};
    const auto background_compiles = Access::stateCompileCount(processor);
    require(!processor.replaceEditorComposite(original, true, capacity, old_revision),
        "old UI document cannot overwrite background host restore before dispatch");
    require(!processor.previewEditorComposite(original, true, capacity, old_revision),
        "old temporary preview cannot overwrite restored runtime");
    require(!context.audition().noteOn(9, 73)
        && !context.audition().noteOff(9),
        "old UI notes and cleanup cannot affect restored host runtime");
    context.acknowledgeStateRestore(processor.editorStateRestoreRevision());
    require(context.audition().noteOn(9, 73)
        && context.audition().noteOff(9),
        "hydrated editor can audition the restored runtime");
    require(Access::stateCompileCount(processor) == background_compiles,
        "stale editor submissions reject before compiling");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    requireWorkingCompositeMatchesProcessor(editor.get(), processor, "background restore hydrates on message thread");
    for (auto* child : editor->getChildren()) {
        if (auto* composite = dynamic_cast<mgstc::app::CompositeEditorComponent*>(child))
        {
            require(EditorAccess::historySize(*composite) == 1,
                "host restore resets old undo history");
            EditorAccess::editName(*composite, "New edit after restore");
            Access::notifyStateRestored(processor);
            require(EditorAccess::sound(*composite).name == "New edit after restore",
                "late duplicate restore notification preserves subsequent edit");
        }
    }
}

void testPluginEditor() {
    MgstcAudioProcessor processor;
    const auto before = stateBytes(processor);
    const auto compiles = Access::stateCompileCount(processor);
    const auto latency = processor.getLatencySamples();
    require(!processor.producesMidi(), "plugin does not produce MIDI");

    auto* editor = processor.createEditor();
    require(editor != nullptr, "createEditor");
    requireWorkingCompositeMatchesProcessor(
        editor,
        processor,
        "first open hydrates processor composite into editor working state");
    require(
        processor.copyPluginState().sound.layers.size() == 1
            && processor.copyPluginState().sound.layers[0].source
                == mgstc::engine::TimbreSource::Psg,
        "first open shows PSG x1, matching DAW MIDI");
    require(
        Access::stateCompileCount(processor) == compiles,
        "opening the editor does not compile");
    require(sameBlock(before, stateBytes(processor)), "opening the editor keeps state");
    require(
        processor.getLatencySamples() == latency,
        "opening the editor keeps latency");
    require(
        Access::blockedBackendCalls(processor) == 0,
        "opening the editor does not enumerate devices");
    require(
        Access::scopeEnabled(processor),
        "composite playback scope runs while editor is open");

    juce::Button* library_toggle = nullptr;
    juce::Button* count_tab = nullptr;
    juce::Button* audition_footer = nullptr;
    juce::Button* stop_footer = nullptr;
    juce::Button* focus_button = nullptr;
    juce::Button* compact_button = nullptr;
    juce::Button* file_menu = nullptr;
    std::array<juce::Button*, 4> source_buttons{};
    bool layer_library_present = false;
    bool graph_entry_enabled = false;
    juce::Button* graph_entry = nullptr;
    mgstc::app::SoundOutputSwitch* output_switch = nullptr;
    bool library_enabled = false;
    juce::Button* library_manage = nullptr;
    int editor_navigation_buttons{}, visible_editor_navigation_buttons{};
    int emu_buttons{}, hardware_buttons{};
    const auto walk = [&](auto&& self, juce::Component* component) -> void {
        if (auto* control = dynamic_cast<mgstc::app::SoundOutputSwitch*>(component))
            output_switch = control;
        if (auto* button = dynamic_cast<juce::Button*>(component)) {
            const auto text = button->getButtonText();
            if (dynamic_cast<mgstc::app::EditorNavigationButton*>(button)) {
                ++editor_navigation_buttons;
                if (button->isVisible()) ++visible_editor_navigation_buttons;
            }
            if (text == juce::String::fromUTF8("保存 / ライブラリ")) library_toggle = button;
            if (text == juce::String::fromUTF8("カウント編集")) count_tab = button;
            if (text == juce::String::fromUTF8("試聴 1秒")) audition_footer = button;
            if (text == juce::String::fromUTF8("全停止")) stop_footer = button;
            if (text == juce::String::fromUTF8("編集に集中")) focus_button = button;
            if (text == juce::String::fromUTF8("概要を縮小")) compact_button = button;
            if (text == juce::String::fromUTF8("ファイル")) file_menu = button;
            const auto tip = button->getTooltip();
            if (tip == juce::String::fromUTF8("MGSCソースを開く")) source_buttons[0] = button;
            if (tip == juce::String::fromUTF8("MGSCソースを書き出す")) source_buttons[1] = button;
            if (tip == juce::String::fromUTF8("貼り付け (Ctrl+V)")) source_buttons[2] = button;
            if (tip == juce::String::fromUTF8("コピー (Ctrl+C)")) source_buttons[3] = button;
            if (text == juce::String::fromUTF8("エミュ") && button->isVisible()) ++emu_buttons;
            if (text == juce::String::fromUTF8("実機") && button->isVisible()) ++hardware_buttons;
            if (button->getTooltip()
                == juce::String::fromUTF8("共通スペクトログラムウィンドウを開きます")) {
                require(text == juce::String::fromUTF8("グラフ")
                        && button->isEnabled() && button->isVisible()
                        && button->onClick,
                    "shared graph entry is available and connected");
                graph_entry_enabled = true;
                graph_entry = button;
            }
            if (text == juce::String::fromUTF8("ライブラリ管理")) {
                require(button->isEnabled(), "shared tone library manager is available");
                library_manage = button;
                library_enabled = true;
            }
        }
        if (auto* label = dynamic_cast<juce::Label*>(component))
            if (label->getText() == juce::String::fromUTF8("レイヤー用単音色")) layer_library_present = true;
        for (int index = 0; index < component->getNumChildComponents(); ++index) {
            self(self, component->getChildComponent(index));
        }
    };
    walk(walk, editor);
    require(graph_entry_enabled, "shared graph entry is present");
    require(graph_entry && output_switch
            && graph_entry->getRight() + UiLayout::controlGap == output_switch->getX(),
        "graph entry is adjacent to the output switch in plugin chrome");
    require(editor_navigation_buttons == 2 && visible_editor_navigation_buttons == 0,
        "VST3 preserves its specified hidden independent-workbench navigation");
    graph_entry->onClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    juce::TopLevelWindow* graph_window = nullptr;
    for (int index = 0; index < juce::TopLevelWindow::getNumTopLevelWindows(); ++index) {
        auto* window = juce::TopLevelWindow::getTopLevelWindow(index);
        if (window != nullptr
            && window->getName()
                == juce::String::fromUTF8("MGS Tone Craft - スペクトログラム")) {
            graph_window = window;
            break;
        }
    }
    require(graph_window != nullptr && graph_window->isVisible(),
        "graph entry opens the shared spectrum and spectrogram window");
    const auto find_graph_button = [](auto&& self, juce::Component& root,
                                      const juce::String& text) -> juce::Button* {
        if (auto* button = dynamic_cast<juce::Button*>(&root);
            button != nullptr && button->getButtonText() == text) return button;
        for (auto* child : root.getChildren())
            if (auto* found = self(self, *child, text)) return found;
        return nullptr;
    };
    require(find_graph_button(find_graph_button, *graph_window,
                juce::String::fromUTF8("スペクトラム")) != nullptr
            && find_graph_button(find_graph_button, *graph_window,
                juce::String::fromUTF8("スペクトログラム")) != nullptr,
        "shared graph window exposes both spectrum display modes");
    require(library_enabled, "library button is present");
    require(emu_buttons == 1 && hardware_buttons == 1,
        "composite view has one visible shared emulator/hardware switch");
    require(library_toggle && count_tab && focus_button, "main workspace navigation is present");
    const auto captures = juce::File::getCurrentWorkingDirectory().getChildFile("composite-ui-captures");
    require(captures.createDirectory().wasOk(), "create workspace snapshot directory");
    const auto capture = [&](const char* name) {
        auto stream = captures.getChildFile(name).createOutputStream();
        require(stream != nullptr, "open workspace snapshot");
        require(stream->setPosition(0) && stream->truncate().wasOk(), "truncate workspace snapshot");
        juce::PNGImageFormat format;
        require(format.writeImageToStream(editor->createComponentSnapshot(editor->getLocalBounds()), *stream),
            "render shared main screen");
    };
    capture("main-editor.png");
    require(compact_button && !file_menu && !layer_library_present,
        "density control remains; obsolete file menu and layer library panel are removed");
    for (std::size_t index = 0; index < source_buttons.size(); ++index) {
        auto* button = source_buttons[index];
        if (button) std::cout << "source toolbar " << index << " bounds="
            << button->getBounds().toString() << " visible=" << button->isVisible()
            << " enabled=" << button->isEnabled() << "\n";
        require(button && button->isVisible() && button->isEnabled() && button->onClick
                && dynamic_cast<juce::DrawableButton*>(button)
                && button->getWidth() == UiLayout::iconButton && button->getHeight() == UiLayout::toolbarH,
            "MGSC and clipboard toolbar uses the shared enabled icon controls");
        if (index > 0)
            require(button->getX() == source_buttons[index - 1]->getRight() + UiLayout::controlGap
                && button->getY() == source_buttons[0]->getY(), "source toolbar order matches single-tone editors");
    }
    compact_button->setToggleState(true, juce::dontSendNotification);
    compact_button->onClick();
    capture("main-compact.png");
    compact_button->setToggleState(false, juce::dontSendNotification);
    compact_button->onClick();
    library_toggle->setToggleState(true, juce::dontSendNotification);
    library_toggle->onClick();
    require(library_manage && library_manage->isVisible(),
        "library manager becomes visible when the library panel opens");
    for (auto* button : {audition_footer, stop_footer}) {
        require(button != nullptr, "composite audition footer control exists");
        require(button->getX() >= UiLayout::panelPad * 2, "audition footer keeps a margin from the left panel edge");
        auto* parent = button->getParentComponent();
        auto* hit = parent->getComponentAt(button->getBounds().getCentre());
        require(hit == button || button->isParentOf(hit), "extended inspector must not cover footer controls");
    }
    capture("main-library.png");
    library_toggle->setToggleState(false, juce::dontSendNotification);
    library_toggle->onClick();
    count_tab->onClick();
    focus_button->setToggleState(true, juce::dontSendNotification);
    focus_button->onClick();
    capture("main-focus.png");
    require(sameBlock(before, stateBytes(processor)), "workspace navigation keeps processor state");
    requireWorkingCompositeMatchesProcessor(editor, processor, "workspace navigation keeps editor sound");
    require(Access::stateCompileCount(processor) == compiles, "workspace navigation does not compile");
    require(Access::blockedBackendCalls(processor) == 0, "workspace navigation does not access backend");
    delete editor;
    require(sameBlock(before, stateBytes(processor)), "closing the editor keeps state");
    require(
        Access::stateCompileCount(processor) == compiles,
        "closing the editor does not recompile");
    require(
        !Access::scopeEnabled(processor),
        "composite playback scope stops when editor closes");
    require(
        Access::blockedBackendCalls(processor) == 0,
        "closing the editor does not enumerate devices");

    MgstcAudioProcessor other;
    const auto other_before = stateBytes(other);
    {
        PluginEditorContext context(processor);
        auto timbre = processor.copyPluginState().sound;
        timbre.name = "instance-a";
        mgstc::app::CompositeAuditionRequest request;
        request.timbre = &timbre;
        request.polyphonic = true;
        const auto applied = context.audition().submitComposite(request);
        require(applied.ok, "composite edit reaches this instance");
        require(
            processor.copyPluginState().sound.name == "instance-a",
            "edited name is stored on this instance");
        require(
            sameBlock(other_before, stateBytes(other)),
            "another instance is unchanged");
        require(
            context.snapshot().capabilities.spectrum_analyzer
                && context.snapshot().capabilities.tone_library
                && context.snapshot().capabilities.waveform_scope
                && context.snapshot().capabilities.composite_playback_waveform
                && context.snapshot().capabilities.independent_scc_opll_workbench
                    == false
                && context.snapshot().capabilities.on_screen_keyboard,
            "shared plugin features are enabled while independent workbenches stay hidden");
        require(
            context.output().availableAsioDrivers().empty(),
            "plugin does not list ASIO drivers");
    }
    require(
        Access::blockedBackendCalls(processor) == 1,
        "ASIO enumeration is the rejected backend call");

    const auto edited = stateBytes(processor);
    editor = processor.createEditor();
    requireWorkingCompositeMatchesProcessor(
        editor,
        processor,
        "reopen hydrates the committed composite, not an empty default");
    require(sameBlock(edited, stateBytes(processor)), "reopen does not revert the edit");
    delete editor;

    processor.prepareToPlay(48'000.0, 512);
    const auto daw_notes = Access::noteOnCount(processor);
    {
        PluginEditorContext context(processor);
        require(context.audition().noteOn(0, 60), "editor keyboard note");
        double peak = 0.0;
        for (int block = 0; block < 8 && peak <= 0.001; ++block) {
            juce::AudioBuffer<float> buffer(2, 512);
            juce::MidiBuffer midi;
            processor.processBlock(buffer, midi);
            require(midi.isEmpty(), "editor keyboard does not write host MIDI");
            peak = std::max(peak, channelPeak(buffer, 0, 512));
        }
        require(peak > 0.001, "editor keyboard is audible");
        require(
            Access::noteOnCount(processor) == daw_notes,
            "editor keyboard does not use the DAW note path");
    }

    MgstcAudioProcessor headless;
    headless.prepareToPlay(48'000.0, 512);
    juce::AudioBuffer<float> heard(2, 512);
    juce::MidiBuffer host_midi;
    host_midi.addEvent(
        juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)),
        0);
    headless.processBlock(heard, host_midi);
    double headless_peak = channelPeak(heard, 0, 512);
    if (headless_peak <= 0.001) {
        juce::AudioBuffer<float> more(2, 2048);
        juce::MidiBuffer empty;
        headless.processBlock(more, empty);
        headless_peak = channelPeak(more, 0, 2048);
    }
    require(headless_peak > 0.001, "audio works with no editor");
}

void testCompositePlaybackWaveform() {
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 2048);
    require(
        !Access::scopeEnabled(processor),
        "composite playback scope is off without an editor");
    mgstc::engine::OpllScopeFrame frame{};
    require(
        !processor.editorPollCompositeScope(frame),
        "no composite waveform frames without an editor");

    auto* editor = processor.createEditor();
    require(editor != nullptr, "waveform test createEditor");
    require(
        Access::scopeEnabled(processor),
        "composite playback scope is on while the editor is open");

    bool saw_wave = false;
    for (int block = 0; block < 8 && !saw_wave; ++block) {
        juce::AudioBuffer<float> buffer(2, 2048);
        juce::MidiBuffer midi;
        if (block == 0) {
            midi.addEvent(
                juce::MidiMessage::noteOn(
                    1, 60, static_cast<juce::uint8>(100)),
                0);
        }
        processor.processBlock(buffer, midi);
        while (processor.editorPollCompositeScope(frame)) {
            for (const float sample : frame.mixed_samples) {
                if (std::fabs(sample) > 1.0e-4F) {
                    saw_wave = true;
                    break;
                }
            }
            if (saw_wave) {
                break;
            }
            for (const float sample : frame.psg_samples) {
                if (std::fabs(sample) > 1.0e-4F) {
                    saw_wave = true;
                    break;
                }
            }
        }
    }
    require(saw_wave, "composite editor receives instance PCM frames");
    delete editor;
    require(
        !Access::scopeEnabled(processor),
        "composite playback scope stops when the editor closes");
    require(
        !processor.editorPollCompositeScope(frame),
        "no composite waveform frames after the editor closes");
}

void testScopeFrameDistributorReaders() {
    mgstc::app::ScopeFrameDistributor distributor;
    std::uint64_t first_cursor{}, second_cursor{}, latest_cursor{};
    int pending = 3;
    std::uint64_t sequence{};
    auto drain = [&](mgstc::engine::OpllScopeFrame& frame) {
        if (pending == 0) return false;
        --pending;
        frame.sequence = ++sequence;
        frame.mixed_samples[0] = static_cast<float>(sequence);
        return true;
    };
    mgstc::engine::OpllScopeFrame first{}, second{}, latest{};
    require(distributor.poll(first, first_cursor, drain) && first.sequence == 1,
        "first waveform view gets full frame history");
    require(distributor.pollLatest(latest, latest_cursor, drain) && latest.sequence == 3,
        "OPLL scope gets the latest frame independently");
    require(distributor.poll(second, second_cursor, drain) && second.sequence == 1,
        "second history view does not steal first view frames");
    require(!distributor.pollLatest(latest, latest_cursor, drain),
        "latest scope does not append the same captured frame twice");
    require(distributor.poll(first, first_cursor, drain) && first.sequence == 2,
        "latest scope does not consume composite waveform history");
    distributor.clear();
    require(!distributor.poll(first, first_cursor, drain),
        "released capture cannot replay stale history");
    pending = 1;
    require(distributor.poll(first, first_cursor, drain) && first.sequence == 4,
        "reopened capture starts at fresh history");
    // A producer that remains busy cannot trap the message thread in receive.
    int calls{};
    auto busy = [&](mgstc::engine::OpllScopeFrame& frame) {
        frame.sequence = static_cast<std::uint64_t>(++calls);
        return true;
    };
    require(distributor.pollLatest(latest, latest_cursor, busy)
            && calls == static_cast<int>(mgstc::app::ScopeFrameDistributor::kMaxDrainFrames),
        "scope distribution drains at most one bounded queue per poll");
}

void testOpllScopeRequiresContinuousLowNoteHistory() {
    mgstc::app::OpllScopeComponent scope;
    scope.setSynchronized(true);
    auto frame = std::make_unique<mgstc::engine::OpllScopeFrame>();
    frame->program_generation = 1;
    for (std::size_t sample = 0; sample < frame->kSampleCount; ++sample)
        frame->samples[sample] = std::sin(static_cast<float>(sample) * 0.02F);
    for (std::uint64_t sequence = 1; sequence <= 4; ++sequence) {
        frame->sequence = sequence;
        frame->sample_end = sequence * frame->kSampleCount;
        scope.appendFrame(*frame, 24);
    }
    require(scope.synchronizedDisplayAvailable(), "continuous low-note frames provide a two-cycle window");
    frame->sequence = 6;
    frame->sample_end = 6 * frame->kSampleCount;
    scope.appendFrame(*frame, 24);
    require(!scope.synchronizedDisplayAvailable(), "a skipped frame starts fresh low-note history");
    for (std::uint64_t sequence = 7; sequence <= 9; ++sequence) {
        frame->sequence = sequence;
        frame->sample_end = sequence * frame->kSampleCount;
        scope.appendFrame(*frame, 24);
    }
    require(scope.synchronizedDisplayAvailable(), "contiguous history recovers after a display gap");
    frame->sequence = 10;
    frame->sample_end = 10 * frame->kSampleCount;
    ++frame->program_generation;
    scope.appendFrame(*frame, 24);
    require(!scope.synchronizedDisplayAvailable(), "a new program cannot inherit the old synchronized window");
    for (std::uint64_t sequence = 11; sequence <= 13; ++sequence) {
        frame->sequence = sequence;
        frame->sample_end = sequence * frame->kSampleCount;
        scope.appendFrame(*frame, 24);
    }
    require(scope.synchronizedDisplayAvailable(), "low-note window recovers within the new program");
    frame->sequence = 14;
    frame->sample_end = 14 * frame->kSampleCount + 1;
    scope.appendFrame(*frame, 24);
    require(!scope.synchronizedDisplayAvailable(), "discarded partial frames cannot masquerade as continuous samples");
    scope.setSynchronized(false);
    scope.appendFrame(*frame, 24);
    ++frame->sequence;
    frame->sample_end += frame->kSampleCount;
    scope.appendFrame(*frame, 24, false);
    require(scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes() - 4.0),
        "OPLL scope did not render its pending frame before measuring overload");
    ++frame->sequence;
    frame->sample_end += frame->kSampleCount;
    scope.appendFrame(*frame, 24, false);
    require(!scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes()),
        "OPLL scope did not skip waveform generation after overload");
    require(scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes()),
        "OPLL scope lost the final pending frame when no new PCM arrived");
    scope.appendFrame(*frame, 25, false);
    require(scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes()),
        "OPLL note change waited behind a skipped scope update");
    ++frame->sequence;
    frame->sample_end += frame->kSampleCount;
    scope.appendFrame(*frame, 25, false);
    bool rendered = false;
    for (int tick = 0; tick < 4 && !rendered; ++tick)
        rendered = scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes() - 4.0);
    require(rendered, "OPLL cadence never consumed its pending frame");
    frame->sequence += 2;
    frame->sample_end += 2 * frame->kSampleCount;
    scope.appendFrame(*frame, 25, false);
    require(!scope.refreshDisplayIfDue(juce::Time::getMillisecondCounterHiRes()),
        "OPLL frame loss bypassed overloaded cadence without a new note");
}

void testOpllLowNoteHistoryWithLargeHostCallbacks() {
    MgstcAudioProcessor processor;
    auto sound = mgstc::engine::defaultCompositeTimbre();
    sound.layers = {sound.layers.back()};
    mgstc::engine::seedDefaultLayerTimbre(sound.layers.front());
    require(processor.replacePluginState(documentFrom(sound, 0, {})), "seed low-note OPLL history fixture");
    processor.prepareToPlay(48'000.0, 2048);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::OpllScopeComponent scope;
    scope.setSynchronized(true);
    auto frame = std::make_unique<mgstc::engine::OpllScopeFrame>();
    std::uint64_t end = 0;
    unsigned received = 0;
    for (int block = 0; block < 2; ++block) {
        juce::AudioBuffer<float> audio(2, 2048);
        juce::MidiBuffer midi;
        if (block == 0) midi.addEvent(juce::MidiMessage::noteOn(1, 24, static_cast<juce::uint8>(100)), 0);
        processor.processBlock(audio, midi);
        while (context.pollOpllScopeHistory(*frame)) {
            require(frame->sample_end == end + frame->kSampleCount, "large host buffers retain every scope window");
            end = frame->sample_end;
            ++received;
            const auto display_note = mgstc::app::scopeDisplayNote(frame->selection_context, frame->selection_note, 60);
            require(display_note == 24, "DAW low note overrides the editor's cached UI audition note");
            scope.appendFrame(*frame, 60, false);
        }
        scope.refreshDisplay();
        if (block == 0) require(!scope.synchronizedDisplayAvailable(),
            "first large callback cannot substitute a short cached-C4 window for C1");
    }
    require(received == 5 && scope.synchronizedDisplayAvailable(),
        "two2048-frame callbacks provide a continuous C1 two-period scope window");
    require(context.pollLatestOpllScope(*frame) && frame->sample_end == 4000,
        "latest-frame API remains independent from the OPLL history reader");
    require(context.pollOpllScope(*frame) && frame->sample_end == 800,
        "OPLL history does not consume the composite display cursor");
}

void testDawMidiScopeFollowsLatestVoiceAndRetainsRelease() {
    MgstcAudioProcessor processor;
    auto sound = mgstc::engine::defaultCompositeTimbre();
    for (auto& layer : sound.layers) {
        mgstc::engine::seedDefaultLayerTimbre(layer);
        layer.volume_envelope.kind = mgstc::engine::EnvelopeKind::Sequence;
        layer.volume_envelope.events = {{.kind = mgstc::engine::EnvelopeEventKind::Volume, .value = 15, .count = 0}};
        layer.envelope_timeline.length_counts = 16;
        layer.envelope_timeline.loop_start_count = 0;
        layer.envelope_timeline.loop_end_count = 16;
    }
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "seed multilayer DAW scope program");
    processor.prepareToPlay(48'000.0, 2048);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    require(editor != nullptr && Access::scopeEnabled(processor),
        "DAW scope capture is enabled for the editor lifetime");
    const auto plan = mgstc::engine::buildCompositePlaybackPlan(sound);

    const auto processAndPoll = [&](const juce::MidiMessage* message) {
        std::optional<mgstc::engine::OpllScopeFrame> latest;
        for (int block = 0; block < 5; ++block) {
            juce::AudioBuffer<float> audio(2, 2048);
            juce::MidiBuffer midi;
            if (message != nullptr && block == 0)
                midi.addEvent(*message, 0);
            processor.processBlock(audio, midi);
            mgstc::engine::OpllScopeFrame frame{};
            while (processor.editorPollCompositeScope(frame)) latest = frame;
        }
        return latest;
    };
    const auto physicalTrackMap = [&](std::uint8_t voice) {
        std::array<std::int8_t, mgstc::engine::RuntimeSession::kTrackCount> tracks{};
        tracks.fill(-1);
        for (const auto& binding : plan.audible_layers) {
            const auto track = plan.physicalTrack(binding, voice);
            if (binding.layer_index < tracks.size() && track < 17)
                tracks[binding.layer_index] = static_cast<std::int8_t>(track);
        }
        return tracks;
    };
    const auto physicalTrackMask = [](const auto& tracks) {
        std::uint32_t mask{};
        for (const auto track : tracks)
            if (track >= 0) mask |= std::uint32_t{1} << static_cast<unsigned>(track);
        return mask;
    };
    const auto hasCapturedSignalForEveryLayer = [](const auto& frame) {
        for (const auto track : frame.layer_tracks) {
            if (track < 0) continue;
            const auto& samples = frame.physical_samples[static_cast<std::size_t>(track)];
            if (std::none_of(samples.begin(), samples.end(), [](float value) {
                    return std::fabs(value) > 1.0e-7F;
                })) return false;
        }
        return true;
    };

    const juce::MidiMessage first_on = juce::MidiMessage::noteOn(
        1, 60, static_cast<juce::uint8>(100));
    auto first = processAndPoll(&first_on);
    const auto first_tracks = physicalTrackMap(0);
    require(first && (first->selection_context & (std::uint64_t{1} << 63U)) != 0
            && first->layer_tracks == first_tracks
            && first->captured_track_mask == physicalTrackMask(first_tracks)
            && hasCapturedSignalForEveryLayer(*first),
        "DAW NoteOn publishes and captures only its actual physical layer channels");
    const auto first_context = first->selection_context;

    const juce::MidiMessage second_on = juce::MidiMessage::noteOn(
        1, 64, static_cast<juce::uint8>(100));
    auto second = processAndPoll(&second_on);
    const auto second_tracks = physicalTrackMap(1);
    require(second && second->selection_context != first_context
            && second->layer_tracks == second_tracks
            && second->captured_track_mask == physicalTrackMask(second_tracks)
            && hasCapturedSignalForEveryLayer(*second),
        "polyphonic DAW input selects and captures only the most recent voice channels");
    const auto selected_track = static_cast<std::size_t>(second->layer_tracks[0]);
    const auto generation = second->track_note_generation[selected_track];
    editor.reset();
    require(!Access::scopeEnabled(processor), "closing the editor pauses capture while DAW audio continues");
    processEmpty(processor, 2048);
    editor.reset(processor.createEditor());
    auto reopened = processAndPoll(nullptr);
    require(reopened && reopened->selection_context == second->selection_context
            && reopened->layer_tracks == second->layer_tracks
            && reopened->captured_track_mask == second->captured_track_mask
            && reopened->track_note_generation[selected_track] == generation
            && reopened->playback_positions[selected_track].active,
        "reopened editor resumes the held DAW voice without another NoteOn");
    const juce::MidiMessage off = juce::MidiMessage::noteOff(1, 64);
    auto released = processAndPoll(&off);
    require(released && released->selection_context == second->selection_context
            && released->layer_tracks == second->layer_tracks
            && released->track_note_generation[selected_track] == generation,
        "DAW NoteOff retains the selected voice mapping during release");
    juce::MidiBuffer all_off;
    all_off.addEvent(juce::MidiMessage::allNotesOff(1), 0);
    juce::AudioBuffer<float> audio(2, 2048);
    processor.processBlock(audio, all_off);
}

void testProcessorOfflineAndTransport() {
    struct PlayHead final : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } play_head;
    MgstcAudioProcessor processor;
    processor.setPlayHead(&play_head);
    processor.prepareToPlay(48'000.0, 512);
    processor.setNonRealtime(true);
    play_head.position.setIsPlaying(true);
    play_head.position.setTimeInSamples(0);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 128);
    processor.processBlock(buffer, midi);
    double peak = channelPeak(buffer, 0, 512);
    for (int block = 1; block < 5; ++block) {
        play_head.position.setTimeInSamples(block * 512);
        processor.processBlock(buffer, midi);
        peak = std::max(peak, channelPeak(buffer, 0, 512));
    }
    require(peak > 0.001, "non realtime host processing produces emulator PCM");
    mgstc::app::EditorSnapshot snap;
    processor.editorPopulateOutputSnapshot(snap);
    require(!snap.hardware_output && !snap.desired_hardware_output && !snap.hardware_owned,
        "offline processing cannot acquire hardware");
    play_head.position.setTimeInSamples(0); // loop/rewind
    processor.processBlock(buffer, midi);
    for (std::uint8_t track = 0; track < mgstc::plugin::LayerDelayScheduler::kPhysicalTrackCount; ++track)
        require(Access::isInactive(processor, track),
            "transport discontinuity stops old voices and delayed starts");
    midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(100)), 0);
    play_head.position.setTimeInSamples(512);
    processor.processBlock(buffer, midi);
    bool active = false;
    for (std::uint8_t track = 0; track < mgstc::plugin::LayerDelayScheduler::kPhysicalTrackCount; ++track)
        active = active || Access::isActive(processor, track);
    require(active, "new notes work after transport loop");
    play_head.position.setIsPlaying(false);
    play_head.position.setTimeInSamples(1024);
    processor.processBlock(buffer, midi);
    for (std::uint8_t track = 0; track < mgstc::plugin::LayerDelayScheduler::kPhysicalTrackCount; ++track)
        require(Access::isInactive(processor, track), "DAW stop ends every active voice");
    processor.setNonRealtime(false);
    processor.processBlock(buffer, midi);
    processor.editorPopulateOutputSnapshot(snap);
    require(!snap.hardware_output && !snap.hardware_owned,
        "leaving offline processing preserves manual output selection");
    processor.setPlayHead(nullptr);
    processor.setNonRealtime(true);
    midi.addEvent(juce::MidiMessage::noteOn(1, 67, static_cast<juce::uint8>(100)), 0);
    processor.processBlock(buffer, midi);
    bool offline_note_active = false;
    for (std::uint8_t track = 0; track < mgstc::plugin::LayerDelayScheduler::kPhysicalTrackCount; ++track)
        offline_note_active = offline_note_active || Access::isActive(processor, track);
    require(offline_note_active, "offline render plays MIDI without a host playhead");
    processor.setNonRealtime(false);
    processor.processBlock(buffer, midi);
    for (std::uint8_t track = 0; track < mgstc::plugin::LayerDelayScheduler::kPhysicalTrackCount; ++track)
        require(Access::isInactive(processor, track),
            "offline to realtime edge clears old voices even without transport metadata");
}

void testLibraryPreviewsPreserveCommittedPluginState() {
    using namespace mgstc::engine;
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    processEmpty(processor, 512); // activate the initial live program before previewing
    std::unique_ptr<juce::AudioProcessorEditor> view(processor.createEditor());
    auto* plugin_editor = dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(view.get());
    require(plugin_editor != nullptr, "library preview test opens shared plugin editor");
    const auto find = [](const auto& self, juce::Component& parent)
        -> mgstc::app::CompositeEditorComponent* {
        if (auto* editor = dynamic_cast<mgstc::app::CompositeEditorComponent*>(&parent))
            return editor;
        for (int index = 0; index < parent.getNumChildComponents(); ++index)
            if (auto* found = self(self, *parent.getChildComponent(index))) return found;
        return nullptr;
    };
    auto* editor = find(find, *view);
    require(editor != nullptr, "library preview test finds shared composite component");
    const auto committed = processor.copyPluginState().sound;
    const auto saved = stateBytes(processor);
    auto preview = sccOnlyTimbre();
    preview.name = "temporary manager preview";
    require(EditorAccess::managerPreview(*editor, preview), "manager preview compiles as temporary sound");
    processEmpty(processor, 512);
    require(Access::plan(processor).audible_layers.front().source == TimbreSource::Scc,
        "manager preview reaches the audio runtime");
    require(sameBlock(saved, stateBytes(processor)), "manager preview does not enter Plugin State");
    require(sameAuthoringSound(plugin_editor->copyWorkingComposite(), committed),
        "working snapshot returns committed sound during manager preview");
    editor->libraryManagerAllNotesOff();
    processEmpty(processor, 512);
    require(Access::plan(processor).audible_layers.front().source == TimbreSource::Psg,
        "manager stop restores committed runtime without another editor action");
    ImportedToneCandidate candidate;
    candidate.type = ImportedToneType::Composite;
    candidate.default_register_as = ImportRegisterAs::Composite;
    candidate.data = preview;
    editor->auditionImportedCandidate(candidate);
    processEmpty(processor, 512);
    require(Access::plan(processor).audible_layers.front().source == TimbreSource::Scc,
        "import preview reaches the audio runtime");
    require(sameBlock(saved, stateBytes(processor)), "import candidate preview does not enter Plugin State");
    require(sameAuthoringSound(plugin_editor->copyWorkingComposite(), committed),
        "working snapshot returns committed sound during import preview");
    editor->stopImportedPreview();
    processEmpty(processor, 512);
    require(Access::plan(processor).audible_layers.front().source == TimbreSource::Psg,
        "import stop restores committed runtime without another editor action");
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    processor.processBlock(buffer, midi);
    require(Access::logTrack(processor, 0) == 0 && channelPeak(buffer, 0, 512) > 0.001,
        "DAW MIDI after preview stop audibly plays the committed PSG sound");
    require(sameAuthoringSound(processor.copyPluginState().sound, committed),
        "ending library previews restores committed sound");
}

bool finishHardware(MgstcAudioProcessor& processor, mgstc::app::HardwareRequestReceipt receipt) {
    if (!receipt.accepted()) return false;
    if (receipt.status == mgstc::app::HardwareRequestStatus::AlreadyCurrent) return true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
        mgstc::app::EditorSnapshot snapshot;
        processor.editorPopulateOutputSnapshot(snapshot);
        if (!snapshot.output_switch_pending) {
            const auto result = Access::hardwareResult(processor);
            if (result && result->id == receipt.id)
                return result->host_accepted && result->connection_succeeded;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("hardware request did not complete within the bounded test window");
}

void testProcessorHardwarePendingUiAndFailureContracts() {
    using namespace mgstc::engine;
    using namespace mgstc::app;
    constexpr std::uint16_t port = 39134;
    std::atomic<bool> hold_probe{false}, probe_entered{false}, fail_writes{false};
    rpc::server server(port);
    // The deliberate handler failure must be returned as an RPC error rather
    // than escaping the server thread and terminating the test process.
    server.suppress_exceptions(true);
    server.bind(MAmidiRpcClient::kMethodName,
        [&](unsigned char device, unsigned char, unsigned int, unsigned int) {
            if (device == 0 && hold_probe.load(std::memory_order_acquire)) {
                probe_entered.store(true, std::memory_order_release);
                const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(4);
                while (hold_probe.load(std::memory_order_acquire)
                    && std::chrono::steady_clock::now() < limit)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (device != 0 && fail_writes.load(std::memory_order_acquire))
                throw std::runtime_error("bounded hardware acknowledgement failure");
        });
    server.async_run(1);
    {
        auto processor = std::make_unique<MgstcAudioProcessor>();
        auto other = std::make_unique<MgstcAudioProcessor>();
        struct ReleaseProbe {
            std::atomic<bool>& hold;
            ~ReleaseProbe() { hold.store(false, std::memory_order_release); }
        } release{hold_probe};
        processor->prepareToPlay(48000, 512);
        HardwareOutputSettings settings;
        settings.host = "127.0.0.1"; settings.port = port;
        require(finishHardware(*processor, processor->editorApplyHardwareSettings(settings, 20)),
            "configure delayed probe on the shared request boundary");
        const auto saved_state = stateBytes(*processor);
        std::unique_ptr<juce::AudioProcessorEditor> editor(processor->createEditor());
        hold_probe.store(true, std::memory_order_release);
        const auto request = processor->editorRequestHardwareMode(true);
        require(request.status == HardwareRequestStatus::Accepted,
            "manual acquisition returns acceptance before probe completion");
        const auto entered_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!probe_entered.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < entered_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(probe_entered.load(std::memory_order_acquire), "worker reaches bounded held probe");
        require(processor->editorReconnectHardware().status == HardwareRequestStatus::RejectedBusy
            && processor->editorApplyHardwareSettings(settings, 44).status == HardwareRequestStatus::RejectedBusy
            && processor->editorRequestHardwareMode(false).status == HardwareRequestStatus::RejectedBusy,
            "all conflicting instance operations reject while the worker is active");
        auto late_instance = std::make_unique<MgstcAudioProcessor>();
        EditorSnapshot initially_busy;
        late_instance->editorPopulateOutputSnapshot(initially_busy);
        require(initially_busy.hardware_settings.host == settings.host
            && initially_busy.hardware_settings.port == settings.port,
            "initial Busy snapshot retains loaded preferences rather than default settings");
        editor.reset();
        editor.reset(processor->createEditor());
        int markers = 0, inputs = 0, paints = 0;
        struct PaintProbe final : juce::Component {
            explicit PaintProbe(int& count) : count_(count) {}
            void paint(juce::Graphics&) override { ++count_; }
            int& count_;
        } paint_probe(paints);
        paint_probe.setSize(8, 8);
        juce::Image image(juce::Image::ARGB, 8, 8, true);
        juce::TextButton input;
        input.onClick = [&] { ++inputs; };
        const auto observation = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < observation) {
            juce::MessageManager::callAsync([&] {
                ++markers;
                input.onClick();
                juce::Graphics graphics(image);
                paint_probe.paintEntireComponent(graphics, false);
            });
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
            EditorSnapshot current, unrelated;
            processor->editorPopulateOutputSnapshot(current);
            const auto read_start = std::chrono::steady_clock::now();
            other->editorPopulateOutputSnapshot(unrelated);
            require(std::chrono::steady_clock::now() - read_start < std::chrono::milliseconds(250),
                "another instance's snapshot does not wait for the held shared lease");
            require(current.output_switch_pending, "pending cannot become success during a held probe");
        }
        require(markers > 2 && inputs == markers && paints == markers,
            "Message markers, input commands and paint callbacks progress before probe release");
        hold_probe.store(false, std::memory_order_release);
        require(finishHardware(*processor, request), "held probe completes after explicit fixture release");
        require(sameBlock(saved_state, stateBytes(*processor)), "pending and Editor recreation preserve Plugin State");

        // Persist a new accepted value while no Editor exists and before any
        // Message snapshot collects the completed native worker.
        settings.unit_no = 5;
        probe_entered.store(false, std::memory_order_release);
        hold_probe.store(true, std::memory_order_release);
        const auto hidden_request = processor->editorApplyHardwareSettings(settings, 23);
        require(hidden_request.status == HardwareRequestStatus::Accepted,
            "active setting change is accepted independently of its Editor");
        const auto hidden_entered = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!probe_entered.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < hidden_entered)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(probe_entered.load(std::memory_order_acquire), "hidden setting change reaches held probe");
        editor.reset();
        hold_probe.store(false, std::memory_order_release);
        const auto hidden_saved = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        const auto preferences = mgstcApplicationDataDirectory().getChildFile("settings-v1.ini");
        const auto saved_unit = [&] {
#if JUCE_WINDOWS
            // Observe the writer's key/value contract without assuming when
            // its intermediate file serialization becomes visible to raw reads.
            return static_cast<int>(GetPrivateProfileIntW(L"SoundOutput", L"UnitNo", -1,
                preferences.getFullPathName().toWideCharPointer()));
#else
            return preferences.loadFileAsString().contains("UnitNo=5") ? 5 : -1;
#endif
        };
        while (saved_unit() != 5
            && std::chrono::steady_clock::now() < hidden_saved)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const bool observed_while_closed = !editor && saved_unit() == 5;
        if (!observed_while_closed) {
            const auto diagnostic = Access::drainHardware(*processor);
            std::fprintf(stderr,
                "closed-Editor save observation failed: unit=%d accepted=%d connected=%d error=%s storage=%s\n",
                saved_unit(), diagnostic && diagnostic->host_accepted,
                diagnostic && diagnostic->connection_succeeded,
                diagnostic ? diagnostic->error.c_str() : "no result",
                diagnostic ? diagnostic->storage_error.c_str() : "no result");
        }
        require(observed_while_closed,
            "worker saves accepted settings while Editor remains closed before collection");
        require(finishHardware(*processor, hidden_request), "closed Editor request remains collectable by Processor");
        require(Access::hardwareResult(*processor)->storage_error.empty(),
            "closed Editor worker confirms preference key writes succeeded");

        auto& host = processor->editorEngineForAnalysis();
        auto edit = host.beginProgramEdit();
        require(edit.valid(), "inspect existing hardware backend for acknowledgement failure");
        auto* remote = dynamic_cast<MAmidiMemoSoundOutput*>(edit.engine->outputBackend());
        require(remote != nullptr, "active request uses the shared hardware backend");
        require(host.discardProgramEdit(edit), "release temporary route inspection");
        require(remote->waitForIdle(2000), "initialization acknowledged before failure injection");
        fail_writes.store(true, std::memory_order_release);
        require(remote->enqueueChipAccess({11, 0, 8, 15}), "submit bounded failing write");
        const auto failed_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (remote->isOpen() && std::chrono::steady_clock::now() < failed_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(!remote->isOpen(), "RPC error reaches existing disconnected backend state");
        require(finishHardware(*processor, processor->editorRequestHardwareMode(false)),
            "explicit emulator release preserves its existing accepted contract");
        require(processor->editorHardwareStatus().find("silence was not acknowledged") != std::string::npos,
            "explicit release reports unacknowledged silence separately from successful handoff");
        EditorSnapshot released_snapshot;
        processor->editorPopulateOutputSnapshot(released_snapshot);
        require(released_snapshot.output_silence_unconfirmed && !released_snapshot.output_operation_failed,
            "header snapshot distinguishes unconfirmed silence warning from rejected operation");
        require(processor->editorRequestHardwareMode(false).status == HardwareRequestStatus::AlreadyCurrent,
            "same emulator selection does not schedule another close");
        require(processor->editorHardwareStatus().find("silence was not acknowledged") != std::string::npos,
            "an already-current no-op does not erase the release warning");
        fail_writes.store(false, std::memory_order_release);
        require(finishHardware(*processor, processor->editorRequestHardwareMode(true)), "manual retry recovers hardware");
        settings.port = 39135; // no server: bounded connection refusal, no permanent DNS injection
        require(!finishHardware(*processor, processor->editorApplyHardwareSettings(settings, 77)),
            "accepted settings and failed connection remain separate outcomes");
        EditorSnapshot failed;
        processor->editorPopulateOutputSnapshot(failed);
        require(failed.output_operation_failed && failed.hardware_output && failed.hardware_owned && !failed.hardware_connected
            && failed.hardware_settings.port == settings.port && failed.opll_keyoff_silence_seconds == 77,
            "D2 retains applied settings and hardware selection after reopen failure");
        const auto result = Access::hardwareResult(*processor);
        require(result && result->host_accepted && !result->connection_succeeded,
            "D2 completion records acceptance without falsely declaring a connection");
        require(failed.output_status.find("Settings applied; connection failed:") != std::string::npos,
            "D2 failure notice distinguishes saved settings from an unapplied request");
        require(mgstcApplicationDataDirectory().getChildFile("settings-v1.ini").loadFileAsString().contains("39135"),
            "D2 accepted settings are saved independently of Editor lifetime");
        require(finishHardware(*processor, processor->editorRequestHardwareMode(false)), "release failed connection");

        // Processor teardown can occur off the Message thread while a control
        // request still owns its Host and persistence state.
        auto doomed = std::make_unique<MgstcAudioProcessor>();
        settings.port = port; settings.unit_no = 8;
        require(finishHardware(*doomed, doomed->editorApplyHardwareSettings(settings, 31)),
            "configure Processor lifetime fixture");
        require(finishHardware(*doomed, doomed->editorRequestHardwareMode(true)),
            "Processor lifetime fixture owns hardware before its pending change");
        settings.unit_no = 9;
        probe_entered.store(false, std::memory_order_release);
        hold_probe.store(true, std::memory_order_release);
        require(doomed->editorApplyHardwareSettings(settings, 32).status == HardwareRequestStatus::Accepted,
            "accept settings before pending Processor destruction");
        const auto destruction_probe = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!probe_entered.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < destruction_probe)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(probe_entered.load(std::memory_order_acquire), "pending destruction fixture reaches held probe");
        std::atomic<bool> destroyed{false};
        std::jthread destruction;
        struct ReleaseAndJoin {
            std::atomic<bool>& hold;
            std::jthread& thread;
            ~ReleaseAndJoin() {
                hold.store(false, std::memory_order_release);
                if (thread.joinable()) thread.join();
            }
        } release_and_join{hold_probe, destruction};
        destruction = std::jthread([value = std::move(doomed), &destroyed]() mutable {
            value.reset();
            destroyed.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        require(!destroyed.load(std::memory_order_acquire),
            "Processor cannot destroy Host or persistence while request is held");
        hold_probe.store(false, std::memory_order_release);
        const auto destruction_done = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!destroyed.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < destruction_done)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(destroyed.load(std::memory_order_acquire), "pending Processor destruction finishes after worker release");
        destruction.join();
        require(preferences.loadFileAsString().contains("UnitNo=9"),
            "pending Processor destruction retains worker persistence until it completes");
    }
    server.stop();
}

void testProcessorHardwareRoutingWithMockRpc() {
    using namespace mgstc::engine;
    constexpr std::uint16_t port = 39118;
    std::atomic<std::uint64_t> writes{0};
    rpc::server server(port);
    server.bind(MAmidiRpcClient::kMethodName,
        [&](unsigned char device, unsigned char, unsigned int, unsigned int) {
            if (device != 0) writes.fetch_add(1, std::memory_order_release);
        });
    server.async_run(1);
    {
        MgstcAudioProcessor a, b;
        a.prepareToPlay(48'000.0, 512);
        b.prepareToPlay(48'000.0, 512);
        const auto original = stateBytes(a);
        mgstc::app::HardwareOutputSettings settings;
        settings.host = "127.0.0.1"; settings.port = port; settings.unit_no = 1;
        require(finishHardware(a, a.editorApplyHardwareSettings(settings, 20)), "processor accepts hardware settings without mode change");
        settings.unit_no = 2;
        require(finishHardware(b, b.editorApplyHardwareSettings(settings, 20)), "second processor configures shared RPC endpoint");
        require(finishHardware(a, a.editorRequestHardwareMode(true)), "processor explicitly acquires hardware");
        {
            test::HeldHostAccess audio(a.editorEngineForAnalysis(), test::HeldHostAccess::Kind::Audio);
            auto changed = settings;
            changed.host = "127.0.0.2";
            changed.waveform_monitor = true;
            require(!finishHardware(a, a.editorApplyHardwareSettings(changed, 123)),
                "settings application reports an audio exclusion timeout");
            mgstc::app::EditorSnapshot unchanged;
            a.editorPopulateOutputSnapshot(unchanged);
            require(unchanged.hardware_settings.host == "127.0.0.1"
                && unchanged.hardware_settings.unit_no == 1
                && !unchanged.hardware_settings.waveform_monitor
                && unchanged.opll_keyoff_silence_seconds == 20,
                "failed settings application retains connection and key-off preferences");
            require(unchanged.hardware_output && unchanged.desired_hardware_output
                && unchanged.hardware_owned && unchanged.hardware_connected
                && !unchanged.output_switch_pending,
                "failed settings application retains output selection and ownership");
            require(!finishHardware(a, a.editorReconnectHardware()), "reconnect times out safely while audio is admitted");
            require(!finishHardware(b, b.editorRequestHardwareMode(true)), "another Processor cannot stop an admitted old owner");
            const auto scope_start = std::chrono::steady_clock::now();
            a.editorRetainCompositeScope();
            require(Access::scopeEnabled(a), "first scope retain is remembered while audio is admitted");
            a.editorReleaseCompositeScope();
            require(!Access::scopeEnabled(a), "last scope release is remembered while audio is admitted");
            a.editorRetainCompositeScope();
            require(Access::scopeEnabled(a), "scope reopen retries the current request");
            a.editorReleaseCompositeScope();
            require(std::chrono::steady_clock::now() - scope_start < std::chrono::milliseconds(100),
                "scope clients waited for the admitted audio callback");
            require(sameBlock(original, stateBytes(a)), "control timeouts leave Plugin State unchanged");
        }
        settings.unit_no = 1;
        require(finishHardware(a, a.editorApplyHardwareSettings(settings, 20)), "settings retry succeeds after audio returns");
        require(finishHardware(a, a.editorReconnectHardware()), "reconnect retry succeeds after audio returns");
        processEmpty(a, 512); // finish route-edge cleanup before starting PCM preview
        auto pcm = std::make_shared<SourcePcm>();
        pcm->sample_rate = 48000; pcm->channels = 2;
        pcm->mono_samples.assign(4096, 0.25f);
        pcm->interleaved_samples.assign(8192, 0.25f);
        require(a.editorPlayPcmPreview(pcm, 0, 4096, 1.0f), "hardware owner starts comparison PCM preview");
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        a.processBlock(buffer, midi);
        require(channelPeak(buffer, 0, 512) == 0 && channelPeak(buffer, 1, 512) == 0,
            "realtime hardware owner clears final DAW PCM including comparison preview");
        a.setNonRealtime(true);
        processEmpty(a, 512); // suppress queued generations and retire the mode edge
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto before_offline = writes.load(std::memory_order_acquire);
        midi.addEvent(juce::MidiMessage::noteOn(1, 62, static_cast<juce::uint8>(100)), 0);
        a.processBlock(buffer, midi);
        require(channelPeak(buffer, 0, 512) > 0.001, "offline hardware selection generates emulator PCM");
        for (int block = 0; block < 10; ++block) processEmpty(a, 512);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        require(writes.load(std::memory_order_acquire) == before_offline,
            "offline Processor emits no newly generated RPC commands");
        mgstc::app::EditorSnapshot snap;
        a.editorPopulateOutputSnapshot(snap);
        require(snap.hardware_output && snap.hardware_owned, "offline rendering preserves selected hardware and lease");
        require(sameBlock(original, stateBytes(a)), "hardware and offline state never enter Plugin State");
        a.setNonRealtime(false);
        processEmpty(a, 512); // physical reset independent of host transport
        require(finishHardware(b, b.editorRequestHardwareMode(true)), "second Processor manually takes hardware");
        a.editorPopulateOutputSnapshot(snap);
        require(!snap.hardware_output && !snap.hardware_owned, "previous Processor returns to emulator");
        midi.addEvent(juce::MidiMessage::noteOn(1, 64, static_cast<juce::uint8>(100)), 0);
        a.processBlock(buffer, midi);
        require(channelPeak(buffer, 0, 512) > 0.001, "nonowner Processor continues normal emulator MIDI");
        {
            std::unique_ptr<juce::AudioProcessorEditor> view(b.createEditor());
        }
        b.editorPopulateOutputSnapshot(snap);
        require(snap.hardware_owned, "closing Editor retains Processor hardware ownership");
        MgstcAudioProcessor restored;
        restored.setStateInformation(original.getData(), static_cast<int>(original.getSize()));
        restored.editorPopulateOutputSnapshot(snap);
        require(!snap.hardware_output && !snap.hardware_owned, "restored project does not acquire hardware");
        {
            auto temporary = std::make_unique<MgstcAudioProcessor>();
            temporary->prepareToPlay(48'000.0, 512);
            settings.unit_no = 3;
            require(finishHardware(*temporary, temporary->editorApplyHardwareSettings(settings, 20)), "temporary Processor configures hardware");
            require(finishHardware(*temporary, temporary->editorRequestHardwareMode(true)), "temporary Processor takes hardware before destruction");
        }
        require(finishHardware(b, b.editorRequestHardwareMode(true)), "destroyed Processor releases its output lease normally");
        require(finishHardware(b, b.editorRequestHardwareMode(false)), "explicit release closes hardware safely");
        require(writes.load(std::memory_order_acquire) > 0, "realtime processor reaches mock RPC server");
    }
    server.stop();
}

void testProcessorHardwareCongestionWithMockRpc() {
    using namespace mgstc::engine;
    constexpr std::uint16_t port = 39125;
    std::atomic<bool> blocked{false}, entered{false};
    std::atomic<std::uint64_t> writes{0};
    rpc::server server(port);
    server.bind(MAmidiRpcClient::kMethodName,
        [&](unsigned char device, unsigned char, unsigned int, unsigned int) {
            if (device == 0) return;
            entered.store(true, std::memory_order_release);
            while (blocked.load(std::memory_order_acquire))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            writes.fetch_add(1, std::memory_order_release);
        });
    server.async_run(1);
    {
        auto processor = std::make_unique<MgstcAudioProcessor>();
        struct Release {
            std::atomic<bool>& blocked;
            ~Release() { blocked.store(false, std::memory_order_release); }
        } release{blocked};
        processor->prepareToPlay(48'000.0, 512);
        const auto saved = stateBytes(*processor);
        mgstc::app::HardwareOutputSettings settings;
        settings.host = "127.0.0.1"; settings.port = port;
        settings.waveform_monitor = true;
        require(finishHardware(*processor, processor->editorApplyHardwareSettings(settings, 20)), "configure recovery mock");
        require(finishHardware(*processor, processor->editorRequestHardwareMode(true)), "select hardware for recovery mock");
        processEmpty(*processor, 512);
        auto& host = processor->editorEngineForAnalysis();
        auto edit = host.beginProgramEdit();
        require(edit.valid(), "borrow prepared route for recovery test");
        auto* remote = dynamic_cast<MAmidiMemoSoundOutput*>(edit.engine->outputBackend());
        require(remote != nullptr, "prepared and active programs share hardware route");
        require(host.discardProgramEdit(edit), "release borrowed program slot");
        require(remote->waitForIdle(2000), "initial route silence acknowledged");
        blocked.store(true, std::memory_order_release);
        entered.store(false, std::memory_order_release);
        require(remote->enqueueChipAccess({11, 0, 8, 15}), "block mock sender");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        require(entered.load(std::memory_order_acquire), "mock sender reaches blocked acknowledgement");
        bool full = false;
        for (int index = 0; index < 20000; ++index)
            if (!remote->enqueueChipAccess({11, 0, 8, 15})) { full = true; break; }
        require(full, "bounded hardware queue reaches capacity");
        juce::AudioBuffer<float> buffer(2, 512);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        const auto before = Access::frame(*processor);
        processor->processBlock(buffer, midi);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        processor->processBlock(buffer, midi);
        for (int block = 0; block < 4; ++block) processEmpty(*processor, 512);
        require(Access::frame(*processor) > before, "DAW processing continues during congestion");
        require(channelPeak(buffer, 0, 512) == 0 && channelPeak(buffer, 1, 512) == 0,
            "congested hardware selection remains silent at final DAW output");
        require(processor->editorHardwareStatus().find("queue is full") != std::string::npos,
            "Editor boundary exposes congestion without rendering failure");
        mgstc::app::EditorSnapshot snap;
        processor->editorPopulateOutputSnapshot(snap);
        require(snap.hardware_output && snap.hardware_owned, "congestion retains mode and lease");
        require(sameBlock(saved, stateBytes(*processor)), "congestion does not alter Plugin State");
        blocked.store(false, std::memory_order_release);
        require(remote->waitForIdle(3000), "old writes and silence complete");
        const auto silenced = writes.load(std::memory_order_acquire);
        processEmpty(*processor, 512);
        require(remote->waitForIdle(2000), "waiting-note processing stays nonblocking");
        require(writes.load(std::memory_order_acquire) == silenced,
            "pre-ack DAW NoteOn is not replayed after silence");
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 65, static_cast<juce::uint8>(100)), 0);
        processor->processBlock(buffer, midi);
        processEmpty(*processor, 512);
        require(remote->waitForIdle(2000), "new DAW NoteOn restores hardware");
        require(writes.load(std::memory_order_acquire) > silenced, "fresh note reaches RPC route");
        require(processor->editorHardwareStatus().find("queue is full") == std::string::npos,
            "successful resynchronization clears congestion status");
        require(finishHardware(*processor, processor->editorRequestHardwareMode(false)), "release recovered hardware");
    }
    server.stop();
}

void testOpllKeyoffSilenceDeadline() {
    MgstcAudioProcessor processor;
    auto sound = opllOnlyTimbre();
    sound.layers[0].start_delay_value = 0;
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "keyoff test loads an OPLL program");
    processor.prepareToPlay(48'000.0, 512);
    Access::keyoffSeconds(processor, 1);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 128);
    processor.processBlock(buffer, midi);
    constexpr std::uint8_t opll_track = 8;
    require(Access::keyoffDue(processor, opll_track) == 48'128,
        "DAW OPLL noteoff arms the configured engine-frame deadline");
    midi.addEvent(juce::MidiMessage::noteOn(1, 62, static_cast<juce::uint8>(100)), 0);
    processor.processBlock(buffer, midi);
    require(Access::keyoffDue(processor, opll_track) == 0,
        "a reused OPLL voice cancels the old force-silence deadline");
    processor.editorArmOpllKeyoffSilence(opll_track);
    processor.processBlock(buffer, midi);
    require(Access::keyoffDue(processor, opll_track) != 0,
        "editor boundary arms the same processor-owned deadline");
    for (int block = 0; block < 96; ++block) processor.processBlock(buffer, midi);
    require(Access::keyoffDue(processor, opll_track) == 0,
        "OPLL force silence expires without UI timers or editor lifetime");
    processor.editorArmOpllKeyoffSilence(opll_track);
    Access::keyoffSeconds(processor, 0);
    processor.processBlock(buffer, midi);
    require(Access::keyoffDue(processor, opll_track) == 0,
        "disabled force-silence setting does not arm a deadline");
    Access::keyoffSeconds(processor, 1);
    PluginEditorContext stale_context(processor);
    stale_context.acknowledgeStateRestore(processor.editorStateRestoreRevision());
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "restore another OPLL snapshot while the old editor still exists");
    processEmpty(processor, 512);
    require(!stale_context.setScopeSelection(1U << opll_track, 0x1234),
        "old editor cannot retarget waveform capture after host state restore");
    {
        mgstc::app::EditorLink link;
        mgstc::app::CompositeEditorComponent stale_editor(stale_context, link, {}, {}, {}, {}, {}, sound);
        require(mgstc::app::CompositeEditorComponentTestAccess::dawScopeRecoversAfterRejectedClear(stale_editor),
            "rejected display request cannot prevent later DAW scope adoption");
    }
    stale_context.audition().armOpllKeyOffSilence(opll_track);
    processEmpty(processor, 512);
    require(Access::keyoffDue(processor, opll_track) == 0,
        "old editor destruction cannot arm a force-silence timer on restored sound");
    processor.editorArmOpllKeyoffSilence(opll_track);
    stale_context.audition().clearOpllKeyOffSilence();
    processEmpty(processor, 512);
    const auto restored_due = Access::keyoffDue(processor, opll_track);
    require(restored_due != 0, "current-generation keyoff request still works after restore");
    stale_context.audition().cancelOpllKeyOffSilence(opll_track);
    processEmpty(processor, 512);
    require(Access::keyoffDue(processor, opll_track) == restored_due,
        "old editor cannot cancel a restored sound's timer");
    stale_context.audition().clearOpllKeyOffSilence();
    processEmpty(processor, 512);
    require(Access::keyoffDue(processor, opll_track) == restored_due,
        "old editor cannot clear restored sound timers");

}

void testCommittedTimelineEditSupersedesPickerPreview() {
    using namespace mgstc::engine;
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto sound = sccOnlyTimbre();
    auto endpoint = *sound.layers[0].base_timbre;
    endpoint.library_id = allocateCompositeOwnedTimbreId(sound);
    endpoint.number_mode = TimbreNumberMode::Automatic;
    endpoint.manual_number.reset();
    endpoint.scc_waveform = sccWaveformToBytes(generateSccPreset(SccWavePreset::Square, SccHarmonic::One));
    sound.embedded_timbres.push_back(endpoint);
    EnvelopeEvent arrival;
    arrival.kind = EnvelopeEventKind::Timbre;
    arrival.count = 20;
    arrival.target_library_id = endpoint.library_id;
    arrival.scc_morph.enabled = true;
    arrival.scc_morph.intermediate_count = 2;
    sound.layers[0].envelope_timeline.length_counts = 40;
    sound.layers[0].timbre_automation = {arrival};
    require(processor.replacePluginState(documentFrom(sound, 0, {})), "seed morph preview state");
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {},
        [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    const auto title = EditorAccess::title(editor);
    require(title.startsWith("MGS Tone Craft"), "composite header shows the editor name");
    require(!title.contains(MGSTC_DOC_VERSION), "composite header has no version");
    require(!title.contains("Debug Build"), "composite header has no Debug suffix");
    const bool old_immediate = EditorAccess::immediate(editor);
    EditorAccess::immediate(editor, true);
    processEmpty(processor, 512);
    EditorAccess::pickerPreview(editor, sound);
    require(EditorAccess::rebuild(editor), "submit old picker preview");
    processEmpty(processor, 512);
    auto changed = sound;
    changed.layers[0].timbre_automation[0].scc_morph.curve = 0.125;
    EditorAccess::commitTimelineSound(editor, changed);
    require(!EditorAccess::hasPickerPreview(editor), "committed morph settings discard stale picker preview");
    require(EditorAccess::previewPending(editor), "committed edit schedules one-second preview");
    require(sameAuthoringSound(processor.copyPluginState().sound, EditorAccess::sound(editor)),
        "new morph authoring reaches plugin state instead of being submitted as stale temporary preview");
    require(EditorAccess::sound(editor).layers[0].timbre_automation[0].scc_morph.curve == 0.125,
        "new morph curve survives the timeline commit");
    processEmpty(processor, 512);
    EditorAccess::fireTimelinePreview(editor);
    require(EditorAccess::scheduled(editor) == 1 && EditorAccess::startsAndStopsShiftedEqually(editor, 1000.0),
        "updated morph triggers the existing one-second note schedule");
    EditorAccess::stop(editor);
    EditorAccess::immediate(editor, old_immediate);
}

void testCompositeUiScopeFollowsLastVoice() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
#if JUCE_WINDOWS
    {
        // Exercise both a standalone peer and a hosted child peer without
        // attaching a test window to any real host or user-owned window.
        juce::Component owner;
        owner.setSize(640, 480);
        owner.addToDesktop(juce::ComponentPeer::windowHasTitleBar);
        require(owner.getPeer() != nullptr, "preview owner smoke creates its own native container");
        const auto owner_handle = static_cast<HWND>(owner.getPeer()->getNativeHandle());
        juce::Component hosted;
        hosted.setSize(400, 300);
        hosted.addToDesktop(0, owner_handle);
        require(hosted.getPeer() != nullptr
                && (GetWindowLongPtrW(static_cast<HWND>(hosted.getPeer()->getNativeHandle()), GWL_STYLE) & WS_CHILD) != 0,
            "preview owner smoke creates a real hosted child peer");
        const int owner_entry_active = UiScale::active_percent;
        UiScale::setActivePercent(UiScale::global_percent == 75 ? 125 : 75);
        const int constructor_active = UiScale::active_percent;
        const int constructor_pad = UiLayout::panelPad;
        const int constructor_field = UiLayout::fieldH;
        int close_count{};
        mgstc::app::MgscPreviewWindow preview([&] { ++close_count; });
        require(UiScale::active_percent == constructor_active && UiLayout::panelPad == constructor_pad
                && UiLayout::fieldH == constructor_field
                && preview.getWidth() == juce::roundToInt(960.0F * UiScale::factorFromPercent(UiScale::global_percent)),
            "preview constructor uses global size without changing editor session metrics");
        require(preview.content().verifyScaleIsolation(),
            "preview text, resize and splitter use global scale and restore caller metrics");
        auto sample = mgstc::engine::defaultCompositeTimbre();
        for (auto& layer : sample.layers) mgstc::engine::seedDefaultLayerTimbre(sample, layer);
        const auto full_source = mgstc::engine::formatMgsComposite(sample);
        sample.layers = {sample.layers[1]};
        const auto selected_source = mgstc::engine::formatMgsComposite(sample);
        require(full_source.valid() && selected_source.valid(), "preview image fixture produces valid MML");
        const auto whole_text = juce::String::fromUTF8(full_source.source.c_str());
        const auto selected_text = juce::String::fromUTF8(selected_source.source.c_str());
        for (auto* anchor : {&owner, &hosted}) {
            UiScale::setActivePercent(anchor == &owner ? 75 : 125);
            const int caller_active = UiScale::active_percent;
            const int caller_pad = UiLayout::panelPad;
            const int caller_field = UiLayout::fieldH;
            preview.content().setTexts(selected_text, whole_text);
            preview.showFor(*anchor);
            require(UiScale::active_percent == caller_active && UiLayout::panelPad == caller_pad
                    && UiLayout::fieldH == caller_field,
                "showing preview from standalone/hosted peers preserves editor scale");
            require(preview.isVisible() && preview.getPeer() != nullptr,
                "MGSC preview opens from standalone and hosted editor peers");
            const auto handle = static_cast<HWND>(preview.getPeer()->getNativeHandle());
            require(GetWindow(handle, GW_OWNER) == GetAncestor(owner_handle, GA_ROOT)
                    && (GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0,
                "MGSC preview uses its editor container as owner without global topmost state");
            preview.closeButtonPressed();
            require(!preview.isVisible() && preview.content().compositeText() == whole_text,
                "closing preview hides it without discarding source text");
        }
        require(close_count == 2, "standalone and hosted preview close callbacks are delivered");
        UiScale::setActivePercent(owner_entry_active);
        const auto previous_scale = UiScale::active_percent;
        const auto previous_global = UiScale::global_percent;
        const auto captures = juce::File::getCurrentWorkingDirectory().getChildFile("composite-ui-captures");
        require(captures.createDirectory().wasOk(), "preview image output directory is available");
        for (const auto scale : {75, 100, 125}) {
            UiScale::global_percent = scale;
            UiScale::setActivePercent(scale);
            preview.refreshFonts();
            preview.setSize(UiScale::sx(960), UiScale::sx(640));
            auto stream = captures.getChildFile("mgsc-preview-" + juce::String(scale) + ".png").createOutputStream();
            require(stream != nullptr, "MGSC preview image output opens");
            stream->setPosition(0); stream->truncate();
            juce::PNGImageFormat png;
            require(png.writeImageToStream(preview.content().createComponentSnapshot(preview.content().getLocalBounds()), *stream),
                "MGSC preview panes render at every UI scale");
        }
        UiScale::global_percent = previous_global;
        UiScale::setActivePercent(previous_scale);
        preview.refreshFonts();
    }
#endif
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto sound = mgstc::engine::defaultCompositeTimbre();
    for (auto& layer : sound.layers) {
        layer.volume_envelope.kind = mgstc::engine::EnvelopeKind::Sequence;
        layer.envelope_timeline.length_counts = 64;
    }
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {},
        [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    const auto original_scale = UiScale::active_percent;
    for (const auto scale : {75, 100, 125}) {
        editor.applyEditorUiScale(scale);
        require(EditorAccess::auditionRowGap(editor) == UiLayout::controlGap,
            "composite graph and audition row share one control gap at each UI scale");
    }
    editor.applyEditorUiScale(original_scale);
    require(EditorAccess::rebuild(editor), "submit composite scope test program");
    processEmpty(processor, 512);

    const auto plan = mgstc::engine::buildCompositePlaybackPlan(sound);
    const auto expectedMask = [&](std::uint8_t voice) {
        std::uint32_t mask = 0;
        for (const auto& binding : plan.audible_layers) {
            const auto track = plan.physicalTrack(binding, voice);
            if (track < 17) mask |= std::uint32_t{1} << track;
        }
        return mask;
    };
    const auto newestFrameAfter = [&](std::uint64_t previous_context) {
        std::optional<mgstc::engine::OpllScopeFrame> latest;
        for (int block = 0; block < 6; ++block) {
            processEmpty(processor, 512);
            mgstc::engine::OpllScopeFrame frame{};
            while (processor.editorPollCompositeScope(frame)) {
                if (frame.selection_context != previous_context) latest = frame;
            }
            if (latest) return latest;
        }
        return latest;
    };
    const auto newestFrameWith = [&](std::uint64_t context_value) {
        std::optional<mgstc::engine::OpllScopeFrame> latest;
        for (int block = 0; block < 6; ++block) {
            processEmpty(processor, 512);
            mgstc::engine::OpllScopeFrame frame{};
            while (processor.editorPollCompositeScope(frame)) {
                if (frame.selection_context == context_value) latest = frame;
            }
            if (latest) return latest;
        }
        return latest;
    };

    EditorAccess::start(editor, 60);
    auto first = newestFrameAfter(0);
    const auto first_voice = EditorAccess::latestScheduledVoice(editor);
    require(first && first->selection_context != 0
            && first->captured_track_mask == expectedMask(first_voice),
        "first UI NoteOn captures its actual physical channels");
    const auto first_context = first->selection_context;

    EditorAccess::start(editor, 64);
    auto second = newestFrameAfter(first_context);
    const auto second_voice = EditorAccess::latestScheduledVoice(editor);
    require(second && second->selection_context != first_context
            && second->captured_track_mask == expectedMask(second_voice),
        "polyphonic UI scope switches to the latest NoteOn voice only");
    const auto second_context = second->selection_context;

    EditorAccess::release(editor, 64, EditorAccess::onset(editor));
    auto released = newestFrameWith(second_context);
    require(released && released->selection_context == second_context
            && released->captured_track_mask == expectedMask(second_voice),
        "key release retains the selected voice channels through its release");

    EditorAccess::start(editor, 67);
    auto retriggered = newestFrameAfter(second_context);
    const auto third_voice = EditorAccess::latestScheduledVoice(editor);
    require(retriggered && retriggered->selection_context != second_context
            && retriggered->captured_track_mask == expectedMask(third_voice),
        "a later NoteOn replaces the retained selection after release");
    EditorAccess::stop(editor);
}

void testVst3CompositeScopeScaleUsesDeliveredPcm() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto sound = mgstc::engine::defaultCompositeTimbre();
    for (auto& layer : sound.layers) mgstc::engine::seedDefaultLayerTimbre(sound, layer);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {},
        [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    editor.setSize(1280, 900);
    editor.addToDesktop(0);
    editor.setVisible(true);
    require(editor.isShowing(), "private VST3 editor peer makes the display timer eligible");
    EditorAccess::setMasterVolume(editor, 50);
    require(processor.editorMasterVolumePercent() == 50, "scope fixture uses the post-engine plugin master volume");
    require(EditorAccess::rebuild(editor), "VST3 scope fixture program submits");
    processEmpty(processor, 512);
    EditorAccess::start(editor, 60);

    bool received_pcm = false;
    for (int block = 0; block < 8; ++block) {
        processEmpty(processor, 512);
        EditorAccess::updateScopeDisplay(editor);
        // Scope frames contain 800 samples. Drain several complete host blocks
        // before treating the cached image as evidence of delivered PCM.
        if (block < 3) continue;
        auto* common = EditorAccess::scopeScaleButton(editor, true);
        require(common != nullptr && common->getToggleState() == false,
            "VST3 timeline exposes common scope scale in its default auto state");
        // Compare below the toolbar, where scale-button chrome cannot explain
        // a pixel difference. The preceding blocks exceed one scope frame.
        const auto auto_image = EditorAccess::scopeTimelineSnapshot(editor);
        if (!auto_image.isNull()) {
            const int first_wave_y = juce::jmin(auto_image.getHeight(),
                EditorAccess::scopeControlsBottomInTimeline(editor) + UiLayout::controlGap);
            if (first_wave_y < auto_image.getHeight()) {
                const auto before = stateBytes(processor);
                const auto model_before = EditorAccess::sound(editor);
                const auto audition_interval = EditorAccess::auditionTimerInterval(editor);
                const auto display_interval = EditorAccess::scopeDisplayTimerInterval(editor);
                auto* auto_button = EditorAccess::scopeScaleButton(editor, false);
                require(auto_button != nullptr && auto_button->getToggleState(),
                    "VST3 scope auto scale button is selected before switching");
                common->triggerClick();
                juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
                require(common->getToggleState() && !auto_button->getToggleState(),
                    "VST3 scope switch dispatch selects the common radio button");
                require(EditorAccess::sound(editor) == model_before
                        && sameBlock(before, stateBytes(processor)),
                    "scope scale change leaves VST3 timbre and Plugin State unchanged");
                require(EditorAccess::scopeDisplayTimerInterval(editor) == display_interval
                        && EditorAccess::auditionTimerInterval(editor) == audition_interval,
                    "scope scale change preserves display and audition timer rates");
                const auto common_image = EditorAccess::scopeTimelineSnapshot(editor);
                require(!common_image.isNull()
                        && common_image.getWidth() == auto_image.getWidth()
                        && common_image.getHeight() == auto_image.getHeight(),
                    "common-scale VST3 timeline renders at the same size");
                bool waveform_region_changed = false;
                for (int y = first_wave_y; y < auto_image.getHeight() && !waveform_region_changed; ++y)
                    for (int x = 0; x < auto_image.getWidth(); ++x)
                        if (auto_image.getPixelAt(x, y) != common_image.getPixelAt(x, y)) {
                            waveform_region_changed = true;
                            break;
                        }
                require(waveform_region_changed,
                    "VST3 delivered PCM changes its rendered waveform under common scale");
                EditorAccess::setMasterVolume(editor, 0);
                // A loaded display may skip up to three ticks before refreshing.
                for (int tick = 0; tick < 4; ++tick)
                    EditorAccess::updateScopeDisplay(editor);
                const auto muted_image = EditorAccess::scopeTimelineSnapshot(editor);
                bool master_changed_waveform = false;
                for (int y = first_wave_y; y < common_image.getHeight() && !master_changed_waveform; ++y)
                    for (int x = 0; x < common_image.getWidth(); ++x)
                        if (common_image.getPixelAt(x, y) != muted_image.getPixelAt(x, y)) {
                            master_changed_waveform = true;
                            break;
                        }
                require(processor.editorMasterVolumePercent() == 0 && master_changed_waveform,
                    "post-engine master volume updates the VST3 common-scale waveform");
                received_pcm = true;
                break;
            }
        }
    }
    require(received_pcm, "VST3 editor drained captured PCM into its visible waveform cache");
    EditorAccess::stop(editor);
}

void testMissingOpllBaseEditorCompletion() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using namespace mgstc::engine;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto sound = defaultCompositeTimbre();
    const auto it = std::find_if(sound.layers.begin(), sound.layers.end(),
        [](const auto& layer) { return layer.source == TimbreSource::Opll; });
    require(it != sound.layers.end(), "default composite includes OPLL");
    const auto index = static_cast<std::size_t>(std::distance(sound.layers.begin(), it));
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {},
        [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    EditorAccess::assignBase(editor, index, {});
    const auto& cleared = EditorAccess::sound(editor).layers[index];
    require(!cleared.base_timbre && cleared.base_opll_rom == 2
            && editor.hasUnsavedChanges() && EditorAccess::missingBaseNotice(editor),
        "clearing OPLL base sets ROM Piano, reports completion and marks unsaved");
    juce::AudioBuffer<float> audio(2, 512);
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
    auto missing = sound;
    missing.layers[index].base_timbre.reset();
    missing.layers[index].base_opll_rom.reset();
    EditorAccess::loadComposite(editor, missing);
    require(EditorAccess::sound(editor).layers[index].base_opll_rom == 2
            && editor.hasUnsavedChanges() && EditorAccess::missingBaseNotice(editor),
        "loading missing OPLL base marks completed author data unsaved");
    processor.processBlock(audio, midi);
    missing.layers[index].base_opll_rom = 0;
    auto pending = EditorAccess::requestLoad(editor, missing);
    require(bool(pending), "completed tone requires confirmation before replacement");
    pending = {};
    require(EditorAccess::sound(editor).layers[index].base_opll_rom == 2
            && editor.hasUnsavedChanges() && EditorAccess::missingBaseNotice(editor),
        "cancel preserves completed tone and its unsaved status");
    pending = EditorAccess::requestLoad(editor, missing);
    require(bool(pending), "retry still requires confirmation");
    pending();
    require(EditorAccess::sound(editor).layers[index].base_opll_rom == 0
            && !editor.hasUnsavedChanges() && !EditorAccess::missingBaseNotice(editor),
        "loading explicit ROM Violin preserves selection with clean baseline");
}

void testCompositeEditorDelayedKeyOff() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto sound = mgstc::engine::defaultCompositeTimbre();
    sound.layers[1].start_delay_form = mgstc::engine::StartDelayForm::NoteLength;
    sound.layers[1].start_delay_value = 10; // r10 = 200 ms at tempo 120
    sound.layers[2].start_delay_form = mgstc::engine::StartDelayForm::AbsoluteTicks;
    sound.layers[2].start_delay_value = 24; // r%24 = 250 ms at tempo 120
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {},
        [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    require(EditorAccess::scopeDisplayTimerRunning(editor)
            && EditorAccess::scopeDisplayTimerInterval(editor) == 16,
        "scope presentation timer runs independently at 60 Hz");
    require(EditorAccess::auditionTimerInterval(editor) == 100,
        "scope presentation timer does not accelerate audition scheduling");
    require(EditorAccess::rebuild(editor),
        "submit the three-layer test program before checking voice capacity");
    // Let the audio side consume the submitted program, as a running host
    // does, so the later rebuild can reuse the retired program slot.
    juce::AudioBuffer<float> initial_audio(2, 512);
    juce::MidiBuffer initial_midi;
    processor.processBlock(initial_audio, initial_midi);

    EditorAccess::start(editor, 60);
    const auto key_on = EditorAccess::onset(editor);
    require(EditorAccess::scheduled(editor) == 3
            && EditorAccess::sounding(editor) == 1,
        "editor initially starts only the undelayed layer");
    EditorAccess::release(editor, 60, key_on + 50.0);
    require(EditorAccess::scheduled(editor) == 2
            && EditorAccess::sounding(editor) == 0
            && EditorAccess::voices(editor) == 1,
        "early release keeps delayed layers and their allocated voice");
    require(EditorAccess::startsAndStopsShiftedEqually(editor, 50.0),
        "r and r% shift key-on and key-off equally");
    EditorAccess::dispatch(editor, key_on + 199.0);
    require(EditorAccess::sounding(editor) == 0,
        "released key still waits for delayed onset");
    EditorAccess::dispatch(editor, key_on + 200.0);
    require(EditorAccess::sounding(editor) == 1,
        "r delayed layer sounds after physical key release");
    EditorAccess::dispatch(editor, key_on + 250.0);
    require(EditorAccess::scheduled(editor) == 1
            && EditorAccess::sounding(editor) == 1
            && EditorAccess::voices(editor) == 1,
        "r layer releases while r% layer starts with original held duration");
    EditorAccess::dispatch(editor, key_on + 300.0);
    require(EditorAccess::scheduled(editor) == 0
            && EditorAccess::sounding(editor) == 0
            && EditorAccess::voices(editor) == 0,
        "last delayed release frees the voice");

    EditorAccess::start(editor, 60, true);
    require(EditorAccess::scopeDisplayTimerInterval(editor) == 16
            && EditorAccess::auditionTimerInterval(editor) == 16,
        "one-second note scheduling and 60 Hz display use separate timers");
    const auto preview_on = EditorAccess::onset(editor);
    require(EditorAccess::startsAndStopsShiftedEqually(editor, 1000.0),
        "one-second preview holds every layer for one second after its onset");
    EditorAccess::dispatch(editor, preview_on + 1000.0);
    require(EditorAccess::scheduled(editor) == 2
            && EditorAccess::sounding(editor) == 2,
        "preview ends undelayed layer before delayed layers");
    EditorAccess::dispatch(editor, preview_on + 1200.0);
    require(EditorAccess::scheduled(editor) == 1,
        "preview r layer lasts exactly one second");
    EditorAccess::dispatch(editor, preview_on + 1250.0);
    require(EditorAccess::scheduled(editor) == 0
            && EditorAccess::voices(editor) == 0,
        "preview r% layer lasts exactly one second");

    EditorAccess::setPolyphonic(editor, true);
    EditorAccess::start(editor, 60);
    EditorAccess::release(editor, 60, EditorAccess::onset(editor) + 50.0);
    EditorAccess::start(editor, 60);
    require(EditorAccess::scheduled(editor) == 3
            && EditorAccess::voices(editor) == 1,
        "same-note retrigger cancels the previous delayed release");
    EditorAccess::start(editor, 62);
    EditorAccess::start(editor, 64);
    EditorAccess::start(editor, 65);
    const auto voice_diagnostic = "voice stealing capacity: expected 3, got "
        + std::to_string(EditorAccess::voices(editor));
    require(EditorAccess::voices(editor) == 3, voice_diagnostic.c_str());
    const auto schedule_diagnostic = "voice stealing schedules: expected 9, got "
        + std::to_string(EditorAccess::scheduled(editor));
    require(EditorAccess::scheduled(editor) == 9, schedule_diagnostic.c_str());
    require(!EditorAccess::containsNote(editor, 60),
        "voice stealing leaves an old scheduled base note");
    EditorAccess::release(editor, 60, EditorAccess::onset(editor) + 10.0);
    require(EditorAccess::scheduled(editor) == 9,
        "late note-off for a stolen note cannot release its replacement");
    EditorAccess::stop(editor);
    require(EditorAccess::scheduled(editor) == 0
            && EditorAccess::sounding(editor) == 0
            && EditorAccess::voices(editor) == 0,
        "all-stop cancels sounding notes and future delayed starts/releases");

    EditorAccess::start(editor, 60);
    EditorAccess::release(editor, 60, EditorAccess::onset(editor) + 50.0);
    EditorAccess::setPolyphonic(editor, false);
    require(EditorAccess::scheduled(editor) == 0
            && EditorAccess::voices(editor) == 0,
        "mode change cancels delayed starts/releases before voice reuse");

    EditorAccess::start(editor, 60);
    EditorAccess::release(editor, 60, EditorAccess::onset(editor) + 50.0);
    require(EditorAccess::rebuild(editor), "editor rebuild succeeds");
    require(EditorAccess::scheduled(editor) == 0
            && EditorAccess::sounding(editor) == 0
            && EditorAccess::voices(editor) == 0,
        "program rebuild cancels previous delayed starts and releases");
    EditorAccess::start(editor, 62);
    require(EditorAccess::scheduled(editor) == 3
            && !EditorAccess::containsNote(editor, 60),
        "rebuilt program does not inherit an old release on a reused voice");
}

#include "vst3_pcm_preview_tests.inc"

void testConversionOwnerClose() {
    auto owner = std::make_unique<juce::Component>();
    auto progress = std::make_shared<mgstc::app::ConversionProgressState>();
    auto finish = std::make_shared<std::atomic_bool>(false);
    bool done = false, cancelled = false;
    mgstc::app::runWithConversionBusyDialog(owner.get(),
        [finish](mgstc::app::ConversionProgressState&) {
            while (!finish->load(std::memory_order_acquire)) juce::Thread::sleep(1);
            return 42;
        }, [&](int result, bool was_cancelled) {
            require(result == 42, "owner close retains worker result");
            cancelled = was_cancelled; done = true;
        }, progress);
    owner.reset();
    for (int wait = 0; wait < 100 && !progress->cancellationRequested(); ++wait)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const bool cancellation_requested = progress->cancellationRequested();
    const bool dialog_hidden = juce::Component::getNumCurrentlyModalComponents() == 0;
    const bool worker_retained = !done;
    finish->store(true, std::memory_order_release);
    for (int wait = 0; wait < 100 && !done; ++wait)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    require(cancellation_requested && dialog_hidden && worker_retained,
            "owner close cancels and hides dialog without waiting for worker");
    require(done && cancelled, "closed owner cannot publish successful conversion");
}
void testConversionCompletionCancellation() {
    for (const bool cancel : {false, true}) {
        auto progress = std::make_shared<mgstc::app::ConversionProgressState>();
        auto ready = std::make_shared<std::atomic_bool>(false);
        bool done = false;
        bool observed_cancel = false;
        mgstc::app::runWithConversionBusyDialog(nullptr,
            [ready](mgstc::app::ConversionProgressState&) {
                ready->store(true, std::memory_order_release);
                return 42;
            }, [&done, &observed_cancel](int result, bool cancelled) {
                require(result == 42, "busy completion result preserved");
                observed_cancel = cancelled;
                done = true;
            }, progress);
        for (int wait = 0; wait < 500 && !ready->load(std::memory_order_acquire); ++wait)
            juce::Thread::sleep(10);
        require(ready->load(), "conversion worker finishes within timeout");
        // Keep message dispatch paused until the worker has posted completion.
        juce::Thread::sleep(20);
        if (cancel) progress->requestCancellation();
        for (int wait = 0; wait < 100 && !done; ++wait)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        require(done && observed_cancel == cancel,
                "late cancellation checked before publication; normal completion remains successful");
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    }
}
void testCompositeWavSourceImportTransactions() {
    using WavAccess = mgstc::app::CompositeWavConversionTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    const auto authoring = processor.copyPluginState().sound;
    const auto message_thread = std::this_thread::get_id();
    // PCM16, mono, 48 kHz, two explicit samples. No filesystem/Audacity fixture.
    const std::vector<std::uint8_t> wave{
        'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,128,187,0,0,0,119,1,0,2,0,16,0,'d','a','t','a',4,0,0,0,
        0,32,0,224};
    bool applied = false;
    auto content = std::make_unique<mgstc::app::CompositeWavConversionContent>(
        [&](const mgstc::engine::CompositeTimbre&, std::function<void()>) { applied = true; },
        context.pcmPreview(), context.backgroundTasks());
    auto finish = [&] {
        for (int wait = 0; wait < 250 && WavAccess::loading(*content); ++wait)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        require(!WavAccess::loading(*content), "source import worker finishes within bounded wait");
    };
    std::atomic<bool> worker_thread{false};
    WavAccess::load(*content, [&] {
        worker_thread.store(std::this_thread::get_id() != message_thread);
        return mgstc::platform::AudacityWaveImportResult{wave, {}};
    });
    finish();
    const auto loaded = WavAccess::source(*content);
    require(worker_thread.load() && loaded && loaded->mono_samples.size() == 2,
        "Audacity/file source provider and common WAVE decoder run on conversion worker");
    const auto range = WavAccess::selection(*content);
    require(range.begin == 0 && range.end == 2 && loaded->sample_rate == 48000
            && loaded->mono_samples[0] == 0.25f && loaded->mono_samples[1] == -0.25f,
        "source import populates exact PCM and full selection without conversion/apply");
    WavAccess::load(*content, [] {
        return mgstc::platform::AudacityWaveImportResult{{}, L"pipe unavailable"};
    });
    finish();
    require(WavAccess::source(*content) == loaded && WavAccess::status(*content).contains("pipe unavailable"),
        "failed Audacity acquisition retains previous valid source and reports its error");
    struct Pending { std::atomic<bool> started{false}; std::atomic<bool> released{false}; };
    auto pending = std::make_shared<Pending>();
    auto provider = [pending, wave] {
        pending->started.store(true);
        for (int wait = 0; wait < 5000 && !pending->released.load(); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return mgstc::platform::AudacityWaveImportResult{wave, {}};
    };
    WavAccess::load(*content, provider);
    for (int wait = 0; wait < 100 && !pending->started.load(); ++wait)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    WavAccess::cancelLoad(*content);
    pending->released.store(true);
    finish();
    require(WavAccess::source(*content) == loaded, "cancelled source acquisition does not publish PCM");
    pending = std::make_shared<Pending>();
    WavAccess::load(*content, [pending, wave] {
        pending->started.store(true);
        for (int wait = 0; wait < 5000 && !pending->released.load(); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return mgstc::platform::AudacityWaveImportResult{wave, {}};
    });
    for (int wait = 0; wait < 100 && !pending->started.load(); ++wait)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    content.reset();
    pending->released.store(true);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
    require(!applied && sameAuthoringSound(processor.copyPluginState().sound, authoring),
        "source inspection/failure/cancellation/editor close never applies or changes VST3 authoring state");
}

void testCompositeWavUiTransactions() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using WavAccess = mgstc::app::CompositeWavConversionTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    auto original = mgstc::engine::defaultCompositeTimbre();
    original.name = "Full original";
    original.tags = {"Preserved"};
    original.favorite = true;
    require(processor.replacePluginState(documentFrom(original, 0, {})),
        "seed VST3 state with the editor's initial authoring snapshot");
    // A Live commit stays unacknowledged until the host processes an audio block.
    processEmpty(processor, 512);
    require(processor.copyPluginState().sound.layers.back().base_opll_rom == 2,
        "host snapshot completes the missing OPLL base before editor hydration");
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {}, [](std::uint8_t) {},
        [](juce::Component*) {}, [] {}, processor.copyPluginState().sound);
    // Let editor hydration and its posted text-control notifications settle
    // before taking the authoring-state baseline for this transaction test.
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto before = EditorAccess::sound(editor);
    require(sameAuthoringSound(processor.copyPluginState().sound, before),
        "editor baseline begins from the committed VST3 Plugin State");
    auto converted = sccOnlyTimbre(); converted.name = "WAV result";
    const auto history_before = EditorAccess::historySize(editor);
    require(EditorAccess::wavEnabled(editor), "VST shared editor enables WAV conversion button");
    require(EditorAccess::hasWaveConversionCaption(editor), "shared editor uses WAV conversion caption");
    require(context.pcmPreview() != nullptr, "VST converter uses host PCM boundary");
    {
        mgstc::app::CompositeWavConversionContent content(
            [&](const mgstc::engine::CompositeTimbre&, std::function<void()>) { throw std::runtime_error("Apply must be explicit"); }, context.pcmPreview(), context.backgroundTasks());
        auto pcm = std::make_shared<mgstc::engine::SourcePcm>();
        pcm->sample_rate = 48000; pcm->channels = 2;
        pcm->mono_samples.assign(128, 0.1f); pcm->interleaved_samples.assign(256, 0.1f);
        WavAccess::source(content, pcm);
        const auto original_pcm = pcm->interleaved_samples;
        auto analysis = std::make_shared<mgstc::engine::SourceAnalysis>();
        analysis->source = pcm; analysis->selection = {0, 128}; analysis->reference_pitch_hz = 440.0;
        WavAccess::seedAnalysis(content, analysis);
        require(WavAccess::analysisMatches(content), "analysis cache matches source, selection and automatic F0 input");
        WavAccess::setConfiguration(content, 2);
        WavAccess::setKeyOff(content, "0.001");
        require(WavAccess::analysis(content) == analysis && WavAccess::analysisMatches(content),
            "conversion options and key-off override reuse immutable source analysis");
        WavAccess::setPitch(content, "441");
        require(!WavAccess::analysis(content) && !WavAccess::analysisMatches(content),
            "changing reference F0 invalidates analysis before conversion");
        WavAccess::setPitch(content, "auto");
        WavAccess::seedAnalysis(content, analysis);
        WavAccess::setSelection(content, 8, 120);
        require(!WavAccess::analysis(content), "changing selected source frames invalidates analysis cache");
        WavAccess::setSelection(content, 0, 128);
        require(pcm->interleaved_samples == original_pcm, "inspection and control changes never mutate original preview PCM");
        mgstc::engine::CompositeWavConversionResult valid;
        valid.completion = mgstc::engine::CompositeWavConversionCompletion::Completed;
        valid.composite_tone = converted;
        require(WavAccess::accept(content, valid, pcm), "UI accepts completed conversion");
        require(WavAccess::matchOn(content), "comparison level matching defaults ON");
        require(!WavAccess::accept(content, {}, {}), "failed reconversion rejected");
        require(WavAccess::result(content)->composite_tone == converted, "failed reconversion retains old full tone");
        require(!WavAccess::accept(content, valid, pcm, true), "cancelled reconversion rejected");
        require(WavAccess::result(content)->composite_tone == converted, "cancelled reconversion retains old full tone");
        const auto old_scale = UiScale::active_percent;
        for (const int scale : {75, 100, 125}) {
            UiScale::setActivePercent(scale);
            content.setSize(UiScale::sx(900), UiScale::sx(900)); content.resized();
            require(WavAccess::buttonsInside(content), "converter minimum layout preserves comparison and result controls");
            require(WavAccess::hasAudacityBesideLoad(content), "Audacity conversion sits beside WAV open inside morph window at every UI scale");
            auto image = content.createComponentSnapshot(content.getLocalBounds());
            const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile("build/composite-wav-ui-captures");
            require(folder.createDirectory().wasOk(), "converter capture directory");
            const auto stream = folder.getChildFile("converter-" + juce::String(scale) + ".png").createOutputStream();
            require(stream && stream->openedOk(), "converter capture output");
            stream->setPosition(0); stream->truncate();
            require(juce::PNGImageFormat().writeImageToStream(image, *stream), "converter UI capture PNG");
        }
        UiScale::setActivePercent(old_scale);
    }
    require(sameAuthoringSound(EditorAccess::sound(editor), before) && EditorAccess::historySize(editor) == history_before
            && sameAuthoringSound(processor.copyPluginState().sound, before),
        "closing converter without Apply preserves complete authoring state and history");
    require(EditorAccess::matches(editor, before), "unchanged conversion snapshot accepted");
    EditorAccess::editName(editor, "Changed while converting");
    processEmpty(processor, 512);
    require(!EditorAccess::matches(editor, before), "stale editor snapshot requires confirmation");
    EditorAccess::editName(editor, before.name);
    processEmpty(processor, 512);
    EditorAccess::applyWave(editor, converted);
    require(sameAuthoringSound(EditorAccess::sound(editor), converted) && EditorAccess::sound(editor).layers.size() == 1,
        "WAV Apply fully replaces all old channels");
    require(sameAuthoringSound(processor.copyPluginState().sound, converted),
        "shared editor Apply publishes converted sound into VST3 Plugin State");
    processEmpty(processor, 512);
    require(EditorAccess::historySize(editor) == history_before + 1, "WAV replacement is one history operation");
    EditorAccess::undo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), before), "Undo restores all previous authoring data");
    require(sameAuthoringSound(processor.copyPluginState().sound, before),
        "Undo republishes the previous complete sound into VST3 Plugin State");
    processEmpty(processor, 512);
    EditorAccess::redo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), converted), "Redo restores entire converted data");
    require(sameAuthoringSound(processor.copyPluginState().sound, converted),
        "Redo republishes the converted sound into VST3 Plugin State");
    processEmpty(processor, 512);
}

void testCompositeStepSlideVstTransactions() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);

    auto original = mgstc::engine::defaultCompositeTimbre();
    auto& edited_layer = original.layers.front();
    edited_layer.envelope_timeline.length_counts = 24;
    edited_layer.envelope_timeline.loop_start_count = 6;
    edited_layer.envelope_timeline.loop_end_count = 18;
    edited_layer.volume_envelope.kind = mgstc::engine::EnvelopeKind::Sequence;
    edited_layer.volume_envelope.events = {
        {mgstc::engine::EnvelopeEventKind::Volume, 15, 0, 0},
        {mgstc::engine::EnvelopeEventKind::Volume, 9, 0, 6},
        {mgstc::engine::EnvelopeEventKind::Volume, 3, 0, 12}};
    edited_layer.pitch_envelope.events.clear();
    mgstc::engine::EnvelopeEvent pitch;
    pitch.kind = mgstc::engine::EnvelopeEventKind::Pitch;
    pitch.value = -3;
    pitch.count = 10;
    edited_layer.pitch_envelope.events.push_back(pitch);
    require(processor.replacePluginState(documentFrom(original, 0, {})),
        "seed VST step-slide transaction state");
    processEmpty(processor, 512);

    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {},
        [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, original);
    EditorAccess::size(editor, 1600, 1050);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

    std::function<juce::TextButton*(juce::Component&, const juce::String&)>
        findButton = [&](juce::Component& root,
                         const juce::String& text) -> juce::TextButton* {
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            auto* child = root.getChildComponent(index);
            if (auto* button = dynamic_cast<juce::TextButton*>(child);
                button != nullptr && button->getButtonText() == text)
                return button;
            if (auto* nested = findButton(*child, text)) return nested;
        }
        return nullptr;
    };
    const auto findHorizontalScrollBar = [](juce::Component& root) -> juce::ScrollBar* {
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            auto* child = root.getChildComponent(index);
            if (auto* bar = dynamic_cast<juce::ScrollBar*>(child);
                bar != nullptr && !bar->isVertical()) return bar;
        }
        return nullptr;
    };
    const auto findVerticalScrollBar = [](juce::Component& root) -> juce::ScrollBar* {
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            auto* child = root.getChildComponent(index);
            if (auto* bar = dynamic_cast<juce::ScrollBar*>(child);
                bar != nullptr && bar->isVertical()) return bar;
        }
        return nullptr;
    };
    auto* step_button = findButton(editor,
        juce::String::fromUTF8("削除/挿入"));
    require(step_button != nullptr && step_button->isVisible(),
        "VST shared editor exposes the step edit toggle");
    auto* timeline_impl = step_button->getParentComponent();
    require(timeline_impl != nullptr,
        "step edit toggle is owned by the shared timeline implementation");
    auto* horizontal_scroll = findHorizontalScrollBar(*timeline_impl);
    require(horizontal_scroll != nullptr,
        "shared timeline exposes its horizontal count range");
    auto* vertical_scroll = findVerticalScrollBar(*timeline_impl);
    require(vertical_scroll != nullptr,
        "shared timeline exposes its graph boundary");
    require(!step_button->getToggleState(),
        "step edit mode defaults off in the VST editor");

    const auto initial_state = stateBytes(processor);
    const auto initial_sound = EditorAccess::sound(editor);
    const auto initial_history = EditorAccess::historySize(editor);
    const auto initial_cursor = EditorAccess::historyCursor(editor);
    step_button->setToggleState(true, juce::dontSendNotification);
    step_button->onClick();
    require(step_button->getToggleState()
            && sameAuthoringSound(EditorAccess::sound(editor), initial_sound)
            && EditorAccess::historySize(editor) == initial_history
            && sameBlock(initial_state, stateBytes(processor)),
        "toggling step edit mode changes no authoring data, history, or Plugin State");
    step_button->setToggleState(false, juce::dontSendNotification);
    step_button->onClick();
    require(!step_button->getToggleState()
            && EditorAccess::historyCursor(editor) == initial_cursor,
        "step edit mode can return to off without an authoring transaction");
    step_button->setToggleState(true, juce::dontSendNotification);
    step_button->onClick();
    require(step_button->getToggleState()
            && sameBlock(initial_state, stateBytes(processor))
            && sameAuthoringSound(EditorAccess::sound(editor), initial_sound),
        "step edit mode can be enabled without changing authoring data");

    const auto pointFor = [&](int count, int lane_y) {
        const auto bounds = step_button->getBounds();
        const int graph_x = bounds.getX() - UiLayout::textButtonH
            - UiLayout::controlGap * 2 - UiLayout::xs;
        const int plot_x = graph_x + UiLayout::compositeOverviewLabelW;
        const int plot_width = vertical_scroll->getX() - plot_x;
        const double start = horizontal_scroll->getCurrentRangeStart();
        const double visible = juce::jmax(1.0,
            horizontal_scroll->getCurrentRangeSize());
        const auto x_for = [&](int at) {
            return plot_x + juce::roundToInt((at - start) * plot_width / visible);
        };
        return juce::Point<int>((x_for(count) + x_for(count + 1)) / 2, lane_y);
    };
    const auto eventAt = [&](juce::Component* target, juce::Point<int> point,
                             juce::Point<int> down, bool ctrl, bool dragged) {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent(
            juce::Desktop::getInstance().getMainMouseSource(), point.toFloat(),
            juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier
                | (ctrl ? juce::ModifierKeys::ctrlModifier : 0)),
            1.0f, 0.0f, 0.0f, 0.0f, 0.0f, target, target, now,
            down.toFloat(), now, 1, dragged);
    };
    const auto drag = [&](juce::Point<int> from, juce::Point<int> to,
                          bool ctrl, bool commit) {
        timeline_impl->mouseDown(eventAt(timeline_impl, from, from, ctrl, false));
        timeline_impl->mouseDrag(eventAt(timeline_impl, to, from, ctrl, true));
        if (!commit) return;
        timeline_impl->mouseUp(eventAt(timeline_impl, to, from, ctrl, true));
    };

    const auto command_y = step_button->getBounds().getCentreY();
    const auto command_from = pointFor(6, command_y);
    const auto command_to = pointFor(8, command_y);
    const auto untouched_layer = initial_sound.layers.at(1);
    drag(command_from, command_to, false, false);
    require(sameAuthoringSound(EditorAccess::sound(editor), initial_sound)
            && sameBlock(initial_state, stateBytes(processor))
            && EditorAccess::historySize(editor) == initial_history,
        "step slide candidate remains local to the timeline until mouse-up");
    timeline_impl->mouseUp(eventAt(timeline_impl, command_to, command_from,
        false, true));
    // Exercise this as a running host: each Live edit consumes a bounded
    // program slot until the next audio block retires it.
    processEmpty(processor, 512);
    const auto inserted_state = stateBytes(processor);
    const auto inserted = EditorAccess::sound(editor);
    require(inserted.layers[0].envelope_timeline.length_counts
                == initial_sound.layers[0].envelope_timeline.length_counts + 2
            && inserted.layers[0].envelope_timeline.loop_start_count == 8
            && inserted.layers[0].envelope_timeline.loop_end_count == 20
            && inserted.layers[0].pitch_envelope.events.front().count == 12
            && inserted.layers[0].volume_envelope.events.back().count == 14
            && inserted.layers[1] == untouched_layer,
        "命令 row commits a two-step slide for only the selected channel, including END and loop");
    require(EditorAccess::historySize(editor) == initial_history + 1
            && processor.copyPluginState().sound == EditorAccess::sound(editor)
            && !sameBlock(initial_state, inserted_state),
        "one completed 命令-row slide publishes one VST Plugin State transaction");
    EditorAccess::undo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), initial_sound)
            && sameBlock(initial_state, stateBytes(processor)),
        "Undo restores the entire pre-slide VST sound and state");
    EditorAccess::redo(editor);
    processEmpty(processor, 512);
    const auto redone_parent_sound = EditorAccess::sound(editor);
    const auto redone_processor_sound = processor.copyPluginState().sound;
    const auto redone_state = stateBytes(processor);
    const auto describeLayer = [](const mgstc::engine::CompositeTimbre& sound,
                                  std::size_t index) {
        if (index >= sound.layers.size()) return std::string("<missing>");
        const auto& layer = sound.layers[index];
        std::string description = "END="
            + std::to_string(layer.envelope_timeline.length_counts)
            + " loop="
            + std::to_string(layer.envelope_timeline.loop_start_count.value_or(~0u))
            + "," + std::to_string(layer.envelope_timeline.loop_end_count.value_or(~0u))
            + " volume=";
        for (const auto& event : layer.volume_envelope.events)
            description += std::to_string(event.count) + ":"
                + std::to_string(event.value) + ",";
        description += " pitch=";
        for (const auto& event : layer.pitch_envelope.events)
            description += std::to_string(event.count) + ":"
                + std::to_string(event.value) + ",";
        return description;
    };
    const auto firstDifferentLayer = [](const mgstc::engine::CompositeTimbre& a,
                                        const mgstc::engine::CompositeTimbre& b) {
        const auto common = std::min(a.layers.size(), b.layers.size());
        for (std::size_t index = 0; index < common; ++index)
            if (a.layers[index] != b.layers[index]) return index;
        return common;
    };
    const bool parent_sound_matches = redone_parent_sound == inserted;
    const bool processor_sound_matches = redone_processor_sound == inserted;
    const bool state_matches = sameBlock(inserted_state, redone_state);
    if (!parent_sound_matches || !processor_sound_matches || !state_matches) {
        const auto parent_layer = firstDifferentLayer(inserted, redone_parent_sound);
        const auto processor_layer = firstDifferentLayer(inserted, redone_processor_sound);
        std::fprintf(stderr,
            "step-slide redo diagnostic: parent=%d processor=%d bytes=%d "
            "history=%zu/%zu stateBytes=%zu/%zu parentLayer[%zu]=[%s] expected=[%s] "
            "processorLayer[%zu]=[%s] expected=[%s]\n",
            parent_sound_matches, processor_sound_matches, state_matches,
            EditorAccess::historyCursor(editor), EditorAccess::historySize(editor),
            redone_state.getSize(), inserted_state.getSize(), parent_layer,
            describeLayer(redone_parent_sound, parent_layer).c_str(),
            describeLayer(inserted, parent_layer).c_str(), processor_layer,
            describeLayer(redone_processor_sound, processor_layer).c_str(),
            describeLayer(inserted, processor_layer).c_str());
    }
    require(parent_sound_matches,
        "Redo restores the slid sound in the shared editor history");
    require(processor_sound_matches,
        "Redo republishes the slid sound into VST Plugin State");
    require(state_matches,
        "Redo restores the serialized VST Plugin State snapshot");
    step_button->setToggleState(false, juce::dontSendNotification);
    step_button->onClick();
    require(!step_button->getToggleState(),
        "Ctrl-drag coverage starts with step edit mode off");

    const auto command_top = step_button->getBounds().getY() - UiLayout::xs;
    const auto source = inserted.layers[0].source;
    const int marker_lanes = source == mgstc::engine::TimbreSource::Scc ? 1 : 2;
    const int volume_y = command_top + UiLayout::commandSummaryH
        + marker_lanes * UiLayout::editMarkerLaneH
        + UiLayout::editVolumeLaneH / 2;
    const auto volume_from = pointFor(6, volume_y);
    const auto volume_to = pointFor(8, volume_y);
    const auto before_cancel = stateBytes(processor);
    const auto cancel_sound = EditorAccess::sound(editor);
    const auto cancel_history = EditorAccess::historySize(editor);
    drag(volume_from, volume_to, true, false);
    require(sameAuthoringSound(EditorAccess::sound(editor), cancel_sound)
            && sameBlock(before_cancel, stateBytes(processor))
            && EditorAccess::historySize(editor) == cancel_history,
        "Ctrl-drag works with mode off while its individual-row candidate remains local");
    require(timeline_impl->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),
        "Escape is consumed while cancelling a provisional step slide");
    timeline_impl->mouseUp(eventAt(timeline_impl, volume_to, volume_from,
        true, true));
    require(sameAuthoringSound(EditorAccess::sound(editor), cancel_sound)
            && sameBlock(before_cancel, stateBytes(processor))
            && EditorAccess::historySize(editor) == cancel_history,
        "Escape cancels Ctrl-drag without changing VST state or history");

    drag(volume_from, volume_to, true, true);
    processEmpty(processor, 512);
    const auto volume_edited = EditorAccess::sound(editor);
    require(volume_edited.layers[0].envelope_timeline
                == cancel_sound.layers[0].envelope_timeline
            && volume_edited.layers[0].pitch_envelope
                == cancel_sound.layers[0].pitch_envelope
            && volume_edited.layers[0].volume_envelope.events
                != cancel_sound.layers[0].volume_envelope.events
            && volume_edited.layers[1] == cancel_sound.layers[1]
            && EditorAccess::historySize(editor) == cancel_history + 1
            && sameAuthoringSound(processor.copyPluginState().sound, volume_edited),
        "Ctrl-drag commits one individual-row edit without moving END, pitch, or another channel");

    MgstcAudioProcessor restored;
    restored.prepareToPlay(48'000.0, 512);
    const auto saved_document = processor.copyPluginState();
    require(restored.replacePluginState(saved_document),
        "saved VST Plugin State accepts a step-edited sound");
    mgstc::plugin::PluginEditorContext restored_context(restored);
    mgstc::app::EditorLink restored_link;
    mgstc::app::CompositeEditorComponent reopened(restored_context, restored_link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {},
        [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, saved_document.sound);
    EditorAccess::size(reopened, 1600, 1050);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    require(sameAuthoringSound(EditorAccess::sound(reopened), volume_edited)
            && sameAuthoringSound(restored.copyPluginState().sound, volume_edited),
        "VST Plugin State and a recreated shared editor preserve step-slide results");
}

void testCompositeLoopVstTransactions() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);

    auto original = mgstc::engine::defaultCompositeTimbre();
    original.layers = {opllOnlyTimbre().layers.front()};
    auto& layer = original.layers.front();
    layer.envelope_timeline.length_counts = 24;
    layer.envelope_timeline.loop_start_count.reset();
    layer.envelope_timeline.loop_end_count.reset();
    layer.pitch_envelope.kind = mgstc::engine::EnvelopeKind::Sequence;
    using Event = mgstc::engine::EnvelopeEvent;
    using Kind = mgstc::engine::EnvelopeEventKind;
    const auto pitch = [](std::uint32_t count, std::int32_t value, bool after,
                          std::uint32_t order = 0) {
        Event event;
        event.kind = Kind::Pitch;
        event.count = count;
        event.value = value;
        event.after_loop_start = after;
        event.command_order = order;
        return event;
    };
    const auto write = [](std::uint32_t count, std::int32_t reg,
                          std::int32_t data, bool after,
                          std::uint32_t order = 0) {
        Event event;
        event.kind = Kind::RegisterWrite;
        event.count = count;
        event.value = reg;
        event.secondary = data;
        event.after_loop_start = after;
        event.command_order = order;
        return event;
    };
    layer.pitch_envelope.events = {
        pitch(4, -2, false), pitch(4, 3, true),
        pitch(10, 5, false), pitch(10, -7, true),
    };
    layer.timbre_automation = {
        write(4, 0x20, 0x11, false), write(4, 0x20, 0x12, true),
        write(10, 0x20, 0x21, false), write(10, 0x20, 0x22, true),
    };

    require(processor.replacePluginState(documentFrom(original, 0, {})),
        "seed VST loop transaction state");
    processEmpty(processor, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {},
        [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, original);
    EditorAccess::size(editor, 1600, 1050);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

    const auto no_loop = EditorAccess::sound(editor);
    const auto no_loop_state = stateBytes(processor);
    const auto history_before = EditorAccess::historySize(editor);
    require(EditorAccess::setLoopStart(editor, 0, 4),
        "VST shared timeline accepts a loop start at an authored step");
    processEmpty(processor, 512);
    const auto started = EditorAccess::sound(editor);
    const auto start_state = stateBytes(processor);
    require(started.layers[0].envelope_timeline.loop_start_count == 4
            && started.layers[0].envelope_timeline.loop_end_count == 24,
        "setting the first loop start defaults the end marker to END");
    require(EditorAccess::historySize(editor) == history_before + 1
            && sameAuthoringSound(processor.copyPluginState().sound, started)
            && !sameBlock(no_loop_state, start_state),
        "loop start is one committed VST authoring and Plugin State transaction");
    EditorAccess::undo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), no_loop)
            && sameAuthoringSound(processor.copyPluginState().sound, no_loop)
            && sameBlock(no_loop_state, stateBytes(processor)),
        "Undo restores the complete pre-loop VST sound and serialized state");
    EditorAccess::redo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), started)
            && sameAuthoringSound(processor.copyPluginState().sound, started)
            && sameBlock(start_state, stateBytes(processor)),
        "Redo restores the auto-END loop start and serialized VST state");
    const auto history_after_start = EditorAccess::historySize(editor);

    require(EditorAccess::setLoopStart(editor, 0, 10),
        "VST shared timeline accepts moving the loop start");
    processEmpty(processor, 512);
    const auto moved = EditorAccess::sound(editor);
    const auto moved_state = stateBytes(processor);
    require(moved.layers[0].envelope_timeline.loop_start_count == 10
            && moved.layers[0].envelope_timeline.loop_end_count == 24,
        "moving loop start preserves the existing END marker");
    require(moved.layers[0].pitch_envelope.events == std::vector<Event>{
                pitch(4, -2, false, 1), pitch(4, 3, false, 2),
                pitch(10, 5, true, 1), pitch(10, -7, true, 2)}
            && moved.layers[0].timbre_automation == std::vector<Event>{
                write(4, 0x20, 0x11, false, 3), write(4, 0x20, 0x12, false, 4),
                write(10, 0x20, 0x21, true, 3), write(10, 0x20, 0x22, true, 4)},
        "moving the start preserves all commands and assigns unspecified pitch before y");
    require(sameAuthoringSound(processor.copyPluginState().sound, moved),
        "moved loop and command zones are published to the VST processor");
    require(EditorAccess::historySize(editor) == history_after_start + 1,
        "moving the loop start is one VST Undo transaction");
    EditorAccess::undo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), started)
            && sameAuthoringSound(processor.copyPluginState().sound, started)
            && sameBlock(start_state, stateBytes(processor)),
        "Undo restores the prior loop boundary and destination command zones");
    EditorAccess::redo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), moved)
            && sameAuthoringSound(processor.copyPluginState().sound, moved)
            && sameBlock(moved_state, stateBytes(processor)),
        "Redo restores the moved boundary and exact command order");
    const auto history_after_move = EditorAccess::historySize(editor);

    EditorAccess::clearLoop(editor, 0);
    processEmpty(processor, 512);
    const auto cleared = EditorAccess::sound(editor);
    const auto cleared_state = stateBytes(processor);
    require(!cleared.layers[0].envelope_timeline.loop_start_count
            && !cleared.layers[0].envelope_timeline.loop_end_count,
        "clearing the loop removes both markers");
    require(cleared.layers[0].pitch_envelope.events == std::vector<Event>{
                pitch(4, -2, false, 1), pitch(4, 3, false, 2),
                pitch(10, 5, false, 1), pitch(10, -7, false, 2)}
            && cleared.layers[0].timbre_automation == std::vector<Event>{
                write(4, 0x20, 0x11, false, 3), write(4, 0x20, 0x12, false, 4),
                write(10, 0x20, 0x21, false, 3), write(10, 0x20, 0x22, false, 4)},
        "clearing the loop flattens before/after in order and preserves relative pitch and y commands");
    require(sameAuthoringSound(processor.copyPluginState().sound, cleared),
        "cleared loop and flattened commands are committed to VST Plugin State");
    require(EditorAccess::historySize(editor) == history_after_move + 1,
        "clearing the loop is one VST Undo transaction");
    EditorAccess::undo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), moved)
            && sameAuthoringSound(processor.copyPluginState().sound, moved)
            && sameBlock(moved_state, stateBytes(processor)),
        "Undo restores the loop and its ordered command zones after clear");
    EditorAccess::redo(editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(EditorAccess::sound(editor), cleared)
            && sameAuthoringSound(processor.copyPluginState().sound, cleared)
            && sameBlock(cleared_state, stateBytes(processor)),
        "Redo restores the flattened no-loop VST state");

    MgstcAudioProcessor restored;
    restored.prepareToPlay(48'000.0, 512);
    restored.setStateInformation(cleared_state.getData(),
        static_cast<int>(cleared_state.getSize()));
    processEmpty(restored, 512);
    require(sameAuthoringSound(restored.copyPluginState().sound, cleared),
        "VST state save/restore preserves flattened pitch and y command order");
    std::unique_ptr<juce::AudioProcessorEditor> reopened(restored.createEditor());
    require(reopened != nullptr, "VST editor recreates after loop state restore");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    require(sameAuthoringSound(restored.copyPluginState().sound, cleared),
        "reopening the VST editor keeps the restored loop-cleared author state");
    requireWorkingCompositeMatchesProcessor(reopened.get(), restored,
        "reopened VST editor hydrates the restored loop-cleared author state");
}

void testPhaseIncompatibleModulationLoopRunsInVst() {
    using namespace mgstc::engine;
    using Access = mgstc::plugin::MgstcAudioProcessorTestAccess;

    auto sound = defaultCompositeTimbre();
    for (auto& layer : sound.layers) layer.enabled = false;
    auto& layer = sound.layers[2];
    layer.enabled = true;
    // defaultCompositeTimbre() intentionally leaves the OPLL base unset.
    // Give the audio assertion an explicit audible ROM patch instead of
    // relying on the emulator's reset patch state.
    layer.base_opll_rom = std::uint8_t{4};
    layer.base_timbre.reset();
    layer.volume = 15;
    layer.start_delay_value = 0;
    layer.opll_sustain = true;
    layer.envelope_timeline = {
        .length_counts = 3,
        .loop_start_count = 0,
        .loop_end_count = 2,
    };
    layer.pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepUp,
        .delay = 0,
        .depth = 8,
        .speed = 0,
        .roughness = 1,
    };
    layer.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .delay = 0,
        .depth = 8,
        .speed = 0,
        .roughness = 1,
    };
    require(!compositeModulationLoopRepresentable(layer),
        "fixture exercises modulation whose later loop phase differs");

    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    require(formatted.valid() && formatted.body.find('[') != std::string::npos
            && formatted.body.find(']') != std::string::npos,
        "MGSC preview formats a phase-incompatible authored loop");

    const TimbreNumberResolution numbers{};
    const auto sampleCommands = [&](CompositeEnvelopeLane lane_kind,
                                    MeaningEventKind command_kind) {
        SequenceEnvelopeRuntime runtime(compileCompositeEnvelopeLane(
            layer, lane_kind, numbers));
        runtime.resetForKeyOn(12);
        EventBuffer events(32);
        std::vector<std::vector<std::int32_t>> commands;
        for (int tick = 0; tick < 24; ++tick) {
            events.clear();
            require(runtime.processTick(events) == SequenceError::None,
                "phase-incompatible loop command stream executes");
            std::vector<std::int32_t> current;
            for (const auto& event : events.events()) {
                if (event.kind == command_kind) current.push_back(event.arg0);
            }
            commands.push_back(std::move(current));
        }
        return commands;
    };
    const auto pitch_commands = sampleCommands(
        CompositeEnvelopeLane::Pitch, MeaningEventKind::FrequencyDelta);
    const auto volume_commands = sampleCommands(
        CompositeEnvelopeLane::Volume, MeaningEventKind::Volume);
    require(pitch_commands[0] == pitch_commands[2]
            && pitch_commands[1] == pitch_commands[3]
            && volume_commands[0] == volume_commands[2]
            && volume_commands[1] == volume_commands[3],
        "the first loop's pitch and absolute tremolo commands repeat in the next pass");
    const auto pitchDelta = [](const auto& commands, std::size_t begin,
                               std::size_t end) {
        std::int64_t sum = 0;
        for (auto tick = begin; tick < end; ++tick)
            for (const auto value : commands[tick]) sum += value;
        return sum;
    };
    const auto first_pass_delta = pitchDelta(pitch_commands, 0, 2);
    const auto second_pass_delta = pitchDelta(pitch_commands, 2, 4);
    const auto accumulated_after_first = first_pass_delta;
    const auto accumulated_after_second = first_pass_delta + second_pass_delta;
    require(first_pass_delta > 0 && second_pass_delta == first_pass_delta,
        "repeated relative Pitch commands add the same positive drift each loop pass");
    require(accumulated_after_second > accumulated_after_first,
        "relative Pitch frequency state accumulates across repeated loop passes");

    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    const auto compiles_before = Access::stateCompileCount(processor);
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "VST accepts a phase-incompatible modulation loop for audition");
    require(Access::stateCompileCount(processor) == compiles_before + 1,
        "VST submits the edited loop through the shared composite compiler");
    processEmpty(processor, 512);
    require(Access::plan(processor).audible_layers.size() == 1,
        "VST active program contains the looped OPLL layer");
    juce::AudioBuffer<float> audio(2, 2048);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(
        1, 60, static_cast<juce::uint8>(100)), 0);
    processor.processBlock(audio, midi);
    require(channelPeak(audio, 0, audio.getNumSamples()) > 0.001,
        "VST produces audio from the phase-incompatible loop");
}

void testVstOpllStepPickerCreatesAndOpensOriginalTimbre() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using Source = mgstc::engine::TimbreSource;
    using Kind = mgstc::engine::EnvelopeEventKind;

    auto sound = opllOnlyTimbre();
    auto& layer = sound.layers.front();
    layer.envelope_timeline.length_counts = 8;
    layer.timbre_automation.clear();
    layer.base_timbre.reset();
    layer.base_opll_rom = 4;

    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "seed an OPLL ROM base with an empty step @ lane");
    processEmpty(processor, 512);

    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    std::optional<std::uint64_t> opened_timbre;
    juce::String opened_context;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [&](const juce::String& scope, std::optional<std::uint64_t> id) {
            opened_context = scope;
            opened_timbre = id;
        }, [] {}, [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, sound);
    EditorAccess::size(editor, 1600, 1050);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

    std::function<juce::Component*(juce::Component&, const juce::String&)>
        findComponentWithText = [&](juce::Component& root,
                                    const juce::String& text) -> juce::Component* {
        if (auto* button = dynamic_cast<juce::Button*>(&root);
            button != nullptr && button->getButtonText() == text) {
            return &root;
        }
        if (auto* combo = dynamic_cast<juce::ComboBox*>(&root)) {
            for (int id = 1; id <= combo->getNumItems(); ++id) {
                if (combo->getItemText(id - 1) == text) return combo;
            }
        }
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            if (auto* found = findComponentWithText(*root.getChildComponent(index), text))
                return found;
        }
        return nullptr;
    };
    auto* parameter = dynamic_cast<juce::ComboBox*>(
        findComponentWithText(editor, juce::String::fromUTF8("@音色")));
    auto* step_button = dynamic_cast<juce::TextButton*>(
        findComponentWithText(editor, juce::String::fromUTF8("削除/挿入")));
    require(parameter != nullptr && step_button != nullptr,
        "VST shared editor exposes the OPLL @ lane and timeline controls");

    auto* timeline_impl = step_button->getParentComponent();
    const auto findScrollBar = [](juce::Component& root, bool vertical,
                                  const auto& self) -> juce::ScrollBar* {
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            auto* child = root.getChildComponent(index);
            if (auto* bar = dynamic_cast<juce::ScrollBar*>(child);
                bar != nullptr && bar->isVertical() == vertical) return bar;
        }
        for (int index = 0; index < root.getNumChildComponents(); ++index) {
            auto* child = root.getChildComponent(index);
            if (auto* found = self(*child, vertical, self)) return found;
        }
        return nullptr;
    };
    auto* horizontal = findScrollBar(*timeline_impl, false, findScrollBar);
    auto* vertical = findScrollBar(*timeline_impl, true, findScrollBar);
    require(horizontal != nullptr && vertical != nullptr,
        "OPLL timeline exposes count and graph scroll boundaries");

    parameter->setSelectedId(3, juce::sendNotificationSync);
    const auto step_bounds = step_button->getBounds();
    const int plot_x = horizontal->getX() + UiLayout::sm + UiLayout::compositeOverviewLabelW;
    const int plot_width = vertical->getX() - UiLayout::sm - plot_x;
    require(plot_width > 0, "timeline graph scroll boundaries form a positive plot width");
    const double count_start = horizontal->getCurrentRangeStart();
    const double visible_counts = juce::jmax(1.0,
        horizontal->getCurrentRangeSize());
    const int x = plot_x + juce::roundToInt(
        (1.5 - count_start) * plot_width / visible_counts);
    const int y = step_bounds.getY() - UiLayout::xs
        + UiLayout::commandSummaryH + UiLayout::editMarkerLaneH / 2;
    const auto now = juce::Time::getCurrentTime();
    const juce::Point<int> point{x, y};
    const juce::MouseEvent click(
        juce::Desktop::getInstance().getMainMouseSource(), point.toFloat(),
        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, timeline_impl, timeline_impl,
        now, point.toFloat(), now, 1, false);
    timeline_impl->mouseDown(click);
    timeline_impl->mouseUp(click);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

    juce::TopLevelWindow* picker_window = nullptr;
    for (int index = 0; index < juce::TopLevelWindow::getNumTopLevelWindows(); ++index) {
        auto* window = juce::TopLevelWindow::getTopLevelWindow(index);
        if (window != nullptr
            && findComponentWithText(*window,
                juce::String::fromUTF8("オリジナルを追加")) != nullptr) {
            picker_window = window;
            break;
        }
    }
    require(picker_window != nullptr,
        "clicking an OPLL step opens a picker that can create an original timbre");
    auto* add_original = dynamic_cast<juce::Button*>(
        findComponentWithText(*picker_window,
            juce::String::fromUTF8("オリジナルを追加")));
    require(add_original != nullptr && add_original->isEnabled(),
        "the step picker enables original OPLL timbre creation");

    const auto history_before = EditorAccess::historySize(editor);
    add_original->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    processEmpty(processor, 512);
    const auto edited = processor.copyPluginState().sound;
    if (edited.layers.size() != 1 || edited.layers[0].base_opll_rom != 4
        || edited.layers[0].timbre_automation.size() != 1) {
        const auto& raw = EditorAccess::sound(editor);
        const auto issue = mgstc::engine::mgsCompositeAuthoringIssue(raw);
        std::fprintf(stderr, "step picker raw_layers=%zu state_layers=%zu issue=%s\n",
            raw.layers.size(), edited.layers.size(), issue ? issue->c_str() : "none");
        std::fprintf(stderr, "step picker click=%d,%d plot=%d,%d range=%f,%f\n",
            x, y, plot_x, plot_width, count_start, visible_counts);
        for (int child_index = 0; child_index < timeline_impl->getNumChildComponents(); ++child_index)
            if (const auto* label = dynamic_cast<juce::Label*>(timeline_impl->getChildComponent(child_index));
                label && label->getText().startsWith("ct "))
                std::fprintf(stderr, "step picker position=%s\n", label->getText().toRawUTF8());
        for (const auto& raw_layer : raw.layers) {
            std::fprintf(stderr, "step picker raw_base_rom=%d kind=%u events=%zu\n",
                raw_layer.base_opll_rom ? static_cast<int>(*raw_layer.base_opll_rom) : -1,
                static_cast<unsigned>(raw_layer.volume_envelope.kind), raw_layer.timbre_automation.size());
            for (const auto& raw_event : raw_layer.timbre_automation)
                std::fprintf(stderr, "step picker kind=%u ct=%u after=%d id=%llu\n",
                    static_cast<unsigned>(raw_event.kind), raw_event.count, raw_event.after_loop_start,
                    static_cast<unsigned long long>(raw_event.target_library_id));
        }
    }
    require(edited.layers.size() == 1
            && edited.layers[0].base_opll_rom == 4
            && edited.layers[0].timbre_automation.size() == 1,
        "adding a step original keeps the channel base ROM and creates one @ event");
    const auto& event = edited.layers[0].timbre_automation.front();
    require(event.kind == Kind::Timbre && event.count == 1
            && event.timbre_pick == mgstc::engine::TimbrePick::Library
            && event.target_library_id != 0,
        "the new original is assigned to the clicked envelope step");
    const auto* embedded = mgstc::engine::findEmbeddedTimbreSnapshot(
        edited, event.target_library_id);
    require(embedded != nullptr && embedded->source == Source::Opll
            && embedded->opll_registers == mgstc::engine::encodeOpllPatch(
                mgstc::engine::defaultOpllPatch()),
        "the step assignment owns editable original OPLL registers in Plugin State");
    require(EditorAccess::historySize(editor) == history_before + 1
            && sameAuthoringSound(EditorAccess::sound(editor), edited),
        "creating the step original is published as one VST authoring edit");

    auto* edit_original = dynamic_cast<juce::Button*>(
        findComponentWithText(*picker_window,
            juce::String::fromUTF8("音色を編集")));
    require(edit_original != nullptr && edit_original->isEnabled(),
        "the newly assigned original remains editable from its step picker");
    edit_original->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    require(opened_context == "opll-envelope"
            && opened_timbre == event.target_library_id,
        "step picker opens the editor for the exact original OPLL snapshot");
}

void testOriginalTimbreAllocationSessionControls() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using NumberMode = mgstc::engine::TimbreNumberMode;
    using Source = mgstc::engine::TimbreSource;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);

    auto original = mgstc::engine::defaultCompositeTimbre();
    auto scc_auto = sccOnlyTimbre().layers.front();
    scc_auto.channel = 0;
    scc_auto.base_timbre->number_mode = NumberMode::Automatic;
    scc_auto.base_timbre->manual_number.reset();
    auto scc_manual = scc_auto;
    scc_manual.channel = 1;
    scc_manual.base_timbre->library_id = 0xff00000000000031ULL;
    scc_manual.base_timbre->number_mode = NumberMode::Manual;
    scc_manual.base_timbre->manual_number = 7;
    scc_manual.scc_output_start = 7;
    scc_manual.base_timbre->scc_waveform[0] ^= 1;

    auto opll_rom = opllOnlyTimbre().layers.front();
    opll_rom.channel = 1;
    auto opll_auto = opll_rom;
    opll_auto.channel = 0;
    opll_auto.base_opll_rom.reset();
    mgstc::engine::SavedTimbreReference opll_reference;
    opll_reference.library_id = 0xff00000000000032ULL;
    opll_reference.name = "Automatic OPLL original";
    opll_reference.source = Source::Opll;
    opll_reference.number_mode = NumberMode::Automatic;
    opll_reference.opll_registers = {0x71, 0x61, 0x1e, 0x17,
        0xd0, 0x78, 0, 0x17};
    opll_auto.base_timbre = opll_reference;
    original.layers = {scc_auto, scc_manual, opll_auto, opll_rom};

    require(processor.replacePluginState(documentFrom(original, 0, {})),
        "seed automatic and fixed timbre allocation inputs");
    processEmpty(processor, 512);
    const auto authored_payload = soundBytes(original);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {},
        [](std::uint8_t) {}, [](juce::Component*) {}, [] {}, original);
    EditorAccess::size(editor, 1600, 1050);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto initial_state = stateBytes(processor);

    auto* scc_start = EditorAccess::originalAllocationCombo(editor, 32);
    auto* opll_start = EditorAccess::originalAllocationCombo(editor, 16);
    require(scc_start != nullptr && scc_start->getItemText(0) == "@0"
            && scc_start->getItemText(31) == "@31"
            && opll_start != nullptr && opll_start->getItemText(0) == "@16"
            && opll_start->getItemText(15) == "@31",
        "session selectors expose the full SCC @0..@31 and OPLL @16..@31 ranges");

    const auto checkAssignments = [&](std::uint8_t expected_scc,
                                      std::uint8_t expected_opll) {
        const auto sound = processor.copyPluginState().sound;
        const auto numbers = mgstc::engine::resolveTimbreNumbers(sound);
        const auto find = [&](std::size_t layer) ->
                const mgstc::engine::ResolvedTimbreNumber* {
            const auto it = std::find_if(numbers.assignments.begin(),
                numbers.assignments.end(), [layer](const auto& item) {
                    return item.layer_index == layer;
                });
            return it == numbers.assignments.end() ? nullptr : &*it;
        };
        const auto* automatic_scc = find(0);
        const auto* manual_scc = find(1);
        const auto* automatic_opll = find(2);
        const bool matches = numbers.valid() && sound.original_timbre_allocation_starts
            && sound.original_timbre_allocation_starts->scc == expected_scc
            && sound.original_timbre_allocation_starts->opll == expected_opll
            && automatic_scc != nullptr && automatic_scc->number == expected_scc
            && !automatic_scc->manually_assigned
            && manual_scc != nullptr && manual_scc->number == 7
            && manual_scc->manually_assigned
            && automatic_opll != nullptr && automatic_opll->number == expected_opll
            && !automatic_opll->manually_assigned
            && sound.layers[3].base_opll_rom == 4;
        if (!matches) {
            std::fprintf(stderr, "Allocation publication expected=%u,%u editor=%d,%d processor=%d,%d valid=%d assignments=%zu\n",
                expected_scc, expected_opll, EditorAccess::originalAllocationStart(editor, 32),
                EditorAccess::originalAllocationStart(editor, 16),
                sound.original_timbre_allocation_starts ? sound.original_timbre_allocation_starts->scc : -1,
                sound.original_timbre_allocation_starts ? sound.original_timbre_allocation_starts->opll : -1,
                numbers.valid(), numbers.assignments.size());
            for (const auto& assignment : numbers.assignments)
                std::fprintf(stderr, "  layer=%zu number=%u manual=%d\n", assignment.layer_index, assignment.number, assignment.manually_assigned);
        }
        return matches;
    };

    EditorAccess::setOriginalAllocationStart(editor, 32, 31);
    EditorAccess::setOriginalAllocationStart(editor, 16, 31);
    processEmpty(processor, 512);
    require(checkAssignments(31, 31),
        "upper-bound session starts reach published core assignments while preserving manual and ROM bases");
    require(EditorAccess::historySize(editor) == 1
            && EditorAccess::historyCursor(editor) == 0
            && sameBlock(initial_state, stateBytes(processor))
            && soundBytes(processor.copyPluginState().sound) == authored_payload,
        "changing allocation starts updates the working program without saving or creating tone Undo entries");

    EditorAccess::setOriginalAllocationStart(editor, 32, 0);
    EditorAccess::setOriginalAllocationStart(editor, 16, 16);
    processEmpty(processor, 512);
    require(checkAssignments(0, 16),
        "lower-bound session starts allocate SCC @0 and OPLL @16");
    require(EditorAccess::historySize(editor) == 1
            && sameBlock(initial_state, stateBytes(processor)),
        "changing between allocation starts leaves saved Plugin State unchanged");

    EditorAccess::editName(editor, "Authored edit after allocation");
    EditorAccess::recordHistory(editor);
    processEmpty(processor, 512);
    require(EditorAccess::historySize(editor) == 2
            && EditorAccess::historyCursor(editor) == 1,
        "authored edits still create an Undo transaction beside session-only settings");
    EditorAccess::undo(editor);
    processEmpty(processor, 512);
    require(EditorAccess::historyCursor(editor) == 0
            && EditorAccess::originalAllocationStart(editor, 32) == 0
            && EditorAccess::originalAllocationStart(editor, 16) == 16
            && EditorAccess::sound(editor).original_timbre_allocation_starts
            && EditorAccess::sound(editor).original_timbre_allocation_starts->scc == 0
            && EditorAccess::sound(editor).original_timbre_allocation_starts->opll == 16,
        "Undo restores authored tone state and retains the current editor allocation starts");
    EditorAccess::recordHistory(editor); // unchanged name-field focus loss
    require(EditorAccess::historySize(editor) == 2
            && EditorAccess::historyCursor(editor) == 0,
        "a no-op history notification after a session change keeps Redo available");
    EditorAccess::redo(editor);
    processEmpty(processor, 512);
    require(EditorAccess::sound(editor).name == "Authored edit after allocation"
            && EditorAccess::originalAllocationStart(editor, 32) == 0
            && checkAssignments(0, 16),
        "Redo restores the authored edit and reapplies the current session numbering");

    EditorAccess::restoreHostState(editor, original);
    require(EditorAccess::sound(editor).name == original.name,
        "host load replaces the authored composite in the editor");
    require(EditorAccess::rebuild(editor),
        "restored sound can rebuild with the retained session allocation starts");
    processEmpty(processor, 512);
    require(EditorAccess::historySize(editor) == 1
            && EditorAccess::originalAllocationStart(editor, 32) == 0
            && EditorAccess::originalAllocationStart(editor, 16) == 16
            && EditorAccess::sound(editor).original_timbre_allocation_starts
            && checkAssignments(0, 16),
        "loading a host sound keeps the editor's current allocation starts out of the saved sound");
}

void testCompositeWavCandidateAudition() {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using WavAccess = mgstc::app::CompositeWavConversionTestAccess;
    using ProcessorAccess = mgstc::plugin::MgstcAudioProcessorTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    auto original = mgstc::engine::defaultCompositeTimbre();
    original.name = "WAV audition original";
    require(processor.replacePluginState(documentFrom(original, 0, {})), "seed candidate audition state");
    processEmpty(processor, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {}, [](std::uint8_t) {},
        [](juce::Component*) {}, [] {}, original);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto before = EditorAccess::sound(editor);
    const auto saved_state = stateBytes(processor);
    const auto history_before = EditorAccess::historySize(editor);
    auto candidate = sccOnlyTimbre();
    candidate.name = "Temporary WAV candidate";
    auto pcm = std::make_shared<mgstc::engine::SourcePcm>();
    pcm->sample_rate = 48000; pcm->channels = 1;
    pcm->mono_samples.assign(128, 0.1f); pcm->interleaved_samples = pcm->mono_samples;
    mgstc::engine::CompositeWavConversionResult valid;
    valid.completion = mgstc::engine::CompositeWavConversionCompletion::Completed;
    valid.composite_tone = candidate;
    {
        mgstc::app::CompositeWavConversionContent content(
            [&](const mgstc::engine::CompositeTimbre& converted, std::function<void()> close) {
                EditorAccess::applyWave(editor, converted);
                if (close) close();
            }, context.pcmPreview(), context.backgroundTasks());
        EditorAccess::bindWaveAudition(editor, content);
        require(WavAccess::hasComparisonButtonsWithoutAb(content), "Original/Converted/Stop remain and A/B is absent");
        require(WavAccess::waveMethod(content) == 1, "SCC wave generation defaults to reconstructed");
        WavAccess::setWaveMethod(content, 2);
        require(WavAccess::waveMethod(content) == 2, "direct periodic generation is keyboard-selectable in shared UI");
        // Windows WM_CHAR supplies a printable text character; the one-argument
        // KeyPress constructor intentionally supplies no text character.
        const juce::KeyPress pc_z('Z', {}, 'z');
        require(!content.keyPressed(pc_z), "no candidate does not capture PC performance keys");
        require(WavAccess::accept(content, valid, pcm), "install completed WAV audition candidate");
        processEmpty(processor, 512);
        require(EditorAccess::hasWavePreview(editor) && sameAuthoringSound(EditorAccess::wavePreview(editor), candidate),
            "actual dialog callback binding publishes a separate temporary candidate");
        const auto& plan = ProcessorAccess::plan(processor);
        require(plan.audible_layers.size() == 1
                && plan.audible_layers.front().source == mgstc::engine::TimbreSource::Scc
                && plan.audible_layers.front().relative_semitones == candidate.layers.front().relative_semitones,
            "editor audition uses the candidate's layers and transposition before Apply");
        require(EditorAccess::scheduled(editor) == 1 && EditorAccess::startsAndStopsShiftedEqually(editor, 1000.0)
            && !EditorAccess::waveAuditionPending(editor), "initial candidate selection starts the existing one-second note audition");
        WavAccess::stopPreview(content);
        require(EditorAccess::scheduled(editor) == 0 && !EditorAccess::waveAuditionPending(editor)
            && sameAuthoringSound(EditorAccess::wavePreview(editor), candidate), "Stop cancels one-second notes without clearing selected performance tone");
        require(content.keyPressed(pc_z), "WAV window forwards PC performance keys through existing mapping");
        require(!content.keyPressed(juce::KeyPress('z', juce::ModifierKeys::ctrlModifier, 'z')),
            "WAV window preserves modified editing shortcuts");
        EditorAccess::start(editor, 72);
        require(EditorAccess::scheduled(editor) == 1 && EditorAccess::containsNote(editor, 72),
            "shared PC/MIDI UI note path uses candidate scheduling rather than original three layers");
        const auto onset = EditorAccess::onset(editor);
        EditorAccess::release(editor, 72, onset + 25.0);
        require(EditorAccess::startsAndStopsShiftedEqually(editor, 25.0),
            "candidate audition preserves layer delays and key release timing");
        require(peakOf(captureAuditionPcm(processor, 8192)) > 0.001,
            "editor MIDI input sounds the temporary candidate through EngineCore");
        require(sameAuthoringSound(EditorAccess::sound(editor), before) && EditorAccess::historySize(editor) == history_before
                && sameBlock(saved_state, stateBytes(processor)),
            "candidate keyboard and editor audition preserve authoring data, Undo and serialized Plugin State");
        auto selected_list = valid;
        auto alternate_tone = candidate; alternate_tone.layers.front().relative_semitones += 7;
        selected_list.retained_candidates = {{candidate, {}, {}, 1}, {alternate_tone, {}, {}, 2}};
        require(WavAccess::accept(content, selected_list, pcm), "install existing evaluated alternates into performance dialog");
        processEmpty(processor, 512); WavAccess::selectCandidate(content, 1); processEmpty(processor, 512);
        require(EditorAccess::scheduled(editor) == 1 && EditorAccess::startsAndStopsShiftedEqually(editor, 1000.0),
            "alternate selection restarts the existing one-second audition with a clean note lifetime");
        require(sameAuthoringSound(EditorAccess::wavePreview(editor), alternate_tone)
            && ProcessorAccess::plan(processor).audible_layers.front().relative_semitones == alternate_tone.layers.front().relative_semitones
            && peakOf(captureAuditionPcm(processor, 8192)) > 0.001
            && EditorAccess::historySize(editor) == history_before && sameBlock(saved_state, stateBytes(processor)),
            "alternate selection changes actual audition plan/audio without changing Undo or Plugin State");
        WavAccess::selectCandidate(content, 0); processEmpty(processor, 512);
        require(!WavAccess::accept(content, {}, {}) && !WavAccess::accept(content, valid, pcm, true),
            "failed or cancelled reconversion is not a candidate replacement");
        require(sameAuthoringSound(EditorAccess::wavePreview(editor), candidate), "failed reconversion retains prior performance candidate");
        // A stopped host has no audio consumer to retire pending programs.
        // Multiple valid conversions must leave one slot for Cancel restoration.
        processEmpty(processor, 512);
        const auto stopped_compiles = ProcessorAccess::stateCompileCount(processor);
        auto latest = valid;
        latest.composite_tone->layers.front().relative_semitones += 7;
        auto list = valid;
        list.retained_candidates = {{candidate, {}, {}, 1}, {*latest.composite_tone, {}, {}, 2}};
        require(WavAccess::accept(content, list, pcm), "publish stopped-host list winner");
        WavAccess::selectCandidate(content, 1);
        WavAccess::selectCandidate(content, 0);
        WavAccess::selectCandidate(content, 1);
        require(sameAuthoringSound(EditorAccess::wavePreview(editor), *latest.composite_tone)
                && sameAuthoringSound(EditorAccess::sound(editor), before) && EditorAccess::historySize(editor) == history_before
                && sameBlock(saved_state, stateBytes(processor)),
            "rapid list selection uses latest pending candidate and preserves authoring, Undo and state");
        require(EditorAccess::waveAuditionPending(editor) && EditorAccess::scheduled(editor) == 0,
            "deferred latest candidate does not start a note on the old runtime program");
        EditorAccess::pollOwned(editor);
        require(ProcessorAccess::stateCompileCount(processor) == stopped_compiles + 1,
            "capacity wait neither compiles nor consumes restoration slot");
        WavAccess::clickCancel(content);
        processEmpty(processor, 512);
        EditorAccess::pollOwned(editor);
        require(!EditorAccess::hasWavePreview(editor) && !EditorAccess::waveAuditionPending(editor) && EditorAccess::scheduled(editor) == 0
                && EditorAccess::voices(editor) == 0 && ProcessorAccess::plan(processor).audible_layers.size() == 3,
            "Cancel stops candidate notes and restores the original host MIDI playback plan");
        require(sameBlock(saved_state, stateBytes(processor)) && sameAuthoringSound(EditorAccess::sound(editor), before),
            "Cancel restores only runtime program and leaves state bytes unchanged");
        require(WavAccess::accept(content, valid, pcm), "candidate can be installed again after cancellation");
        require(WavAccess::accept(content, latest, pcm), "retain latest candidate for resumed host");
        processEmpty(processor, 512);
        EditorAccess::pollOwned(editor);
        processEmpty(processor, 512);
        require(ProcessorAccess::plan(processor).audible_layers.front().relative_semitones
                == latest.composite_tone->layers.front().relative_semitones,
            "timer publishes the latest candidate when actual program capacity returns");
        require(!EditorAccess::waveAuditionPending(editor) && EditorAccess::scheduled(editor) == 1
            && EditorAccess::startsAndStopsShiftedEqually(editor, 1000.0), "latest deferred candidate starts one-second audition after publication succeeds");
        require(WavAccess::accept(content, selected_list, pcm), "restore Apply candidate list");
        processEmpty(processor, 512); WavAccess::selectCandidate(content, 1);
        WavAccess::clickApply(content);
        require(!EditorAccess::hasWavePreview(editor) && sameAuthoringSound(processor.copyPluginState().sound, alternate_tone)
                && EditorAccess::historySize(editor) == history_before + 1,
            "Apply clears temporary preview before committing exactly one Undo transaction");
        processEmpty(processor, 512);
        EditorAccess::undo(editor);
        require(sameAuthoringSound(EditorAccess::sound(editor), before) && sameAuthoringSound(processor.copyPluginState().sound, before),
            "Undo after candidate audition and Apply restores complete original sound");
        processEmpty(processor, 512);
        require(WavAccess::accept(content, valid, pcm), "candidate is available for host-restore lifecycle test");
        processEmpty(processor, 512);
        auto restored = before; restored.name = "DAW state restored during WAV preview";
        require(processor.replacePluginState(documentFrom(restored, 0, {})), "host restores a sound while candidate is installed");
        processEmpty(processor, 512);
        editor.restoreHostState(processor.copyPluginState().sound);
        require(!EditorAccess::hasWavePreview(editor), "host restore drops stale candidate without resubmission");
        WavAccess::clickCancel(content);
        require(sameAuthoringSound(processor.copyPluginState().sound, restored) && sameAuthoringSound(EditorAccess::sound(editor), restored),
            "old converter cancellation cannot overwrite a newer DAW state");
    }
    processEmpty(processor, 512);
    const auto closed_state = stateBytes(processor);
    {
        mgstc::app::CompositeWavConversionContent closing_content(
            [](const mgstc::engine::CompositeTimbre&, std::function<void()>) {},
            context.pcmPreview(), context.backgroundTasks());
        EditorAccess::bindWaveAudition(editor, closing_content);
        require(WavAccess::accept(closing_content, valid, pcm), "close test publishes first candidate");
        auto newest = valid;
        newest.composite_tone->layers.front().relative_semitones += 7;
        require(WavAccess::accept(closing_content, newest, pcm), "close test retains newest candidate");
        // Destruction closes the converter without an audio block between candidates.
    }
    processEmpty(processor, 512);
    EditorAccess::pollOwned(editor);
    require(!EditorAccess::hasWavePreview(editor)
            && ProcessorAccess::plan(processor).audible_layers.size() == 3
            && sameBlock(closed_state, stateBytes(processor)),
        "closing stopped-host converter restores author program and discards deferred candidate");
}

void testCompositeWavRetainedSelectionAndPreview() {
    using Access = mgstc::app::CompositeWavConversionTestAccess;
    struct RecordingPcm final : mgstc::app::PcmPreviewBoundary {
        std::shared_ptr<const mgstc::engine::SourcePcm> played;
        int plays{}, stops{};
        bool play(std::shared_ptr<const mgstc::engine::SourcePcm> pcm, std::size_t, std::size_t, float) override {
            played = std::move(pcm); ++plays; return true;
        }
        void stop() noexcept override { played.reset(); ++stops; }
    } playback;
    MgstcAudioProcessor processor;
    mgstc::plugin::PluginEditorContext context(processor);
    std::optional<mgstc::engine::CompositeTimbre> published, applied;
    mgstc::app::CompositeWavConversionContent content(
        [&](const mgstc::engine::CompositeTimbre& tone, std::function<void()>) { applied = tone; },
        &playback, context.backgroundTasks());
    int single_note_previews = 0, single_note_stops = 0;
    std::optional<mgstc::engine::CompositeTimbre> preview_tone;
    content.setAuditionCallbacks([&](const auto* tone) {
        if (tone) published = *tone; else published.reset();
    }, [](const juce::KeyPress&) { return true; }, [] {}, [&] {
        preview_tone = published; ++single_note_previews;
    }, [&] { ++single_note_stops; });
    require(Access::candidatesEmpty(content), "candidate region is present before conversion");
    auto winner = sccOnlyTimbre(); winner.name = "winner";
    auto alternate = winner; alternate.name = "alternate"; alternate.layers.front().relative_semitones = 7;
    auto third = alternate; third.name = "third"; third.layers.front().relative_semitones = -5;
    mgstc::engine::CompositeWavConversionResult result;
    result.completion = mgstc::engine::CompositeWavConversionCompletion::Completed;
    result.composite_tone = winner;
    result.preview.requested_key_off_frame = 4000;
    result.retained_candidates = {{winner, {}, {}, 10}, {alternate, {}, {}, 11}, {third, {}, {}, 12}};
    result.retained_candidates[0].resources.scc_waveforms = 1;
    result.retained_candidates[1].resources.scc_waveforms = 3;
    auto winnerPcm = std::make_shared<mgstc::engine::SourcePcm>();
    winnerPcm->sample_rate = 48000; winnerPcm->channels = 2;
    winnerPcm->mono_samples.assign(4800, 0.0f); winnerPcm->interleaved_samples.assign(9600, 0.0f);
    auto completedAnalysis = std::make_shared<mgstc::engine::SourceAnalysis>();
    completedAnalysis->source = winnerPcm; completedAnalysis->selection = {0, 4800};
    completedAnalysis->reference_pitch_hz = 523.251130601;
    result.analysis_reference = completedAnalysis;
    require(Access::accept(content, result, winnerPcm) && Access::selectedCandidate(content) == 0
        && published == winner, "completion initially selects and publishes unchanged automatic winner");
    require(single_note_previews == 1 && preview_tone == winner && !playback.played && !Access::previewPending(content),
        "initial row selection triggers one-second note callback without source-duration PCM rendering");
    Access::previewSelected(content);
    require(playback.played == winnerPcm && !Access::previewPending(content) && single_note_stops == 1,
        "converted play stops one-second notes before playing existing winner PCM directly");
    require(Access::moveCandidate(content, juce::KeyPress::downKey) && Access::selectedCandidate(content) == 1,
        "list supports down-arrow selection through ordinary JUCE keyboard handling");
    require(Access::moveCandidate(content, juce::KeyPress::upKey) && Access::selectedCandidate(content) == 0,
        "list supports up-arrow selection");
    Access::selectCandidate(content, 1);
    require(published == alternate && preview_tone == alternate && single_note_previews == 4
        && !playback.played && !Access::alternatePcm(content),
        "selection stops old PCM, publishes alternate before one-second audition and retains no PCM");
    Access::selectCandidate(content, 1);
    require(single_note_previews == 4, "selecting the same row does not duplicate one-second audition");
    require(content.keyPressed(juce::KeyPress('Z', {}, 'z')), "selected candidate retains PC-key routing");
    require(!Access::accept(content, {}, {}) && !Access::accept(content, result, winnerPcm, true)
        && Access::selectedCandidate(content) == 1 && published == alternate,
        "failed and cancelled reconversion preserve prior list, selection and audition");
    Access::previewSelected(content);
    require(Access::previewPending(content), "alternate PCM starts only on explicit converted-play request");
    Access::selectCandidate(content, 2);
    Access::previewSelected(content); // Queue latest explicit request behind cancelled worker.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (Access::previewPending(content) && std::chrono::steady_clock::now() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    require(!Access::previewPending(content) && Access::alternatePcm(content)
        && playback.played == Access::alternatePcm(content) && published == third,
        "cancelled old preview cannot overwrite newest selection; latest request renders and plays");
    mgstc::engine::CompositeWavRenderOptions options;
    options.frame_count = 4800; options.key_off_frame = 4000; options.midi_note = 72;
    const auto expected = mgstc::engine::renderCompositeWav(third, options);
    require(expected.ok() && playback.played->mono_samples == expected.mono_pcm,
        "converted PCM is exactly the selected completed tone's Engine rendering");
    const auto cached = playback.played; Access::previewSelected(content);
    require(playback.played == cached && !Access::previewPending(content), "current alternate cache replays without another render");
    Access::clickApply(content);
    require(applied == third, "Apply passes currently selected completed tone");
    Access::selectCandidate(content, 0);
    require(!Access::alternatePcm(content), "switching away discards alternate PCM cache");
    require(Access::accept(content, result, winnerPcm) && Access::selectedCandidate(content) == 0 && published == winner,
        "successful reconversion reselects candidate one even when old row zero was selected");
    const auto savedScale = UiScale::active_percent;
    for (const int scale : {75, 100, 125}) {
        UiScale::setActivePercent(scale);
        content.setSize(UiScale::sx(1080), UiScale::sx(900)); content.resized();
        require(Access::candidateLayout(content), "source limit below total limit, level match beside Stop, compact settings and 65/35 result layout hold at supported scales");
    }
    UiScale::setActivePercent(savedScale);
    Access::source(content, winnerPcm);
    Access::selectCandidate(content, 1);
    const auto handle_note_stops = single_note_stops;
    Access::releaseRangeHandle(content, true);
    require(single_note_stops == handle_note_stops + 1 && playback.played == winnerPcm && published == alternate,
        "start-handle source preview stops one-second notes while preserving the selected candidate");
    Access::releaseRangeHandle(content, false);
    require(single_note_stops == handle_note_stops + 2 && playback.played == winnerPcm && published == alternate,
        "end-handle source preview stops one-second notes while preserving the selected candidate");
    Access::selectCandidate(content, 1); Access::previewSelected(content); Access::previewSource(content);
    const auto source_plays = playback.plays;
    const auto source_note_stops = single_note_stops;
    require(source_note_stops > 1, "Original stops the candidate one-second audition");
    while (Access::previewPending(content) && std::chrono::steady_clock::now() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    require(playback.played == winnerPcm && playback.plays == source_plays && !Access::alternatePcm(content),
        "Original cancels pending converted render and prevents late autoplay");
    Access::previewSelected(content); Access::stopPreview(content);
    require(single_note_stops >= source_note_stops + 2, "Converted and Stop both route to existing note-stop callback");
    const auto stopped_plays = playback.plays;
    while (Access::previewPending(content) && std::chrono::steady_clock::now() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    require(!playback.played && playback.plays == stopped_plays && !Access::alternatePcm(content),
        "Stop cancels pending render without late autoplay");
    Access::previewSelected(content); Access::clickCancel(content);
    require(!published && !Access::hasResult(content) && !Access::alternatePcm(content),
        "Cancel discards temporary candidates and cache and restores performance audition");
}

void testCompositeWavRangeInteractions() {
    using WavAccess = mgstc::app::CompositeWavConversionTestAccess;
    auto pcm = std::make_shared<mgstc::engine::SourcePcm>();
    pcm->sample_rate = 48000; pcm->channels = 2;
    pcm->mono_samples.assign(1000, 0); pcm->interleaved_samples.assign(2000, 0.25f);
    mgstc::app::CompositeWavRange range; range.setSize(1000, 150); range.setSource(pcm);
    require(range.selection().begin == 0 && range.selection().end == 1000, "range end is original frame count exclusive");
    range.setSelection(100, 900);
    int callbacks = 0; bool last_start = false;
    range.changed = [&](bool start) { ++callbacks; last_start = start; };
    auto event = [&](float x, bool pressed, bool dragged) {
        return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), {x, 60.0f},
            juce::ModifierKeys(pressed ? juce::ModifierKeys::leftButtonModifier : 0), 1, 0, 0, 0, 0,
            &range, &range, juce::Time::getCurrentTime(), {100.0f, 60.0f}, juce::Time::getCurrentTime(), 1, dragged);
    };
    range.mouseDown(event(100, true, false)); range.mouseDrag(event(200, true, true));
    require(callbacks == 0 && range.selection().begin == 200, "handle dragging changes sample range without preview retrigger");
    range.mouseUp(event(200, false, true));
    require(callbacks == 1 && last_start, "start release triggers exactly one preview request");
    range.mouseDown(event(900, true, false)); range.mouseDrag(event(1000, true, true)); range.mouseUp(event(1000, false, true));
    require(callbacks == 2 && !last_start && range.selection().end == 1000, "end release preserves exclusive final frame");
    require(range.keyPressed(juce::KeyPress(juce::KeyPress::leftKey)), "range handles support keyboard adjustment");
    require(range.selection().end == 999, "keyboard adjusts end by one original sample");
    range.setSelection(950, 900);
    require(range.selection().end > range.selection().begin, "range prevents reversed/empty selection");
}

void testCompositeWavPatchSlideControls() {
    using Access=mgstc::app::CompositeWavConversionTestAccess;
    mgstc::app::CompositeWavConversionContent content([](const auto&,auto) {});
    const std::array<const char*,7> labels{"SCC単音", "SCC × SCC", "SCC × OPLL固定", "SCC × OPLLオリジナル",
        "SCC × OPLLパッチスライド", "OPLLオリジナル × OPLLパッチスライド", "OPLLパッチスライド × OPLLパッチスライド"};
    require(Access::configurationCount(content)==7, "WAV configurations retain all four existing choices and add exactly three");
    Access::setBudget(content,8); Access::setSourceBudget(content,3); Access::setWaveMethod(content,2);
    for (int id=1;id<=7;++id) {
        Access::setConfiguration(content,id);
        require(Access::configurationLabel(content,id)==juce::String::fromUTF8(labels[static_cast<std::size_t>(id-1)]),
            "WAV configuration labels/order do not match the engine enum");
        require(Access::sccControlsMatch(content,id<=5), "SCC settings must be marked not applicable only for the two OPLL-only configurations");
        require(Access::budgetText(content)=="8" && Access::sourceBudget(content)==3 && Access::waveMethod(content)==2,
            "configuration changes must retain inactive SCC settings for returning to SCC");
        if (id!=1) for (int strategy=1;strategy<=5;++strategy) {
            Access::setStrategy(content,strategy);
            require(Access::strategiesEnabled(content) && Access::strategy(content)==strategy,
                "every two-channel configuration must expose all five real strategies");
        }
    }
    const auto previous_scale=UiScale::active_percent;
    const auto* captures=std::getenv("MGSTC_PATCHSLIDE_SCREENSHOTS");
    for (const int scale:{75,100,125}) {
        UiScale::setActivePercent(scale);
        content.setSize(UiScale::sx(1080),UiScale::sx(900)); content.resized();
        require(Access::buttonsInside(content) && Access::longConfigurationLayout(content),
            "new long configuration labels and all settings must fit at every supported scale");
        if (captures) {
            juce::File directory(juce::String::fromUTF8(captures));
            require(directory.createDirectory().wasOk(), "cannot create WAV UI screenshot directory");
            auto output=directory.getChildFile("wav-patchslide-"+juce::String(scale)+".png").createOutputStream();
            require(output && juce::PNGImageFormat().writeImageToStream(content.createComponentSnapshot(content.getLocalBounds()),*output),
                "cannot render WAV PatchSlide UI verification image");
        }
    }
    UiScale::setActivePercent(previous_scale);
}

bool havePatchSlideUiDatabase() {
    const auto* configured=std::getenv("MGSTC_PATCHSLIDE_TEST_DB_DIR");
    const auto directory=configured ? std::filesystem::path(configured) : mgstc::engine::PatchSlideDatabase::defaultDirectory();
    const bool present=std::filesystem::is_regular_file(directory/"patchslide.sqlite")
        && std::filesystem::is_regular_file(directory/"patchslide_search.sqlite")
        && std::filesystem::is_regular_file(directory/"manifest.json");
    require(present || !configured, "explicitly configured PatchSlide UI test DB is missing");
    if (!present) std::cout << "Actual PatchSlide WAV UI worker skipped (optional DB not installed).\n";
    return present;
}

void testCompositeWavActualUiWorkerAndApply(
    mgstc::engine::CompositeWavConfiguration configuration = mgstc::engine::CompositeWavConfiguration::Scc) {
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    using WavAccess = mgstc::app::CompositeWavConversionTestAccess;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    auto original = mgstc::engine::defaultCompositeTimbre();
    original.name = "Before actual conversion";
    require(processor.replacePluginState(documentFrom(original, 0, {})),
        "seed actual conversion test with matching VST3 program state");
    processEmpty(processor, 512);
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {}, [](std::uint8_t) {},
        [](juce::Component*) {}, [] {}, original);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto previous = EditorAccess::sound(editor);
    require(sameAuthoringSound(processor.copyPluginState().sound, previous),
        "actual conversion editor baseline matches committed VST3 state");
    auto pcm = std::make_shared<mgstc::engine::SourcePcm>();
    pcm->sample_rate = 48'000; pcm->channels = 1; pcm->bit_depth = 32;
    pcm->sample_format = mgstc::engine::SourceSampleFormat::FloatPcm;
    pcm->mono_samples.resize(9'600);
    pcm->interleaved_samples.resize(9'600);
    for (std::size_t i = 0; i < pcm->mono_samples.size(); ++i) {
        const auto value = static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 220.0 * i / pcm->sample_rate));
        pcm->mono_samples[i] = value;
        pcm->interleaved_samples[i] = value;
    }
    bool applied = false;
    mgstc::app::CompositeWavConversionContent content(
        [&](const mgstc::engine::CompositeTimbre& converted, std::function<void()> close) {
            applied = true;
            EditorAccess::applyWave(editor, converted);
            if (close) close();
        }, context.pcmPreview(), context.backgroundTasks(),
        std::getenv("MGSTC_PATCHSLIDE_TEST_DB_DIR") ? std::filesystem::path(std::getenv("MGSTC_PATCHSLIDE_TEST_DB_DIR")) : std::filesystem::path{});
    EditorAccess::bindWaveAudition(editor, content);
    WavAccess::source(content, pcm);
    WavAccess::setConfiguration(content, static_cast<int>(configuration) + 1);
    const bool uses_scc=mgstc::engine::configurationUsesScc(configuration);
    if (!uses_scc) {
        WavAccess::setStrategy(content, 5);
        WavAccess::setPreference(content, 3);
        WavAccess::setPitch(content, "220");
    }
    WavAccess::setWaveMethod(content, 2);
    WavAccess::setBudget(content, uses_scc ? 8 : 0);
    require(WavAccess::sourceBudget(content) == 0, "source limit defaults to automatic");
    WavAccess::setSourceBudget(content, 1);
    WavAccess::clickAnalyze(content);
    for (int wait = 0; wait < 400 && !WavAccess::analysis(content); ++wait)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    require(WavAccess::analysis(content) != nullptr, "Analyze button completes bounded source analysis on worker");
    require(WavAccess::analysisMatches(content)
            && WavAccess::status(content).contains("解析結果")
            && WavAccess::status(content).contains("信頼度"),
        "worker completion exposes inspectable F0/key-off confidence before conversion");
    WavAccess::setKeyOff(content, "0.200");
    require(WavAccess::analysisMatches(content), "manual key-off correction keeps pitch/source analysis reusable");
    WavAccess::clickConvert(content);
    // Unoptimized Debug PCM candidate evaluation can exceed 30 seconds.
    // Keep a finite worker-completion wait without imposing a Release-speed
    // requirement on this functional transaction test.
    for (int wait = 0; wait < 15000 && !WavAccess::hasResult(content); ++wait) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        if (!WavAccess::loading(content) && !WavAccess::hasResult(content)) {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
            break;
        }
    }
    const auto conversion_failure=std::string("Convert button failed to publish actual result: ")+WavAccess::status(content).toStdString();
    require(WavAccess::hasResult(content),conversion_failure.c_str());
    std::set<std::array<std::uint8_t, 32>> source_waves;
    const auto& converted_tone = *WavAccess::result(content)->composite_tone;
    for (const auto& layer : converted_tone.layers) {
        if (layer.source != mgstc::engine::TimbreSource::Scc) continue;
        if (layer.base_timbre) source_waves.insert(layer.base_timbre->scc_waveform);
        for (const auto& event : layer.timbre_automation) {
            if (event.kind != mgstc::engine::EnvelopeEventKind::Timbre) continue;
            const auto* ref = mgstc::engine::findEmbeddedTimbreSnapshot(converted_tone, event.target_library_id);
            require(ref != nullptr, "converted UI source resolves");
            source_waves.insert(ref->scc_waveform);
        }
    }
    if (uses_scc) require(source_waves.size() == 1, "UI source limit reaches optimizer independently of total Bank limit");
    else {
        require(source_waves.empty() && WavAccess::result(content)->resource_plan.scc_waveforms == 0
            && converted_tone.layers.size() == 2
            && std::all_of(converted_tone.layers.begin(), converted_tone.layers.end(),
                [](const auto& layer) { return layer.source == mgstc::engine::TimbreSource::Opll; }),
            "OPLL-only UI conversion ignores disabled zero SCC budget and actually creates two OPLL channels");
        require(mgstc::engine::buildCompositePlaybackPlan(converted_tone).voice_capacity == 4,
            "two OPLL channels share the real nine-channel chip instead of independent chips");
    }
    require(EditorAccess::hasWavePreview(editor) && sameAuthoringSound(EditorAccess::sound(editor), previous)
            && sameAuthoringSound(processor.copyPluginState().sound, previous),
        "actual direct-periodic conversion publishes candidate for performance without committing it");
    // Deliberately keep the candidate pending: Apply must commit directly even
    // when the host has not consumed another block after worker completion.
    const auto apply_compiles = Access::stateCompileCount(processor);
    WavAccess::clickApply(content);
    require(Access::stateCompileCount(processor) == apply_compiles + 1,
        "Apply submits one converted program without an obsolete original-program restore");
    require(applied && EditorAccess::sound(editor) != previous,
        "Apply control sends actual converted result through shared editor transaction");
    require(processor.copyPluginState().sound == EditorAccess::sound(editor),
        "actual WAV conversion is reflected in VST3 Plugin State");
    processEmpty(processor, 512);
    EditorAccess::undo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), previous) && sameAuthoringSound(processor.copyPluginState().sound, previous),
        "Undo restores pre-conversion authoring and VST3 program state");
    processEmpty(processor, 512);
    EditorAccess::redo(editor);
    require(processor.copyPluginState().sound == EditorAccess::sound(editor),
        "Redo restores actual converted sound in VST3 Plugin State");
    processEmpty(processor, 512);
}

void testWavMorphPlanVstStateAndReediting() {
    using namespace mgstc::engine;
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    auto pcm = std::make_shared<SourcePcm>();
    pcm->sample_rate = 48'000; pcm->channels = 1; pcm->bit_depth = 32;
    pcm->sample_format = SourceSampleFormat::FloatPcm;
    // Use the measured 0.25s benchmark source/budget that actually retains a
    // nonzero Morph plan. A static winner is legal for the old low-budget source.
    constexpr std::size_t fixture_frames = 12'000;
    constexpr std::size_t fixture_key_off = 8'640;
    constexpr double fixture_frequency = 261.625565;
    for (std::size_t i = 0; i < fixture_frames; ++i) {
        const double t = static_cast<double>(i) / 48'000;
        const double attack = std::min(1.0, t / .012);
        const double release = i < fixture_key_off ? 1.0
            : std::exp(-static_cast<double>(i - fixture_key_off) / (48'000 * .055));
        const double phase = 2 * std::numbers::pi * fixture_frequency * t;
        const auto value = static_cast<float>(.34 * attack * release
            * (.72 * std::sin(phase) + .21 * std::sin(2 * phase + .17)
                + .07 * std::sin(3 * phase + .41)));
        pcm->mono_samples.push_back(value); pcm->interleaved_samples.push_back(value);
    }
    SourceAnalysisOptions analysis_options; analysis_options.reference_pitch_hz = fixture_frequency;
    auto analysis = analyzeCompositeWaveSource(pcm, {0, pcm->mono_samples.size()}, analysis_options);
    require(analysis.analysis != nullptr, "WAV plan VST fixture analysis completes");
    CompositeWavConversionOptions options;
    options.max_scc_waveforms = 8; options.max_evaluations = 96;
    options.key_off_position = fixture_key_off;
    options.stagnation_limit = 0;
    options.loop_mode = CompositeWavLoopMode::Automatic;
    auto converted = convertCompositeWave(analysis.analysis, options);
    require(converted.composite_tone.has_value() && converted.morph_search.complete_comparisons > 0,
        "actual VST fixture conversion completes fair three-mode comparison");
    const auto confirmed = *converted.composite_tone;
    std::size_t confirmed_intervals{};
    for (const auto& layer : confirmed.layers)
        for (const auto& event : layer.timbre_automation)
            if (event.scc_morph.enabled && event.scc_morph.explicit_plan) ++confirmed_intervals;
    require(confirmed_intervals > 0, "actual converter freezes final mode and u/count placement in author data");
    const auto compiled = compileSccMorph(confirmed);
    const auto exported = formatMgsComposite(confirmed);
    require(compiled.valid && exported.valid(), "confirmed converter plan compiles for audition and MGSC");
    CompositeWavRenderOptions rendering;
    rendering.midi_note = 60; rendering.frame_count = fixture_frames; rendering.key_off_frame = fixture_key_off;
    const auto original_pcm = renderCompositeWav(confirmed, rendering);
    require(original_pcm.ok(), "confirmed converter plan uses actual Engine PCM for state parity");

    MgstcAudioProcessor processor;
    processor.prepareToPlay(48'000.0, 512);
    const auto original = processor.copyPluginState().sound;
    mgstc::plugin::PluginEditorContext context(processor);
    mgstc::app::EditorLink link;
    mgstc::app::CompositeEditorComponent editor(context, link,
        [](const juce::String&, std::optional<std::uint64_t>) {}, [] {}, [](std::uint8_t) {},
        [](juce::Component*) {}, [] {}, original);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    EditorAccess::applyWave(editor, confirmed);
    require(sameAuthoringSound(EditorAccess::sound(editor), confirmed) && sameAuthoringSound(processor.copyPluginState().sound, confirmed),
        "actual WAV three-mode output applies through shared editor and VST state");
    processEmpty(processor, 512);
    const auto stored = stateBytes(processor);
    // Remove every original-WAV/analysis/preview owner before reopening.
    analysis.analysis.reset(); pcm.reset(); converted = {};
    MgstcAudioProcessor restored;
    restored.prepareToPlay(48'000.0, 512);
    restored.setStateInformation(stored.getData(), static_cast<int>(stored.getSize()));
    processEmpty(restored, 512);
    const auto restored_sound = restored.copyPluginState().sound;
    require(sameAuthoringSound(restored_sound, confirmed), "VST state preserves confirmed plan without original WAV");
    require(compileSccMorph(restored_sound).timbre == compiled.timbre
            && formatMgsComposite(restored_sound).source == exported.source,
        "WAV-free VST load generates bit-identical SCC waves and MGSC output");
    require(renderCompositeWav(restored_sound, rendering).stereo_pcm == original_pcm.stereo_pcm,
        "WAV-free VST state regenerates bit-identical actual Engine PCM");
    {
        std::unique_ptr<juce::AudioProcessorEditor> recreated(restored.createEditor());
        require(recreated != nullptr, "VST editor recreation succeeds with confirmed WAV morph plan");
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        require(sameAuthoringSound(restored.copyPluginState().sound, confirmed),
            "VST editor open/close hydration preserves saved u/count plan");
    }
    EditorAccess::undo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), original) && sameAuthoringSound(processor.copyPluginState().sound, original),
        "Undo of actual WAV mode selection restores complete prior VST author state");
    processEmpty(processor, 512);
    EditorAccess::redo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), confirmed) && sameAuthoringSound(processor.copyPluginState().sound, confirmed),
        "Redo restores converter-confirmed plans exactly");
    processEmpty(processor, 512);

    const auto original_base = *confirmed.layers.front().base_timbre;
    // The optimizer may retain a redundant embedded copy of the layer's base.
    // Exercise the separate base-only picker precondition without changing any
    // saved Morph plan, layer base or other source waveform.
    auto picker_source = confirmed;
    std::erase_if(picker_source.embedded_timbres, [&](const auto& snapshot) {
        return snapshot.library_id == original_base.library_id;
    });
    require(renderCompositeWav(picker_source, rendering).stereo_pcm == original_pcm.stereo_pcm,
        "base-only picker setup preserves the converter-confirmed actual Engine PCM");
    EditorAccess::applyWave(editor, picker_source);
    processEmpty(processor, 512);
    const auto replacement = std::find_if(confirmed.embedded_timbres.begin(), confirmed.embedded_timbres.end(),
        [&](const auto& snapshot) {
            return snapshot.source == TimbreSource::Scc && snapshot.library_id != original_base.library_id;
        });
    require(replacement != confirmed.embedded_timbres.end(), "base reassignment fixture has a distinct existing SCC source");
    require(std::none_of(picker_source.embedded_timbres.begin(), picker_source.embedded_timbres.end(),
        [&](const auto& snapshot) { return snapshot.library_id == original_base.library_id; }),
        "old WAV base exists only in its layer before the actual assignment");
    const auto base_history = EditorAccess::historySize(editor);
    const auto base_state = stateBytes(processor);
    EditorAccess::assignBase(editor, 0, replacement->library_id);
    const auto reassigned = EditorAccess::sound(editor);
    const auto* retained_base = findEmbeddedTimbreSnapshot(reassigned, original_base.library_id);
    require(reassigned.layers.front().base_timbre->library_id == replacement->library_id
            && retained_base && *retained_base == original_base,
        "actual base picker retains the displaced snapshot still referenced by explicit @0");
    require(reassigned.layers.front().timbre_automation == confirmed.layers.front().timbre_automation,
        "base picker preserves explicit @ author intent and unchanged confirmed WAV plans");
    const auto conflict = mgsCompositeCommandConflict(reassigned);
    const auto reassigned_morph = compileSccMorph(reassigned);
    if (!reassigned_morph.valid || !mgsCompositeHasOnlyCommandConflicts(reassigned)) {
        std::fprintf(stderr, "WAV reassigned morph=%d error=%s conflict=%s\n",
            reassigned_morph.valid, reassigned_morph.error.c_str(), conflict ? conflict->c_str() : "none");
        for (const auto& issue : formatMgsComposite(reassigned).issues)
            std::fprintf(stderr, "WAV reassigned: %s\n", issue.c_str());
    }
    require(reassigned_morph.valid && mgsCompositeHasOnlyCommandConflicts(reassigned),
        "base reassignment retains every resolvable WAV source and confirmed plan");
    require(conflict && conflict->find("ct 0") != std::string::npos
            && conflict->find("@") != std::string::npos
            && conflict->find("自動追加") != std::string::npos
            && !formatMgsComposite(reassigned).valid(),
        "a different implicit base and authored @0 cannot both be emitted in one zone");
    require(sameAuthoringSound(processor.copyPluginState().sound, picker_source)
            && sameBlock(base_state, stateBytes(processor)),
        "a new invalid authoring edit cannot replace the valid Processor snapshot");
    require(EditorAccess::historySize(editor) == base_history + 1,
        "actual base source reassignment creates one author history transaction");
    processEmpty(processor, 512);
    const auto legacy_bytes = mgstc::plugin::serializePluginState(documentFrom(reassigned, 0, {}));
    auto legacy_processor = std::make_unique<MgstcAudioProcessor>();
    legacy_processor->prepareToPlay(48'000.0, 512);
    legacy_processor->setStateInformation(legacy_bytes.data(), static_cast<int>(legacy_bytes.size()));
    require(sameAuthoringSound(legacy_processor->copyPluginState().sound, reassigned)
            && !legacy_processor->editorProgramReady()
            && peakOf(captureHostNotePcm(*legacy_processor, 4096)) == 0,
        "legacy WAV State retains the displaced base and confirmed plans while blocking audio");
    const auto reassigned_blob = stateBytes(*legacy_processor);
    const auto reassigned_parse = mgstc::plugin::parsePluginBankState(
        reassigned_blob.getData(), reassigned_blob.getSize());
    require(reassigned_parse.status == mgstc::plugin::PluginStateStatus::Ok
            && sameAuthoringSound(mgstc::plugin::projectPluginBankState(reassigned_parse.document).sound, reassigned),
        "retained old base and confirmed plans survive WAV-free Plugin State serialization");
    EditorAccess::undo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), picker_source) && sameAuthoringSound(processor.copyPluginState().sound, picker_source),
        "Undo of base selection removes the retained copy and restores original confirmed WAV state");
    processEmpty(processor, 512);
    EditorAccess::redo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), reassigned)
            && sameAuthoringSound(processor.copyPluginState().sound, picker_source),
        "Redo retains invalid author data for repair without publishing an invalid program");
    processEmpty(processor, 512);
    EditorAccess::assignBase(editor, 0, replacement->library_id);
    require(sameAuthoringSound(EditorAccess::sound(editor), reassigned)
            && EditorAccess::historySize(editor) == base_history + 1,
        "reselecting the same base neither duplicates retained sources nor adds history");
    processEmpty(processor, 512);
    EditorAccess::assignBase(editor, 0, {});
    const auto reset_base = EditorAccess::sound(editor);
    if (const auto reset_issue = mgsCompositeCommandConflict(reset_base))
        std::fprintf(stderr, "WAV base reset: %s\n", reset_issue->c_str());
    require(!reset_base.layers.front().base_timbre
            && findEmbeddedTimbreSnapshot(reset_base, original_base.library_id)
            && reset_base.layers.front().timbre_automation == confirmed.layers.front().timbre_automation
            && compileSccMorph(reset_base).valid && mgsCompositeHasOnlyCommandConflicts(reset_base)
            && !formatMgsComposite(reset_base).valid()
            && sameAuthoringSound(processor.copyPluginState().sound, picker_source),
        "base reset retains explicit WAV sources and plans but rejects the conflicting fallback base");
    processEmpty(processor, 512);
    EditorAccess::undo(editor); // reset -> reassigned
    processEmpty(processor, 512);
    EditorAccess::undo(editor); // reassigned -> base-only picker source
    require(sameAuthoringSound(EditorAccess::sound(editor), picker_source) && sameAuthoringSound(processor.copyPluginState().sound, picker_source),
        "Undo of base reset and reassignment restores the complete base-only picker input");
    processEmpty(processor, 512);
    if (picker_source != confirmed) EditorAccess::undo(editor); // remove redundant-copy setup
    require(sameAuthoringSound(EditorAccess::sound(editor), confirmed) && sameAuthoringSound(processor.copyPluginState().sound, confirmed),
        "Undo of base reset and reassignment restores complete WAV-free conversion state");
    processEmpty(processor, 512);

    const EnvelopeEvent* selected = nullptr;
    for (const auto& event : confirmed.layers.front().timbre_automation)
        if (event.scc_morph.explicit_plan) { selected = &event; break; }
    require(selected != nullptr, "owned-wave edit test has a confirmed destination");
    auto changed_wave = *findEmbeddedTimbreSnapshot(confirmed, selected->target_library_id);
    changed_wave.scc_waveform[5] ^= 1;
    const auto history_cursor_before = EditorAccess::historyCursor(editor);
    link.publishOwned(changed_wave);
    EditorAccess::pollOwned(editor);
    const auto changed = EditorAccess::sound(editor);
    std::size_t retained_intervals{};
    for (const auto& layer : changed.layers)
        for (const auto& event : layer.timbre_automation)
            if (event.scc_morph.explicit_plan) ++retained_intervals;
    require(retained_intervals < confirmed_intervals && changed != confirmed
            && sameAuthoringSound(processor.copyPluginState().sound, changed),
        "actual owned SCC waveform edit invalidates dependent WAV plans and republishes VST state");
    require(compileSccMorph(changed).valid
            && EditorAccess::historyCursor(editor) == history_cursor_before + 1
            && EditorAccess::historySize(editor) == history_cursor_before + 2,
        "edited WAV endpoints regenerate through common DSP with one Undo transaction and truncate the old Redo branch");
    processEmpty(processor, 512);
    EditorAccess::undo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), confirmed) && sameAuthoringSound(processor.copyPluginState().sound, confirmed),
        "Undo of waveform editing restores original waves and confirmed WAV plans");
    processEmpty(processor, 512);
    EditorAccess::redo(editor);
    require(sameAuthoringSound(EditorAccess::sound(editor), changed) && sameAuthoringSound(processor.copyPluginState().sound, changed),
        "Redo preserves invalidated plan state after waveform editing");
    processEmpty(processor, 512);
}

void testTemporaryCompositePreviewPreservesState() {
    MgstcAudioProcessor processor;
    const auto before = stateBytes(processor);
    auto preview = processor.copyPluginState().sound;
    preview.name = "temporary-manual-y-preview";
    std::uint8_t capacity = 0;
    require(processor.previewEditorComposite(preview, true, capacity),
        "temporary composite preview compiles");
    require(capacity >= 1, "temporary preview has a voice");
    require(sameBlock(before, stateBytes(processor)),
        "temporary preview does not change plugin state");
    require(processor.copyPluginState().sound.name != preview.name,
        "temporary preview does not replace processor sound");
    require(processor.editorRestoreCommittedProgram(),
        "temporary preview restores committed program");
    require(sameBlock(before, stateBytes(processor)),
        "restoring temporary preview preserves plugin state");
}

void testPatchSlideUiOwnershipAndModal() {
    using namespace mgstc::engine;
    using mgstc::app::PatchSlideApplyContent;
    MgstcAudioProcessor processor;
    processor.prepareToPlay(48000.0,512);
    const auto before=stateBytes(processor);
    auto stock=processor.editorPatchSlideStock();
    stock->add("transient_candidate");
    require(sameBlock(before,stateBytes(processor)),"Stock entered serialized Plugin State");
    {mgstc::plugin::PluginEditorContext context(processor);
     require(context.patchSlideStock()==stock,"Editor context has a different stock owner");}
    {mgstc::plugin::PluginEditorContext context(processor);
     require(context.patchSlideStock()->contains("transient_candidate"),"Context recreation lost stock");}
    MgstcAudioProcessor independent;
    independent.setStateInformation(before.getData(),static_cast<int>(before.getSize()));
    require(independent.editorPatchSlideStock()->ids().empty(),"Restored or independent instance inherited stock");
    auto document=processor.copyPluginState();
    require(processor.replacePluginState(document) && stock->contains("transient_candidate"),"DAW state restore cleared runtime stock");
    std::weak_ptr<mgstc::app::PatchSlideStock> lifetime;
    {auto owner=std::make_unique<MgstcAudioProcessor>();lifetime=owner->editorPatchSlideStock();}
    require(lifetime.expired(),"Stock survived instance destruction");
    const auto find=[](const auto& self,juce::Component& parent)->mgstc::app::CompositeEditorComponent* {
        if(auto* editor=dynamic_cast<mgstc::app::CompositeEditorComponent*>(&parent))return editor;
        for(auto* child:parent.getChildren())if(auto* found=self(self,*child))return found;
        return nullptr;
    };
    processEmpty(processor,512);
    std::unique_ptr<juce::AudioProcessorEditor> view(processor.createEditor());
    auto* editor=find(find,*view);require(editor!=nullptr,"Composite editor absent");
    PatchSlideCandidate candidate;candidate.patch_a=0;candidate.patch_b=5;candidate.change_count=1;
    candidate.hold_a_steps=1;candidate.hold_pattern="h1";candidate.candidate_id="modal_candidate";
    auto sound=makePatchSlideTimbre(candidate);require(sound.has_value(),"Modal candidate invalid");
    const auto initial=processor.copyPluginState().sound;
    const auto modalCount=juce::Component::getNumCurrentlyModalComponents();
    processEmpty(processor,512);
    editor->requestApplyPatchSlide(*sound);
    auto* dialog=dynamic_cast<ModalDialogWindow*>(juce::Component::getCurrentlyModalComponent());
    require(dialog && juce::Component::getNumCurrentlyModalComponents()==modalCount+1,"Apply selection is not modal");
    auto* content=dynamic_cast<PatchSlideApplyContent*>(dialog->getContentComponent());
    require(content && content->sourceName()==juce::String::fromUTF8(sound->name.c_str()),"Dialog lost the immutable source name");
    require(content->targetControl().getNumItems()>0,"Dialog has no original target choices");
    processEmpty(processor,512);
    editor->requestApplyPatchSlide(*sound);
    require(juce::Component::getNumCurrentlyModalComponents()==modalCount+1,"Duplicate apply dialog appeared");
    content->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    require(juce::Component::getNumCurrentlyModalComponents()==modalCount && sameAuthoringSound(initial,processor.copyPluginState().sound),"Escape changed the document or leaked modal state");
    processEmpty(processor,512);
    editor->requestApplyPatchSlide(*sound);
    dialog=dynamic_cast<ModalDialogWindow*>(juce::Component::getCurrentlyModalComponent());
    content=dynamic_cast<PatchSlideApplyContent*>(dialog->getContentComponent());
    content->targetControl().setSelectedId(content->targetControl().getNumItems(),juce::sendNotificationSync);
    content->targetControl().keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    processEmpty(processor,512);
    editor=find(find,*view);require(editor!=nullptr,"Editor vanished after modal confirmation");
    const auto modal_failure = std::string("Enter did not apply the original add-layer choice; expected=")
        + std::to_string(initial.layers.size()+1) + "; processor=" + std::to_string(processor.copyPluginState().sound.layers.size())
        + "; editor=" + std::to_string(editor->workingTimbre().layers.size())
        + "; modal_count=" + std::to_string(juce::Component::getNumCurrentlyModalComponents())
        + "; status=" + mgstc::app::CompositeEditorComponentTestAccess::patchSlideStatus(*editor).toStdString();
    require(processor.copyPluginState().sound.layers.size()==initial.layers.size()+1,modal_failure.c_str());
    juce::Component parent;parent.setVisible(true);
    const auto after=processor.copyPluginState().sound;
    editor->requestApplyPatchSlide(*sound,&parent);parent.setVisible(false);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    require(juce::Component::getNumCurrentlyModalComponents()==modalCount && sameAuthoringSound(after,processor.copyPluginState().sound),"Hiding the library owner did not cancel cleanly");
    processEmpty(processor,512);
    editor->requestApplyPatchSlide(*sound);
    auto changed=processor.copyPluginState();changed.sound.name="Restored while modal";
    require(processor.replacePluginState(changed),"Restore while modal failed");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    if(auto* pending=dynamic_cast<ModalDialogWindow*>(juce::Component::getCurrentlyModalComponent())) {
        if(auto* c=dynamic_cast<PatchSlideApplyContent*>(pending->getContentComponent()))c->keyPressed(juce::KeyPress(juce::KeyPress::returnKey));
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    require(processor.copyPluginState().sound.name==changed.sound.name,"Stale modal overwrote a restored host document");
    editor=find(find,*view);require(editor!=nullptr,"Restored editor absent");
    processEmpty(processor,512);
    editor->requestApplyPatchSlide(*sound);view.reset();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    require(juce::Component::getNumCurrentlyModalComponents()==modalCount,"Editor destruction leaked its modal dialog");
    view.reset(processor.createEditor());require(stock==processor.editorPatchSlideStock() && stock->contains("transient_candidate"),"Actual editor recreation lost stock");
    view.reset();
}

void testPatchSlideSharedEditorTransactions() {
    using namespace mgstc::engine;
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    const auto makeSound = [](bool second) {
        PatchSlideCandidate candidate;
        candidate.candidate_id = second ? "slide_14_0_h2" : "slide_0_5_14_h12";
        candidate.patch_a = second ? 14 : 0;
        candidate.patch_b = second ? 0 : 5;
        candidate.hold_a_steps = second ? 2 : 1;
        candidate.hold_pattern = second ? "h2" : "h12";
        if (!second) {
            candidate.change_count = 2;
            candidate.patch_c = 14;
            candidate.hold_b_steps = 2;
        }
        candidate.tags = {"Bright", "Metallic"};
        auto sound = makePatchSlideTimbre(candidate);
        require(sound.has_value(), "PatchSlide test sound expands without opening a database");
        return *sound;
    };
    const auto slide = makeSound(false);
    const auto other_slide = makeSound(true);
    const auto find = [](const auto& self, juce::Component& parent)
        -> mgstc::app::CompositeEditorComponent* {
        if (auto* editor = dynamic_cast<mgstc::app::CompositeEditorComponent*>(&parent))
            return editor;
        for (int index = 0; index < parent.getNumChildComponents(); ++index)
            if (auto* found = self(self, *parent.getChildComponent(index))) return found;
        return nullptr;
    };
    MgstcAudioProcessor processor;
    auto original = defaultCompositeTimbre();
    original.name = "PatchSlide destination";
    original.tags = {"Keep original metadata"};
    original.memo = "Keep SCC, PSG and unrelated channel settings";
    original.favorite = true;
    original.layers[2].channel = 3;
    original.layers[2].envelope_number = 9;
    require(processor.replacePluginState(documentFrom(original, 0, {})), "Seed PatchSlide destination");
    processor.prepareToPlay(48'000.0, 512);
    processEmpty(processor, 512);
    MgstcAudioProcessor independent;
    independent.prepareToPlay(48'000.0, 512);
    const auto independent_state = stateBytes(independent);
    std::unique_ptr<juce::AudioProcessorEditor> view(processor.createEditor());
    auto* plugin_editor = dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(view.get());
    require(plugin_editor != nullptr, "PatchSlide uses the real shared VST3 editor");
    auto* editor = find(find, *view);
    require(editor != nullptr, "PatchSlide shared composite editor is connected");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto before = editor->workingTimbre();
    const auto before_state = stateBytes(processor);
    const auto history_before = EditorAccess::historySize(*editor);
    const auto cursor_before = EditorAccess::historyCursor(*editor);
    require(before.layers.size() == 3, "PatchSlide fixture retains all three chip sources");

    const auto preview = [&](const CompositeTimbre& sound) {
        ImportedToneCandidate imported;
        imported.source_format = "OPLL PatchSlide";
        imported.type = ImportedToneType::Composite;
        imported.default_register_as = ImportRegisterAs::Composite;
        imported.data = sound;
        editor->auditionImportedCandidate(imported);
        processEmpty(processor, 512);
        require(Access::plan(processor).audible_layers.size() == 1
                && Access::plan(processor).audible_layers.front().source == TimbreSource::Opll,
                "PatchSlide preview reaches the existing OPLL runtime");
        require(sameBlock(before_state, stateBytes(processor))
                && sameAuthoringSound(editor->workingTimbre(), before)
                && sameAuthoringSound(plugin_editor->copyWorkingComposite(), before),
                "PatchSlide preview preserves working sound and Plugin State");
        require(EditorAccess::historySize(*editor) == history_before
                && EditorAccess::historyCursor(*editor) == cursor_before,
                "Changing PatchSlide preview creates no Undo transaction");
    };
    preview(slide);
    preview(other_slide);
    editor->stopImportedPreview();
    processEmpty(processor, 512);
    require(sameBlock(before_state, stateBytes(processor))
            && Access::plan(processor).audible_layers.size() == 3,
            "Stopping PatchSlide preview restores the full committed program");
    require(!editor->applyPatchSlideAt(slide, 0)
            && !editor->applyPatchSlideAt(slide, before.layers.size() + 1),
            "PatchSlide application cannot overwrite PSG or use an invalid layer index");
    require(sameBlock(before_state, stateBytes(processor))
            && EditorAccess::historySize(*editor) == history_before,
            "Rejected PatchSlide targets leave state and history intact");
    preview(other_slide);
    require(editor->applyPatchSlideAt(slide, 2), "Confirmed PatchSlide replaces the selected OPLL channel");
    processEmpty(processor, 512);
    const auto applied = editor->workingTimbre();
    require(applied.layers.size() == before.layers.size()
            && applied.layers[0] == before.layers[0] && applied.layers[1] == before.layers[1],
            "PatchSlide replacement preserves SCC and PSG layers");
    auto expected_layer = slide.layers.front();
    expected_layer.channel = before.layers[2].channel;
    expected_layer.envelope_number = before.layers[2].envelope_number;
    require(applied.layers[2] == expected_layer,
            "PatchSlide replacement retains selected channel and envelope allocation");
    require(applied.name == before.name && applied.tags == before.tags
            && applied.memo == before.memo && applied.favorite == before.favorite,
            "PatchSlide replacement preserves the edited composite metadata");
    require(EditorAccess::historySize(*editor) == history_before + 1
            && EditorAccess::historyCursor(*editor) == cursor_before + 1
            && sameAuthoringSound(processor.copyPluginState().sound, applied),
            "One PatchSlide apply is one Undo transaction and one committed native sound");
    const auto saved = stateBytes(processor);
    EditorAccess::undo(*editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(editor->workingTimbre(), before)
            && sameAuthoringSound(processor.copyPluginState().sound, before),
            "Undo restores pre-application composite in editor and Processor");
    EditorAccess::redo(*editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(editor->workingTimbre(), applied)
            && sameAuthoringSound(processor.copyPluginState().sound, applied),
            "Redo restores every PatchSlide event in editor and Processor");

    const auto append_history = EditorAccess::historyCursor(*editor);
    require(editor->applyPatchSlideAt(other_slide, applied.layers.size()), "PatchSlide can append an OPLL layer");
    processEmpty(processor, 512);
    const auto appended = editor->workingTimbre();
    require(appended.layers.size() == applied.layers.size() + 1
            && std::equal(applied.layers.begin(), applied.layers.end(), appended.layers.begin())
            && appended.layers.back().source == TimbreSource::Opll
            && appended.layers.back().channel != applied.layers[2].channel
            && appended.layers.back().envelope_number != applied.layers[2].envelope_number,
            "Append preserves existing layers and allocates a free OPLL channel and ENV");
    require(EditorAccess::historyCursor(*editor) == append_history + 1,
            "Appending a PatchSlide is one Undo transaction");
    EditorAccess::undo(*editor);
    processEmpty(processor, 512);
    require(sameAuthoringSound(editor->workingTimbre(), applied), "Undo removes only the appended PatchSlide layer");
    require(sameBlock(independent_state, stateBytes(independent)), "PatchSlide editor operations are instance-local");

    view.reset();
    processEmpty(processor, 512);
    view.reset(processor.createEditor());
    requireWorkingCompositeMatchesProcessor(view.get(), processor,
        "Recreated VST3 editor hydrates the committed PatchSlide sound");
    require(sameAuthoringSound(processor.copyPluginState().sound, applied),
            "Closing and reopening the editor retains native PatchSlide data");
    view.reset();

    MgstcAudioProcessor restored;
    restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    require(sameAuthoringSound(restored.copyPluginState().sound, applied),
            "Plugin State restores PatchSlide events without a DB lookup");
    restored.prepareToPlay(48'000.0, 512);
    const auto pcm = captureHostNotePcm(restored);
    require(peakOf(pcm) > 0.001, "Restored native PatchSlide composite plays through DAW MIDI without an editor");
    std::unique_ptr<juce::AudioProcessorEditor> restored_view(restored.createEditor());
    requireWorkingCompositeMatchesProcessor(restored_view.get(), restored,
        "Editor created after DB-independent state restore has the full PatchSlide timeline");
    require(sameBlock(independent_state, stateBytes(independent)),
            "Restoring another PatchSlide instance leaves the original independent instance unchanged");
    std::unique_ptr<juce::AudioProcessorEditor> independent_view(independent.createEditor());
    auto* independent_editor = find(find, *independent_view);
    require(independent_editor != nullptr, "Independent instance uses the same shared editor");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    const auto without_opll = independent_editor->workingTimbre();
    require(std::none_of(without_opll.layers.begin(), without_opll.layers.end(),
                [](const CompositeLayer& layer) { return layer.source == TimbreSource::Opll; }),
            "Fresh instance has no OPLL destination layer");
    require(independent_editor->applyPatchSlideAt(slide, without_opll.layers.size()),
            "PatchSlide appends when the composite has no OPLL layer");
    processEmpty(independent, 512);
    const auto first_opll = independent_editor->workingTimbre();
    require(first_opll.layers.size() == without_opll.layers.size() + 1
            && std::equal(without_opll.layers.begin(), without_opll.layers.end(), first_opll.layers.begin())
            && first_opll.layers.back().source == TimbreSource::Opll
            && first_opll.layers.back().channel == 0,
            "First OPLL application retains every existing layer and uses channel zero");
    require(sameAuthoringSound(processor.copyPluginState().sound, applied),
            "Applying PatchSlide in the second instance leaves the first instance unchanged");
}

void testEnvelopePatchSlideTransactions() {
    using namespace mgstc::engine;
    using EditorAccess = mgstc::app::CompositeEditorComponentTestAccess;
    PatchSlideCandidate candidate;
    candidate.candidate_id = "envelope_0_5_14_h12";
    candidate.patch_a = 0; candidate.patch_b = 5; candidate.patch_c = 14;
    candidate.change_count = 2; candidate.hold_a_steps = 1; candidate.hold_b_steps = 2; candidate.hold_pattern = "h12";
    auto original = defaultCompositeTimbre();
    original.name = "Envelope PatchSlide transaction";
    auto& layer = original.layers[2];
    SavedTimbreReference owned_original;
    owned_original.source = TimbreSource::Opll;
    owned_original.library_id = 0xff00000000000077ULL;
    owned_original.name = "Owned OPLL source";
    owned_original.opll_registers = encodeOpllPatch(defaultOpllPatch());
    layer.base_opll_rom.reset();
    layer.base_timbre = owned_original;
    original.embedded_timbres.push_back(owned_original);
    layer.envelope_timeline.length_counts = 12;
    layer.envelope_timeline.loop_start_count.reset(); layer.envelope_timeline.loop_end_count.reset();
    layer.volume_envelope.events = {{.kind=EnvelopeEventKind::Volume,.value=12,.count=0},
        {.kind=EnvelopeEventKind::Volume,.value=6,.count=6}};
    layer.pitch_envelope.events = {{.kind=EnvelopeEventKind::Pitch,.value=2,.count=1}};
    layer.timbre_automation = {{.kind=EnvelopeEventKind::Timbre,.value=3,.count=1,.timbre_pick=TimbrePick::OpllRom},
        {.kind=EnvelopeEventKind::Timbre,.value=8,.count=10,.timbre_pick=TimbrePick::OpllRom},
        {.kind=EnvelopeEventKind::RegisterWrite,.value=12,.secondary=3,.count=1}};
    MgstcAudioProcessor preview_processor, apply_processor;
    require(preview_processor.replacePluginState(documentFrom(original, 0, {}))
        && apply_processor.replacePluginState(documentFrom(original, 0, {})), "seed envelope PatchSlide processors");
    preview_processor.prepareToPlay(48'000.0,512); apply_processor.prepareToPlay(48'000.0,512);
    processEmpty(preview_processor,512); processEmpty(apply_processor,512);
    mgstc::plugin::PluginEditorContext preview_context(preview_processor), apply_context(apply_processor);
    mgstc::app::EditorLink preview_link, apply_link;
    mgstc::app::CompositeEditorComponent preview(preview_context, preview_link,
        [](const juce::String&,std::optional<std::uint64_t>){}, []{}, [](std::uint8_t){}, [](juce::Component*){}, []{}, original);
    mgstc::app::CompositeEditorComponent applied(apply_context, apply_link,
        [](const juce::String&,std::optional<std::uint64_t>){}, []{}, [](std::uint8_t){}, [](juce::Component*){}, []{}, original);
    MgstcAudioProcessor scope_processor;
    require(scope_processor.replacePluginState(documentFrom(original, 0, {})), "seed isolated scope-routing processor");
    scope_processor.prepareToPlay(48'000.0, 512);
    processEmpty(scope_processor, 512);
    mgstc::plugin::PluginEditorContext scope_context(scope_processor);
    mgstc::app::EditorLink scope_link;
    mgstc::app::CompositeEditorComponent scope_editor(scope_context, scope_link,
        [](const juce::String&,std::optional<std::uint64_t>){}, []{}, [](std::uint8_t){}, [](juce::Component*){}, []{}, original);
    EditorAccess::bindOwnedScopeTarget(scope_editor, owned_original, 2);
    EditorAccess::setOwnedCompositeScope(scope_editor, false);
    require(EditorAccess::ownedMonoLayer(scope_editor) == std::optional<std::size_t>(2),
        "owned Mono scope routes audition to the exact opened layer");
    const auto scope_authoring = scope_editor.workingTimbre();
    const auto scope_state = stateBytes(scope_processor);
    const auto scope_history = EditorAccess::historySize(scope_editor);
    EditorAccess::auditionOwnedNote(scope_editor, 60);
    if (EditorAccess::scheduledAuditionLayers(scope_editor) != std::vector<std::size_t>{2}) {
        const auto diagnostic = mgstc::engine::mgsCompositeAuthoringIssue(scope_editor.workingTimbre());
        std::fprintf(stderr, "owned scope ready=%d kind=%u issue=%s\n", scope_processor.editorProgramReady(),
            static_cast<unsigned>(scope_editor.workingTimbre().layers[2].volume_envelope.kind),
            diagnostic ? diagnostic->c_str() : "none");
    }
    require(EditorAccess::scheduledAuditionLayers(scope_editor) == std::vector<std::size_t>{2},
        "owned Mono audition schedules only the exact SCC/OPLL editor target layer");
    EditorAccess::releaseOwnedNote(scope_editor, 60);
    EditorAccess::setOwnedCompositeScope(scope_editor, true);
    require(!EditorAccess::ownedMonoLayer(scope_editor), "owned whole-composite scope removes the single-layer filter");
    EditorAccess::auditionOwnedNote(scope_editor, 60);
    require(EditorAccess::scheduledAuditionLayers(scope_editor) == std::vector<std::size_t>({0, 1, 2}),
        "owned Poly/whole-composite audition schedules each audible source layer");
    EditorAccess::releaseOwnedNote(scope_editor, 60);
    require(sameAuthoringSound(scope_editor.workingTimbre(), scope_authoring)
        && EditorAccess::historySize(scope_editor) == scope_history
        && sameBlock(scope_state, stateBytes(scope_processor)),
        "switching owned audition scope changes no authoring sound, Plugin State, or Undo history");
    const auto before = preview.workingTimbre();
    const auto before_state = stateBytes(preview_processor);
    const auto history = EditorAccess::historySize(preview);
    EditorAccess::beginEnvelopePatchSlide(preview,2); EditorAccess::beginEnvelopePatchSlide(applied,2);
    EditorAccess::envelopePatchSlide(preview,candidate,true);
    EditorAccess::envelopePatchSlide(applied,candidate,true,false,true);
    processEmpty(preview_processor,512); processEmpty(apply_processor,512);
    require(EditorAccess::hasWavePreview(preview)
        && sameAuthoringSound(EditorAccess::wavePreview(preview), applied.workingTimbre()),
        "whole preview and commit use the identical partial transformation");
    require(sameAuthoringSound(preview.workingTimbre(),before) && sameBlock(before_state,stateBytes(preview_processor))
        && EditorAccess::historySize(preview)==history, "envelope preview preserves authoring, history and Plugin State");
    const auto preview_pcm=captureAuditionPcm(preview_processor,8192);
    const auto applied_pcm=captureAuditionPcm(apply_processor,8192);
    require(peakOf(preview_pcm)>0.001 && hashPcm(preview_pcm)==hashPcm(applied_pcm),
        "whole preview PCM exactly matches committed PCM under identical editor attacks and engine conditions");
    const auto committed=applied.workingTimbre();
    require(committed.layers[0]==before.layers[0] && committed.layers[1]==before.layers[1]
        && committed.layers[2].volume_envelope==before.layers[2].volume_envelope
        && committed.layers[2].pitch_envelope==before.layers[2].pitch_envelope,
        "envelope apply preserves other sources, volume and pitch");
    require(EditorAccess::historySize(applied)==history+1, "envelope apply creates exactly one undo transaction");
    EditorAccess::undo(applied); processEmpty(apply_processor,512);
    require(sameAuthoringSound(applied.workingTimbre(),before), "envelope Undo restores full original events");
    EditorAccess::redo(applied); processEmpty(apply_processor,512);
    require(sameAuthoringSound(applied.workingTimbre(),committed), "envelope Redo restores partial replacement");
    EditorAccess::finishEnvelopePatchSlide(preview); processEmpty(preview_processor,512);
    require(!EditorAccess::hasWavePreview(preview) && sameAuthoringSound(preview.workingTimbre(),before)
        && sameBlock(before_state,stateBytes(preview_processor)), "closing envelope preview restores author program and committed state");
    EditorAccess::beginEnvelopePatchSlide(preview,2);
    EditorAccess::envelopePatchSlide(preview,candidate,false,true);
    processEmpty(preview_processor,512);
    require(EditorAccess::hasWavePreview(preview) && EditorAccess::wavePreview(preview).layers.size()==1,
        "standalone PatchSlide preview uses only the candidate");
    const auto before_compare_history = EditorAccess::historySize(preview);
    const auto before_compare_state = stateBytes(preview_processor);
    EditorAccess::previewEnvelopeOriginal(preview, false);
    require(EditorAccess::hasWavePreview(preview)
        && EditorAccess::wavePreview(preview) == *EditorAccess::envelopeQuerySource(preview, 2)
        && sameAuthoringSound(preview.workingTimbre(), before)
        && EditorAccess::historySize(preview) == before_compare_history
        && sameBlock(before_compare_state, stateBytes(preview_processor)),
        "A/B original in single mode auditions the resolved selected layer without changing edit state");
    EditorAccess::previewEnvelopeOriginal(preview, true);
    require(EditorAccess::hasWavePreview(preview) && EditorAccess::wavePreview(preview) == before
        && sameAuthoringSound(preview.workingTimbre(), before)
        && EditorAccess::historySize(preview) == before_compare_history
        && sameBlock(before_compare_state, stateBytes(preview_processor)),
        "A/B original in whole mode auditions the original full composite without changing edit state");
    EditorAccess::finishEnvelopePatchSlide(preview); processEmpty(preview_processor,512);
    EditorAccess::beginEnvelopePatchSlide(preview,2);
    EditorAccess::editName(preview,"New authoring while searching");
    EditorAccess::envelopePatchSlide(preview,candidate,true,false,true);
    require(preview.workingTimbre().name=="New authoring while searching" && !EditorAccess::envelopeCurrent(preview),
        "a stale envelope source cannot overwrite subsequent authoring");
    EditorAccess::finishEnvelopePatchSlide(preview);
    auto restored=before; restored.name="Host restored during envelope search";
    EditorAccess::beginEnvelopePatchSlide(preview,2);
    EditorAccess::restoreHostState(preview,restored);
    require(!EditorAccess::envelopeCurrent(preview) && !EditorAccess::hasWavePreview(preview)
        && sameAuthoringSound(preview.workingTimbre(),restored), "host restoration invalidates envelope search and temporary audition");
    auto looped=before; looped.layers[2].envelope_timeline.loop_start_count=0;
    looped.layers[2].envelope_timeline.loop_end_count=2;
    EditorAccess::restoreHostState(preview,looped);
    EditorAccess::beginEnvelopePatchSlide(preview,2);
    EditorAccess::envelopePatchSlide(preview,candidate,true);
    require(!EditorAccess::hasWavePreview(preview) && sameAuthoringSound(preview.workingTimbre(),looped),
        "unconfirmed loop conflict neither auditions a different loop nor commits");
    EditorAccess::approveEnvelopeLoop(preview,candidate);
    EditorAccess::envelopePatchSlide(preview,candidate,true);
    const auto approved=EditorAccess::wavePreview(preview);
    EditorAccess::envelopePatchSlide(preview,candidate,true,false,true);
    require(sameAuthoringSound(preview.workingTimbre(),approved), "approved loop settings are identical for preview and apply");
    EditorAccess::undo(preview);
    require(sameAuthoringSound(preview.workingTimbre(),looped), "one Undo restores the original loop together with original @/y");
    EditorAccess::finishEnvelopePatchSlide(preview);
    const auto modal_count = juce::Component::getNumCurrentlyModalComponents();
    EditorAccess::showEnvelopePatchSlide(preview, 2);
    require(EditorAccess::hasEnvelopePatchSlideWindow(preview), "envelope browser opens an owned modal window");
    EditorAccess::envelopePatchSlide(preview, candidate, true, true);
    require(EditorAccess::envelopeLoopConfirmationPending(preview), "trial playback opens explicit loop confirmation");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    EditorAccess::restoreHostState(preview, restored);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(30);
    require(!EditorAccess::hasEnvelopePatchSlideWindow(preview)
        && juce::Component::getNumCurrentlyModalComponents() == modal_count,
        "host restore closes both the envelope browser and its owned loop confirmation");
}

void testPluginSoundAuthority() {
    MgstcAudioProcessor reference;
    MgstcAudioProcessor shared;
    reference.prepareToPlay(48'000.0, 512);
    shared.prepareToPlay(48'000.0, 512);
    const auto baseline = captureHostNotePcm(reference);
    {
        PluginEditorContext context(shared);
        mgstc::app::SharedAuditionRequest request;
        const auto wave = mgstc::engine::generateSccPreset(
            mgstc::engine::SccWavePreset::Square,
            mgstc::engine::SccHarmonic::One);
        const auto patch = mgstc::engine::defaultOpllPatch();
        request.scc = &wave;
        request.opll = &patch;
        request.commit_scc = true;
        request.commit_opll = true;
        require(
            !context.audition().submitShared(request),
            "plugin shared audition does not replace the composite program");
        require(
            !shared.editorSharedProgramActive(),
            "shared audition is not plugin sound authority");
    }
    const auto after_shared = captureHostNotePcm(shared);
    require(
        hashPcm(baseline) == hashPcm(after_shared),
        "DAW MIDI still plays Composite after submitShared");

    MgstcAudioProcessor instance_a;
    MgstcAudioProcessor instance_b;
    instance_a.editorSetMasterVolumePercent(25);
    {
        PluginEditorContext context(instance_a);
        auto sound = instance_a.copyPluginState().sound;
        sound.name = "isolated-a";
        mgstc::app::CompositeAuditionRequest request;
        request.timbre = &sound;
        request.polyphonic = true;
        require(
            context.audition().submitComposite(request).ok,
            "instance A commits");
    }
    require(
        instance_a.copyPluginState().sound.name == "isolated-a",
        "A owns its composite");
    require(
        instance_b.copyPluginState().sound.name != "isolated-a",
        "instance B composite is independent");
    require(
        instance_b.editorMasterVolumePercent() == 100,
        "instance B master volume is independent");
    require(
        Access::scopeEnabled(instance_a) == false
            && Access::scopeEnabled(instance_b) == false,
        "scope is off without editors");

    auto* editor_a = instance_a.createEditor();
    auto* editor_b = instance_b.createEditor();
    require(
        Access::scopeEnabled(instance_a) && Access::scopeEnabled(instance_b),
        "each open editor enables only its instance scope");
    requireWorkingCompositeMatchesProcessor(
        editor_a,
        instance_a,
        "instance A editor rehydrates from A");
    requireWorkingCompositeMatchesProcessor(
        editor_b,
        instance_b,
        "instance B editor rehydrates from B");
    auto* plugin_a =
        dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(editor_a);
    auto* plugin_b =
        dynamic_cast<mgstc::plugin::MgstcAudioProcessorEditor*>(editor_b);
    require(plugin_a != nullptr && plugin_b != nullptr, "plugin editor types");
    require(
        plugin_a->copyWorkingComposite().name == "isolated-a"
            && plugin_b->copyWorkingComposite().name != "isolated-a",
        "instances rehydrate independently");
    delete editor_a;
    require(
        !Access::scopeEnabled(instance_a) && Access::scopeEnabled(instance_b),
        "closing A leaves B scope on");
    delete editor_b;
    require(
        !Access::scopeEnabled(instance_a)
            && !Access::scopeEnabled(instance_b),
        "closing both editors stops both scopes");
}

void testToneLibrarySessionFallback() {
    // Run last: startup fallback deliberately lasts until process exit.
    const auto lock_name = "MGSTCStartupLibraryLockTest_" + juce::Uuid().toString();
    juce::WaitableEvent holder_ready;
    juce::WaitableEvent release_holder;
    std::atomic<bool> holder_locked{};
    std::jthread holder([&] {
        juce::InterProcessLock held_lock(lock_name);
        holder_locked.store(held_lock.enter(1000));
        holder_ready.signal();
        if (holder_locked.load()) {
            static_cast<void>(release_holder.wait(10000));
            held_lock.exit();
        }
    });
    require(holder_ready.wait(2000) && holder_locked.load(),
            "startup recovery lock test holder acquires shared lock");
    juce::InterProcessLock startup_lock(lock_name);
    std::string error;
    const auto begin = std::chrono::steady_clock::now();
    const bool loaded = mgstc::app::initialiseToneLibrarySession(startup_lock, &error);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - begin).count();
    release_holder.signal();
    holder.join();
    require(!loaded && error == "failed to acquire shared tone library lock",
            "startup does not read the DB while another instance owns the library lock");
    require(elapsed_ms >= mgstc::app::kLibraryIpcLockTimeoutMs - 300
                && elapsed_ms < mgstc::app::kLibraryIpcLockTimeoutMs + 4000,
            "startup library lock uses the existing bounded timeout");
    require(startup_lock.enter(0), "startup lock is available after holder releases it");
    startup_lock.exit();
    error.clear();
    const auto snapshot = mgstc::app::loadToneLibraries(&error);
    const auto timbres = mgstc::app::loadSharedTimbreLibrary(&error);
    const auto composites =
        mgstc::app::loadSharedCompositeTimbreLibrary(&error);
    require(snapshot && snapshot->timbres.entries().empty()
                && snapshot->composites.entries().empty(),
            "disabled DB yields one empty combined library snapshot");
    require(timbres && timbres->entries().empty()
                && composites && composites->entries().empty(),
            "disabled DB yields empty libraries in all editors without reload errors");
    require(error.empty(), "disabled DB fallback does not repeat startup errors");
    require(!mgstc::app::persistTimbreLibrary(*timbres)
                && !mgstc::app::persistCompositeTimbreLibrary(*composites)
                && !mgstc::app::persistToneLibraries(*timbres, *composites),
            "disabled DB rejects every persistence path instead of replacing unreadable data");
    mgstc::app::ToneLibrarySnapshot available;
    mgstc::engine::TimbreLibraryEntry single;
    single.name = "Recovered OPLL";
    single.opll_registers = {0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
    const auto single_id = available.timbres.add(single, 1);
    auto sound = mgstc::engine::defaultCompositeTimbre();
    sound.name = "Recovered Composite";
    const auto composite_id = available.composites.add(sound, 1);
    mgstc::app::disableToneLibraryForSession(std::move(available));
    const auto recovered = mgstc::app::loadToneLibraries(&error);
    const auto recovered_singles = mgstc::app::loadSharedTimbreLibrary(&error);
    const auto recovered_composites =
        mgstc::app::loadSharedCompositeTimbreLibrary(&error);
    require(recovered && recovered->timbres.find(single_id)
                && recovered->composites.find(composite_id)
                && recovered_singles && recovered_singles->find(single_id)
                && recovered_composites && recovered_composites->find(composite_id),
            "partial startup snapshot remains available through every editor load path");
    require(recovered_singles->find(single_id)->opll_registers == single.opll_registers
                && recovered_composites->find(composite_id)->timbre.name == sound.name,
            "partial startup snapshot retains readable sound data and metadata");
    require(!mgstc::app::persistTimbreLibrary(*recovered_singles)
                && !mgstc::app::persistCompositeTimbreLibrary(*recovered_composites)
                && !mgstc::app::persistToneLibraries(*recovered_singles, *recovered_composites),
            "partial startup snapshot cannot overwrite rows that failed to load");
}

#include "vst3_program_metrics.inc"

void testSequenceFaultQuarantinesVst3Layer() {
    using namespace mgstc::engine;
    for (const bool delayed : {false, true}) {
        ProgramMetricHost host;
        auto& processor = host.processor;
        auto sound = psgOnlyTimbre();
        sound.layers.push_back(sccOnlyTimbre().layers.front());
        auto& psg = sound.layers.front();
        auto& scc = sound.layers.back();
        psg.start_delay_form = StartDelayForm::AbsoluteTicks;
        psg.start_delay_value = delayed ? 2 : 0;
        scc.start_delay_form = StartDelayForm::AbsoluteTicks;
        scc.start_delay_value = delayed ? 0 : 2;
        scc.volume_envelope.kind = EnvelopeKind::Sequence;
        scc.volume_envelope.events = {
            {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        };
        scc.envelope_timeline.length_counts = 1;
        scc.envelope_timeline.loop_start_count = 0;
        scc.envelope_timeline.loop_end_count = 1;
        require(processor.replacePluginState(documentFrom(sound, 0, {})),
            "load valid PSG and SCC layers");
        host.prepare();
        processor.editorRetainCompositeScope();
        Access::publishSequenceFaultFixture(processor, sound);
        host.render();

        const auto psg_track = Access::plan(processor).physicalTrack(0, 0);
        const auto scc_track = Access::plan(processor).physicalTrack(1, 0);
        const auto psg_bit = std::uint32_t{1} << psg_track;
        const auto scc_bit = std::uint32_t{1} << scc_track;
        auto& engine = processor.editorEngineForAnalysis();
        std::uint64_t fault_generation{};
        int faults = 0;
        int rejections = 0;
        const auto render = [&](int blocks) {
            double peak{};
            for (int block = 0; block < blocks; ++block)
                peak = std::max(peak, host.render());
            EngineNotice notice{};
            while (engine.pollNotice(notice)) {
                if (notice.type == EngineNoticeType::TrackSequenceFault) {
                    require(notice.track == psg_track
                            && notice.sequence_error == SequenceError::InstructionBudgetExceeded
                            && notice.generation != 0,
                        "the first fault identifies the PSG track, reason and Program generation");
                    ++faults;
                    fault_generation = notice.generation;
                } else if (notice.type == EngineNoticeType::CommandRejected
                            && notice.sequence_error == SequenceError::InstructionBudgetExceeded) {
                    require(notice.command == EngineCommandType::NoteOn
                            && notice.track == psg_track && notice.generation == fault_generation,
                        "rejection identifies the latched PSG track and its Program generation");
                    ++rejections;
                }
            }
            return peak;
        };

        host.noteOn();
        host.render();
        require(Access::scheduler(processor).isPending(delayed ? psg_track : scc_track)
                && !processor.editorAuditionBlockReason().empty(),
            "a real delayed layer is pending and blocks audition");
        const auto initial_peak = render(16);
        require(faults == 1 && rejections == 0 && engine.realtimeSequenceFaulted(psg_track),
            "first onset produces exactly one PSG budget fault");
        require(Access::isInactive(processor, psg_track) && Access::keyoffDue(processor, psg_track) == 0
                && Access::isActive(processor, scc_track) && initial_peak > 0.001
                && Access::scheduler(processor).pendingCount() == 0,
            "the healthy SCC layer remains audible and the PSG is inactive");

        auto scope = std::make_unique<OpllScopeFrame>();
        std::uint64_t cursor{};
        const auto checkMixedScope = [&] {
            require(processor.editorPollLatestOpllScope(*scope, cursor)
                    && scope->program_generation == fault_generation
                    && (scope->captured_track_mask & (psg_bit | scc_bit)) == scc_bit,
                "scope captures the SCC sibling and excludes the faulted PSG");
        };
        checkMixedScope();
        const auto note_generation = scope->track_note_generation[psg_track];
        double retry_peak{};
        for (int retry = 0; retry < 2; ++retry) {
            const auto log_start = Access::noteOnCount(processor);
            host.noteOff();
            host.noteOn();
            retry_peak = render(16);
            require(faults == 1 && rejections == retry + 1 && retry_peak > 0.001
                    && Access::isInactive(processor, psg_track)
                    && Access::isActive(processor, scc_track)
                    && Access::scheduler(processor).pendingCount() == 0,
                "same-track retry rejects the faulted layer and preserves the audible sibling");
            require(Access::noteOnCount(processor) == log_start + 1
                    && Access::logTrack(processor, log_start) == scc_track,
                "the rejected layer adds no onset record");
            checkMixedScope();
            require(scope->track_note_generation[psg_track] == note_generation,
                "rejected retry does not start a new PSG note generation");
        }

        const auto previous_context = scope->selection_context;
        const auto previous_sample_end = scope->sample_end;
        const auto log_before_fault_only = Access::noteOnCount(processor);
        constexpr int fault_only_note = 118; // PSG: 116, SCC: 121 (out of range).
        host.noteOff();
        host.noteOn(fault_only_note);
        render(16);
        require(faults == 1 && rejections == 3
                && Access::noteOnCount(processor) == log_before_fault_only
                && Access::scheduler(processor).pendingCount() == 0 && !engine.hasRealtimeWork(),
            "a note targeting only the faulted PSG produces no new DAW or engine work");
        checkMixedScope();
        require(scope->selection_context == previous_context
                && scope->sample_end > previous_sample_end,
            "a rejected fault-only note preserves the prior scope selection in newly rendered frames");

        host.noteOff(fault_only_note);
        // Service the bounded scope queue while the output DC blocker settles.
        // Otherwise the eight old frames fill it before the reload.
        for (int i = 0; i < 8; ++i) {
            render(16);
            static_cast<void>(processor.editorPollLatestOpllScope(*scope, cursor));
        }
        const auto stopped_peak = host.render();
        const auto pcm = createProgramMetricPcm();
        require(stopped_peak < 1.0e-5 && !engine.hasRealtimeWork()
                && processor.editorAuditionBlockReason().empty()
                && processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f),
            "last note-off clears work and restores editor audition after a fault");
        const auto preview_peak = host.render();
        require(preview_peak > 0.2, "the admitted editor audition produces PCM");
        processor.editorStopPcmPreview();
        host.midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
        host.render();
        require(!engine.hasRealtimeWork() && Access::scheduler(processor).pendingCount() == 0,
            "All Sound Off clears all remaining work and delayed events");

        auto repaired = psgOnlyTimbre();
        repaired.layers.front().start_delay_value = 0;
        require(processor.replacePluginState(documentFrom(repaired, 0, {})),
            "publish a healthy Program on the former fault track");
        host.render();
        require(!engine.realtimeSequenceFaulted(psg_track), "new Program clears the fault latch");
        host.noteOn();
        const auto recovered_peak = render(16);
        const bool captured = processor.editorPollLatestOpllScope(*scope, cursor);
        std::printf("fault_recovery peak=%.10f active=%d captured=%d gen=%llu fault_gen=%llu mask=%u psg=%u\n",
            recovered_peak, Access::isActive(processor, psg_track), captured,
            static_cast<unsigned long long>(scope->program_generation),
            static_cast<unsigned long long>(fault_generation), scope->captured_track_mask, psg_bit);
        require(recovered_peak > 0.001 && Access::isActive(processor, psg_track)
                && captured
                && scope->program_generation != fault_generation
                && (scope->captured_track_mask & psg_bit) != 0,
            "the new Program renders and captures the former fault track under a fresh generation");
        processor.editorReleaseCompositeScope();
        std::printf("sequence_fault_vst3 start=%s track=%u sibling=%u fault_generation=%llu "
                    "reload_generation=%llu faults=%d rejected=%d sibling_pcm=%f retry_pcm=%f "
                    "after_off=%f preview=%f recovered=%f\n",
            delayed ? "due" : "immediate", static_cast<unsigned>(psg_track),
            static_cast<unsigned>(scc_track), static_cast<unsigned long long>(fault_generation),
            static_cast<unsigned long long>(scope->program_generation), faults, rejections,
            initial_peak, retry_peak, stopped_peak, preview_peak, recovered_peak);
    }
}

struct ShortNoteMidiEvent {
    int host_frame;
    juce::MidiMessage message;
};

ShortNoteMidiEvent shortNoteOn(int frame, int note = 60) {
    return {frame, juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100))};
}

ShortNoteMidiEvent shortNoteOff(int frame, int note = 60) {
    return {frame, juce::MidiMessage::noteOff(1, note)};
}

mgstc::engine::CompositeTimbre shortNoteTimbre(mgstc::engine::TimbreSource source) {
    using namespace mgstc::engine;
    auto sound = source == TimbreSource::Psg ? psgOnlyTimbre()
        : source == TimbreSource::Scc ? sccOnlyTimbre() : opllOnlyTimbre();
    auto& layer = sound.layers.front();
    layer.volume = 15;
    layer.relative_semitones = 0;
    layer.start_delay_value = 0;
    layer.key_off_hang = 0;
    layer.timbre_automation.clear();
    layer.pitch_envelope.events.clear();
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
    };
    layer.envelope_timeline = {.length_counts = 1, .loop_start_count = 0, .loop_end_count = 1};
    return sound;
}

struct ShortNoteCapture {
    std::vector<float> pcm;
    std::uint64_t first_physical_frame_end{};
    double physical_peak{};
    bool captured_track{};
    bool pending_after_first_block{};
    bool audition_blocked_after_first_block{};
    bool audition_resumed{};
    bool idle{};
};

ShortNoteCapture renderShortNoteMidi(
    const mgstc::engine::CompositeTimbre& sound,
    std::uint32_t rate, bool offline, int block_size,
    std::initializer_list<ShortNoteMidiEvent> events,
    bool check_audition = false) {
    using namespace mgstc::engine;
    ProgramMetricHost host;
    auto& processor = host.processor;
    require(processor.replacePluginState(documentFrom(sound, 0, {})),
        "load the short-note fixture through the normal Program path");
    processor.setNonRealtime(offline);
    processor.prepareToPlay(rate, block_size);
    processor.editorRetainCompositeScope();
    const auto track = Access::plan(processor).physicalTrack(0, 0);
    require(track < RuntimeSession::kTrackCount, "the fixture must map its first layer");
    const auto track_bit = std::uint32_t{1} << track;
    auto scope = std::make_unique<OpllScopeFrame>();
    std::uint64_t cursor{};
    ShortNoteCapture result;
    // Long enough for the selected programs' key-off to run and for SRC history
    // to be included when comparing the entire output to the timed reference.
    const int total_frames = 4'096;
    result.pcm.reserve(total_frames);
    for (int start = 0; start < total_frames; start += block_size) {
        const int frames = std::min(block_size, total_frames - start);
        for (const auto& event : events) {
            if (event.host_frame >= start && event.host_frame < start + frames) {
                host.midi.addEvent(event.message, event.host_frame - start);
            }
        }
        host.render(frames);
        const auto* samples = host.buffer.getReadPointer(0);
        result.pcm.insert(result.pcm.end(), samples, samples + frames);
        if (start == 0) {
            result.pending_after_first_block = Access::hasRealtimeWork(processor);
            result.audition_blocked_after_first_block = !processor.editorAuditionBlockReason().empty();
        }
        while (processor.editorPollCompositeScope(*scope, cursor)) {
            if ((scope->captured_track_mask & track_bit) == 0) continue;
            result.captured_track = true;
            double peak = 0.0;
            for (const float sample : scope->physical_samples[track]) {
                peak = std::max(peak, std::abs(static_cast<double>(sample)));
            }
            if (peak > 0.001 && result.first_physical_frame_end == 0) {
                result.first_physical_frame_end = scope->sample_end;
                require(scope->track_note_generation[track] != 0,
                    "physical scope PCM belongs to a started track");
            }
            result.physical_peak = std::max(result.physical_peak, peak);
        }
    }
    result.idle = !Access::hasRealtimeWork(processor)
        && Access::scheduler(processor).pendingCount() == 0;
    if (check_audition) {
        const auto pcm = createProgramMetricPcm();
        result.audition_resumed = processor.editorAuditionBlockReason().empty()
            && processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
            && host.render() > 0.2;
        processor.editorStopPcmPreview();
    }
    processor.editorReleaseCompositeScope();
    return result;
}

void checkShortNotePcm(
    const ShortNoteCapture& actual, const ShortNoteCapture& reference,
    int expected_first_frame_end, const char* context) {
    require(actual.pcm.size() == reference.pcm.size(), "equal host render lengths");
    double pcm_error = 0.0;
    for (std::size_t index = 0; index < actual.pcm.size(); ++index) {
        pcm_error = std::max(pcm_error,
            std::abs(static_cast<double>(actual.pcm[index]) - reference.pcm[index]));
    }
    std::printf("short_note_vst3 %s first_scope_end=%llu reference_scope_end=%llu "
                "physical_peak=%.8f host_peak=%.8f pcm_error=%.10f\n",
        context, static_cast<unsigned long long>(actual.first_physical_frame_end),
        static_cast<unsigned long long>(reference.first_physical_frame_end),
        actual.physical_peak, peakOf(actual.pcm), pcm_error);
    require(pcm_error < 1.0e-6, "host PCM must match the explicit tick-boundary reference, including key-off");
    if (expected_first_frame_end == 0) {
        require(!actual.captured_track && !reference.captured_track && peakOf(actual.pcm) == 0.0,
            "a cancelled note produces neither physical scope nor host audio");
    } else {
        require(actual.first_physical_frame_end == static_cast<std::uint64_t>(expected_first_frame_end)
                && reference.first_physical_frame_end == actual.first_physical_frame_end
                && actual.physical_peak > 0.001 && peakOf(actual.pcm) > 0.001,
            "the intended source produces physical PCM in the first expected ENV tick");
    }
}

void testVst3ShortNoteMinimumTick() {
    using namespace mgstc::engine;
    struct Case {
        int on;
        int off;
        int expected_on;
        int expected_off;
        int host_block;
    };
    const auto psg = shortNoteTimbre(TimbreSource::Psg);
    constexpr std::array cases{
        Case{100, 200, 800, 1600, 256},
        Case{100, 200, 800, 1600, 128},
        Case{100, 100, 0, 0, 256},
        Case{799, 799, 0, 0, 256},
        Case{798, 799, 800, 1600, 256},
        Case{799, 800, 800, 1600, 256},
        Case{800, 801, 800, 1600, 256},
        Case{100, 900, 800, 1600, 256},
        Case{100, 2020, 800, 2400, 256},
    };
    for (const auto& test : cases) {
        const bool check_audition = test.on == 100 && test.off == 200 && test.host_block == 256;
        const auto actual = renderShortNoteMidi(psg, 48'000, false, test.host_block,
            {shortNoteOn(test.on), shortNoteOff(test.off)}, check_audition);
        const auto reference = test.expected_off == 0
            ? renderShortNoteMidi(psg, 48'000, false, test.host_block, {})
            : renderShortNoteMidi(psg, 48'000, false, test.host_block,
                {shortNoteOn(test.expected_on), shortNoteOff(test.expected_off)});
        const auto context = "48k PSG on=" + std::to_string(test.on)
            + " off=" + std::to_string(test.off) + " block=" + std::to_string(test.host_block)
            + " expected_on=" + std::to_string(test.expected_on)
            + " expected_off=" + std::to_string(test.expected_off);
        checkShortNotePcm(actual, reference, test.expected_off == 0 ? 0 : test.expected_on + 800, context.c_str());
        require(actual.idle, "completed or cancelled PSG notes leave no render work");
        if (check_audition) {
            require(actual.pending_after_first_block && actual.audition_blocked_after_first_block
                    && actual.audition_resumed,
                "the pre-tick note blocks audition until its scheduled off runs, then preview plays");
        }
    }

    for (const auto source : {TimbreSource::Scc, TimbreSource::Opll}) {
        const auto sound = shortNoteTimbre(source);
        const auto actual = renderShortNoteMidi(sound, 48'000, false, 256,
            {shortNoteOn(100), shortNoteOff(200)});
        const auto reference = renderShortNoteMidi(sound, 48'000, false, 256,
            {shortNoteOn(800), shortNoteOff(1600)});
        checkShortNotePcm(actual, reference, 1600,
            source == TimbreSource::Scc ? "48k SCC on=100 off=200" : "48k OPLL on=100 off=200");
    }

    for (const auto rate : {44'100U, 48'000U}) {
        const bool src = rate == 44'100;
        const int tick_host = src ? 735 : 800;
        const int short_on = src ? 92 : 100;
        const int short_off = src ? 184 : 200;
        require(hostFrameToEngineFrame(tick_host, rate) == 800
                && hostFrameToEngineFrame(2 * tick_host, rate) == 1600
                && hostFrameToEngineFrame(short_on, rate) < hostFrameToEngineFrame(short_off, rate),
            "the absolute host/source mapping places the reference at exact ENV boundaries");
        for (const bool offline : {false, true}) {
            if (rate == 48'000 && !offline) continue; // Covered by the native boundary matrix.
            const auto actual = renderShortNoteMidi(psg, rate, offline, 128,
                {shortNoteOn(short_on), shortNoteOff(short_off)});
            const auto reference = renderShortNoteMidi(psg, rate, offline, 128,
                {shortNoteOn(tick_host), shortNoteOff(2 * tick_host)});
            const auto context = std::to_string(rate) + "Hz offline=" + std::to_string(offline)
                + " source_on=" + std::to_string(hostFrameToEngineFrame(short_on, rate))
                + " source_off=" + std::to_string(hostFrameToEngineFrame(short_off, rate));
            checkShortNotePcm(actual, reference, 1600, context.c_str());
            const auto ordinary = renderShortNoteMidi(psg, rate, offline, 128,
                {shortNoteOn(short_on), shortNoteOff(tick_host + short_off)});
            checkShortNotePcm(ordinary, reference, 1600, (context + " already_started").c_str());
            require(actual.idle, "the mapped short note has no pending layer or release after completion");
            const auto cancelled = renderShortNoteMidi(psg, rate, offline, 128,
                {shortNoteOn(short_on), shortNoteOff(short_on)});
            const auto silence = renderShortNoteMidi(psg, rate, offline, 128, {});
            checkShortNotePcm(cancelled, silence, 0, (context + " same_frame").c_str());
        }
    }
}

void testVst3ShortNoteReplacementAndCancellation() {
    using namespace mgstc::engine;
    const auto psg = shortNoteTimbre(TimbreSource::Psg);
    constexpr auto rate = 48'000;
    const auto silence = renderShortNoteMidi(psg, rate, false, 256, {});
    const auto replacement = renderShortNoteMidi(psg, rate, false, 256,
        {shortNoteOn(800, 67), shortNoteOff(2400, 67)});
    const auto retrigger = renderShortNoteMidi(psg, rate, false, 256,
        {shortNoteOn(100), shortNoteOff(200), shortNoteOn(200, 67), shortNoteOff(2350, 67)});
    checkShortNotePcm(retrigger, replacement, 1600, "Off-On replacement clears the previous deferred Off");

    auto mono = psg;
    auto second = mono.layers.front();
    second.channel = 1;
    mono.layers.push_back(second);
    require(buildCompositePlaybackPlan(mono).voice_capacity == 1, "force a real steal on the second Note On");
    const auto stolen = renderShortNoteMidi(mono, rate, false, 256,
        {shortNoteOn(100), shortNoteOn(200, 67), shortNoteOff(2350, 67)});
    const auto mono_reference = renderShortNoteMidi(mono, rate, false, 256,
        {shortNoteOn(800, 67), shortNoteOff(2400, 67)});
    checkShortNotePcm(stolen, mono_reference, 1600, "mono steal cancels the unstarted note");

    const auto duplicate_off = renderShortNoteMidi(psg, rate, false, 256,
        {shortNoteOn(100), shortNoteOff(200), shortNoteOff(210)});
    const auto single_off = renderShortNoteMidi(psg, rate, false, 256,
        {shortNoteOn(800), shortNoteOff(1600)});
    checkShortNotePcm(duplicate_off, single_off, 1600, "duplicate Note Off does not cancel a protected onset");

    for (const bool hard : {false, true}) {
        const auto stop = hard ? juce::MidiMessage::allSoundOff(1) : juce::MidiMessage::allNotesOff(1);
        const auto cancelled = renderShortNoteMidi(psg, rate, false, 256,
            {shortNoteOn(100), shortNoteOff(200), {300, stop}});
        checkShortNotePcm(cancelled, silence, 0, hard ? "All Sound Off" : "All Notes Off");
        require(cancelled.idle, "stop clears the protected pending onset and off");
    }

    for (bool zero_length : {true, false}) {
        ProgramMetricHost timer;
        const auto opll = shortNoteTimbre(TimbreSource::Opll);
        require(timer.processor.replacePluginState(documentFrom(opll, 0, {})), "load OPLL cancellation fixture");
        timer.processor.prepareToPlay(rate, 256);
        Access::keyoffSeconds(timer.processor, 1);
        timer.noteOn(60, 100);
        timer.noteOff(60, zero_length ? 100 : 200);
        require(timer.render() == 0.0, "no premature OPLL onset");
        const auto track = Access::plan(timer.processor).physicalTrack(0, 0);
        if (!zero_length) {
            require(Access::keyoffDue(timer.processor, track) != 0, "a protected short note arms the deadline");
            timer.midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
            require(timer.render() == 0.0, "All Notes Off cancels before OPLL onset");
        }
        require(Access::keyoffDue(timer.processor, track) == 0 && !Access::hasRealtimeWork(timer.processor),
            "no OPLL deadline or pending work survives cancellation");
    }

    auto pair = psg;
    pair.layers.push_back(shortNoteTimbre(TimbreSource::Scc).layers.front());
    const auto both = renderShortNoteMidi(pair, rate, false, 256,
        {shortNoteOn(100), shortNoteOff(200)});
    const auto both_reference = renderShortNoteMidi(pair, rate, false, 256,
        {shortNoteOn(800), shortNoteOff(1600)});
    checkShortNotePcm(both, both_reference, 1600, "simultaneous PSG and SCC");
    require(both.idle, "both tracks execute their own pending off");

    ProgramMetricHost switched;
    require(switched.processor.replacePluginState(documentFrom(psg, 0, {})), "load initial short note program");
    switched.processor.prepareToPlay(rate, 256);
    switched.noteOn(60, 100);
    switched.noteOff(60, 200);
    require(switched.render() == 0.0 && Access::hasRealtimeWork(switched.processor),
        "the old Program has an unstarted short note");
    require(switched.processor.replacePluginState(documentFrom(pair, 0, {})), "replace before the first onset");
    for (int i = 0; i < 12; ++i)
        require(switched.render() == 0.0, "the former Program's note must never start");
    require(!Access::hasRealtimeWork(switched.processor), "no deferred work crosses Program generations");

    auto delayed = psg;
    auto& layer = delayed.layers.front();
    layer.start_delay_form = StartDelayForm::AbsoluteTicks;
    layer.start_delay_value = 1;
    const int due = 100 + static_cast<int>(delayMillisecondsToEngineFrames(
        startDelayMilliseconds(layer.start_delay_form, layer.start_delay_value, delayed.playback_tempo)));
    require(due > 100 && due + 1 < 4096 && due % 800 != 0,
        "choose a delay whose due frame precedes the next ENV tick");
    const auto before_due = renderShortNoteMidi(delayed, rate, false, 256,
        {shortNoteOn(100), shortNoteOff(due)});
    checkShortNotePcm(before_due, silence, 0, "same-frame delayed layer cancellation");
    const auto after_due = renderShortNoteMidi(delayed, rate, false, 256,
        {shortNoteOn(100), shortNoteOff(due + 1)});
    checkShortNotePcm(after_due, silence, 0, "already due delayed layer remains outside the immediate-note policy");
}

void testRateReleaseAllowsAudition() {
    using namespace mgstc::engine;
    using mgstc::plugin::PluginStateDocument;
    const auto pcm = createProgramMetricPcm();
    for (const auto source : {TimbreSource::Psg, TimbreSource::Scc}) {
        for (const bool stopped_transport : {false, true}) {
            ProgramMetricHost host;
            auto& processor = host.processor;
            if (stopped_transport) {
                host.play_head.position.setIsPlaying(false);
                processor.setPlayHead(&host.play_head);
            }
            PluginStateDocument document;
            document.sound = source == TimbreSource::Psg ? psgOnlyTimbre() : sccOnlyTimbre();
            auto& layer = document.sound.layers.front();
            layer.start_delay_value = 0;
            layer.volume = 15;
            layer.volume_envelope.kind = EnvelopeKind::Rate;
            layer.volume_envelope.rate = {
                .tone_mode = 1,
                .attack_level = 255,
                .sustain_level = 255,
                .release_rate = 64,
            };
            require(processor.replacePluginState(std::move(document)), "load rate release Program");
            host.prepare();

            host.noteOn();
            double held_peak = 0.0;
            // At 48 kHz eight 256-frame callbacks span more than two 60 Hz ticks.
            for (int block = 0; block < 8; ++block)
                held_peak = std::max(held_peak, host.render());
            require(held_peak > 0.001 && Access::noteOnCount(processor) == 1
                    && !processor.editorAuditionBlockReason().empty(),
                "the DAW note is audible and excludes audition before NoteOff");

            host.noteOff();
            const double release_peak = host.render();
            // Confirm the release remains occupied after crossing the first release tick.
            double release_tail_peak = 0.0;
            for (int block = 0; block < 4; ++block) {
                release_tail_peak = std::max(release_tail_peak, host.render());
                require(!processor.editorAuditionBlockReason().empty(),
                    "DAW rate release excludes audition after NoteOff");
            }
            require(release_tail_peak > 0.001
                    && !processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
                    && !processor.editorAuditionBlockReason().empty(),
                "audition is refused with a reason during the audible rate release");

            // RR64 takes four ticks to reach zero. Allow one additional tick for
            // alignment to the note event and buffer boundary.
            int blocks_after_off = 5;
            while (blocks_after_off < 16 && !processor.editorAuditionBlockReason().empty()) {
                host.render();
                ++blocks_after_off;
            }
            require(processor.editorAuditionBlockReason().empty(),
                "completed rate release stops blocking audition within five ticks");
            require(processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f),
                "the editor accepts PCM audition in the first idle callback after DAW rate release");
            const double audition_peak = host.render();
            require(audition_peak > 0.2, "the admitted PCM audition actually sounds");
            processor.editorStopPcmPreview();

            // The synth DC blocker can decay after the chip volume reaches zero.
            for (int block = 0; block < 128; ++block) host.render();
            const double silent_peak = host.render();
            require(silent_peak < 1e-5 && Access::scheduler(processor).pendingCount() == 0,
                "the released DAW note is silent after the filter tail and has no pending layer");
            require(processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
                    && host.render() > 0.2,
                "restart PCM audition before testing DAW resumption");

            host.noteOn();
            host.render();
            require(Access::noteOnCount(processor) == 2 && !processor.editorAuditionBlockReason().empty(),
                "a new DAW NoteOn reclaims the released track and restores the audition conflict");
            // NoteOn can be between 60 Hz ticks. Read a full block after the
            // next tick without waiting for the 4096-frame PCM preview to end.
            for (int block = 0; block < 3; ++block) host.render();
            const double resumed_peak = host.render();
            const auto* samples = host.buffer.getReadPointer(0);
            const auto [low, high] = std::minmax_element(samples, samples + host.buffer.getNumSamples());
            require(resumed_peak > 0.001 && *high - *low > 0.001f,
                "the resumed DAW note produces a varying waveform after the constant PCM preview");

            std::printf("rate_release_audition chip=%s transport=%s held=%f release_first=%f "
                        "release_tail=%f frames_until_idle=%d silent=%f audition=%f resumed=%f\n",
                source == TimbreSource::Psg ? "PSG" : "SCC", stopped_transport ? "stopped" : "unknown",
                held_peak, release_peak, release_tail_peak, blocks_after_off * 256,
                silent_peak, audition_peak, resumed_peak);
        }
    }
}

}  // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI juce_init;
    try {
        if (std::getenv("MGSTC_WAV_PATCHSLIDE_UI_ONLY")) {
            testCompositeWavPatchSlideControls();
            if (havePatchSlideUiDatabase()) testCompositeWavActualUiWorkerAndApply(mgstc::engine::CompositeWavConfiguration::OpllPatchSlideOpllPatchSlide);
            return 0;
        }
        if (std::getenv("MGSTC_PATCHSLIDE_UI_ONLY")) {
            testPatchSlideUiOwnershipAndModal();
            testPatchSlideSharedEditorTransactions();
            testEnvelopePatchSlideTransactions();
            return 0;
        }
        if (std::getenv("MGSTC_COMMON_HOST_UI_ONLY")) {
            testPluginConflictedStatePreservesAuthoringAndSilencesProgram();
            testPluginLegacyImportedTimingPreservesAuthoring();
            testPluginBankStateWire();
            testPluginStateFoundation();
            testHostBankStateKeepsPlayingAndEditingIndependent();
            testMissingOpllBaseStateRestore();
            testBankRestoreRecoversMissingSnapshotsByProgram();
            testBankSaveSelfVerifiesWithoutChangingLiveState();
            testStateNoticeAppearsWhenEditorIsOpened();
            testHostLayerIdsFollowExplicitEditorHistory();
            testInitialEditingUndoReturnsToEmpty();
            testBankContentOperationsKeepFixedAddresses();
            testBankStateFullOccupancyAndAutomationCapacity();
            testPluginProjectRestore();
            testPluginEditor();
            testCompositePlaybackWaveform();
            testCompositeUiScopeFollowsLastVoice();
            testVst3CompositeScopeScaleUsesDeliveredPcm();
            testOpllScopeRequiresContinuousLowNoteHistory();
            testOpllLowNoteHistoryWithLargeHostCallbacks();
            testDawMidiScopeFollowsLatestVoiceAndRetainsRelease();
            testScopeFrameDistributorReaders();
            testProcessorOfflineAndTransport();
            LibraryManagerListTabTestAccess::run();
            testLibraryPreviewsPreserveCommittedPluginState();
            testProcessorHardwarePendingUiAndFailureContracts();
            testProcessorHardwareRoutingWithMockRpc();
            testProcessorHardwareCongestionWithMockRpc();
            testOpllKeyoffSilenceDeadline();
            testVstPcmPreviewStereoRangeGainAndHostRate();
            testVstPcmPreviewMuteClampAndInvalidRequests();
            testVstPcmPreviewReplaceStopAndLifecycle();
            testPluginSoundAuthority();
            testTemporaryCompositePreviewPreservesState();
            testPatchSlideUiOwnershipAndModal();
            testPatchSlideSharedEditorTransactions();
            testEnvelopePatchSlideTransactions();
            return 0;
        }
        if (std::getenv("MGSTC_WAV_CANDIDATE_UI_ONLY")) {
            testConversionOwnerClose();
            testConversionCompletionCancellation();
            testCompositeWavUiTransactions();
            testCompositeStepSlideVstTransactions();
            testCompositeWavCandidateAudition();
            testCompositeWavRetainedSelectionAndPreview();
            testCompositeWavRangeInteractions();
            testToneLibrarySessionFallback();
            return 0;
        }
        testSincRingMatchesLinearShift();
        testNoteOnAtSample128DoesNotAffectPrefix();
        testInvalidSampleRateIsSilentAndDoesNotAdvanceEngine();
        testHostEngineMapping();
        testCubaseFirstNoteOnAfterSilence();
        testEngineNeverLeadsHostMapping();
        testRealtimeDeadlineCost();
        profileEngineIdleBreakdown();
        testIdleDurationChangesNextNotePcm();
        testNeverPlayedIsQuiescentAndReleaseStillSounds();
        testBatchSourceRenderCallCount();
        testMidBlockNoteIsNotRoundedToBatchStart();
        testNon48kHzProducesAudio();
        testNon48kHzOutputIsFinite();
        testLatencyReportedOnlyFromPrepareAndRelease();
        testHostBufferContractAcrossRates();
        test48kHzBypassesSrcAndHasZeroLatency();
        test44100MidiOffsetMapsToEngine480();
        testLayerDelayIs9600EngineFramesAtEveryHostRate();
        testCancellationAt44100();
        testSameFrameCancelAt44100();
        testVoiceStealAndAllNotesOffAt44100();
        testAllSoundOffAt44100();
        testBlockSizeInvarianceAt44100();
        testLongRunDriftAt44100();
        testRateChangeResetsSrcTimelineAndLatency();
        testTwoProcessorsDoNotShareSrcState();
        testPitchIndependentOfHostRate();
        testDurationIndependentOfHostRate();
        testTwoProcessorsDoNotShareVoiceState();
        testZeroDelayFiresAtMidiFrame();
        testDelayedLayersFireAtExactDueAndAcrossBlocks();
        testNoteOffBeforeDueCancelsDelayedLayers();
        testNoteOffAfterDueLeavesReleasePath();
        testSameFrameNoteOffCancelsDueEvent();
        testVoiceStealCancelsOldPending();
        testAllNotesOffCancelsPending();
        testAllSoundOffCancelsPending();
        testLifecycleResetDropsPending();
        testProgramChangeDropsPending();
        testHostProgramChangeSelectsOnlyPlayingAddress();
        testProgramSwitchPressureAndReleases();
        testHostProgramChangePreservesClocksAndLatency();
        testBankOperationsApplyToPlayingProgram();
        testVst3ProgramMetrics();
        testSequenceFaultQuarantinesVst3Layer();
        testRateReleaseAllowsAudition();
        testVst3ShortNoteMinimumTick();
        testVst3ShortNoteReplacementAndCancellation();
        testProgramAutomationTechnicalProbes();
        testOverdueMappedEventsKeepOrderAndDoNotStick();
        testExactFrameStillConsumedAndFutureStaysQueued();
        testOverdueThenSameFrameKeepsQueueOrder();
        testOverdueNoteOffCancelsDueLayer();
        testOverdueVoiceStealReplacesDueLayer();
        testOverdueAllNotesOffAndAllSoundOff();
        testDirectSpanConsumesOverdueWithoutStalling();
        testIteratorOverdueIsConsumedInOrder();
        testBlockBoundaryMidiStaysOnItsFrame();
        testHostRateOverdueNoteIsAppliedNow();
        testPluginConflictedStatePreservesAuthoringAndSilencesProgram();
        testPluginLegacyImportedTimingPreservesAuthoring();
        testPluginBankStateWire();
        testPluginStateFoundation();
        testWideSoftwareLfoMatchesDirectEngineCoreWithPitchEnvelope();
        testSccMorphPluginStateCompatibility();
        testHostBankStateKeepsPlayingAndEditingIndependent();
        testMissingOpllBaseStateRestore();
        testBankRestoreRecoversMissingSnapshotsByProgram();
        testBankSaveSelfVerifiesWithoutChangingLiveState();
        testStateNoticeAppearsWhenEditorIsOpened();
        testHostLayerIdsFollowExplicitEditorHistory();
        testInitialEditingUndoReturnsToEmpty();
        testBankContentOperationsKeepFixedAddresses();
        testBankStateFullOccupancyAndAutomationCapacity();
        testPluginProjectRestore();
        testPluginEditor();
        testOwnedEditorPendingTargetKeepsSnapshot();
        testEditorParityCorrections();
        testCompositePlaybackWaveform();
        testCompositeUiScopeFollowsLastVoice();
        testVst3CompositeScopeScaleUsesDeliveredPcm();
        testOpllScopeRequiresContinuousLowNoteHistory();
        testOpllLowNoteHistoryWithLargeHostCallbacks();
        testDawMidiScopeFollowsLatestVoiceAndRetainsRelease();
        testScopeFrameDistributorReaders();
        testProcessorOfflineAndTransport();
        LibraryManagerListTabTestAccess::run();
        testLibraryPreviewsPreserveCommittedPluginState();
        testProcessorHardwarePendingUiAndFailureContracts();
        testProcessorHardwareRoutingWithMockRpc();
        testProcessorHardwareCongestionWithMockRpc();
        testOpllKeyoffSilenceDeadline();
        testCommittedTimelineEditSupersedesPickerPreview();
        testMissingOpllBaseEditorCompletion();
        testCompositeEditorDelayedKeyOff();
        testPluginSoundAuthority();
        testTemporaryCompositePreviewPreservesState();
        testPatchSlideUiOwnershipAndModal();
        testPatchSlideSharedEditorTransactions();
        testEnvelopePatchSlideTransactions();
        testVstPcmPreviewStereoRangeGainAndHostRate();
        testVstPcmPreviewMuteClampAndInvalidRequests();
        testVstPcmPreviewReplaceStopAndLifecycle();
        testVstSharedSccMorphHostAudio();
        testVstConverterWorkerQuiescesAtProcessorTeardown();
        testConversionOwnerClose();
        testConversionCompletionCancellation();
        testCompositeWavSourceImportTransactions();
        testCompositeWavUiTransactions();
        testCompositeStepSlideVstTransactions();
        testCompositeLoopVstTransactions();
        testPhaseIncompatibleModulationLoopRunsInVst();
        testVstOpllStepPickerCreatesAndOpensOriginalTimbre();
        testOriginalTimbreAllocationSessionControls();
        testCompositeWavCandidateAudition();
        testCompositeWavRetainedSelectionAndPreview();
        testCompositeWavRangeInteractions();
        testCompositeWavActualUiWorkerAndApply();
        testCompositeWavPatchSlideControls();
        if (havePatchSlideUiDatabase()) testCompositeWavActualUiWorkerAndApply(mgstc::engine::CompositeWavConfiguration::OpllPatchSlideOpllPatchSlide);
        testWavMorphPlanVstStateAndReediting();
        testToneLibrarySessionFallback();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
