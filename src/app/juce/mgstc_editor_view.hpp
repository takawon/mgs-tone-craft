// SPDX-License-Identifier: AGPL-3.0-only
// Shared Standalone / VST editor. Host access goes through EditorSession.
// Do not include the standalone service headers or the realtime host header.
// Independent OPLL scope polls run only when capabilities.waveform_scope
// is set. Composite Editor playback waveform uses
// capabilities.composite_playback_waveform and the same OpllScopeFrame
// ring; it is not the independent Waveform Scope workbench.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>

#pragma comment(lib, "Comctl32.lib")

#include <juce_gui_extra/juce_gui_extra.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "BinaryData.h"

#include "ui_hang_watchdog.hpp"
#include "ui_chrome_constants.hpp"
#include "ui_window_title.hpp"
#include "ui_paths.hpp"
#include "ui_scale.hpp"
#include "ui_fonts.hpp"
#include "ui_layout.hpp"
#include "ui_paint.hpp"
#include "ui_focus.hpp"
#include "ui_modal_dialog.hpp"
#include "ui_image_io.hpp"
#include "conversion_busy_dialog.hpp"
#include "juce_chip_tracks.hpp"
#include "last_audition_note.hpp"
#include "pitch_command_labels.hpp"
#include "midi_note_name.hpp"
#include "tag_ui.hpp"
#include "opll_patch_ui.hpp"
#include "editor_session.hpp"
#include "editor_navigation_button.hpp"
#include "editor_header_layout.hpp"
#include "composite_timeline.hpp"
#include "scope_waveform.hpp"
#include "juce_utf8.hpp"
#include "library_browser_chrome.hpp"
#include "library_manager.hpp"
#include "tone_library_session.hpp"
#include "tone_set_filter.hpp"
#include "tone_import_tab.hpp"
#include "tone_export_tab.hpp"
#include "patchslide_browser.hpp"
#include "patchslide_apply_dialog.hpp"
#include "mgstc/engine/mgstc_tone_set.hpp"
#include "switch_look_and_feel.hpp"
#include "mgstc_look_and_feel.hpp"
#include "about_panel.hpp"
#include "audio_import_bridge.hpp"
#include "../scc_numeric_wave.hpp"

#include "mgstc/engine/chip_volume_curve.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/composite_wav_conversion.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/composite_timbre_library.hpp"
#include "mgstc/engine/volume.hpp"
#include "mgstc/engine/engine_core.hpp"
#include "mgstc/engine/envelope_sequence.hpp"
#include "mgstc/engine/envelope_rate.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"
#include "mgstc/engine/mgs_timbre_io.hpp"
#include "mgstc/engine/opll_envelope_trace.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/opll_register_auto.hpp"
#include "mgstc/engine/note_pitch.hpp"
#include "mgstc/engine/pc_keyboard.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/timbre_library.hpp"
#include "mgstc/engine/timbre_tags.hpp"
#include "mgstc/engine/voice_allocator.hpp"
#include "mgstc/engine/wave_import.hpp"
#include "opll_conversion_session.hpp"
#include "scc_single_audition.hpp"

namespace mgstc::app {

inline EditorHeaderLayout layoutEditorHeader(
    int host_width, juce::Label& title, juce::Label& description,
    EditorNavigationButton& navigation_a, EditorNavigationButton& navigation_b,
    juce::TextButton& graph, juce::Component& output,
    juce::DrawableButton& immediate, juce::Slider& volume,
    juce::Label& volume_label, juce::DrawableButton& settings) {
    const int title_width = juce::GlyphArrangement::getStringWidthInt(
        title.getFont(), title.getText());
    const int description_width = juce::GlyphArrangement::getStringWidthInt(
        description.getFont(), description.getText());
    const int text_width = juce::jmax(title_width, description_width)
        + UiLayout::sm * 2;
    const int graph_width = editorGraphButtonWidth();
    const auto layout = calculateEditorHeaderLayout(host_width, text_width,
        navigation_a.isVisible() ? navigation_a.preferredWidth() : 0,
        navigation_b.isVisible() ? navigation_b.preferredWidth() : 0,
        graph_width);
    title.setBounds(layout.title);
    description.setBounds(layout.description);
    navigation_a.setBounds(layout.navigation[0]);
    navigation_b.setBounds(layout.navigation[1]);
    graph.setBounds(layout.graph);
    output.setBounds(layout.output);
    immediate.setBounds(layout.immediate);
    volume.setBounds(layout.volume);
    volume_label.setBounds(layout.volume_label);
    settings.setBounds(layout.settings);
    return layout;
}

constexpr int kPcOctaveDownVirtualKey = VK_NEXT;
constexpr int kPcOctaveUpVirtualKey = VK_PRIOR;
constexpr std::array<std::uint16_t, 33>
    kPcPerformanceScanCodes{
        0x2C, 0x1F, 0x2D, 0x20, 0x2E, 0x2F, 0x22, 0x30,
        0x23, 0x31, 0x24, 0x32,
        0x10, 0x03, 0x11, 0x04, 0x12, 0x13, 0x06, 0x14,
        0x07, 0x15, 0x08, 0x16, 0x17, 0x0A, 0x18, 0x0B,
        0x19, 0x1A, 0x0D, 0x1B, 0x7D};

using EditorOpenCallback =
    std::function<void(
        const juce::String&,
        std::optional<std::uint64_t>)>;
using SccToOpllCallback = std::function<void(engine::SccWaveform, std::uint8_t)>;
using EditorCloseCallback =
    std::function<void(const juce::String&)>;
using EditorActivateCallback =
    std::function<void(const juce::String&)>;
using TagManagementCallback =
    std::function<void(juce::Component*)>;
using LibrariesChangedCallback = std::function<void()>;
using SpectrogramOpenCallback = std::function<void()>;
using SpectrogramSourceMaskCallback = std::function<void(std::uint8_t)>;

inline void greyOutHostControl(juce::Component& control) {
    if (!control.isEnabled() && control.getAlpha() <= 0.46f) {
        return;
    }
    control.setEnabled(false);
    control.setAlpha(0.45f);
}

inline void showDiscardConfirmation(
    juce::Component* parent,
    const juce::String& action,
    std::function<void()> continue_action) {
    juce::AlertWindow::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(
                juce::String::fromUTF8("未保存の変更があります"))
            .withMessage(
                juce::String::fromUTF8(
                    "現在の編集内容は保存されていません。\n")
                + action
                + juce::String::fromUTF8("を続けますか？"))
            .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("保存せず続行"), 1}.withPreferredAction())
            .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
            .withAssociatedComponent(parent),
        [continue_action = std::move(continue_action)](int result) {
            if (result == 1 && continue_action) {
                continue_action();
            }
        });
}

// U+25B6 BLACK RIGHT-POINTING TRIANGLE as explicit UTF-8 bytes.
// Keep A/B labels independent of source-file encoding while still
// rendering the play glyph through juce::String::fromUTF8.
inline [[nodiscard]] juce::String abNextSideButtonText(bool next_is_a) {
    return juce::String::fromUTF8(
        next_is_a ? "\xE2\x96\xB6" "A" : "\xE2\x96\xB6" "B");
}

inline [[nodiscard]] bool sameEditableTimbreLibraryEntry(
    const mgstc::engine::TimbreLibraryEntry& left,
    const mgstc::engine::TimbreLibraryEntry& right) {
    return left.category == right.category
        && left.name == right.name
        && left.tags == right.tags
        && left.memo == right.memo
        && left.favorite == right.favorite
        && left.opll_registers == right.opll_registers
        && left.scc_waveform == right.scc_waveform;
}

inline [[nodiscard]] bool isCommandLetter(
    const juce::KeyPress& key, int letter_lower) {
    if (!key.getModifiers().isCommandDown()
        || key.getModifiers().isAltDown()) {
        return false;
    }
    const auto code = key.getKeyCode();
    return code == letter_lower
        || code == (letter_lower - 32); // 'c'/'C'
}

inline [[nodiscard]] bool componentWindowIsActive(
    const juce::Component& component) {
    const auto* top_level = component.getTopLevelComponent();
    const auto* peer = top_level ? top_level->getPeer() : nullptr;
    return peer != nullptr && peer->isFocused();
}

inline [[nodiscard]] bool physicalKeyIsDown(std::uint16_t scan_code) {
    const auto virtual_key = MapVirtualKeyW(
        scan_code, MAPVK_VSC_TO_VK_EX);
    return virtual_key != 0
        && (GetAsyncKeyState(static_cast<int>(virtual_key))
            & 0x8000)
            != 0;
}

inline [[nodiscard]] bool virtualKeyIsDown(int virtual_key) {
    return virtual_key != 0
        && (GetAsyncKeyState(virtual_key) & 0x8000) != 0;
}

using SccWaveform = mgstc::engine::SccWaveform;

inline [[nodiscard]] mgstc::engine::WavePcm makeSccReferencePcm(
    const SccWaveform& waveform) {
    constexpr std::uint32_t sample_rate = 48'000;
    constexpr double frequency = 261.625565;
    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = sample_rate;
    pcm.mono_samples.resize(sample_rate);
    double phase = 0.0;
    const double step = frequency * 32.0 / sample_rate;
    for (auto& sample : pcm.mono_samples) {
        const auto first = static_cast<std::size_t>(phase) % 32;
        const auto second = (first + 1) % 32;
        const float fraction = static_cast<float>(
            phase - std::floor(phase));
        sample = (static_cast<float>(waveform[first])
                    + (static_cast<float>(waveform[second])
                       - static_cast<float>(waveform[first]))
                        * fraction)
            / 128.0F;
        phase += step;
        while (phase >= 32.0) {
            phase -= 32.0;
        }
    }
    return pcm;
}

inline [[nodiscard]] mgstc::engine::WavePcm makeOpllReferencePcm(
    const mgstc::engine::OpllPatchParameters& patch,
    std::size_t start_sample) {
    constexpr std::uint32_t sample_rate = 48'000;
    constexpr std::size_t capture_samples = 8'192;
    constexpr std::uint8_t kCaptureMidiNote = 60;
    mgstc::engine::Ym2413Adapter opll;
    const auto registers = mgstc::engine::encodeOpllPatch(patch);
    for (std::size_t index = 0; index < registers.size(); ++index) {
        static_cast<void>(opll.write(
            static_cast<std::uint8_t>(index), registers[index]));
    }
    mgstc::engine::NotePitch pitch{};
    if (!mgstc::engine::notePitch(kCaptureMidiNote, pitch)) {
        return {};
    }
    static_cast<void>(opll.write(0x30, 0x00));
    static_cast<void>(opll.write(
        0x10, static_cast<std::uint8_t>(pitch.opll.f_number & 0xFF)));
    static_cast<void>(opll.write(
        0x20,
        static_cast<std::uint8_t>(
            0x10
            | ((pitch.opll.block & 7) << 1)
            | ((pitch.opll.f_number >> 8) & 1))));
    for (std::size_t index = 0; index < start_sample; ++index) {
        static_cast<void>(opll.renderSample());
    }
    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = sample_rate;
    pcm.mono_samples.resize(capture_samples);
    for (auto& sample : pcm.mono_samples) {
        sample = opll.renderSample();
    }
    return pcm;
}

inline [[nodiscard]] juce::File pendingConversionFile(
    const juce::String& target) {
    return mgstcApplicationDataDirectory().getChildFile(
        "pending-" + target + "-conversion.txt");
}


inline void configureSettingsButton(
    juce::DrawableButton& button,
    std::function<void()> action) {
    const auto normal = makeEditorIcon(
        EditorIcon::Settings, juce::Colour(0xFFE6EDF3));
    const auto over = makeEditorIcon(
        EditorIcon::Settings, juce::Colour(kUiHoverAccent));
    const auto down = makeEditorIcon(
        EditorIcon::Settings, juce::Colour(0xFF2AD6C9));
    button.setImages(normal.get(), over.get(), down.get());
    button.setTooltip(
        juce::String::fromUTF8("アプリ設定を開きます"));
    button.onClick = std::move(action);
}

template <typename Work, typename OnDone>
inline juce::Component::SafePointer<ConversionBusyDialog> runWithConversionBusyDialog(
    juce::Component* anchor,
    Work work,
    OnDone on_done,
    std::shared_ptr<ConversionProgressState> progress = {},
    BackgroundTaskBoundary* background_tasks = nullptr) {
    using Result =
        std::invoke_result_t<Work, ConversionProgressState&>;
    struct Task final : EditorBackgroundTask {
        explicit Task(std::shared_ptr<ConversionProgressState> state) : progress(std::move(state)) {}
        ~Task() override { cancel(); join(); }
        void cancel() noexcept override { progress->requestCancellation(); }
        void join() noexcept override {
            std::lock_guard<std::mutex> lock(start_mu);
            shutdown = true;
            if (worker.joinable()) worker.join();
        }
        bool completed() const noexcept override { return ready.load(std::memory_order_acquire); }
        bool start(std::function<void()> run) {
            std::lock_guard<std::mutex> lock(start_mu);
            if (shutdown) return false;
            worker = std::jthread([run = std::move(run)] { run(); });
            return true;
        }
        std::jthread worker;
        std::mutex start_mu;
        bool shutdown{};
        std::shared_ptr<ConversionProgressState> progress;
        std::atomic<bool> ready{false};
        Result result{};
        std::string error;
    };

    if (!progress) progress = std::make_shared<ConversionProgressState>();
    auto task = std::make_shared<Task>(progress);
    // A plugin retains this task before the first instruction on the worker.
    // Destruction may close the registration between this call and start();
    // Task::join prevents a late start in that interval.
    if (background_tasks && !background_tasks->registerTask(task)) {
        task->cancel();
        on_done(Result{}, true);
        return {};
    }
    auto* dialog = new ConversionBusyDialog(progress, anchor);
    if (anchor != nullptr) {
        dialog->centreAroundComponent(
            anchor, dialog->getWidth(), dialog->getHeight());
    }
    dialog->enterModalState(true, nullptr, false);

    juce::Component::SafePointer<ConversionBusyDialog> safe_dialog(
        dialog);
    dialog->keepTaskAlive(task,
        [task, on_done = std::move(on_done)](bool cancellation_requested) mutable {
            const bool cancelled = cancellation_requested || !task->error.empty();
            on_done(std::move(task->result), cancelled);
            if (!task->error.empty()) {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon,
                    juce::String::fromUTF8("変換エラー"),
                    juce::String::fromUTF8(task->error.c_str()));
            }
        });
    auto prepared_work = std::make_shared<Work>(std::move(work));
    const bool started = task->start(
        [raw_task = task.get(), progress, prepared_work]() mutable {
            try {
                raw_task->result = (*prepared_work)(*progress);
            } catch (const std::exception& exception) {
                raw_task->error = exception.what();
            } catch (...) {
                raw_task->error = "Conversion worker failed";
            }
            prepared_work.reset();
            progress.reset();
            // No worker-side JUCE callback survives a processor/DLL teardown.
            raw_task->ready.store(true, std::memory_order_release);
        });
    if (!started) {
        task->cancel();
        delete dialog;
        return {};
    }
    return safe_dialog;
}


inline void configureImmediateAuditionButton(
    juce::DrawableButton& button,
    bool enabled,
    std::function<void()> action) {
    const auto normal = makeEditorIcon(
        EditorIcon::Audition, juce::Colour(0xFF9AA8B5));
    const auto over = makeEditorIcon(
        EditorIcon::Audition, juce::Colour(0xFFE6EDF3));
    const auto normal_on = makeEditorIcon(
        EditorIcon::Audition, juce::Colour(0xFFFFFFFF));
    const auto over_on = makeEditorIcon(
        EditorIcon::Audition, juce::Colour(0xFFF2F4F5));
    // down == over, down_on == over_on
    button.setImages(
        normal.get(), over.get(), over.get(), nullptr,
        normal_on.get(), over_on.get(), over_on.get(), nullptr);
    button.setClickingTogglesState(true);
    button.setToggleState(enabled, juce::dontSendNotification);
    button.setTooltip(
        juce::String::fromUTF8(
            "即時発音。ONでは設定変更時に最後の手動音程で1秒発音します"));
    button.onClick = std::move(action);
}

#include "composite_wav_conversion_ui.hpp"

class SccWaveGraph final
    : public juce::Component,
      public juce::SettableTooltipClient {
public:
    friend struct SatelliteEditorParityTestAccess;
    using CommitCallback =
        std::function<void(const SccWaveform&, const SccWaveform&)>;
    using LiveEditCallback =
        std::function<void(const SccWaveform&)>;
    using ValueCommitCallback =
        std::function<void(const SccWaveform&)>;

    SccWaveGraph() {
        setTooltip(
            juce::String::fromUTF8(
                "波形枠内をドラッグして32個の波形値を編集します"));
        for (std::size_t index = 0; index < waveform_.size(); ++index) {
            auto decimal = std::make_unique<juce::TextEditor>();
            auto hexadecimal = std::make_unique<juce::TextEditor>();
            configureValueEditor(*decimal, false);
            configureValueEditor(*hexadecimal, true);
            decimal->setExplicitFocusOrder(
                static_cast<int>(index + 1));
            hexadecimal->setExplicitFocusOrder(
                static_cast<int>(index + 33));
            decimal->onReturnKey = [this, index] {
                commitValueEditor(index, false);
            };
            decimal->onFocusLost = [this, index] {
                commitValueEditor(index, false);
            };
            hexadecimal->onReturnKey = [this, index] {
                commitValueEditor(index, true);
            };
            hexadecimal->onFocusLost = [this, index] {
                commitValueEditor(index, true);
            };
            addAndMakeVisible(*decimal);
            addAndMakeVisible(*hexadecimal);
            decimal_editors_[index] = std::move(decimal);
            hex_editors_[index] = std::move(hexadecimal);
        }
        syncValueEditors(waveform_);
    }

    void setWaveform(const SccWaveform& waveform) {
        reference_waveform_.reset();
        waveform_ = waveform;
        syncValueEditors(waveform_);
        repaint();
    }

    void setPreview(
        const SccWaveform& current,
        const SccWaveform& candidate) {
        reference_waveform_ = current;
        waveform_ = candidate;
        syncValueEditors(current);
        repaint();
    }

    void setApplyRange(mgstc::engine::SccApplyRange range) {
        if (apply_range_ == range) {
            return;
        }
        apply_range_ = range;
        repaint();
    }

    void clearPreviewOverlay() {
        if (!reference_waveform_) {
            return;
        }
        waveform_ = *reference_waveform_;
        reference_waveform_.reset();
        syncValueEditors(waveform_);
        repaint();
    }

    [[nodiscard]] bool hasPreviewOverlay() const noexcept {
        return reference_waveform_.has_value();
    }

    [[nodiscard]] const SccWaveform& waveform() const noexcept {
        return waveform_;
    }

    void setCommitCallback(CommitCallback callback) {
        on_commit_ = std::move(callback);
    }

    void setLiveEditCallback(LiveEditCallback callback) {
        on_live_edit_ = std::move(callback);
    }

    void setValueCommitCallback(ValueCommitCallback callback) {
        on_value_commit_ = std::move(callback);
    }

    void setPreviewClearedCallback(std::function<void()> callback) {
        on_preview_cleared_ = std::move(callback);
    }

    void setBackgroundImage(
        const juce::Image& image,
        bool visible,
        float opacity,
        int offset_x,
        int offset_y,
        int display_width,
        int display_height) {
        background_image_ = image;
        background_visible_ = visible;
        background_opacity_ =
            juce::jlimit(0.0F, 1.0F, opacity);
        background_x_ = offset_x;
        background_y_ = offset_y;
        background_width_ = juce::jmax(1, display_width);
        background_height_ = juce::jmax(1, display_height);
        repaint();
    }

    void clearBackgroundImage() {
        background_image_ = {};
        repaint();
    }

    void paint(juce::Graphics& graphics) override {
        const auto graph = graphBounds();
        graphics.setColour(juce::Colour(0xFF111820));
        graphics.fillRoundedRectangle(graph.toFloat(), 6.0F);

        if (background_visible_
            && background_image_.isValid()) {
            juce::Graphics::ScopedSaveState clip(graphics);
            graphics.reduceClipRegion(graph);
            graphics.setOpacity(background_opacity_);
            graphics.drawImageWithin(
                background_image_,
                graph.getX() + background_x_,
                graph.getY() + background_y_,
                background_width_,
                background_height_,
                juce::RectanglePlacement::stretchToFit,
                false);
            graphics.setOpacity(1.0F);
        }

        graphics.setColour(juce::Colour(0xFF34404C));
        graphics.drawRoundedRectangle(graph.toFloat(), 6.0F, 1.0F);
        graphics.drawHorizontalLine(
            juce::roundToInt(sampleY(0, graph)),
            static_cast<float>(graph.getX()),
            static_cast<float>(graph.getRight()));

        const auto pitch =
            static_cast<float>(graph.getWidth()) / waveform_.size();
        graphics.setColour(juce::Colour(0x302AD6C9));
        for (std::size_t index = 0; index < waveform_.size(); ++index) {
            const auto x = static_cast<float>(graph.getX())
                + (static_cast<float>(index) + 0.5F) * pitch;
            graphics.drawVerticalLine(
                juce::roundToInt(x),
                static_cast<float>(graph.getY()),
                static_cast<float>(graph.getBottom()));
        }

        const auto& confirmed = reference_waveform_ ? *reference_waveform_ : waveform_;
        const auto zero_y = sampleY(0, graph);
        graphics.setColour(juce::Colour(0x4853E3A6));
        for (std::size_t index = 0; index < confirmed.size(); ++index) {
            const auto tip = sampleY(confirmed[index], graph);
            graphics.fillRect(juce::Rectangle<float>(
                static_cast<float>(graph.getX()) + static_cast<float>(index) * pitch,
                std::min(zero_y, tip), pitch, std::abs(tip - zero_y)));
            if (tip != zero_y) {
                graphics.setColour(juce::Colour(0x5053E3A6));
                graphics.drawRect(juce::Rectangle<float>(
                    static_cast<float>(graph.getX()) + static_cast<float>(index) * pitch,
                    std::min(zero_y, tip), pitch, std::abs(tip - zero_y)), 0.7F);
                graphics.setColour(juce::Colour(0x4853E3A6));
            }
        }

        const auto make_path =
            [&](const SccWaveform& waveform) {
                juce::Path path;
                const auto first_y =
                    sampleY(waveform.front(), graph);
                const auto last_y =
                    sampleY(waveform.back(), graph);
                path.startNewSubPath(
                    static_cast<float>(graph.getX()),
                    (first_y + last_y) * 0.5F);
                for (std::size_t index = 0;
                     index < waveform.size();
                     ++index) {
                    path.lineTo(
                        static_cast<float>(graph.getX())
                            + (static_cast<float>(index) + 0.5F)
                                * pitch,
                        sampleY(waveform[index], graph));
                }
                path.lineTo(
                    static_cast<float>(graph.getRight()),
                    (first_y + last_y) * 0.5F);
                return path;
            };

        const auto confirmed_colour = juce::Colour(0xFF53E3A6);
        const auto candidate_colour = juce::Colour(0xFFFF9F43);

        if (reference_waveform_) {
            graphics.setColour(confirmed_colour);
            graphics.strokePath(
                make_path(*reference_waveform_),
                juce::PathStrokeType(
                    2.0F,
                    juce::PathStrokeType::curved,
                    juce::PathStrokeType::rounded));

            juce::Path dashed;
            const float dash_lengths[] = {5.0F, 4.0F};
            juce::PathStrokeType(1.8F).createDashedStroke(
                dashed,
                make_path(waveform_),
                dash_lengths,
                2);
            graphics.setColour(candidate_colour);
            graphics.strokePath(
                dashed,
                juce::PathStrokeType(
                    1.8F,
                    juce::PathStrokeType::curved,
                    juce::PathStrokeType::rounded));

            graphics.setFont(UiFonts::dense());
            graphics.setColour(confirmed_colour);
            graphics.drawText(
                juce::String::fromUTF8("確定"),
                8,
                2,
                42,
                20,
                juce::Justification::centredLeft);
            graphics.setColour(candidate_colour);
            graphics.drawText(
                juce::String::fromUTF8("候補"),
                52,
                2,
                58,
                20,
                juce::Justification::centredLeft);

            // 左半分／右半分適用時、変更しない側へ半透明マスクを重ねる。
            if (apply_range_
                != mgstc::engine::SccApplyRange::All) {
                const auto mid_x = graph.getCentreX();
                const auto masked =
                    apply_range_
                        == mgstc::engine::SccApplyRange::LeftHalf
                    ? juce::Rectangle<int>(
                          mid_x,
                          graph.getY(),
                          graph.getRight() - mid_x,
                          graph.getHeight())
                    : juce::Rectangle<int>(
                          graph.getX(),
                          graph.getY(),
                          mid_x - graph.getX(),
                          graph.getHeight());
                graphics.setColour(
                    juce::Colour(0x99091018));
                graphics.fillRect(masked);
                graphics.setColour(juce::Colour(0x66A0AEBC));
                graphics.drawVerticalLine(
                    mid_x,
                    static_cast<float>(graph.getY()),
                    static_cast<float>(graph.getBottom()));
            }
        } else {
            graphics.setColour(confirmed_colour);
            graphics.strokePath(
                make_path(waveform_),
                juce::PathStrokeType(
                    2.0F,
                    juce::PathStrokeType::curved,
                    juce::PathStrokeType::rounded));
        }

        graphics.setColour(juce::Colours::white.withAlpha(0.82F));
        graphics.setFont(UiFonts::dense(true));
        graphics.drawFittedText(
            "DEC",
            1,
            graph.getBottom() + 3,
            26,
            21,
            juce::Justification::centred,
            1);
        graphics.drawFittedText(
            "HEX",
            1,
            graph.getBottom() + 26,
            26,
            21,
            juce::Justification::centred,
            1);

        if (selected_index_ >= 0) {
            const auto& display_wave = reference_waveform_
                ? *reference_waveform_
                : waveform_;
            const auto text = formatSampleValueLabel(
                selected_index_,
                display_wave[static_cast<std::size_t>(selected_index_)]);
            graphics.setColour(juce::Colours::white);
            graphics.drawText(
                text,
                getLocalBounds().removeFromTop(24),
                juce::Justification::centredRight);
        }

        drawHoverValuePopup(graphics);
    }

    void mouseDown(const juce::MouseEvent& event) override {
        // 初回クリックは波形枠内だけを受け付ける。枠外からの開始は無視する。
        if (!graphBounds().contains(event.getPosition())) {
            mouse_edit_active_ = false;
            updateEditCursor(event.getPosition());
            updateHoverFromMouse(event.getPosition());
            return;
        }
        // DEC/HEX入力欄にフォーカスが残っているとPCキー演奏が抑制される。
        // 波形ドラッグ開始時にフォーカスを奪い、演奏できる状態へ戻す。
        setWantsKeyboardFocus(true);
        grabKeyboardFocus();
        mouse_edit_active_ = true;
        setMouseCursor(juce::MouseCursor::CrosshairCursor);
        if (reference_waveform_) {
            waveform_ = *reference_waveform_;
            reference_waveform_.reset();
            syncValueEditors(waveform_);
            if (on_preview_cleared_) {
                on_preview_cleared_();
            }
        }
        drag_start_ = waveform_;
        updateFromMouse(event.position);
        updateHoverFromMouse(event.getPosition());
    }

    void mouseDrag(const juce::MouseEvent& event) override {
        // 枠内で開始したドラッグは、枠外へ出ても従来どおり追従する。
        if (!mouse_edit_active_) {
            return;
        }
        setMouseCursor(juce::MouseCursor::CrosshairCursor);
        updateFromMouse(event.position);
        updateHoverFromMouse(event.getPosition());
    }

    void mouseUp(const juce::MouseEvent& event) override {
        if (!mouse_edit_active_) {
            updateEditCursor(event.getPosition());
            updateHoverFromMouse(event.getPosition());
            return;
        }
        mouse_edit_active_ = false;
        if (drag_start_ != waveform_ && on_commit_) {
            on_commit_(drag_start_, waveform_);
        }
        updateEditCursor(event.getPosition());
        updateHoverFromMouse(event.getPosition());
    }

    void mouseMove(const juce::MouseEvent& event) override {
        updateEditCursor(event.getPosition());
        updateHoverFromMouse(event.getPosition());
    }

    void mouseExit(const juce::MouseEvent&) override {
        if (mouse_edit_active_) {
            return;
        }
        setMouseCursor(juce::MouseCursor::NormalCursor);
        if (hover_mouse_pos_ || hover_index_ >= 0 || hover_value_) {
            hover_mouse_pos_.reset();
            hover_index_ = -1;
            hover_value_.reset();
            repaint();
        }
    }

    void resized() override {
        const auto graph = graphBounds();
        const auto pitch =
            static_cast<float>(graph.getWidth()) / waveform_.size();
        for (std::size_t index = 0; index < waveform_.size(); ++index) {
            const auto left = juce::roundToInt(
                static_cast<float>(graph.getX())
                + static_cast<float>(index) * pitch);
            const auto right = juce::roundToInt(
                static_cast<float>(graph.getX())
                + static_cast<float>(index + 1) * pitch);
            decimal_editors_[index]->setBounds(
                left, graph.getBottom() + 3, right - left, 21);
            hex_editors_[index]->setBounds(
                left, graph.getBottom() + 26, right - left, 21);
        }
    }

private:
    [[nodiscard]] juce::Rectangle<int> graphBounds() const {
        return getLocalBounds()
            .withTrimmedTop(26)
            .withTrimmedBottom(52 + UiLayout::fieldH + UiLayout::xs)
            .withTrimmedLeft(28)
            .reduced(2, 0);
    }

    void updateEditCursor(juce::Point<int> position) {
        if (mouse_edit_active_
            || graphBounds().contains(position)) {
            setMouseCursor(juce::MouseCursor::CrosshairCursor);
        } else {
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
    }

    [[nodiscard]] int sampleIndexAtX(float x) const {
        const auto graph = graphBounds();
        if (graph.isEmpty()) {
            return 0;
        }
        const auto relative_x = juce::jlimit(
            0.0F,
            static_cast<float>(graph.getWidth() - 1),
            x - static_cast<float>(graph.getX()));
        return juce::jlimit(
            0,
            static_cast<int>(waveform_.size()) - 1,
            static_cast<int>(
                relative_x * waveform_.size()
                / static_cast<float>(graph.getWidth())));
    }

    // Invert sampleY: graph Y → signed sample (−128…127), same as draw edit.
    [[nodiscard]] static std::int8_t sampleValueAtY(
        float y,
        juce::Rectangle<int> graph) {
        if (graph.isEmpty()) {
            return 0;
        }
        const auto normalized_y = juce::jlimit(
            0.0F,
            1.0F,
            (y - static_cast<float>(graph.getY()))
                / static_cast<float>(juce::jmax(1, graph.getHeight() - 1)));
        return static_cast<std::int8_t>(juce::jlimit(
            -128,
            127,
            juce::roundToInt(127.0F - normalized_y * 255.0F)));
    }

    void updateHoverFromMouse(juce::Point<int> position) {
        const auto graph = graphBounds();
        const bool over_graph = graph.contains(position);
        if (!over_graph && !mouse_edit_active_) {
            if (hover_mouse_pos_ || hover_index_ >= 0) {
                hover_mouse_pos_.reset();
                hover_index_ = -1;
                hover_value_.reset();
                repaint();
            }
            return;
        }
        const auto index = sampleIndexAtX(
            static_cast<float>(position.x));
        const auto value = sampleValueAtY(
            static_cast<float>(position.y), graph);
        if (hover_mouse_pos_
            && *hover_mouse_pos_ == position
            && hover_index_ == index
            && hover_value_
            && *hover_value_ == value) {
            return;
        }
        hover_mouse_pos_ = position;
        hover_index_ = index;
        hover_value_ = value;
        repaint();
    }

    [[nodiscard]] static juce::String formatSampleValueLabel(
        int index,
        std::int8_t sample) {
        return juce::String::formatted(
            "%02d : %d (0x%02X)",
            index,
            static_cast<int>(sample),
            static_cast<unsigned int>(
                static_cast<std::uint8_t>(sample)));
    }

    void drawHoverValuePopup(juce::Graphics& graphics) const {
        if (!hover_mouse_pos_ || hover_index_ < 0 || !hover_value_) {
            return;
        }
        const auto graph = graphBounds();
        if (graph.isEmpty()) {
            return;
        }
        const auto text = formatSampleValueLabel(
            hover_index_, *hover_value_);
        const auto font = UiFonts::body(true);
        graphics.setFont(font);
        const int pad_x = UiScale::sx(6);
        const int pad_y = UiScale::sx(2);
        const int text_w = juce::jmax(
            UiScale::sx(24),
            juce::GlyphArrangement::getStringWidthInt(font, text)
                + pad_x * 2);
        const int text_h = juce::jmax(
            UiScale::sx(18),
            juce::roundToInt(font.getHeight()) + pad_y * 2);
        auto box = juce::Rectangle<int>(
            hover_mouse_pos_->x + UiScale::sx(12),
            hover_mouse_pos_->y - text_h - UiScale::sx(8),
            text_w,
            text_h);
        box.setX(juce::jlimit(
            graph.getX(),
            graph.getRight() - text_w,
            box.getX()));
        box.setY(juce::jlimit(
            graph.getY(),
            graph.getBottom() - text_h,
            box.getY()));
        graphics.setColour(juce::Colour(0xEE151A20));
        graphics.fillRoundedRectangle(box.toFloat(), 3.0F);
        graphics.setColour(juce::Colour(kUiHoverAccent));
        graphics.drawRoundedRectangle(box.toFloat(), 3.0F, 1.0F);
        graphics.setColour(juce::Colour(0xFFE6EDF3));
        graphics.drawText(
            text, box, juce::Justification::centred, false);
    }

    static void configureValueEditor(
        juce::TextEditor& editor,
        bool hexadecimal) {
        UiFonts::styleDenseField(editor);
        editor.setJustification(juce::Justification::centred);
        editor.setBorder(juce::BorderSize<int>(1));
        editor.setIndents(1, 0);
        editor.setSelectAllWhenFocused(true);
        editor.setPopupMenuEnabled(false);
        editor.setInputRestrictions(
            hexadecimal ? 2 : 4,
            hexadecimal
                ? "0123456789abcdefABCDEF"
                : "-0123456789");
        editor.setTooltip(
            hexadecimal
                ? juce::String::fromUTF8(
                    "8bit 16進数 00～FF。Enterで確定")
                : juce::String::fromUTF8(
                    "符号付き10進数 -128～127。Enterで確定。"
                    "左右キーで桁を移動できます"));
    }

    static std::optional<int> parseEditorValue(
        const juce::String& text,
        bool hexadecimal) {
        const auto trimmed = text.trim();
        const auto utf8 = trimmed.toUTF8();
        const std::string_view source(
            utf8.getAddress(),
            static_cast<std::size_t>(utf8.sizeInBytes() - 1));
        if (source.empty()
            || (hexadecimal && source.size() != 2)) {
            return std::nullopt;
        }
        int value{};
        const auto parsed = std::from_chars(
            source.data(),
            source.data() + source.size(),
            value,
            hexadecimal ? 16 : 10);
        if (parsed.ec != std::errc{}
            || parsed.ptr != source.data() + source.size()) {
            return std::nullopt;
        }
        if (hexadecimal) {
            if (value < 0 || value > 255) {
                return std::nullopt;
            }
            return static_cast<int>(
                static_cast<std::int8_t>(
                    static_cast<std::uint8_t>(value)));
        }
        return value >= -128 && value <= 127
            ? std::optional<int>(value)
            : std::nullopt;
    }

    void commitValueEditor(
        std::size_t index,
        bool hexadecimal) {
        if (reference_waveform_) {
            waveform_ = *reference_waveform_;
            reference_waveform_.reset();
            if (on_preview_cleared_) {
                on_preview_cleared_();
            }
        }
        auto& editor = hexadecimal
            ? *hex_editors_[index]
            : *decimal_editors_[index];
        const auto parsed =
            parseEditorValue(editor.getText(), hexadecimal);
        if (!parsed) {
            syncValueEditors(waveform_);
            return;
        }
        reference_waveform_.reset();
        const auto value = static_cast<std::int8_t>(*parsed);
        if (waveform_[index] == value) {
            syncValueEditors(waveform_);
            return;
        }
        waveform_[index] = value;
        syncValueEditors(waveform_);
        repaint();
        if (on_value_commit_) {
            on_value_commit_(waveform_);
        }
    }

    void syncValueEditors(const SccWaveform& waveform) {
        for (std::size_t index = 0; index < waveform.size(); ++index) {
            decimal_editors_[index]->setText(
                juce::String(static_cast<int>(waveform[index])), false);
            hex_editors_[index]->setText(
                juce::String::formatted(
                    "%02X",
                    static_cast<unsigned int>(
                        static_cast<std::uint8_t>(waveform[index]))),
                false);
        }
    }

    [[nodiscard]] static float sampleY(
        std::int8_t sample,
        juce::Rectangle<int> graph) {
        const auto normalized =
            (127.0F - static_cast<float>(sample)) / 255.0F;
        return static_cast<float>(graph.getY())
            + normalized * static_cast<float>(juce::jmax(1, graph.getHeight() - 1));
    }

    void updateFromMouse(juce::Point<float> position) {
        const auto graph = graphBounds();
        if (graph.isEmpty()) {
            return;
        }
        const auto relative_x = juce::jlimit(
            0.0F,
            static_cast<float>(graph.getWidth() - 1),
            position.x - static_cast<float>(graph.getX()));
        const auto index = juce::jlimit(
            0,
            static_cast<int>(waveform_.size()) - 1,
            static_cast<int>(
                relative_x * waveform_.size()
                / static_cast<float>(graph.getWidth())));
        const auto next = sampleValueAtY(position.y, graph);
        selected_index_ = index;
        auto& sample =
            waveform_[static_cast<std::size_t>(index)];
        if (sample == next) {
            repaint();
            return;
        }
        sample = next;
        repaint();
        if (on_live_edit_) {
            on_live_edit_(waveform_);
        }
    }

    SccWaveform waveform_{};
    std::optional<SccWaveform> reference_waveform_;
    SccWaveform drag_start_{};
    CommitCallback on_commit_;
    LiveEditCallback on_live_edit_;
    ValueCommitCallback on_value_commit_;
    std::function<void()> on_preview_cleared_;
    juce::Image background_image_;
    bool background_visible_{true};
    float background_opacity_{0.35F};
    int background_x_{0};
    int background_y_{0};
    int background_width_{256};
    int background_height_{128};
    std::array<std::unique_ptr<juce::TextEditor>, 32>
        decimal_editors_;
    std::array<std::unique_ptr<juce::TextEditor>, 32>
        hex_editors_;
    int selected_index_{-1};
    int hover_index_{-1};
    std::optional<std::int8_t> hover_value_;
    std::optional<juce::Point<int>> hover_mouse_pos_;
    bool mouse_edit_active_{};
    mgstc::engine::SccApplyRange apply_range_{
        mgstc::engine::SccApplyRange::All};
};

// One control shared by composite and owned/independent single-tone editors.
// Selection displays the actual route; desire, lease and connection remain
// separate in the session snapshot. All callbacks run on the message thread.
class SoundOutputSwitch final : public juce::Component, private juce::Timer {
public:
    void bind(EditorSession& session) {
        session_ = &session;
        emu_.setButtonText(juce::String::fromUTF8("エミュ"));
        hardware_.setButtonText(juce::String::fromUTF8("実機"));
        configureSegmentButton(emu_, 0, 2);
        configureSegmentButton(hardware_, 1, 2);
        addAndMakeVisible(emu_);
        addAndMakeVisible(hardware_);
        addAndMakeVisible(status_);
        emu_.setExplicitFocusOrder(201);
        hardware_.setExplicitFocusOrder(202);
        emu_.onClick = [this] { request(false); };
        hardware_.onClick = [this] { request(true); };
        status_.setJustificationType(juce::Justification::centred);
        status_.setInterceptsMouseClicks(false, false);
        refresh();
        startTimerHz(10);
    }

    void resized() override {
        auto row = getLocalBounds().removeFromTop(UiLayout::textButtonH);
        emu_.setBounds(row.removeFromLeft(row.getWidth() / 2));
        hardware_.setBounds(row);
        status_.setFont(UiFonts::body());
        status_.setBounds(0, UiLayout::textButtonH, getWidth(),
            juce::roundToInt(UiFonts::body().getHeight()));
    }

private:
    void timerCallback() override { refresh(); }
    void refresh() {
        if (session_ == nullptr) return;
        const auto snap = session_->snapshot();
        const bool pending = local_pending_ || snap.output_switch_pending;
        emu_.setToggleState(!snap.hardware_output, juce::dontSendNotification);
        hardware_.setToggleState(snap.hardware_output, juce::dontSendNotification);
        emu_.setEnabled(!pending);
        hardware_.setEnabled(!pending);
        const auto detail = statusTextFromUtf8(snap.output_status);
        if (failed_ && detail != failed_status_) failed_ = false;
        emu_.setTooltip(detail);
        hardware_.setTooltip(detail + juce::String::fromUTF8(
            "\n手動で実機使用権を取得します。波形は内蔵エミュによるモニタです。"));
        juce::String caption;
        if (pending) caption = juce::String::fromUTF8("切替中…");
        else if (snap.output_silence_unconfirmed)
            caption = juce::String::fromUTF8("消音未確認");
        else if (snap.hardware_output && !snap.hardware_connected)
            caption = juce::String::fromUTF8("接続断");
        else if (failed_ || snap.output_operation_failed)
            caption = juce::String::fromUTF8("切替失敗");
        status_.setText(caption, juce::dontSendNotification);
        status_.setTooltip(detail);
    }
    void request(bool hardware) {
        if (session_ == nullptr || local_pending_) return;
        local_pending_ = true;
        failed_ = false;
        refresh();
        juce::Component::SafePointer<SoundOutputSwitch> safe(this);
        juce::MessageManager::callAsync([safe, hardware] {
            if (safe == nullptr) return;
            const auto receipt = safe->session_->output().requestHardwareMode(hardware);
            safe->failed_ = !receipt.accepted();
            safe->failed_status_ = statusTextFromUtf8(
                safe->session_->snapshot().output_status);
            safe->local_pending_ = false;
            safe->refresh();
        });
    }
    EditorSession* session_{};
    juce::TextButton emu_, hardware_;
    juce::Label status_;
    bool local_pending_{}, failed_{};
    juce::String failed_status_;
};

inline void configureMasterVolumeSlider(
    juce::Slider& slider,
    EditorSession& session,
    juce::Component* popup_parent) {
    slider.setSliderStyle(juce::Slider::RotaryVerticalDrag);
    slider.setRange(0.0, 100.0, 1.0);
    slider.setValue(
        session.snapshot().master_volume_percent,
        juce::dontSendNotification);
    slider.setVelocityBasedMode(false);
    slider.setMouseDragSensitivity(120);
    slider.setScrollWheelEnabled(true);
    slider.setDoubleClickReturnValue(true, 100.0);
    slider.setTextBoxStyle(
        juce::Slider::NoTextBox, false, 0, 0);
    slider.setTextValueSuffix("%");
    slider.setPopupDisplayEnabled(true, true, popup_parent);
    slider.setTooltip(
        juce::String::fromUTF8(
            "マスターボリューム 0～100%。PSG・SCC・OPLLの"
            "合成後、Windowsへ出力する全画面共通音量です。"
            "上下ドラッグまたはホイールで変更、"
            "ダブルクリックで100%へ戻します"));
    slider.onValueChange = [&slider, &session] {
        session.output().setMasterVolumePercent(
            juce::roundToInt(slider.getValue()));
    };
}

inline void configureMasterVolumeLabel(juce::Label& label) {
    label.setText(
        juce::String::fromUTF8("音量"),
        juce::dontSendNotification);
    label.setFont(UiFonts::body());
    label.setJustificationType(juce::Justification::centred);
    label.setInterceptsMouseClicks(false, false);
}

inline void synchronizeMasterVolumeSlider(
    juce::Slider& slider,
    std::uint64_t& observed_revision,
    EditorSession& session) {
    const auto snap = session.snapshot();
    if (snap.master_volume_revision == observed_revision) {
        return;
    }
    observed_revision = snap.master_volume_revision;
    slider.setValue(
        snap.master_volume_percent,
        juce::dontSendNotification);
}

struct TimbreLibraryWidgets {
    juce::Label& title;
    juce::TextEditor& filter;
    juce::ComboBox& set_filter;
    juce::TextButton& tag_filter;
    juce::TextButton& tag_manage;
    juce::ToggleButton& favorite_only;
    juce::TextButton& ab_audition;
    juce::ComboBox& sort;
    juce::ComboBox& list;
    juce::TextButton& library_load;
    juce::TextButton& library_delete;
    juce::TextEditor& name;
    juce::TextButton& library_rename;
    juce::TextButton& tags;
    juce::TextEditor& memo;
    juce::ToggleButton& favorite;
    juce::TextButton& library_save;
    juce::TextButton& library_save_as;
    juce::TextButton& library_new;
    juce::TextButton& library_import;
    juce::TextButton& library_export;
    juce::Label& mgsc_title;
    juce::Label& output_number_label;
    juce::TextEditor& output_number;
    juce::TextEditor& mgsc_preview;
};

inline void layoutTimbreLibraryPanel(
    juce::Rectangle<int> panel,
    TimbreLibraryWidgets widgets) {
    using namespace UiLayout;
    auto area = panel.reduced(panelPad);
    widgets.title.setBounds(area.removeFromTop(libraryTitleH));
    area.removeFromTop(sm);
    layoutLibraryBrowserChrome(
        area,
        LibraryBrowserChromeWidgets{
            widgets.filter,
            widgets.tag_filter,
            widgets.tag_manage,
            widgets.favorite_only,
            widgets.ab_audition,
            widgets.sort,
            widgets.list,
            widgets.library_load,
            widgets.library_delete,
            widgets.name,
            widgets.library_rename,
            widgets.tags,
            &widgets.memo,
            &widgets.set_filter});
    area.removeFromTop(xs + xs / 2);
    widgets.favorite.setBounds(area.removeFromTop(fieldH));
    area.removeFromTop(sm);

    auto edit_row = area.removeFromTop(libraryButtonH);
    const int edit_w =
        (edit_row.getWidth() - controlGap * 2) / 3;
    widgets.library_save.setBounds(
        edit_row.removeFromLeft(juce::jmax(libraryButtonMinW, edit_w)));
    edit_row.removeFromLeft(controlGap);
    widgets.library_save_as.setBounds(
        edit_row.removeFromLeft(juce::jmax(libraryButtonMinW, edit_w)));
    edit_row.removeFromLeft(controlGap);
    widgets.library_new.setBounds(edit_row);

    area.removeFromTop(xs + xs / 2);
    auto file_row = area.removeFromTop(libraryButtonH);
    const int file_w =
        (file_row.getWidth() - controlGap) / 2;
    widgets.library_import.setBounds(
        file_row.removeFromLeft(juce::jmax(libraryButtonMinW, file_w)));
    file_row.removeFromLeft(controlGap);
    widgets.library_export.setBounds(file_row);

    area.removeFromTop(sm);
    widgets.mgsc_title.setBounds(area.removeFromTop(libraryTitleH));
    area.removeFromTop(xs);
    auto number_row = area.removeFromTop(fieldH);
    widgets.output_number_label.setBounds(
        number_row.removeFromLeft(UiScale::sx(118)));
    number_row.removeFromLeft(sm);
    widgets.output_number.setBounds(
        number_row.removeFromLeft(UiScale::sx(54)));
    area.removeFromTop(sm);
    widgets.mgsc_preview.setBounds(area);
}

struct CompositeLibraryWidgets {
    juce::Label& title;
    juce::TextEditor& filter;
    juce::ComboBox& set_filter;
    juce::TextButton& tag_filter;
    juce::TextButton& tag_manage;
    juce::ToggleButton& favorite_only;
    juce::TextButton& ab_audition;
    juce::ComboBox& sort;
    juce::ComboBox& list;
    juce::TextButton& library_load;
    juce::TextButton& library_delete;
    juce::TextEditor& name;
    juce::TextButton& library_rename;
    juce::TextButton& tags;
    juce::ToggleButton& favorite;
    juce::TextButton& library_save;
    juce::TextButton& library_save_as;
    juce::TextButton& library_new;
    juce::TextButton& library_duplicate;
};

inline void layoutCompositeLibraryPanel(
    juce::Rectangle<int> panel,
    CompositeLibraryWidgets widgets) {
    using namespace UiLayout;
    auto area = panel.reduced(panelPad);
    widgets.title.setBounds(area.removeFromTop(libraryTitleH));
    area.removeFromTop(sm);
    layoutLibraryBrowserChrome(
        area,
        LibraryBrowserChromeWidgets{
            widgets.filter,
            widgets.tag_filter,
            widgets.tag_manage,
            widgets.favorite_only,
            widgets.ab_audition,
            widgets.sort,
            widgets.list,
            widgets.library_load,
            widgets.library_delete,
            widgets.name,
            widgets.library_rename,
            widgets.tags,
            nullptr,
            &widgets.set_filter});
    area.removeFromTop(sm);
    widgets.favorite.setBounds(area.removeFromTop(fieldH));
    area.removeFromTop(sm);

    auto edit_row = area.removeFromTop(libraryButtonH);
    const int edit_w =
        (edit_row.getWidth() - controlGap * 2) / 3;
    widgets.library_save.setBounds(
        edit_row.removeFromLeft(juce::jmax(libraryButtonMinW, edit_w)));
    edit_row.removeFromLeft(controlGap);
    widgets.library_save_as.setBounds(
        edit_row.removeFromLeft(juce::jmax(libraryButtonMinW, edit_w)));
    edit_row.removeFromLeft(controlGap);
    widgets.library_new.setBounds(edit_row);

    area.removeFromTop(xs + xs / 2);
    auto extra_row = area.removeFromTop(libraryButtonH);
    widgets.library_duplicate.setBounds(
        extra_row.removeFromLeft(
            juce::jmax(libraryButtonMinW, extra_row.getWidth() / 2)));
}

// Tab traverses siblings by explicit order, then Y/X. Without this, the right
// library column interleaves with the left editor by vertical position.
inline void assignExplicitFocusOrders(
    std::initializer_list<juce::Component*> components,
    int start_order) {
    int order = start_order;
    for (auto* component : components) {
        if (component != nullptr) {
            component->setExplicitFocusOrder(order++);
        }
    }
}


class MgscMidiKeyboardComponent final
    : public juce::MidiKeyboardComponent {
public:
    MgscMidiKeyboardComponent(
        juce::MidiKeyboardState& state,
        Orientation orientation)
        : juce::MidiKeyboardComponent(state, orientation) {}

    juce::String getWhiteNoteText(int midi_note_number) override {
        if (midi_note_number % 12 != 0) {
            return {};
        }
        return "C" + juce::String(midi_note_number / 12 - 1);
    }

    void drawWhiteNote(
        int midi_note_number,
        juce::Graphics& graphics,
        juce::Rectangle<float> area,
        bool is_down,
        bool is_over,
        juce::Colour line_colour,
        juce::Colour text_colour) override {
        auto overlay = juce::Colours::transparentWhite;
        if (is_down) {
            overlay = findColour(keyDownOverlayColourId);
        }
        if (is_over) {
            overlay = overlay.overlaidWith(
                findColour(mouseOverKeyOverlayColourId));
        }
        graphics.setColour(overlay);
        graphics.fillRect(area);

        const auto text = getWhiteNoteText(midi_note_number);
        if (text.isNotEmpty()) {
            // Body role: C* labels match parameter / value chrome.
            const auto font_height = juce::jmin(
                UiFonts::bodyHeight(),
                getKeyWidth() * 0.9F);
            graphics.setColour(text_colour);
            graphics.setFont(
                UiFonts::body()
                    .withHeight(font_height)
                    .withHorizontalScale(0.8F));
            switch (getOrientation()) {
            case horizontalKeyboard:
                graphics.drawText(
                    text,
                    area.withTrimmedLeft(1.0F).withTrimmedBottom(2.0F),
                    juce::Justification::centredBottom,
                    false);
                break;
            case verticalKeyboardFacingLeft:
                graphics.drawText(
                    text,
                    area.reduced(2.0F),
                    juce::Justification::centredLeft,
                    false);
                break;
            case verticalKeyboardFacingRight:
                graphics.drawText(
                    text,
                    area.reduced(2.0F),
                    juce::Justification::centredRight,
                    false);
                break;
            default:
                break;
            }
        }

        if (!line_colour.isTransparent()) {
            graphics.setColour(line_colour);
            switch (getOrientation()) {
            case horizontalKeyboard:
                graphics.fillRect(area.withWidth(1.0F));
                break;
            case verticalKeyboardFacingLeft:
                graphics.fillRect(area.withHeight(1.0F));
                break;
            case verticalKeyboardFacingRight:
                graphics.fillRect(area.removeFromBottom(1.0F));
                break;
            default:
                break;
            }
            if (midi_note_number == getRangeEnd()) {
                switch (getOrientation()) {
                case horizontalKeyboard:
                    graphics.fillRect(
                        area.expanded(1.0F, 0).removeFromRight(1.0F));
                    break;
                case verticalKeyboardFacingLeft:
                    graphics.fillRect(
                        area.expanded(0, 1.0F).removeFromBottom(1.0F));
                    break;
                case verticalKeyboardFacingRight:
                    graphics.fillRect(
                        area.expanded(0, 1.0F).removeFromTop(1.0F));
                    break;
                default:
                    break;
                }
            }
        }
    }
};

enum class SnapshotResult : int {
    Success = 0,
    MissingContent = 10,
    InvalidImage = 11,
    DirectoryFailure = 12,
    StreamFailure = 13,
    PngFailure = 14,
    InvalidPath = 15,
    WindowRoutingFailure = 16,
};

inline [[nodiscard]] SnapshotResult writeComponentPngSnapshot(
    juce::Component& component,
    const juce::File& output_file) {
    if (component.getWidth() <= 0 || component.getHeight() <= 0) {
        return SnapshotResult::MissingContent;
    }
    const auto image = component.createComponentSnapshot(
        component.getLocalBounds(),
        true,
        1.0F);
    if (!image.isValid()) {
        return SnapshotResult::InvalidImage;
    }
    if (output_file.getParentDirectory().createDirectory().failed()) {
        return SnapshotResult::DirectoryFailure;
    }
    auto stream = output_file.createOutputStream();
    if (stream == nullptr || !stream->openedOk()) {
        return SnapshotResult::StreamFailure;
    }
    if (!stream->setPosition(0) || !stream->truncate()) {
        return SnapshotResult::StreamFailure;
    }
    juce::PNGImageFormat format;
    return format.writeImageToStream(image, *stream)
        ? SnapshotResult::Success
        : SnapshotResult::PngFailure;
}

[[nodiscard]] inline SnapshotResult showAppSettings(
    EditorSession& session_ref,
    juce::Component& owner,
    int initial_tab = 0,
    const juce::File* capture_file = nullptr,
    std::function<void(int)> apply_midi = {},
    std::function<void()> midi_changed = {}) {
    UiScale::forceGlobalForNonEditorUi();
    auto* session = &session_ref;

    class SettingsContent final : public juce::Component, private juce::Timer {
    public:
        SettingsContent(
            EditorSession& session,
            int selected_midi_id,
            int initial_tab)
            : session_(session) {
            tabs_.setOutline(0);
            addAndMakeVisible(tabs_);

            auto* view_page = new juce::Component();
            ui_scale_label_.setText(
                juce::String::fromUTF8("画面の大きさ"),
                juce::dontSendNotification);
            ui_scale_label_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFFE6EDF3));
            ui_scale_label_.setTooltip(
                juce::String::fromUTF8(
                    "編集画面・ダイアログなどアプリ全体の表示倍率。"
                    "ウィンドウの位置とサイズは保存しません。"));
            view_page->addAndMakeVisible(ui_scale_label_);
            ui_scale_.addItem("125%", 125);
            ui_scale_.addItem("100%", 100);
            ui_scale_.addItem("75%", 75);
            ui_scale_.setSelectedId(
                UiScale::global_percent, juce::dontSendNotification);
            ui_scale_.setTooltip(ui_scale_label_.getTooltip());
            view_page->addAndMakeVisible(ui_scale_);

            auto* midi_page = new juce::Component();
            midi_help_.setText(
                juce::String::fromUTF8(
                    "使用するMIDI入力機器を選択してください。\n"
                    "接続状態は鍵盤上部のオクターブ操作（PgUp）の右側へ常時表示されます。"),
                juce::dontSendNotification);
            midi_help_.setJustificationType(
                juce::Justification::topLeft);
            midi_help_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFFE6EDF3));
            midi_page->addAndMakeVisible(midi_help_);

            juce::StringArray devices;
            devices.add(juce::String::fromUTF8("MIDI入力なし"));
            for (const auto& device : session_.snapshot().midi_devices) {
                devices.add(device.name);
            }
            midi_input_.addItemList(devices, 1);
            midi_input_.setSelectedId(
                selected_midi_id, juce::dontSendNotification);
            midi_page->addAndMakeVisible(midi_input_);

            apply_midi_.setButtonText(
                juce::String::fromUTF8("適用"));
            refresh_.setButtonText(
                juce::String::fromUTF8("一覧更新"));
            midi_page->addAndMakeVisible(apply_midi_);
            midi_page->addAndMakeVisible(refresh_);

            auto* output_page = new juce::Component();
            pc_audio_help_.setText(
                juce::String::fromUTF8(
                    "PC音声出力を選びます。既定はWASAPI共有モードです。\n"
                    "ASIOはドライバー選択後に適用し、必要ならASIO設定を開きます。"),
                juce::dontSendNotification);
            pc_audio_help_.setJustificationType(
                juce::Justification::topLeft);
            pc_audio_help_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFFE6EDF3));
            output_page->addAndMakeVisible(pc_audio_help_);

            pc_audio_kind_.addItem(
                juce::String::fromUTF8(
                    "既定出力 (WASAPI共有モード)"),
                1);
            pc_audio_kind_.addItem("ASIO", 2);
            pc_audio_kind_.setSelectedId(
                session_.snapshot().pc_audio_backend
                        == PcAudioBackend::Asio
                    ? 2
                    : 1,
                juce::dontSendNotification);
            output_page->addAndMakeVisible(pc_audio_kind_);

            const auto saved_driver =
                session_.snapshot().asio_driver_name;
            int saved_driver_id{};
            int driver_id = 1;
            if (session_.snapshot().capabilities.audio_device_settings) {
                for (const auto& driver :
                     session_.output().availableAsioDrivers()) {
                    asio_driver_.addItem(
                        juce::String::fromUTF8(driver.c_str()),
                        driver_id);
                    if (driver == saved_driver) {
                        saved_driver_id = driver_id;
                    }
                    ++driver_id;
                }
            }
            if (saved_driver_id != 0) {
                asio_driver_.setSelectedId(
                    saved_driver_id, juce::dontSendNotification);
            } else if (asio_driver_.getNumItems() > 0) {
                asio_driver_.setSelectedItemIndex(
                    0, juce::dontSendNotification);
            }
            output_page->addAndMakeVisible(asio_driver_);

            asio_settings_.setButtonText(
                juce::String::fromUTF8("ASIO設定"));
            output_page->addAndMakeVisible(asio_settings_);
            pc_audio_status_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFF9AA8B5));
            pc_audio_status_.setJustificationType(
                juce::Justification::topLeft);
            output_page->addAndMakeVisible(pc_audio_status_);
            acceptPcAudioSelection();
            pc_audio_kind_.onChange = [this] {
                observePcAudioSelectionEdit();
                const auto asio = pc_audio_kind_.getSelectedId() == 2;
                asio_driver_.setEnabled(asio);
            };
            asio_driver_.onChange = [this] {
                observePcAudioSelectionEdit();
            };
            asio_driver_.setEnabled(
                pc_audio_kind_.getSelectedId() == 2);
            refreshPcAudioStatus();
            startTimerHz(5);
            applyCapabilityGrey();

            mamidi_help_.setText(
                juce::String::fromUTF8(
                    "実機出力の接続先を設定します。MAmidiMEmo は "
                    "MAmidiMEmo.exe -chip_server 起動後に接続します。\n"
                    "切断時はエミュレータへ自動切替しません。"),
                juce::dontSendNotification);
            mamidi_help_.setFont(UiFonts::body());
            mamidi_help_.setJustificationType(
                juce::Justification::topLeft);
            mamidi_help_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFFE6EDF3));
            output_page->addAndMakeVisible(mamidi_help_);

            const auto mamidi =
                session_.snapshot().hardware_settings;
            host_.setText(mamidi.host, false);
            UiFonts::styleBodyField(host_);
            port_.setInputRestrictions(5, "0123456789");
            port_.setText(juce::String(mamidi.port), false);
            UiFonts::styleBodyField(port_);
            unit_.setInputRestrictions(3, "0123456789");
            unit_.setText(juce::String(mamidi.unit_no), false);
            UiFonts::styleBodyField(unit_);
            scc_plus_.setButtonText("SCC+");
            scc_plus_.setToggleState(
                mamidi.scc_plus, juce::dontSendNotification);
            waveform_monitor_.setButtonText(
                juce::String::fromUTF8("波形モニタ"));
            waveform_monitor_.setTooltip(
                juce::String::fromUTF8(
                    "MAmidiMEmo 経由で実機へ出力しているときも、"
                    "画面の波形表示用に内蔵の音源シミュレーションで"
                    "波形を生成します。"
                    "パソコンのスピーカーからは鳴りません。"));
            waveform_monitor_.setToggleState(
                mamidi.waveform_monitor,
                juce::dontSendNotification);
            output_page->addAndMakeVisible(host_);
            output_page->addAndMakeVisible(port_);
            output_page->addAndMakeVisible(unit_);
            output_page->addAndMakeVisible(scc_plus_);
            output_page->addAndMakeVisible(waveform_monitor_);

            opll_silence_label_.setText(
                juce::String::fromUTF8(
                    "OPLLキーオフ後の強制消音（秒）"),
                juce::dontSendNotification);
            opll_silence_label_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFFE6EDF3));
            output_page->addAndMakeVisible(opll_silence_label_);
            opll_silence_seconds_.setInputRestrictions(
                4, "0123456789");
            opll_silence_seconds_.setText(
                juce::String(
                    session_.snapshot().opll_keyoff_silence_seconds),
                false);
            UiFonts::styleBodyField(opll_silence_seconds_);
            opll_silence_seconds_.setTooltip(
                juce::String::fromUTF8(
                    "OPLLでキーオフ後も鳴り続ける音色（RR=0など）を、"
                    "指定秒数後に強制消音します。0で無効。"
                    "鍵盤演奏と1秒プレビューの両方に適用します。"));
            output_page->addAndMakeVisible(opll_silence_seconds_);
            displayed_hardware_fields_ = hardwareFieldValues();

            apply_output_.setButtonText(
                juce::String::fromUTF8("適用"));
            reconnect_.setButtonText(
                juce::String::fromUTF8("再接続"));
            output_page->addAndMakeVisible(apply_output_);
            output_page->addAndMakeVisible(reconnect_);

            output_status_.setColour(
                juce::Label::textColourId,
                juce::Colour(0xFF9AA8B5));
            const auto output_caps = session_.snapshot().capabilities;
            output_status_.setText(
                (output_caps.hardware_output || output_caps.mamidi)
                    ? statusTextFromUtf8(
                          session_.output().hardwareStatus())
                    : juce::String{},
                juce::dontSendNotification);
            output_page->addAndMakeVisible(output_status_);

            tabs_.addTab(
                "View",
                juce::Colour(0xFF243040),
                view_page,
                true);
            tabs_.addTab(
                "MIDI",
                juce::Colour(0xFF243040),
                midi_page,
                true);
            tabs_.addTab(
                "Output",
                juce::Colour(0xFF243040),
                output_page,
                true);
            tabs_.addTab(
                "About",
                juce::Colour(0xFF243040),
                new AboutPanel(),
                true);
            tabs_.setCurrentTabIndex(
                juce::jlimit(0, 3, initial_tab),
                juce::dontSendNotification);

            close_.setButtonText(
                juce::String::fromUTF8("閉じる"));
            addAndMakeVisible(close_);
            setSize(
                UiLayout::settingsDialogW,
                UiLayout::settingsDialogH);
        }

        void paint(juce::Graphics& graphics) override {
            UiScale::forceGlobalForNonEditorUi();
            juce::Component::paint(graphics);
        }

        void resized() override {
            UiScale::forceGlobalForNonEditorUi();
            auto area = getLocalBounds().reduced(UiLayout::panelPad);
            auto bottom = area.removeFromBottom(UiLayout::fieldH);
            close_.setBounds(bottom.removeFromRight(UiScale::sx(96)));
            area.removeFromBottom(UiLayout::sm);
            tabs_.setBounds(area);
            tabs_.setTabBarDepth(UiLayout::fieldH);

            if (auto* view_page = tabs_.getTabContentComponent(0)) {
                auto page = view_page->getLocalBounds().reduced(UiLayout::md);
                ui_scale_label_.setBounds(
                    page.removeFromTop(UiLayout::fieldH));
                page.removeFromTop(UiLayout::sm);
                ui_scale_.setBounds(
                    page.removeFromTop(UiLayout::fieldH).removeFromLeft(
                        UiScale::sx(160)));
            }
            if (auto* midi_page = tabs_.getTabContentComponent(1)) {
                auto page = midi_page->getLocalBounds().reduced(UiLayout::md);
                midi_help_.setBounds(page.removeFromTop(UiScale::sx(56)));
                page.removeFromTop(UiLayout::sm);
                midi_input_.setBounds(
                    page.removeFromTop(UiScale::sx(28)));
                page.removeFromTop(UiLayout::md);
                auto row = page.removeFromTop(UiScale::sx(30));
                apply_midi_.setBounds(row.removeFromLeft(UiScale::sx(96)));
                row.removeFromLeft(UiLayout::sm);
                refresh_.setBounds(row.removeFromLeft(UiScale::sx(96)));
            }
            if (auto* output_page =
                    tabs_.getTabContentComponent(2)) {
                auto page =
                    output_page->getLocalBounds().reduced(12);
                if (session_.snapshot().capabilities.audio_device_settings) {
                pc_audio_help_.setBounds(page.removeFromTop(48));
                page.removeFromTop(8);
                pc_audio_kind_.setBounds(page.removeFromTop(28));
                page.removeFromTop(8);
                asio_driver_.setBounds(page.removeFromTop(28));
                page.removeFromTop(8);
                asio_settings_.setBounds(
                    page.removeFromTop(30).removeFromLeft(112));
                page.removeFromTop(8);
                pc_audio_status_.setBounds(page.removeFromTop(48));
                page.removeFromTop(12);
                }
                mamidi_help_.setBounds(page.removeFromTop(72));
                page.removeFromTop(10);
                auto row = page.removeFromTop(UiLayout::fieldH);
                host_.setBounds(row.removeFromLeft(180));
                row.removeFromLeft(8);
                port_.setBounds(row.removeFromLeft(72));
                row.removeFromLeft(8);
                unit_.setBounds(row.removeFromLeft(54));
                row.removeFromLeft(8);
                scc_plus_.setBounds(row.removeFromLeft(72));
                page.removeFromTop(10);
                waveform_monitor_.setBounds(
                    page.removeFromTop(UiLayout::fieldH));
                page.removeFromTop(10);
                opll_silence_label_.setBounds(
                    page.removeFromTop(22));
                page.removeFromTop(4);
                opll_silence_seconds_.setBounds(
                    page.removeFromTop(28).removeFromLeft(96));
                page.removeFromTop(12);
                auto buttons = page.removeFromTop(30);
                apply_output_.setBounds(buttons.removeFromLeft(96));
                buttons.removeFromLeft(8);
                reconnect_.setBounds(buttons.removeFromLeft(96));
                page.removeFromTop(12);
                output_status_.setBounds(page.removeFromTop(48));
            }
        }

        std::array<juce::String, 6> hardwareFieldValues() const {
            return {host_.getText(), port_.getText(), unit_.getText(),
                scc_plus_.getToggleState() ? "1" : "0",
                waveform_monitor_.getToggleState() ? "1" : "0",
                opll_silence_seconds_.getText()};
        }

        void refreshOutputStatus() {
            const auto snap = session_.snapshot();
            const auto caps = snap.capabilities;
            const bool enabled = !snap.output_switch_pending;
            const auto values = hardwareFieldValues();
            auto normalized = values;
            normalized[0] = values[0].trim();
            if (normalized[0].isEmpty()) normalized[0] = "localhost";
            normalized[1] = juce::String(juce::jlimit(1, 65535, values[1].getIntValue()));
            normalized[2] = juce::String(juce::jlimit(0, 255, values[2].getIntValue()));
            normalized[5] = juce::String(juce::jlimit(0, 9999, values[5].getIntValue()));
            hardware_fields_edited_ = hardware_fields_edited_
                || values != displayed_hardware_fields_;
            const auto& settings = snap.hardware_settings;
            const std::array<juce::String, 6> confirmed{
                juce::String::fromUTF8(settings.host.c_str()),
                juce::String(settings.port), juce::String(settings.unit_no),
                settings.scc_plus ? "1" : "0",
                settings.waveform_monitor ? "1" : "0",
                juce::String(snap.opll_keyoff_silence_seconds)};
            if (enabled && (!hardware_fields_edited_ || normalized == confirmed)) {
                host_.setText(confirmed[0], false);
                port_.setText(confirmed[1], false);
                unit_.setText(confirmed[2], false);
                scc_plus_.setToggleState(settings.scc_plus, juce::dontSendNotification);
                waveform_monitor_.setToggleState(settings.waveform_monitor, juce::dontSendNotification);
                opll_silence_seconds_.setText(confirmed[5], false);
                displayed_hardware_fields_ = confirmed;
                hardware_fields_edited_ = false;
            }
            if (caps.hardware_output || caps.mamidi || caps.vsif) {
                host_.setEnabled(enabled);
                port_.setEnabled(enabled);
                unit_.setEnabled(enabled);
                scc_plus_.setEnabled(enabled);
                waveform_monitor_.setEnabled(enabled);
                opll_silence_seconds_.setEnabled(enabled);
                apply_output_.setEnabled(enabled);
                reconnect_.setEnabled(enabled);
            }
            output_status_.setText(
                (caps.hardware_output || caps.mamidi)
                    ? statusTextFromUtf8(
                          session_.output().hardwareStatus())
                    : juce::String{},
                juce::dontSendNotification);
        }

        void acceptPcAudioSelection() {
            pc_audio_selection_edited_ = false;
            pc_audio_displayed_kind_id_ = pc_audio_kind_.getSelectedId();
            pc_audio_displayed_driver_ = asio_driver_.getText();
        }

        void observePcAudioSelectionEdit() {
            // ComboBox updates its value before delivering its asynchronous onChange.
            pc_audio_selection_edited_ = pc_audio_selection_edited_
                || pc_audio_kind_.getSelectedId() != pc_audio_displayed_kind_id_
                || asio_driver_.getText() != pc_audio_displayed_driver_;
        }

        void refreshPcAudioStatus() {
            observePcAudioSelectionEdit();
            if (!pc_audio_selection_edited_) {
                pc_audio_kind_.setSelectedId(
                    session_.snapshot().pc_audio_backend == PcAudioBackend::Asio ? 2 : 1,
                    juce::dontSendNotification);
                pc_audio_displayed_kind_id_ = pc_audio_kind_.getSelectedId();
                asio_driver_.setEnabled(pc_audio_kind_.getSelectedId() == 2);
            }
            pc_audio_status_.setText(
                statusTextFromUtf8(
                    session_.snapshot().pc_audio_status),
                juce::dontSendNotification);
            if (!session_.snapshot().capabilities.audio_device_settings) {
                asio_settings_.setEnabled(false);
                return;
            }
            asio_settings_.setEnabled(
                session_.snapshot().asio_control_panel_available);
        }

        void timerCallback() override {
            // Asynchronous device completion must update an already-open dialog.
            // Follow a completed fallback unless the user has staged a new choice.
            refreshPcAudioStatus();
            refreshOutputStatus();
        }

        void applyCapabilityGrey() {
            const auto caps = session_.snapshot().capabilities;
            if (!caps.midi_device_settings) {
                midi_help_.setText("Audio / MIDI: DAW", juce::dontSendNotification);
                midi_input_.setVisible(false);
                apply_midi_.setVisible(false);
                refresh_.setVisible(false);
            }
            if (!caps.audio_device_settings) {
                pc_audio_help_.setVisible(false);
                pc_audio_kind_.setVisible(false);
                asio_driver_.setVisible(false);
                asio_settings_.setVisible(false);
                pc_audio_status_.setVisible(false);
            }
            if (!caps.hardware_output && !caps.mamidi && !caps.vsif) {
                greyOutHostControl(host_);
                greyOutHostControl(port_);
                greyOutHostControl(unit_);
                greyOutHostControl(scc_plus_);
                greyOutHostControl(waveform_monitor_);
                greyOutHostControl(opll_silence_seconds_);
                greyOutHostControl(apply_output_);
                greyOutHostControl(reconnect_);
            }
        }

        juce::TabbedComponent tabs_{
            juce::TabbedButtonBar::TabsAtTop};
        juce::Label ui_scale_label_;
        juce::ComboBox ui_scale_;
        juce::Label midi_help_;
        juce::ComboBox midi_input_;
        juce::TextButton apply_midi_;
        juce::TextButton refresh_;
        juce::Label pc_audio_help_;
        juce::ComboBox pc_audio_kind_;
        juce::ComboBox asio_driver_;
        bool pc_audio_selection_edited_{false};
        int pc_audio_displayed_kind_id_{1};
        juce::String pc_audio_displayed_driver_;
        juce::TextButton asio_settings_;
        juce::Label pc_audio_status_;
        juce::Label mamidi_help_;
        juce::TextEditor host_;
        juce::TextEditor port_;
        juce::TextEditor unit_;
        juce::ToggleButton scc_plus_;
        juce::ToggleButton waveform_monitor_;
        juce::Label opll_silence_label_;
        juce::TextEditor opll_silence_seconds_;
        juce::TextButton apply_output_;
        juce::TextButton reconnect_;
        juce::Label output_status_;
        juce::TextButton close_;
        std::array<juce::String, 6> displayed_hardware_fields_;
        bool hardware_fields_edited_{};
        EditorSession& session_;
    };

    auto* content = new SettingsContent(
        session_ref,
        session_ref.snapshot().midi_selected_combo_id,
        initial_tab);
    auto* dialog = new ModalDialogWindow(
        juce::String::fromUTF8("アプリ設定"),
        juce::Colour(0xFF1B222C));
    dialog->setUsingNativeTitleBar(true);
    dialog->setResizable(false, false);
    dialog->setContentOwned(content, true);
    dialog->centreWithSize(
        content->getWidth(), content->getHeight() + 32);

    if (capture_file != nullptr) {
        // Give fixed-width device controls enough room in documentation.
        // The ordinary settings dialog keeps its existing dimensions.
        content->setSize(UiScale::sx(640), content->getHeight());
        // Public documentation captures must not disclose the installed
        // device list. These widgets have no commit callbacks attached yet.
        content->midi_input_.clear(juce::dontSendNotification);
        content->midi_input_.addItem(
            juce::String::fromUTF8("MIDI入力なし"), 1);
        content->midi_input_.setSelectedId(1, juce::dontSendNotification);
        content->asio_driver_.clear(juce::dontSendNotification);
        content->asio_driver_.addItem("ASIO driver (example)", 1);
        content->asio_driver_.setSelectedId(1, juce::dontSendNotification);
        const auto result =
            writeComponentPngSnapshot(*content, *capture_file);
        delete dialog;
        return result;
    }

    juce::Component::SafePointer<juce::Component> safe(&owner);
    juce::Component::SafePointer<juce::DialogWindow> safe_dialog(
        dialog);
    juce::Component::SafePointer<SettingsContent> safe_content(
        content);

    content->ui_scale_.onChange = [safe, safe_content, safe_dialog, session] {
        if (safe == nullptr || safe_content == nullptr) {
            return;
        }
        const int percent = safe_content->ui_scale_.getSelectedId();
        if (!UiScale::isStep(percent)
            || percent == UiScale::global_percent) {
            return;
        }
        // Clears editor session overrides via listeners; scales all roots.
        UiScale::setGlobalPercent(
            percent,
            standaloneHostPreferences(
                session->snapshot().capabilities));
        safe_content->setSize(
            UiLayout::settingsDialogW,
            UiLayout::settingsDialogH);
        safe_content->sendLookAndFeelChange();
        safe_content->resized();
        if (safe_dialog != nullptr) {
            safe_dialog->setSize(
                safe_content->getWidth(),
                safe_content->getHeight() + 32);
            safe_dialog->centreWithSize(
                safe_dialog->getWidth(),
                safe_dialog->getHeight());
            clampWindowToDisplayWorkArea(*safe_dialog);
        }
    };
    content->apply_midi_.onClick = [safe, safe_content, session, apply_midi] {
        if (safe == nullptr || safe_content == nullptr) {
            return;
        }
        const int selected = safe_content->midi_input_.getSelectedId();
        if (selected == session->snapshot().midi_selected_combo_id) {
            return;
        }
        if (apply_midi) {
            apply_midi(selected);
        } else if (session->snapshot().capabilities.midi_device_settings) {
            session->midi().selectDevice(selected, true);
        }
    };
    content->refresh_.onClick =
        [safe, safe_dialog, session, apply_midi, midi_changed] {
            if (safe == nullptr
                || !session->snapshot()
                        .capabilities.midi_device_settings) {
                return;
            }
            session->midi().refreshDevices(false);
            if (midi_changed) midi_changed();
            if (safe_dialog != nullptr) {
                safe_dialog->exitModalState(0);
            }
            juce::MessageManager::callAsync([safe, session, apply_midi, midi_changed] {
                if (safe != nullptr) {
                    static_cast<void>(
                        showAppSettings(*session, *safe, 1, nullptr,
                            apply_midi, midi_changed));
                }
            });
        };
    content->apply_output_.onClick = [safe, safe_content, session, midi_changed] {
        if (safe == nullptr || safe_content == nullptr) {
            return;
        }
        const auto caps = session->snapshot().capabilities;
        if (!caps.audio_device_settings
            && !caps.hardware_output
            && !caps.mamidi
            && !caps.vsif) {
            return;
        }
        const auto pc_backend =
            safe_content->pc_audio_kind_.getSelectedId() == 2
            ? PcAudioBackend::Asio
            : PcAudioBackend::Wasapi;
        const auto driver_name = utf8String(
            safe_content->asio_driver_.getText());
        if (caps.audio_device_settings) {
            static_cast<void>(session->output().applyPcAudio(
                pc_backend,
                driver_name));
            safe_content->acceptPcAudioSelection();
        }
        safe_content->refreshPcAudioStatus();

        HardwareOutputSettings settings{};
        settings.host = utf8String(
            safe_content->host_.getText().trim());
        if (settings.host.empty()) {
            settings.host = "localhost";
        }
        settings.port = static_cast<std::uint16_t>(juce::jlimit(
            1,
            65535,
            safe_content->port_.getText().getIntValue()));
        settings.unit_no = static_cast<std::uint8_t>(juce::jlimit(
            0,
            255,
            safe_content->unit_.getText().getIntValue()));
        settings.scc_plus =
            safe_content->scc_plus_.getToggleState();
        settings.waveform_monitor =
            safe_content->waveform_monitor_.getToggleState();
        const int silence_seconds = juce::jlimit(
            0,
            9999,
            safe_content->opll_silence_seconds_.getText()
                .getIntValue());
        static_cast<void>(session->output().applyHardwareSettings(
            std::move(settings), silence_seconds));
        // Keep the submitted draft while the accepted operation is pending.
        // Its completion must not overwrite edits made in another window.
        safe_content->refreshOutputStatus();
        if (midi_changed) midi_changed();
    };
    content->asio_settings_.onClick = [safe, safe_content, session] {
        if (safe == nullptr || safe_content == nullptr) {
            return;
        }
        static_cast<void>(
            session->output().showAsioControlPanel());
        safe_content->refreshPcAudioStatus();
    };
    content->reconnect_.onClick = [safe, safe_content, session, midi_changed] {
        if (safe == nullptr || safe_content == nullptr) {
            return;
        }
        const auto caps = session->snapshot().capabilities;
        if (!caps.hardware_output && !caps.mamidi && !caps.vsif) {
            return;
        }
        MGSTC_UI_ACTIVITY(
            "settings: MAmidiMEmo reconnect");
        static_cast<void>(
            session->output().reconnectHardware());
        safe_content->refreshOutputStatus();
        if (midi_changed) midi_changed();
    };
    content->close_.onClick = [safe_dialog] {
        if (safe_dialog != nullptr) {
            safe_dialog->exitModalState(0);
        }
    };

    dialog->enterModalState(true, nullptr, true);
    return SnapshotResult::Success;
}


class PerformanceKeyboard final
    : public juce::Component,
      private juce::MidiKeyboardState::Listener,
      private juce::Timer,
      private MidiDrainListener {
public:
    friend struct SatelliteEditorParityTestAccess;
    using NoteCallback = std::function<void(std::uint8_t)>;
    using ModeCallback = std::function<void(bool)>;
    using SuppressCallback = std::function<bool()>;

    explicit PerformanceKeyboard(EditorSession& session)
        : session_(session),
          keyboard_(
              keyboard_state_,
              juce::MidiKeyboardComponent::horizontalKeyboard) {
        keyboard_state_.addListener(this);
        keyboard_.setAvailableRange(24, 119);
        keyboard_.setLowestVisibleKey(24);
        keyboard_.setScrollButtonsVisible(false);
        keyboard_.setMidiChannel(kScreenMidiChannel);
        keyboard_.setColour(
            juce::MidiKeyboardComponent::keyDownOverlayColourId,
            juce::Colour(0xFF35C4ED));
        // JUCE default is "awsedftgyhujkolp;" (home-row). Spec uses
        // Z/S/X… + Q-row via pollPcKeyboard scan codes instead.
        keyboard_.clearKeyMappings();
        keyboard_.setWantsKeyboardFocus(false);
        addAndMakeVisible(keyboard_);

        midi_input_.setTextWhenNothingSelected(
            juce::String::fromUTF8("MIDI入力なし"));
        midi_input_.setTooltip(
            juce::String::fromUTF8(
                "演奏に使用するMIDI入力機器を選択します"));
        midi_input_.onChange = [this] {
            if (!syncing_midi_controls_) {
                allNotesOff();
                session_.midi().selectDevice(
                    midi_input_.getSelectedId(), true);
                syncMidiControls();
            }
        };
        addChildComponent(midi_input_);

        octave_down_.setButtonText("PgDn");
        octave_down_.setTooltip(
            juce::String::fromUTF8(
                "PCキーボードのオクターブを下げます（Page Down）"));
        octave_down_.onClick = [this] { changePcOctave(-1); };
        addAndMakeVisible(octave_down_);

        octave_up_.setButtonText("PgUp");
        octave_up_.setTooltip(
            juce::String::fromUTF8(
                "PCキーボードのオクターブを上げます（Page Up）"));
        octave_up_.onClick = [this] { changePcOctave(1); };
        addAndMakeVisible(octave_up_);

        pc_octave_ = standaloneHostPreferences(
                         session_.snapshot().capabilities)
            ? loadPcOctave()
            : 4;
        updateOctaveLabel();
        octave_label_.setJustificationType(
            juce::Justification::centred);
        addAndMakeVisible(octave_label_);

        midi_status_.setJustificationType(
            juce::Justification::centredLeft);
        midi_status_.setColour(
            juce::Label::textColourId,
            juce::Colour(0xFF9AA8B5));
        addAndMakeVisible(midi_status_);

        mode_.setButtonText("Poly");
        mode_.setTooltip(
            juce::String::fromUTF8(
                "Poly: 複数キーを同時発音 / Mono: 従来の単音発音"));
        mode_.onClick = [this] {
            allNotesOff();
            polyphonic_ = !polyphonic_;
            mode_.setButtonText(polyphonic_ ? "Poly" : "Mono");
            if (mode_changed_) {
                mode_changed_(polyphonic_);
            }
        };
        addAndMakeVisible(mode_);

        single_tone_.setButtonText(juce::String::fromUTF8("単音色"));
        whole_tone_.setButtonText(juce::String::fromUTF8("複合音色全体"));
        configureSegmentButton(single_tone_, 0, 2);
        configureSegmentButton(whole_tone_, 1, 2);
        single_tone_.setLookAndFeel(&scope_look_and_feel_);
        whole_tone_.setLookAndFeel(&scope_look_and_feel_);
        single_tone_.setExplicitFocusOrder(398);
        whole_tone_.setExplicitFocusOrder(399);
        single_tone_.onClick = [this] { setWholeComposite(false); };
        whole_tone_.onClick = [this] { setWholeComposite(true); };
        addChildComponent(single_tone_);
        addChildComponent(whole_tone_);

        if (session_.snapshot().capabilities.midi_device_settings) {
            syncMidiControls();
            session_.midi().addDrainListener(this);
        } else {
            greyOutHostControl(midi_input_);
            greyOutHostControl(midi_status_);
        }
        // Event-driven PC keys / MIDI drain are primary; keep a light
        // safety timer for stuck keys and inactive-window cleanup.
        startTimerHz(15);
    }

    ~PerformanceKeyboard() override {
        stopTimer();
        single_tone_.setLookAndFeel(nullptr);
        whole_tone_.setLookAndFeel(nullptr);
        if (session_.snapshot().capabilities.midi_device_settings) {
            session_.midi().removeDrainListener(this);
        }
        if (standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            MGSTC_UI_ACTIVITY("settings: flush last audition note");
            LastAuditionNoteStore::instance().flushIfDirty();
        }
        keyboard_state_.removeListener(this);
    }

    // Host editors call this from keyPressed / keyStateChanged.
    void setCompositeScopeCallback(std::function<void(bool)> callback) {
        scope_changed_ = std::move(callback);
        single_tone_.setVisible(bool(scope_changed_) && !headless_);
        whole_tone_.setVisible(bool(scope_changed_) && !headless_);
        setWholeComposite(true);
        resized();
    }

    void setWholeComposite(bool whole, bool notify = true) {
        if (notify) allNotesOff();
        whole_composite_ = whole;
        single_tone_.setToggleState(!whole, juce::dontSendNotification);
        whole_tone_.setToggleState(whole, juce::dontSendNotification);
        if (notify && scope_changed_) scope_changed_(whole);
    }

    [[nodiscard]] bool wholeComposite() const noexcept { return whole_composite_; }

    void pollPerformanceInput() {
        serviceActiveWindowInput(true);
    }

    void setCallbacks(
        NoteCallback note_on,
        NoteCallback note_off) {
        note_on_ = std::move(note_on);
        note_off_ = std::move(note_off);
    }

    void setSuppressPcInputCallback(SuppressCallback callback) {
        suppress_pc_input_ = std::move(callback);
    }

    // Keep MIDI / PC keys alive while an approved auxiliary window holds focus.
    void setInputActiveOverride(bool enabled) noexcept {
        input_active_override_ = enabled;
    }

    void setModeCallback(ModeCallback callback) {
        mode_changed_ = std::move(callback);
    }

    [[nodiscard]] bool polyphonic() const noexcept {
        return polyphonic_;
    }

    void setPolyphonic(bool polyphonic) {
        if (polyphonic_ == polyphonic) {
            return;
        }
        allNotesOff();
        polyphonic_ = polyphonic;
        mode_.setButtonText(polyphonic_ ? "Poly" : "Mono");
        if (mode_changed_) {
            mode_changed_(polyphonic_);
        }
    }

    void setModeQueryCallback(std::function<bool()> query) {
        mode_query_ = std::move(query);
    }

    void showSettingsDialog() {
        static_cast<void>(showAppSettings(0, nullptr));
    }

    [[nodiscard]] SnapshotResult captureSettingsTab(
        int initial_tab,
        const juce::File& output_file) {
        return showAppSettings(initial_tab, &output_file);
    }

    [[nodiscard]] bool shouldConsumeKeyPress(
        const juce::KeyPress& key) const {
        if (suppress_pc_input_ && suppress_pc_input_()) {
            return false;
        }
        const auto modifiers = key.getModifiers();
        if (modifiers.isCtrlDown()
            || modifiers.isAltDown()
            || modifiers.isCommandDown()) {
            return false;
        }
        const auto character = key.getTextCharacter();
        if (character >= 0x20 && character != 0x7F) {
            return true;
        }
        const auto code = key.getKeyCode();
        return code == juce::KeyPress::pageUpKey
            || code == juce::KeyPress::pageDownKey;
    }

    [[nodiscard]] bool hasActiveNote() const noexcept {
        return !held_notes_.empty();
    }

    // プログラム差し替え後に、押し中の鍵盤音を同じノートで張り直す。
    void retriggerHeldNotes() {
        if (!note_on_ || held_notes_.empty()) {
            return;
        }
        std::vector<std::uint8_t> notes;
        notes.reserve(held_notes_.size());
        for (const auto& held : held_notes_) {
            const auto note = static_cast<std::uint8_t>(held.note);
            if (std::find(notes.begin(), notes.end(), note)
                == notes.end()) {
                notes.push_back(note);
            }
        }
        for (const auto note : notes) {
            note_on_(note);
        }
    }

    [[nodiscard]] int pcOctave() const noexcept {
        return pc_octave_;
    }

    // ライブラリ管理など鍵盤UI不要な場面向け。MIDI／PCキーのポーリングは継続する。
    void setHeadlessMode(bool headless) {
        headless_ = headless;
        keyboard_.setVisible(!headless);
        midi_input_.setVisible(false);
        octave_down_.setVisible(!headless);
        octave_up_.setVisible(!headless);
        octave_label_.setVisible(!headless);
        midi_status_.setVisible(!headless);
        mode_.setVisible(!headless);
        single_tone_.setVisible(!headless && bool(scope_changed_));
        whole_tone_.setVisible(!headless && bool(scope_changed_));
        setInterceptsMouseClicks(!headless, !headless);
        if (headless) {
            setSize(0, 0);
        }
    }

    void allNotesOff() {
        clearPreviewNote();
        releasePcNote();
        keyboard_state_.allNotesOff(0);
    }

    void showPreviewNote(std::uint8_t note) {
        const auto clamped = static_cast<std::uint8_t>(
            juce::jlimit(24, 119, static_cast<int>(note)));
        if (preview_note_ == clamped) {
            return;
        }
        clearPreviewNote();
        juce::ScopedValueSetter<bool> scoped(preview_update_, true);
        preview_note_ = clamped;
        keyboard_state_.noteOn(
            kPreviewMidiChannel, clamped, 1.0F);
    }

    void clearPreviewNote() {
        if (!preview_note_) {
            return;
        }
        juce::ScopedValueSetter<bool> scoped(preview_update_, true);
        keyboard_state_.noteOff(
            kPreviewMidiChannel, *preview_note_, 1.0F);
        preview_note_.reset();
    }

    void resized() override {
        if (headless_) {
            return;
        }
        auto area = getLocalBounds();
        auto controls = area.removeFromTop(30);
        if (scope_changed_) {
            single_tone_.setBounds(controls.removeFromLeft(UiScale::sx(64)));
            whole_tone_.setBounds(controls.removeFromLeft(UiScale::sx(112)));
            controls.removeFromLeft(UiLayout::controlGap);
        }
        mode_.setBounds(controls.removeFromLeft(68));
        controls.removeFromLeft(10);
        octave_down_.setBounds(controls.removeFromLeft(48));
        controls.removeFromLeft(4);
        octave_label_.setBounds(controls.removeFromLeft(132));
        controls.removeFromLeft(4);
        octave_up_.setBounds(controls.removeFromLeft(48));
        controls.removeFromLeft(12);
        midi_status_.setBounds(controls);
        area.removeFromTop(5);
        keyboard_.setKeyWidth(
            static_cast<float>(area.getWidth()) / 56.0F);
        keyboard_.setBounds(area);
        keyboard_.setLowestVisibleKey(24);
    }

private:
    static constexpr int kPreviewMidiChannel = 14;
    static constexpr int kScreenMidiChannel = 15;
    static constexpr int kPcMidiChannel = 16;

    [[nodiscard]] SnapshotResult showAppSettings(
        int initial_tab,
        const juce::File* capture_file) {
        syncMidiControls();
        juce::Component::SafePointer<PerformanceKeyboard> safe(this);
        return mgstc::app::showAppSettings(
            session_, *this, initial_tab, capture_file,
            [safe](int selected) {
                if (safe == nullptr) return;
                safe->allNotesOff();
                safe->session_.midi().selectDevice(selected, true);
                safe->syncMidiControls();
            },
            [safe] {
                if (safe != nullptr) safe->syncMidiControls();
            });
    }

    struct HeldNote {
        int channel{};
        int note{};
    };

    [[nodiscard]] static juce::File settingsFile() {
        return mgstcApplicationDataDirectory().getChildFile(
            "settings-v1.ini");
    }

    [[nodiscard]] static int loadPcOctave() {
        const auto file = settingsFile();
        const int value = GetPrivateProfileIntW(
            L"Application",
            L"PcKeyboardOctave",
            4,
            file.getFullPathName().toWideCharPointer());
        return juce::jlimit(1, 6, value);
    }

    static void savePcOctave(int octave) {
        const auto file = settingsFile();
        if (file.getParentDirectory()
                .createDirectory()
                .failed()) {
            return;
        }
        const auto path = file.getFullPathName();
        const auto value = juce::String(octave);
        static_cast<void>(WritePrivateProfileStringW(
            L"Application",
            L"SchemaVersion",
            L"1",
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"Application",
            L"PcKeyboardOctave",
            value.toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            nullptr, nullptr, nullptr, path.toWideCharPointer()));
    }

    void syncMidiControls() {
        const auto snap = session_.snapshot();
        if (!snap.capabilities.midi_device_settings) {
            midi_status_.setText({}, juce::dontSendNotification);
            return;
        }
        midi_service_revision_ = snap.midi_revision;
        midi_input_.clear(juce::dontSendNotification);
        midi_input_.addItem(
            juce::String::fromUTF8("MIDI入力なし"), 1);
        for (int index = 0;
             index < static_cast<int>(snap.midi_devices.size());
             ++index) {
            midi_input_.addItem(
                snap.midi_devices[static_cast<std::size_t>(index)].name,
                index + 2);
        }
        syncing_midi_controls_ = true;
        midi_input_.setSelectedId(
            snap.midi_selected_combo_id,
            juce::dontSendNotification);
        syncing_midi_controls_ = false;
        auto status = snap.midi_status;
        if (snap.capabilities.hardware_output || snap.capabilities.mamidi) {
            status += " | ";
            status += statusTextFromUtf8(
                session_.output().hardwareStatus());
        }
        midi_status_.setText(status, juce::dontSendNotification);
    }

    [[nodiscard]] bool windowIsActive() const {
        if (input_active_override_) {
            return juce::Process::isForegroundProcess();
        }
        const auto* top_level = getTopLevelComponent();
        const auto* peer =
            top_level ? top_level->getPeer() : nullptr;
        return peer != nullptr && peer->isFocused();
    }

    void handleNoteOn(
        juce::MidiKeyboardState*,
        int channel,
        int note,
        float) override {
        if (preview_update_) {
            return;
        }
        MGSTC_UI_ACTIVITY("keyboard: note on callbacks");
        const HeldNote incoming{channel, note};
        std::erase_if(
            held_notes_,
            [&](const auto& item) {
                return item.channel == incoming.channel
                    && item.note == incoming.note;
            });
        if (!polyphonic_ && !held_notes_.empty() && note_off_) {
            note_off_(
                static_cast<std::uint8_t>(
                    held_notes_.back().note));
        }
        held_notes_.push_back(incoming);
        if (standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            LastAuditionNoteStore::instance().mark(
                static_cast<std::uint8_t>(note));
        }
        if (note_on_) {
            note_on_(static_cast<std::uint8_t>(note));
        }
    }

    void handleNoteOff(
        juce::MidiKeyboardState*,
        int channel,
        int note,
        float) override {
        if (preview_update_) {
            return;
        }
        MGSTC_UI_ACTIVITY("keyboard: note off callbacks");
        const bool was_active = polyphonic_
            || (
            !held_notes_.empty()
            && held_notes_.back().channel == channel
            && held_notes_.back().note == note);
        std::erase_if(
            held_notes_,
            [&](const auto& item) {
                return item.channel == channel
                    && item.note == note;
            });
        if (!was_active) {
            return;
        }
        if (note_off_) {
            note_off_(static_cast<std::uint8_t>(note));
        }
        if (!polyphonic_ && !held_notes_.empty() && note_on_) {
            note_on_(
                static_cast<std::uint8_t>(
                    held_notes_.back().note));
        }
    }

    void setPcNote(std::optional<std::uint8_t> note) {
        if (pc_note_ == note) {
            return;
        }
        if (pc_note_) {
            keyboard_state_.noteOff(
                kPcMidiChannel, *pc_note_, 1.0F);
        }
        pc_note_ = note;
        if (pc_note_) {
            keyboard_state_.noteOn(
                kPcMidiChannel, *pc_note_, 1.0F);
        }
    }

    void releasePcNote() {
        if (polyphonic_) {
            keyboard_state_.allNotesOff(kPcMidiChannel);
        }
        setPcNote(std::nullopt);
        active_pc_scan_.reset();
    }

    void resetPcKeyEdges() {
        for (std::size_t index = 0;
             index < kPcPerformanceScanCodes.size();
             ++index) {
            pc_key_down_[index] = physicalKeyIsDown(
                kPcPerformanceScanCodes[index]);
        }
        octave_down_key_ =
            virtualKeyIsDown(kPcOctaveDownVirtualKey);
        octave_up_key_ =
            virtualKeyIsDown(kPcOctaveUpVirtualKey);
    }

    void pollPcKeyboard() {
        const auto modifiers =
            juce::ModifierKeys::getCurrentModifiersRealtime();
        if (modifiers.isCtrlDown()
            || modifiers.isCommandDown()
            || (suppress_pc_input_ && suppress_pc_input_())) {
            releasePcNote();
            resetPcKeyEdges();
            return;
        }
        const bool down =
            virtualKeyIsDown(kPcOctaveDownVirtualKey);
        const bool up =
            virtualKeyIsDown(kPcOctaveUpVirtualKey);
        if (down && !octave_down_key_) {
            changePcOctave(-1);
        }
        if (up && !octave_up_key_) {
            changePcOctave(1);
        }
        octave_down_key_ = down;
        octave_up_key_ = up;

        if (polyphonic_) {
            for (std::size_t index = 0;
                 index < kPcPerformanceScanCodes.size();
                 ++index) {
                const auto scan_code = kPcPerformanceScanCodes[index];
                const bool key_down = physicalKeyIsDown(scan_code);
                if (key_down == pc_key_down_[index]) {
                    continue;
                }
                pc_key_down_[index] = key_down;
                const auto note =
                    mgstc::engine::pcKeyboardMidiNoteFromScanCode(
                        scan_code, pc_octave_);
                if (!note) {
                    continue;
                }
                if (key_down) {
                    keyboard_state_.noteOn(
                        kPcMidiChannel, *note, 1.0F);
                } else {
                    keyboard_state_.noteOff(
                        kPcMidiChannel, *note, 1.0F);
                }
            }
            return;
        }

        std::optional<std::uint16_t> newly_pressed;
        for (std::size_t index = 0;
             index < kPcPerformanceScanCodes.size();
             ++index) {
            const auto scan_code =
                kPcPerformanceScanCodes[index];
            const bool key_down = physicalKeyIsDown(scan_code);
            if (key_down && !pc_key_down_[index]) {
                newly_pressed = scan_code;
            }
            pc_key_down_[index] = key_down;
        }
        if (newly_pressed) {
            const auto note =
                mgstc::engine::pcKeyboardMidiNoteFromScanCode(
                    *newly_pressed, pc_octave_);
            if (note) {
                active_pc_scan_ = newly_pressed;
                setPcNote(note);
            }
            return;
        }
        if (!active_pc_scan_
            || physicalKeyIsDown(*active_pc_scan_)) {
            return;
        }
        active_pc_scan_.reset();
        for (std::size_t index =
                 kPcPerformanceScanCodes.size();
             index-- > 0;) {
            if (!pc_key_down_[index]) {
                continue;
            }
            const auto scan_code =
                kPcPerformanceScanCodes[index];
            const auto note =
                mgstc::engine::pcKeyboardMidiNoteFromScanCode(
                    scan_code, pc_octave_);
            if (note) {
                active_pc_scan_ = scan_code;
                setPcNote(note);
                return;
            }
        }
        setPcNote(std::nullopt);
    }

    void changePcOctave(int delta) {
        releasePcNote();
        pc_octave_ = juce::jlimit(1, 6, pc_octave_ + delta);
        if (standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            savePcOctave(pc_octave_);
        }
        updateOctaveLabel();
    }

    void updateOctaveLabel() {
        octave_label_.setText(
            juce::String::fromUTF8("PC Oct ")
                + juce::String(pc_octave_)
                + juce::String::fromUTF8("  Z=C"),
            juce::dontSendNotification);
    }

    void drainPendingMidi() {
        for (const auto& message :
             session_.midi().takePendingMessages()) {
            keyboard_state_.processNextMidiEvent(message);
        }
    }

    void serviceActiveWindowInput(bool poll_pc_keys) {
        if (mode_query_) {
            setPolyphonic(mode_query_());
        }
        const auto caps = session_.snapshot().capabilities;
        if (caps.midi_device_settings
            && midi_service_revision_ != session_.snapshot().midi_revision) {
            syncMidiControls();
        }
        if (!windowIsActive()) {
            allNotesOff();
            resetPcKeyEdges();
            was_window_active_ = false;
            return;
        }
        if (caps.midi_device_settings) {
            if (!was_window_active_) {
                session_.midi().clearPendingMessages();
                was_window_active_ = true;
            }
            drainPendingMidi();
        } else {
            was_window_active_ = true;
        }
        if (poll_pc_keys) {
            pollPcKeyboard();
        }
    }

    void midiMessagesPending() override {
        serviceActiveWindowInput(false);
    }

    void timerCallback() override {
        if (standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            MGSTC_UI_ACTIVITY("settings: flush last audition note");
            LastAuditionNoteStore::instance().flushIfDirty();
        }
        serviceActiveWindowInput(true);
    }

    EditorSession& session_;
    juce::MidiKeyboardState keyboard_state_;
    MgscMidiKeyboardComponent keyboard_;
    juce::ComboBox midi_input_;
    juce::TextButton octave_down_;
    juce::TextButton octave_up_;
    juce::Label octave_label_;
    juce::Label midi_status_;
    MgstcLookAndFeel scope_look_and_feel_;
    juce::TextButton mode_;
    juce::TextButton single_tone_, whole_tone_;
    std::function<void(bool)> scope_changed_;
    bool whole_composite_{true};
    std::vector<HeldNote> held_notes_;
    std::array<bool, kPcPerformanceScanCodes.size()>
        pc_key_down_{};
    std::optional<std::uint16_t> active_pc_scan_;
    std::optional<std::uint8_t> pc_note_;
    std::optional<std::uint8_t> preview_note_;
    NoteCallback note_on_;
    NoteCallback note_off_;
    ModeCallback mode_changed_;
    std::function<bool()> mode_query_;
    SuppressCallback suppress_pc_input_;
    bool input_active_override_{};
    int pc_octave_{4};
    std::uint64_t midi_service_revision_{};
    bool syncing_midi_controls_{};
    bool was_window_active_{};
    bool polyphonic_{true};
    bool preview_update_{};
    bool headless_{};
    bool octave_down_key_{};
    bool octave_up_key_{};
};

class LibraryManagerContent final : public juce::Component {
public:
    using ApplyTagCallback = TagManagementContent::ApplyCallback;
    using PreviewCallback =
        std::function<void(LibraryManagerKind, std::uint64_t)>;
    using OpenEditorCallback =
        std::function<void(LibraryManagerKind, std::uint64_t)>;
    using RefreshEditorsCallback = std::function<void()>;
    using NoteOnCallback = std::function<void(
        LibraryManagerKind, std::uint64_t, std::uint8_t)>;
    using NoteOffCallback = std::function<void(
        LibraryManagerKind, std::uint8_t)>;
    using AllNotesOffCallback = std::function<void()>;
    using ImportPreviewCallback = std::function<void(
        const mgstc::engine::ImportedToneCandidate&)>;
    using ImportEditCallback = std::function<void(
        const mgstc::engine::ImportedToneCandidate&)>;
    using ImportNoteOnCallback = std::function<void(
        const mgstc::engine::ImportedToneCandidate&, std::uint8_t)>;
    using PolyphonicQuery = std::function<bool(LibraryManagerKind)>;

    LibraryManagerContent(
        LibraryManagerKind initial_kind,
        mgstc::engine::TimbreLibrary timbres,
        mgstc::engine::CompositeTimbreLibrary composites,
        EditorSession& session,
        juce::InterProcessLock& shared_library_lock,
        ApplyTagCallback apply_tag,
        PreviewCallback preview,
        OpenEditorCallback open_editor,
        RefreshEditorsCallback refresh_editors,
        NoteOnCallback note_on,
        NoteOffCallback note_off,
        AllNotesOffCallback all_notes_off,
        ImportPreviewCallback import_preview = {},
        ImportEditCallback import_edit = {},
        ImportNoteOnCallback import_note_on = {},
        PolyphonicQuery editor_polyphonic = {},
        std::function<void(const engine::CompositeTimbre&)> patchslide_apply = {},
        std::filesystem::path capture_db_directory = {})
        : timbres_(std::move(timbres)),
          composites_(std::move(composites)),
          apply_tag_(std::move(apply_tag)),
          preview_(std::move(preview)),
          open_editor_(std::move(open_editor)),
          refresh_editors_(std::move(refresh_editors)),
          note_on_(std::move(note_on)),
          note_off_(std::move(note_off)),
          all_notes_off_(std::move(all_notes_off)),
          shared_library_lock_(&shared_library_lock),
          import_preview_(std::move(import_preview)),
          import_edit_(std::move(import_edit)),
          import_note_on_(std::move(import_note_on)),
          editor_polyphonic_(std::move(editor_polyphonic)),
          performance_keyboard_(session) {
        setWantsKeyboardFocus(true);
        tabs_.setTabBarDepth(UiLayout::fieldH);
        addAndMakeVisible(tabs_);

        list_tab_ = std::make_unique<LibraryManagerListTab>(
            initial_kind,
            preview_,
            open_editor_,
            [this] { return reloadLibraries(); },
            [this] { return persistToneLibraries(timbres_, composites_); },
            [this] { return &timbres_; },
            [this] { return &composites_; },
            [this] { performance_keyboard_.allNotesOff(); },
            [this] {
                refreshTagManagementFromLibraries();
                if (refresh_editors_) {
                    refresh_editors_();
                }
            },
            shared_library_lock_,
            [this] { return &tone_sets_; },
            [this] { return &tone_members_; },
            [this] {
                return persistToneSets(tone_sets_, tone_members_);
            });
        tabs_.addTab(
            juce::String::fromUTF8("音色一覧"),
            juce::Colour(UiLayout::panelFill),
            list_tab_.get(),
            false);

        patchslide_tab_ = std::make_unique<PatchSlideBrowserComponent>(
            PatchSlideBrowserComponent::Callbacks{
                [this](const engine::CompositeTimbre& sound) {
                    if (import_preview_) import_preview_(patchSlideImported(sound));
                },
                std::move(patchslide_apply),
                [this](const engine::CompositeTimbre& sound) { registerPatchSlide(sound); },
                [this] {
                    performance_keyboard_.allNotesOff();
                    if (all_notes_off_) all_notes_off_();
                }}, session.backgroundTasks(), session.patchSlideStock(),
            std::move(capture_db_directory));
        tabs_.addTab(juce::String::fromUTF8("パッチスライド"),
            juce::Colour(UiLayout::panelFill), patchslide_tab_.get(), false);

        tag_tab_ = std::make_unique<TagManagementContent>(
            collectCustomTags(),
            apply_tag_,
            true,
            [this] { handleTagManagementChanged(); });
        tabs_.addTab(
            juce::String::fromUTF8("タグ管理"),
            juce::Colour(UiLayout::panelFill),
            tag_tab_.get(),
            false);

        import_tab_ = std::make_unique<ToneImportTab>(
            import_preview_,
            import_edit_,
            [this] { return reloadLibraries(); },
            [this] { return persistToneLibraries(timbres_, composites_); },
            [this] { return &timbres_; },
            [this] { return &composites_; },
            [this] {
                if (list_tab_ != nullptr) {
                    list_tab_->reloadFromParent();
                }
                refreshTagManagementFromLibraries();
                if (refresh_editors_) {
                    refresh_editors_();
                }
            },
            shared_library_lock_);
        tabs_.addTab(
            juce::String::fromUTF8("インポート"),
            juce::Colour(UiLayout::panelFill),
            import_tab_.get(),
            false);
        import_tab_->setMgstcImporter(
            [this](const juce::File& file, juce::String& message) {
                return importPortableMgstc(file, message);
            });

        export_tab_ = std::make_unique<ToneExportTab>(
            *shared_library_lock_,
            [this] { return reloadLibraries(); },
            [this] { return &timbres_; },
            [this] { return &composites_; },
            [this] { return &tone_sets_; },
            [this] { return &tone_members_; });
        tabs_.addTab(
            juce::String::fromUTF8("エクスポート"),
            juce::Colour(UiLayout::panelFill),
            export_tab_.get(),
            false);
        if (list_tab_ != nullptr) {
            list_tab_->setExportHandler(
                [this](const std::vector<LibraryManagerRow>& rows) {
                    if (export_tab_ == nullptr) {
                        return;
                    }
                    for (const auto& row : rows) {
                        if (row.role == LibraryManagerRowRole::SetHeader) {
                            export_tab_->addRequest(
                                ToneExportRequest{true, 0, row.id});
                        } else if (libraryManagerRowIsBody(row)) {
                            export_tab_->addRequest(ToneExportRequest{
                                false,
                                static_cast<std::uint8_t>(row.kind),
                                row.id});
                        }
                    }
                });
        }

        performance_keyboard_.setHeadlessMode(true);
        performance_keyboard_.setCallbacks(
            [this](std::uint8_t note) { handlePerformanceNoteOn(note); },
            [this](std::uint8_t note) {
                handlePerformanceNoteOff(note);
            });
        performance_keyboard_.setModeQueryCallback(
            [this] { return currentEditorPolyphonic(); });
        performance_keyboard_.setSuppressPcInputCallback(
            [this] { return textEntryHasFocusWithin(*this); });
        addChildComponent(performance_keyboard_);

        setSize(
            UiLayout::libraryManagerW,
            UiLayout::libraryManagerH);
        {
            juce::Component::SafePointer<LibraryManagerContent> safe(this);
            ui_scale_listener_ = UiScale::addGlobalListener([safe] {
                if (safe == nullptr) {
                    return;
                }
                UiScale::forceGlobalForNonEditorUi();
                safe->setSize(
                    UiLayout::libraryManagerW,
                    UiLayout::libraryManagerH);
                safe->sendLookAndFeelChange();
                safe->resized();
                if (auto* top = safe->getTopLevelComponent()) {
                    if (auto* window =
                            dynamic_cast<juce::ResizableWindow*>(top)) {
                        window->setResizeLimits(
                            PatchSlideBrowserComponent::minimumContentWidth() + UiLayout::panelPad * 2,
                            UiScale::sx(560), UiScale::sx(1600), UiScale::sx(960));
                        window->setSize(
                            safe->getWidth(),
                            safe->getHeight() + 32);
                        clampWindowToDisplayWorkArea(*window);
                    }
                }
            });
        }
    }

    ~LibraryManagerContent() override {
        UiScale::removeGlobalListener(ui_scale_listener_);
        performance_keyboard_.allNotesOff();
        if (all_notes_off_) {
            all_notes_off_();
        }
    }

    void paint(juce::Graphics& graphics) override {
        UiScale::forceGlobalForNonEditorUi();
        juce::Component::paint(graphics);
    }

    void resized() override {
        UiScale::forceGlobalForNonEditorUi();
        tabs_.setBounds(getLocalBounds());
        tabs_.setTabBarDepth(UiLayout::fieldH);
    }

    void setCaptureTab(int index) {
        tabs_.setCurrentTabIndex(
            juce::jlimit(0, tabs_.getNumTabs() - 1, index),
            juce::dontSendNotification);
        resized();
    }

    void prepareCaptureData() {
        if (mgstcDiagnosticDataDirectory() == juce::File{}) return;
        // Self-authored, in-memory examples only: do not save capture fixtures.
        capture_data_prepared_ = true;
        timbres_ = {};
        composites_ = {};
        const auto now = currentUnixTime();
        engine::TimbreLibraryEntry triangle;
        triangle.category = engine::TimbreCategory::Scc;
        triangle.name = "Demo Triangle";
        triangle.tags = {"Demo"};
        triangle.memo = "Screenshot example";
        const auto waveform = engine::generateSccPreset(
            engine::SccWavePreset::Triangle, engine::SccHarmonic::One);
        for (std::size_t i = 0; i < waveform.size(); ++i)
            triangle.scc_waveform[i] = static_cast<std::uint8_t>(waveform[i]);
        const auto triangle_id = timbres_.add(std::move(triangle), now);
        engine::TimbreLibraryEntry square;
        square.category = engine::TimbreCategory::Scc;
        square.name = "Demo Square";
        square.tags = {"Demo"};
        for (std::size_t i = 0; i < square.scc_waveform.size(); ++i)
            square.scc_waveform[i] = static_cast<std::uint8_t>(i < 16 ? 127 : -128);
        const auto square_id = timbres_.add(std::move(square), now);
        tone_sets_ = {{1, "Demo Set", "Screenshot example", now, now, 1}};
        tone_members_ = {{1, triangle_id, 0, 0}};
        if (list_tab_) list_tab_->reloadFromParent();
        refreshTagManagementFromLibraries();
        if (export_tab_) {
            export_tab_->addRequest({false,
                static_cast<std::uint8_t>(LibraryManagerKind::Scc), triangle_id});
            export_tab_->addRequest({false,
                static_cast<std::uint8_t>(LibraryManagerKind::Scc), square_id});
        }
    }

    void setReplaceMode(
        std::optional<LibraryManagerKind> kind,
        std::function<void(std::uint64_t)> on_replace) {
        const bool replacing = kind.has_value();
        if (list_tab_ != nullptr) {
            list_tab_->setReplaceMode(kind, std::move(on_replace));
        }
        tabs_.setCurrentTabIndex(0, juce::dontSendNotification);
        tabs_.setTabBarDepth(replacing ? 0 : UiLayout::fieldH);
        for (int index = 1; index < tabs_.getNumTabs(); ++index)
            if (auto* bar = tabs_.getTabbedButtonBar().getTabButton(index))
                bar->setEnabled(!replacing);
        resized();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        // Scale shortcuts are editor-only (Composite / SCC / OPLL).
        if (performance_keyboard_.shouldConsumeKeyPress(key)) {
            performance_keyboard_.pollPerformanceInput();
            return true;
        }
        return false;
    }

    bool keyStateChanged(bool) override {
        performance_keyboard_.pollPerformanceInput();
        return false;
    }

    void prepareToHide() {
        if (patchslide_tab_) patchslide_tab_->prepareToHide();
        performance_keyboard_.allNotesOff();
        if (all_notes_off_) {
            all_notes_off_();
        }
    }

    void reloadFromExternalChange() {
        if (!reloadLibraries()) {
            return;
        }
        if (list_tab_ != nullptr) {
            list_tab_->reloadFromParent();
        }
        refreshTagManagementFromLibraries();
    }

private:
    void handlePerformanceNoteOn(std::uint8_t note) {
        if (tabs_.getCurrentContentComponent() == patchslide_tab_.get()) {
            if (import_note_on_ && patchslide_tab_->selectedTimbre()) {
                active_performance_kind_ = LibraryManagerKind::Composite;
                import_note_on_(patchSlideImported(*patchslide_tab_->selectedTimbre()), note);
            }
            return;
        }
        if (tabs_.getCurrentContentComponent() == import_tab_.get()
            && import_tab_ != nullptr
            && import_note_on_) {
            const auto* candidate = import_tab_->selectedCandidate();
            if (candidate == nullptr) {
                return;
            }
            active_performance_kind_ = kindFromImported(*candidate);
            import_note_on_(*candidate, note);
            return;
        }
        if (list_tab_ == nullptr || !note_on_) {
            return;
        }
        const auto target = list_tab_->performanceTarget();
        if (!target) {
            return;
        }
        active_performance_kind_ = target->kind;
        note_on_(target->kind, target->id, note);
    }

    void handlePerformanceNoteOff(std::uint8_t note) {
        if (!note_off_ || !active_performance_kind_) {
            return;
        }
        note_off_(*active_performance_kind_, note);
    }

    [[nodiscard]] std::vector<TagChoice> collectCustomTags() const {
        std::vector<std::vector<std::string>> tag_sets;
        tag_sets.reserve(
            timbres_.entries().size()
            + composites_.entries().size());
        for (const auto& entry : timbres_.entries()) {
            tag_sets.push_back(entry.tags);
        }
        for (const auto& entry : composites_.entries()) {
            tag_sets.push_back(entry.timbre.tags);
        }
        std::vector<TagChoice> custom_tags;
        for (auto usage :
             mgstc::engine::collectTimbreTagUsage(tag_sets)) {
            if (!mgstc::engine::isPresetTimbreTag(usage.name)) {
                custom_tags.push_back(
                    {std::move(usage.name), usage.count});
            }
        }
        return custom_tags;
    }

    bool importPortableMgstc(
        const juce::File& file,
        juce::String& message) {
        const auto source = utf8String(file.loadFileAsString());
        const auto kind = engine::detectMgstcFileKind(source);
        if (kind == engine::MgstcPortableKind::Unknown) {
            message = juce::String::fromUTF8(
                "対応していない .mgstc です");
            return false;
        }
        juce::String prompt = juce::String::fromUTF8(
            "音色を新しい ID で追加します。既存の音色は変更しません。");
        if (kind == engine::MgstcPortableKind::ToneSet) {
            std::string error;
            const auto document =
                engine::deserializeMgstcToneSet(source, &error);
            if (!document) {
                message = juce::String::fromUTF8(
                    "セットファイルを読み取れませんでした");
                return false;
            }
            prompt = juce::String::fromUTF8("セット「")
                + juce::String::fromUTF8(document->name.c_str())
                + juce::String::fromUTF8(
                    "」を新しい音色として追加します。既存の音色とセットは変更しません。");
        }
        if (!juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::QuestionIcon,
                juce::String::fromUTF8("インポート"),
                prompt)) {
            message.clear();
            return false;
        }
        if (shared_library_lock_ == nullptr) {
            message = juce::String::fromUTF8(
                "共有ライブラリを更新できません");
            return false;
        }
        ScopedLibraryIpcLock lock(*shared_library_lock_);
        if (!lock.isLocked() || !reloadLibraries()) {
            message = juce::String::fromUTF8(
                "共有ライブラリを更新できません");
            return false;
        }
        std::string error;
        const auto now = currentUnixTime();
        bool saved = false;
        bool completed_opll_base = false;
        if (kind == engine::MgstcPortableKind::ToneSet) {
            auto document =
                engine::deserializeMgstcToneSet(source, &error);
            if (!document) {
                message = juce::String::fromUTF8(
                    "セットファイルを読み取れませんでした");
                return false;
            }
            for (auto& member : document->members)
                if (auto* composite = std::get_if<engine::CompositeTimbreLibraryEntry>(&member))
                    completed_opll_base |= engine::completeMissingOpllBase(composite->timbre);
            const auto imported = engine::importMgstcToneSet(
                *document,
                timbres_,
                composites_,
                tone_sets_,
                tone_members_,
                now,
                &error);
            saved = imported.has_value()
                && persistToneLibrariesAndSets(
                    timbres_, composites_, tone_sets_, tone_members_);
            if (saved) {
                message = juce::String::fromUTF8("セット「")
                    + juce::String::fromUTF8(imported->set_name.c_str())
                    + juce::String::fromUTF8("」を追加しました");
            }
        } else if (kind == engine::MgstcPortableKind::TimbreLibrary) {
            const auto ids =
                timbres_.importSerialized(source, now, &error);
            saved = ids.has_value() && persistTimbreLibrary(timbres_);
            if (saved) {
                message = juce::String(static_cast<int>(ids->size()))
                    + juce::String::fromUTF8(" 件の音色を追加しました");
            }
        } else {
            const auto imported =
                engine::CompositeTimbreLibrary::deserialize(source, &error);
            if (!imported) {
                message = juce::String::fromUTF8(
                    "複合音色ファイルを読み取れませんでした");
                return false;
            }
            for (const auto& entry : imported->entries()) {
                auto timbre = entry.timbre;
                completed_opll_base |= engine::completeMissingOpllBase(timbre);
                timbre.name = composites_.uniqueName(timbre.name);
                composites_.add(std::move(timbre), now);
            }
            saved = persistCompositeTimbreLibrary(composites_);
            if (saved) {
                message = juce::String(
                    static_cast<int>(imported->entries().size()))
                    + juce::String::fromUTF8(" 件の複合音色を追加しました");
            }
        }
        if (!saved) {
            reloadLibraries();
            message = juce::String::fromUTF8(
                "ライブラリへ保存できませんでした");
            return false;
        }
        if (completed_opll_base)
            message += juce::String::fromUTF8(" / 基本音色なしのため @2 Piano を設定しました");
        if (list_tab_ != nullptr) {
            list_tab_->reloadFromParent();
        }
        refreshTagManagementFromLibraries();
        if (refresh_editors_) {
            refresh_editors_();
        }
        return true;
    }

    bool reloadLibraries() {
        if (capture_data_prepared_) return true;
        std::string error;
        auto loaded = loadToneLibraries(&error);
        if (!loaded) {
            return false;
        }
        timbres_ = std::move(loaded->timbres);
        composites_ = std::move(loaded->composites);
        tone_sets_ = std::move(loaded->sets);
        tone_members_ = std::move(loaded->members);
        return true;
    }

    void refreshTagManagementFromLibraries() {
        if (tag_tab_ != nullptr) {
            tag_tab_->setCustomTags(collectCustomTags());
        }
    }

    void handleTagManagementChanged() {
        if (!reloadLibraries()) {
            return;
        }
        if (refresh_editors_) {
            refresh_editors_();
        }
        if (list_tab_ != nullptr) {
            list_tab_->reloadFromParent();
        }
        refreshTagManagementFromLibraries();
    }

    [[nodiscard]] bool currentEditorPolyphonic() const {
        if (!editor_polyphonic_) {
            return true;
        }
        if (tabs_.getCurrentContentComponent() == patchslide_tab_.get())
            return editor_polyphonic_(LibraryManagerKind::Composite);
        if (tabs_.getCurrentContentComponent() == import_tab_.get()
            && import_tab_ != nullptr) {
            const auto* candidate = import_tab_->selectedCandidate();
            if (candidate != nullptr) {
                return editor_polyphonic_(kindFromImported(*candidate));
            }
        }
        if (list_tab_ != nullptr) {
            if (const auto target = list_tab_->performanceTarget()) {
                return editor_polyphonic_(target->kind);
            }
        }
        return true;
    }

    [[nodiscard]] static LibraryManagerKind kindFromImported(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        switch (candidate.default_register_as) {
        case mgstc::engine::ImportRegisterAs::Scc:
            return LibraryManagerKind::Scc;
        case mgstc::engine::ImportRegisterAs::Composite:
            return LibraryManagerKind::Composite;
        case mgstc::engine::ImportRegisterAs::Opll:
            break;
        }
        return LibraryManagerKind::Opll;
    }

    static engine::ImportedToneCandidate patchSlideImported(const engine::CompositeTimbre& sound) {
        engine::ImportedToneCandidate result;
        result.name = sound.name;
        result.data = sound;
        result.default_register_as = engine::ImportRegisterAs::Composite;
        result.source_format = "OPLL PatchSlide";
        result.tags = sound.tags;
        return result;
    }

    void registerPatchSlide(const engine::CompositeTimbre& sound) {
        ScopedLibraryIpcLock lock(*shared_library_lock_);
        if (!lock.isLocked() || !reloadLibraries()) return;
        auto copy = sound;
        copy.name = composites_.uniqueName(copy.name);
        composites_.add(std::move(copy), currentUnixTime());
        if (!persistCompositeTimbreLibrary(composites_)) {
            reloadLibraries();
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8("複合音色を保存できませんでした。"));
            return;
        }
        list_tab_->reloadFromParent();
        refreshTagManagementFromLibraries();
        if (refresh_editors_) refresh_editors_();
    }

    mgstc::engine::TimbreLibrary timbres_;
    mgstc::engine::CompositeTimbreLibrary composites_;
    std::vector<mgstc::engine::ToneSetRecord> tone_sets_;
    std::vector<mgstc::engine::ToneSetMemberRecord> tone_members_;
    ApplyTagCallback apply_tag_;
    PreviewCallback preview_;
    OpenEditorCallback open_editor_;
    RefreshEditorsCallback refresh_editors_;
    NoteOnCallback note_on_;
    NoteOffCallback note_off_;
    AllNotesOffCallback all_notes_off_;
    juce::InterProcessLock* shared_library_lock_{};
    ImportPreviewCallback import_preview_;
    ImportEditCallback import_edit_;
    ImportNoteOnCallback import_note_on_;
    PolyphonicQuery editor_polyphonic_;
    PerformanceKeyboard performance_keyboard_;
    std::optional<LibraryManagerKind> active_performance_kind_;
    juce::TabbedComponent tabs_{
        juce::TabbedButtonBar::TabsAtTop};
    std::unique_ptr<LibraryManagerListTab> list_tab_;
    std::unique_ptr<PatchSlideBrowserComponent> patchslide_tab_;
    std::unique_ptr<TagManagementContent> tag_tab_;
    std::unique_ptr<ToneImportTab> import_tab_;
    std::unique_ptr<ToneExportTab> export_tab_;
    std::uint64_t ui_scale_listener_{};
    bool capture_data_prepared_{};
};

class LibraryManagerWindow final : public juce::DocumentWindow {
public:
    LibraryManagerWindow(std::unique_ptr<LibraryManagerContent> content)
        : DocumentWindow(
            juce::String::fromUTF8("ライブラリ管理"),
            juce::Colour(0xFF1B222C),
            DocumentWindow::closeButton | DocumentWindow::minimiseButton) {
        setUsingNativeTitleBar(true);
        setResizable(true, true);
        setResizeLimits(
            PatchSlideBrowserComponent::minimumContentWidth() + UiLayout::panelPad * 2,
            UiScale::sx(560),
            UiScale::sx(1600),
            UiScale::sx(960));
        content_ = content.get();
        setContentOwned(content.release(), true);
    }

    void closeButtonPressed() override {
        if (content_ != nullptr) {
            content_->prepareToHide();
        }
        setVisible(false);
    }

    void reloadFromExternalChange() {
        if (content_ != nullptr) {
            content_->reloadFromExternalChange();
        }
    }

    void setReplaceMode(
        std::optional<LibraryManagerKind> kind,
        std::function<void(std::uint64_t)> on_replace) {
        if (content_ != nullptr) {
            content_->setReplaceMode(kind, std::move(on_replace));
        }
    }

    void activeWindowStatusChanged() override {
        juce::DocumentWindow::activeWindowStatusChanged();
        if (!isActiveWindow()) {
            return;
        }
        reloadFromExternalChange();
        UiScale::forceGlobalForNonEditorUi();
        if (auto* content = getContentComponent()) {
            content->sendLookAndFeelChange();
            content->resized();
            content->repaint();
        }
    }

    void resized() override {
        UiScale::forceGlobalForNonEditorUi();
        juce::DocumentWindow::resized();
    }

private:
    LibraryManagerContent* content_{};
};

// The browser remains shared with the library. This wrapper only fixes the
// authoring destination and forwards performance to the editor's bounded
// temporary program slot; it owns no audio engine or persistent data.
class EnvelopePatchSlideContent final : public juce::Component,
                                       private juce::Timer {
public:
    struct Callbacks {
        std::function<void(const engine::PatchSlideCandidate&, bool, bool)> preview;
        std::function<void(const engine::PatchSlideCandidate&)> apply;
        std::function<void(const engine::CompositeTimbre&)> registerTimbre;
        std::function<void(bool)> stop;
        std::function<bool()> current;
        std::function<void()> pollKeys;
        std::function<bool(const juce::KeyPress&)> key;
        std::function<void(bool, bool)> original;
    };
    EnvelopePatchSlideContent(EditorSession& session, engine::CompositeTimbre source,
        Callbacks callbacks, std::filesystem::path directory = {})
        : callbacks_(std::move(callbacks)) {
        setWantsKeyboardFocus(true);
        notice_.setFont(UiFonts::body());
        addAndMakeVisible(notice_);
        browser_ = std::make_unique<PatchSlideBrowserComponent>(PatchSlideBrowserComponent::Callbacks{
            [this](const auto&) { requestPreview(true); },
            [this](const auto&) {
                if (const auto* candidate = browser_->selectedCandidate(); candidate && callbacks_.apply)
                    callbacks_.apply(*candidate);
            },
            [this](const auto& sound) { if (callbacks_.registerTimbre) callbacks_.registerTimbre(sound); },
            [this] { if (callbacks_.stop) callbacks_.stop(browser_ && browser_->selectedCandidate() != nullptr); },
            [this](const auto& sound) {
                if (sound.layers.empty()) { if (callbacks_.stop) callbacks_.stop(false); }
                else requestPreview(false);
            }}, session.backgroundTasks(),
            session.patchSlideStock(), std::move(directory));
        addAndMakeVisible(*browser_);
        browser_->setEnvelopeAuditionControls(
            [this](bool) { if (callbacks_.stop) callbacks_.stop(false); requestPreview(false); },
            [this](bool) { requestPreview(true); });
        browser_->setExternalQuerySource(std::move(source));
        setSize(PatchSlideBrowserComponent::minimumContentWidth(), UiScale::sx(740) - UiLayout::fieldH);
        const juce::Component::SafePointer<EnvelopePatchSlideContent> safe(this);
        scale_listener_ = UiScale::addGlobalListener([safe] {
            if (!safe) return;
            UiScale::forceGlobalForNonEditorUi();
            safe->setSize(PatchSlideBrowserComponent::minimumContentWidth(), UiScale::sx(740) - UiLayout::fieldH);
            safe->sendLookAndFeelChange();
            safe->resized();
            if (auto* window = dynamic_cast<juce::DialogWindow*>(safe->getTopLevelComponent())) {
                window->setResizeLimits(PatchSlideBrowserComponent::minimumContentWidth(), UiScale::sx(600), UiScale::sx(1800), UiScale::sx(1400));
                window->setSize(safe->getWidth(), safe->getHeight() + UiLayout::fieldH);
                clampWindowToDisplayWorkArea(*window);
            }
        });
        startTimerHz(30);
    }
    ~EnvelopePatchSlideContent() override {
        stopTimer();
        UiScale::removeGlobalListener(scale_listener_);
        // Destroy the browser while the captured wrapper callbacks still exist.
        browser_.reset();
        if (callbacks_.stop) callbacks_.stop(false);
    }
    void setNotice(const juce::String& text) {
        notice_.setText(text, juce::dontSendNotification); notice_.setTooltip(text);
        notice_.setVisible(text.isNotEmpty()); resized();
    }
    bool keyPressed(const juce::KeyPress& key) override {
        return callbacks_.key && callbacks_.key(key);
    }
    bool keyStateChanged(bool) override { if (callbacks_.pollKeys) callbacks_.pollKeys(); return false; }
    void paint(juce::Graphics& g) override { paintPageBackground(g, getLocalBounds()); }
    void resized() override {
        using namespace UiLayout;
        auto area = getLocalBounds();
        notice_.setBounds(notice_.getText().isNotEmpty()
            ? area.removeFromTop(fieldH).reduced(panelPad, 0) : juce::Rectangle<int>{});
        browser_->setBounds(area);
        notice_.setFont(UiFonts::body());
    }
private:
    void requestPreview(bool one_second) {
        if (callbacks_.current && !callbacks_.current()) return;
        if (browser_ && browser_->auditionOriginal()) {
            if (callbacks_.original) callbacks_.original(browser_->auditionWholeComposite(), one_second);
            return;
        }
        const auto* candidate = browser_ ? browser_->selectedCandidate() : nullptr;
        if (!candidate) { if (callbacks_.stop) callbacks_.stop(false); return; }
        if (callbacks_.preview) callbacks_.preview(*candidate, browser_->auditionWholeComposite(), one_second);
    }
    void timerCallback() override {
        if (callbacks_.current && !callbacks_.current()) {
            if (!stale_) {
                stale_ = true;
                browser_->setEnabled(false);
                if (callbacks_.stop) callbacks_.stop(false);
                setNotice(juce::String::fromUTF8("編集中の音色が変更されました。閉じて検索し直してください。"));
            }
            return;
        }
        if (callbacks_.pollKeys) callbacks_.pollKeys();
    }
    Callbacks callbacks_;
    juce::Label notice_;
    std::unique_ptr<PatchSlideBrowserComponent> browser_;
    bool stale_{};
    std::uint64_t scale_listener_{};
};

class CompositeEditorComponent final
    : public juce::Component,
      private juce::Timer {
    friend struct CompositeEditorComponentTestAccess;
public:
    explicit CompositeEditorComponent(
        EditorSession& session,
        EditorLink& link,
        EditorOpenCallback open_editor,
        SpectrogramOpenCallback open_spectrogram,
        SpectrogramSourceMaskCallback spectrogram_source_mask_changed,
        TagManagementCallback manage_tags,
        LibrariesChangedCallback libraries_changed = {},
        std::optional<mgstc::engine::CompositeTimbre> initial_timbre = {})
        : open_editor_(std::move(open_editor)),
          open_spectrogram_(std::move(open_spectrogram)),
          spectrogram_source_mask_changed_(
              std::move(spectrogram_source_mask_changed)),
          manage_tags_(std::move(manage_tags)),
          libraries_changed_(std::move(libraries_changed)),
          session_(session),
          link_(link),
          tooltip_window_(this, 450),
          timbre_(std::move(initial_timbre).value_or(
              mgstc::engine::defaultCompositeTimbre())),
          performance_keyboard_(session_),
          hydrate_from_host_(initial_timbre.has_value()) {
        const bool completed_initial_opll = hydrate_from_host_
            && mgstc::engine::completeMissingOpllBase(timbre_);
        hydrating_ = true;
        setWantsKeyboardFocus(true);
        last_audition_note_ = loadLastAuditionNoteSetting();

        title_.setText(
            editorWindowTitle(juce::String::fromUTF8(
                "MGS Tone Craft - 総合音色エディタ")),
            juce::dontSendNotification);
        title_.setFont(UiFonts::title());
        addAndMakeVisible(title_);
        configureSettingsButton(
            settings_, [this] {
                performance_keyboard_.showSettingsDialog();
            });
        addAndMakeVisible(settings_);
        output_switch_.bind(session_);
        addAndMakeVisible(output_switch_);
        configureMasterVolumeSlider(
            master_volume_, session_, this);
        master_volume_revision_ =
            session_.snapshot().master_volume_revision;
        addAndMakeVisible(master_volume_);
        configureMasterVolumeLabel(master_volume_label_);
        addAndMakeVisible(master_volume_label_);
        title_.setInterceptsMouseClicks(false, false);
        description_.setInterceptsMouseClicks(false, false);
        open_scc_.setButtonText(juce::String::fromUTF8("SCC音色"));
        open_scc_.setTooltip(juce::String::fromUTF8(
            "チャンネルを追加していなくてもSCC音色エディタを開けます"));
        open_scc_.onClick = [this] {
            open_editor_("scc", std::nullopt);
        };
        addAndMakeVisible(open_scc_);
        open_opll_.setButtonText(juce::String::fromUTF8("OPLL音色"));
        open_opll_.setTooltip(juce::String::fromUTF8(
            "チャンネルを追加していなくてもOPLL音色エディタを開けます"));
        open_opll_.onClick = [this] {
            open_editor_("opll", std::nullopt);
        };
        addAndMakeVisible(open_opll_);
        spectrogram_.setButtonText(
            juce::String::fromUTF8("\xE3\x82\xB0\xE3\x83\xA9\xE3\x83\x95"));
        spectrogram_.setTooltip(juce::String::fromUTF8(
            "共通スペクトログラムウィンドウを開きます"));
        spectrogram_.onClick = [this] {
            const auto caps = session_.snapshot().capabilities;
            if (!caps.spectrum_analyzer && !caps.spectrogram) {
                return;
            }
            if (open_spectrogram_) {
                open_spectrogram_();
            }
        };
        addAndMakeVisible(spectrogram_);
        configureImmediateAuditionButton(
            immediate_audition_,
            loadCompositeImmediateAuditionSetting(),
            [this] {
                if (!immediate_audition_.getToggleState()) {
                    timeline_preview_pending_ = false;
                }
                saveCompositeImmediateAuditionSetting(
                    immediate_audition_.getToggleState());
                updateStatus(
                    immediate_audition_.getToggleState()
                        ? juce::String::fromUTF8(
                              "複合音色の即時発音をONにしました")
                        : juce::String::fromUTF8(
                              "複合音色の即時発音をOFFにしました"));
            });
        addAndMakeVisible(immediate_audition_);
        description_.setText(
            juce::String::fromUTF8(
                "PSG・SCC・OPLLの音色とソフトウェアエンベロープを"
                "レイヤーとして組み合わせます。"),
            juce::dontSendNotification);
        addAndMakeVisible(description_);

        name_label_.setText(
            juce::String::fromUTF8("複合音色名"),
            juce::dontSendNotification);
        name_label_.setVisible(false);
        addChildComponent(name_label_);
        composite_library_title_.setText(
            juce::String::fromUTF8("複合音色ライブラリ"),
            juce::dontSendNotification);
        composite_library_title_.setFont(UiFonts::heading());
        addAndMakeVisible(composite_library_title_);
        name_.setText(
            authorTextFromUtf8(timbre_.name), false);
        name_.onTextChange = [this] {
            timbre_.name = name_.getText().toStdString();
        };
        name_.onReturnKey = [this] { recordHistory(); };
        name_.onFocusLost = [this] { recordHistory(); };
        UiFonts::styleBodyField(name_);
        addAndMakeVisible(name_);
        tags_.setButtonText(juce::String::fromUTF8("タグを選択"));
        tags_.setTooltip(
                juce::String::fromUTF8(
                "複合音色へ標準タグまたは独自タグを複数設定します"));
        tags_.onClick = [this] { showTagEditor(); };
        addAndMakeVisible(tags_);
        favorite_.setButtonText(juce::String::fromUTF8("★お気に入り"));
        favorite_.onClick = [this] {
            timbre_.favorite = favorite_.getToggleState();
            recordHistory();
        };
        addAndMakeVisible(favorite_);

        configureIconButton(mgsc_open_, EditorIcon::Open,
            juce::String::fromUTF8("MGSCソースを開く"), [this] { openMgsCompositeFile(); });
        configureIconButton(mgsc_save_, EditorIcon::Save,
            juce::String::fromUTF8("MGSCソースを書き出す"), [this] { saveMgsCompositeFile(); });
        configureIconButton(clipboard_paste_, EditorIcon::Paste,
            juce::String::fromUTF8("貼り付け (Ctrl+V)"), [this] { pasteCompositeProgram(); });
        configureIconButton(clipboard_copy_, EditorIcon::Copy,
            juce::String::fromUTF8("コピー (Ctrl+C)"), [this] { copyCompositeProgram(); });
        configureIconButton(
            undo_,
            EditorIcon::Undo,
            juce::String::fromUTF8("Undo (Ctrl+Z)"),
            [this] { undo(); });
        configureIconButton(
            redo_,
            EditorIcon::Redo,
            juce::String::fromUTF8("Redo (Ctrl+Y)"),
            [this] { redo(); });
        configureButton(import_wave_, juce::String::fromUTF8("WAV変換"),
            juce::String::fromUTF8("WAVから複合音色へ変換"),
            [this] { openWaveConverter(); });
        composite_filter_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("名前・タグ・メモを検索"),
            juce::Colour(0xFF7F8993));
        composite_filter_.onTextChange = [this] {
            refreshCompositeSelector();
        };
        UiFonts::styleBodyField(composite_filter_);
        addAndMakeVisible(composite_filter_);
        composite_tag_filter_.setButtonText(
            juce::String::fromUTF8("タグで絞り込み"));
        composite_tag_filter_.onClick = [this] {
            showLibraryTagFilter();
        };
        addAndMakeVisible(composite_tag_filter_);
        tag_manage_.setButtonText(
            juce::String::fromUTF8("ライブラリ管理"));
        tag_manage_.setTooltip(
            juce::String::fromUTF8(
                "音色ライブラリの一覧・複製・削除・タグ管理を行います"));
        tag_manage_.onClick = [this] {
            if (!session_.snapshot().capabilities.tone_library) {
                return;
            }
            if (manage_tags_) {
                manage_tags_(this);
            }
        };
        addAndMakeVisible(tag_manage_);
        composite_favorite_only_.setButtonText(
            juce::String::fromUTF8("★のみ"));
        composite_favorite_only_.setLookAndFeel(
            &switch_look_and_feel_);
        composite_favorite_only_.onClick = [this] {
            refreshCompositeSelector();
        };
        addAndMakeVisible(composite_favorite_only_);
        composite_sort_.addItem(
            juce::String::fromUTF8("★優先"), 1);
        composite_sort_.addItem(
            juce::String::fromUTF8("最近使った順"), 2);
        composite_sort_.addItem(
            juce::String::fromUTF8("更新日時順"), 3);
        composite_sort_.addItem(
            juce::String::fromUTF8("名前順"), 4);
        composite_sort_.setSelectedId(1, juce::dontSendNotification);
        composite_sort_.onChange = [this] {
            refreshCompositeSelector();
        };
        addAndMakeVisible(composite_sort_);
        configureEditorSetFilter(composite_set_filter_, [this] {
            refreshCompositeSelector();
        });
        addAndMakeVisible(composite_set_filter_);
        new_.setButtonText(juce::String::fromUTF8("新規"));
        new_.onClick = [this] { newCompositeTimbre(); };
        addAndMakeVisible(new_);
        save_.setButtonText(juce::String::fromUTF8("保存"));
        save_.setTooltip(
            juce::String::fromUTF8(
                "選択中の複合音色へ上書きします。未保存なら新規保存します"));
        save_.onClick = [this] { saveCompositeTimbre(false); };
        addAndMakeVisible(save_);
        save_as_.setButtonText(
            juce::String::fromUTF8("別名保存"));
        save_as_.setTooltip(
            juce::String::fromUTF8(
                "現在の内容を新しい複合音色として保存します"));
        save_as_.onClick = [this] {
            saveCompositeTimbre(true);
        };
        addAndMakeVisible(save_as_);
        duplicate_.setButtonText(juce::String::fromUTF8("複製"));
        duplicate_.setTooltip(
            juce::String::fromUTF8(
                "選択した保存済み複合音色を複製します"));
        duplicate_.onClick = [this] {
            duplicateSelectedCompositeTimbre();
        };
        addAndMakeVisible(duplicate_);
        rename_.setButtonText(juce::String::fromUTF8("名前変更"));
        rename_.setTooltip(
            juce::String::fromUTF8(
                "名前欄の内容へ保存済み複合音色の名前だけを変更します"));
        rename_.onClick = [this] { renameSelectedCompositeTimbre(); };
        addAndMakeVisible(rename_);
        delete_.setButtonText(juce::String::fromUTF8("削除"));
        delete_.setTooltip(
            juce::String::fromUTF8(
                "選択した保存済み複合音色を削除します"));
        delete_.onClick = [this] { deleteSelectedCompositeTimbre(); };
        addAndMakeVisible(delete_);
        composite_select_.setTextWhenNothingSelected(
            juce::String::fromUTF8("保存済み複合音色"));
        composite_select_.setTooltip(
            juce::String::fromUTF8(
                "保存済み複合音色を選択して即時試聴します"));
        composite_select_.onChange = [this] {
            selectCompositePreview();
        };
        addAndMakeVisible(composite_select_);
        load_.setButtonText(juce::String::fromUTF8("読込"));
        load_.setTooltip(
            juce::String::fromUTF8(
                "選択した複合音色を編集値へ読み込みます"));
        load_.onClick = [this] { loadSelectedCompositeTimbre(); };
        addAndMakeVisible(load_);
        composite_ab_.setButtonText("A/B");
        composite_ab_.setEnabled(false);
        composite_ab_.setTooltip(
            juce::String::fromUTF8(
                "編集中(A)と選択した保存複合音色(B)を交互に試聴します"));
        composite_ab_.onClick = [this] { auditionCompositeAb(); };
        addAndMakeVisible(composite_ab_);

        constexpr std::array<const char*, 3> source_names{
            "PSG", "SCC", "OPLL"};
        for (std::size_t index = 0;
             index < juce::jmin(timbre_.layers.size(), source_.size());
             ++index) {
            source_[index].setText(
                source_names[index], juce::dontSendNotification);
            source_[index].setFont(
                UiFonts::heading());
            source_[index].setColour(
                juce::Label::textColourId,
                sourceColour(timbre_.layers[index].source));
            addAndMakeVisible(source_[index]);

            enabled_[index].setButtonText(
                juce::String::fromUTF8("有効"));
            mute_[index].setButtonText(
                juce::String::fromUTF8("ミュート"));
            solo_[index].setButtonText(
                juce::String::fromUTF8("ソロ"));
            for (auto* toggle :
                 {&enabled_[index], &mute_[index], &solo_[index]}) {
                toggle->setLookAndFeel(&switch_look_and_feel_);
                toggle->onClick = [this, index] {
                    syncLayerToModel(index);
                };
                addAndMakeVisible(*toggle);
            }

            layer_name_[index].onTextChange = [this, index] {
                syncLayerToModel(index);
            };
            UiFonts::styleBodyField(layer_name_[index]);
            addAndMakeVisible(layer_name_[index]);

            timbre_select_[index].setTextWhenNothingSelected(
                index == 0
                    ? juce::String::fromUTF8("PSG音色は準備中")
                    : juce::String::fromUTF8("保存音色を選択"));
            timbre_select_[index].setEnabled(index != 0);
            timbre_select_[index].setTooltip(
                juce::String::fromUTF8(
                    "音色エディタで名前を付けて保存した音色を選択"));
            timbre_select_[index].onChange = [this, index] {
                selectSavedTimbre(index);
            };
            addAndMakeVisible(timbre_select_[index]);

            const int channel_count = index == 0 ? 3 : (index == 1 ? 5 : 9);
            for (int channel = 0; channel < channel_count; ++channel) {
                channel_[index].addItem(
                    juce::String::fromUTF8("Ch.")
                        + juce::String(channel + 1),
                    channel + 1);
            }
            channel_[index].onChange = [this, index] {
                syncLayerToModel(index);
            };
            addAndMakeVisible(channel_[index]);

            number_mode_[index].addItem(
                juce::String::fromUTF8("自動"), 1);
            number_mode_[index].addItem(
                juce::String::fromUTF8("手動"), 2);
            number_mode_[index].setSelectedId(
                1, juce::dontSendNotification);
            number_mode_[index].setEnabled(index != 0);
            number_mode_[index].setTooltip(
                juce::String::fromUTF8(
                    "MGSC音色番号を自動または手動で割り付け"));
            number_mode_[index].onChange = [this, index] {
                syncNumberAssignment(index);
            };
            addAndMakeVisible(number_mode_[index]);

            timbre_number_[index].setRange(15.0, 31.0, 1.0);
            timbre_number_[index].setSliderStyle(
                juce::Slider::LinearHorizontal);
            timbre_number_[index].setTextBoxStyle(
                juce::Slider::TextBoxLeft, false, 42, 24);
            timbre_number_[index].setValue(
                15.0, juce::dontSendNotification);
            timbre_number_[index].setEnabled(false);
            timbre_number_[index].setTooltip(
                juce::String::fromUTF8(
                    "手動割り付け時のMGSC音色番号（15～31）"));
            timbre_number_[index].onValueChange = [this, index] {
                syncNumberAssignment(index);
            };
            addAndMakeVisible(timbre_number_[index]);

            configureLayerSlider(
                pitch_[index], -24.0, 24.0, " st", index);
            configureLayerSlider(
                detune_[index], -127.0, 127.0, "", index);
            configureLayerSlider(
                delay_[index], 0.0, 120.0, " ct", index);
            configureLayerSlider(
                volume_[index], 0.0, 15.0, "", index);
            configureLayerLabel(
                pitch_label_[index],
                juce::String::fromUTF8("相対音程"));
            configureLayerLabel(
                detune_label_[index],
                juce::String::fromUTF8("デチューン"));
            configureLayerLabel(
                delay_label_[index],
                juce::String::fromUTF8("休符ディレイ"));
            delay_[index].setTooltip(juce::String::fromUTF8(
                "発音前の休符ディレイ（トラックMMLの r / r%）。"
                "@e内の待ちではない。実時間はグローバルテンポに依存"));
            configureLayerLabel(
                volume_label_[index],
                juce::String::fromUTF8("音量"));

            edit_[index].setButtonText(
                index == 0
                    ? juce::String::fromUTF8("PSG設定")
                    : juce::String::fromUTF8("単音色編集"));
            edit_[index].onClick = [this, index] {
                if (index >= timbre_.layers.size()) {
                    return;
                }
                openOwnedLayerTimbreEditor(index);
            };
            edit_[index].setEnabled(index != 0);
            edit_[index].setTooltip(
                index == 0
                    ? juce::String::fromUTF8(
                          "PSG詳細設定は次の実装段階です")
                    : juce::String::fromUTF8(
                          "この複合音色にコピーしたオリジナルを編集します。"
                          "単音色ライブラリとは独立です"));
            addAndMakeVisible(edit_[index]);
        }

        // A new composite starts empty. The controls above are reusable slots;
        // channels are created only through the three add buttons.
        if (!hydrate_from_host_) {
            timbre_.layers.clear();
        }
        history_.clear();
        history_.push_back(timbre_);
        history_cursor_ = 0;
        updateHistoryButtons();

        library_toggle_.setButtonText(juce::String::fromUTF8("保存 / ライブラリ"));
        library_toggle_.setClickingTogglesState(true);
        library_toggle_.onClick = [this] { resized(); repaint(); };
        addAndMakeVisible(library_toggle_);
        audition_.setButtonText(juce::String::fromUTF8("試聴 1秒"));
        audition_.onClick = [this] { startAudition(); };
        addAndMakeVisible(audition_);

        stop_.setButtonText(juce::String::fromUTF8("全停止"));
        stop_.onClick = [this] { stopAudition(); };
        addAndMakeVisible(stop_);

        resource_.setFont(UiFonts::body(true));
        addAndMakeVisible(resource_);
        warning_.setColour(
            juce::Label::textColourId,
            juce::Colour(0xFFFFC56B));
        warning_.setJustificationType(
            juce::Justification::centredLeft);
        addAndMakeVisible(warning_);
        status_.setJustificationType(
            juce::Justification::centredLeft);
        addAndMakeVisible(status_);
        addAndMakeVisible(timeline_);
        timeline_.setEditCallback(
            [this](
                const mgstc::engine::CompositeTimbre& edited,
                bool commit,
                bool request_preview) {
                if (hydrating_) {
                    return;
                }
                const bool structure_changed =
                    edited.layers.size() != timbre_.layers.size();
                const bool allocation_only = timbre_.original_timbre_allocation_starts != edited.original_timbre_allocation_starts
                    && sameCompositeAuthoring(timbre_, edited);
                timbre_ = edited;
                composite_program_stale_ = true;
                if (structure_changed) {
                    refreshTimbreSelectors();
                    syncControlsFromModel();
                    resized();
                }
                if (!commit) {
                    updateStatus(
                        juce::String::fromUTF8(
                            "共通時間軸をマウス編集中"));
                    return;
                }
                // A committed timeline edit supersedes the picker/y preview
                // copied before that edit. Submit and audition the new author data.
                manual_y_preview_timbre_.reset();
                if (!allocation_only) recordHistory();
                if (!structure_changed) {
                    refreshValidationSummary();
                }
                if (!configureEngine()) {
                    return;
                }
                if (request_preview
                    && !satellite_session_
                    && immediate_audition_.getToggleState()) {
                    timeline_preview_pending_ = true;
                    timeline_preview_due_ms_ =
                        juce::Time::getMillisecondCounterHiRes() + 50.0;
                    ensureCompositeTimerRate();
                }
                updateStatus(
                    juce::String::fromUTF8(
                        "共通時間軸のイベントを設定しました"));
            });
        timeline_.setStatusCallback(
            [this](const juce::String& text) {
                updateStatus(text);
            });
        timeline_.setTimbreCatalogCallback(
            [this](mgstc::engine::TimbreSource source) {
                return envelopeTimbreCatalog(source);
            });
        timeline_.setOpenTimbreCallback(
            [this](
                const juce::String& kind,
                std::optional<std::uint64_t> library_id) {
                openOwnedTimbreEditor(kind, library_id);
            });
        timeline_.setPatchSlideCallback([this](std::size_t index) { showEnvelopePatchSlide(index); });
        timeline_.setAssignTimbreCallback(
            [this](std::size_t index, LayerBaseTimbreAssign assign) {
                if (assign.opll_rom) {
                    assignLayerOpllRom(index, *assign.opll_rom);
                    return;
                }
                assignLayerLibraryId(index, assign.library_id);
            });
        timeline_.setTimbreNameCallback(
            [this](std::uint64_t library_id) {
                if (const auto* entry = timbre_library_.find(library_id)) {
                    return juce::String::fromUTF8(entry->name.c_str());
                }
                if (const auto* snap =
                        mgstc::engine::findEmbeddedTimbreSnapshot(
                            timbre_, library_id)) {
                    return juce::String::fromUTF8(snap->name.c_str());
                }
                return juce::String{};
            });
        timeline_.setTimbreLibraryCallback(
            [this]() -> const mgstc::engine::TimbreLibrary* {
                return &timbre_library_;
            });
        timeline_.setManageTagsCallback([this] {
            if (manage_tags_) {
                manage_tags_(this);
            }
        });
        timeline_.setLibraryReplaceCallback(
            [this](mgstc::engine::TimbreSource source, std::size_t index) {
                if (!library_replace_opener_) {
                    return;
                }
                library_replace_opener_(
                    source,
                    [this, index](std::uint64_t id) {
                        static_cast<void>(reloadToneLibrariesFromDisk());
                        assignLayerLibraryId(index, id);
                    });
            });
        timeline_.setBaseTimbrePerformance(
            [this](std::uint8_t note) {
                startCompositeNote(note, false);
            },
            [this](std::uint8_t note) { stopCompositeNote(note); },
            [this] { startCompositeNote(last_audition_note_, true); });
        timeline_.setManualYPerformance(
            [this](mgstc::engine::CompositeTimbre preview,
                std::uint8_t note, bool one_second) {
                if (!session_.snapshot().audio_running) return;
                if (!manual_y_preview_timbre_
                    || *manual_y_preview_timbre_ != preview) {
                    silenceAuditionNotes();
                    manual_y_preview_timbre_ = std::move(preview);
                    if (!configureEngine()) return;
                }
                startCompositeNote(note, one_second, true);
            },
            [this](std::uint8_t note) { stopCompositeNote(note); },
            [this] {
                silenceAuditionNotes();
                manual_y_preview_timbre_.reset();
                static_cast<void>(configureEngine());
            });
        timeline_.setMutateTimbreNameCallback(
            [this](std::uint64_t id, juce::String name) {
                return mutateSharedTimbreName(id, std::move(name));
            });
        timeline_.setMutateTimbreTagsCallback(
            [this](std::uint64_t id, std::vector<std::string> tags) {
                return mutateSharedTimbreTags(id, std::move(tags));
            });
        timeline_.setMutateTimbreMemoCallback(
            [this](std::uint64_t id, juce::String memo) {
                return mutateSharedTimbreMemo(id, std::move(memo));
            });
        timeline_.setLfoSessionCallback(
            [this](
                std::optional<std::size_t> layer,
                bool start_audition,
                bool isolate) {
                satellite_session_ = layer.has_value();
                audition_layer_filter_ =
                    isolate && layer ? layer : std::nullopt;
                performance_keyboard_.setInputActiveOverride(
                    satellite_session_ || spectrogram_input_active_ || wave_conversion_preview_.has_value());
                composite_program_stale_ = true;
                if (!layer) {
                    stopAudition();
                    static_cast<void>(configureEngine());
                    return;
                }
                if (start_audition) {
                    startCompositeNote(last_audition_note_, true, false);
                    return;
                }
                if (!configureEngine()) {
                    return;
                }
                timeline_preview_pending_ = false;
                stopAudition();
            });
        timeline_.setLfoPollKeysCallback(
            [this] {
                if (textEntryHasFocusWithin(*this)) {
                    return;
                }
                auto* focused =
                    juce::Component::getCurrentlyFocusedComponent();
                if (focused != nullptr) {
                    for (auto* component = focused;
                         component != nullptr;
                         component = component->getParentComponent()) {
                        if (const auto* editor =
                                dynamic_cast<const juce::TextEditor*>(
                                    component);
                            editor != nullptr && !editor->isReadOnly()) {
                            return;
                        }
                    }
                }
                performance_keyboard_.pollPerformanceInput();
            });
        timeline_.setEditorSession(&session_);
        performance_keyboard_.setCallbacks(
            [this](std::uint8_t note) { startSccOpllPerformanceNote(note); },
            [this](std::uint8_t note) { stopSccOpllPerformanceNote(note); });
        performance_keyboard_.setModeCallback(
            [this](bool polyphonic) {
                silenceAuditionNotes();
                voice_allocator_.setPolyphonic(polyphonic);
            });
        performance_keyboard_.setSuppressPcInputCallback(
            [this] {
                if (textEntryHasFocusWithin(*this)) {
                    return true;
                }
                if (!audition_layer_filter_ && !wave_conversion_preview_) {
                    return false;
                }
                auto* focused =
                    juce::Component::getCurrentlyFocusedComponent();
                if (focused == nullptr) {
                    return false;
                }
                for (auto* component = focused;
                     component != nullptr;
                     component = component->getParentComponent()) {
                    if (const auto* editor =
                            dynamic_cast<const juce::TextEditor*>(component);
                        editor != nullptr && !editor->isReadOnly()) {
                        return true;
                    }
                    if (const auto* label =
                            dynamic_cast<juce::Label*>(component);
                        label != nullptr && label->isBeingEdited()) {
                        return true;
                    }
                }
                return false;
            });
        addAndMakeVisible(performance_keyboard_);

        syncTimelineTimbre(true);
        static_cast<void>(loadCompositeLibrary());
        refreshTimbreSelectors();
        refreshCompositeSelector();
        syncControlsFromModel();
        setEditorBaseline();
        loaded_missing_opll_base_ = completed_initial_opll;
        setSize(UiLayout::editorWindowW, UiLayout::editorWindowH);
        {
            juce::Component::SafePointer<CompositeEditorComponent> safe(this);
            ui_scale_listener_ = UiScale::addGlobalListener([safe] {
                if (safe != nullptr) {
                    safe->onGlobalUiScaleChanged();
                }
            });
        }
        hydrating_ = false;
        if (hydrate_from_host_) {
            const auto plan = mgstc::engine::buildCompositePlaybackPlan(timbre_);
            voice_allocator_.setChannelCount(plan.voice_capacity);
            voice_allocator_.setPolyphonic(
                performance_keyboard_.polyphonic());
        }
        engine_ready_ = session_.snapshot().audio_running;
        composite_program_stale_ = !hydrate_from_host_;
        applyHostCapabilities();
        resized();
        startTimer(100);
        scope_display_timer_.startTimerHz(60);
        ensureCompositeTimerRate();
        updateStatus(
            engine_ready_
                ? juce::String::fromUTF8(
                      "準備完了 / PC鍵盤 Z=C・上段+1oct・PgDn/PgUp=oct移動")
                : juce::String::fromUTF8(
                      "音声出力を開始できませんでした"));
        if (completed_initial_opll) updateStatus(missingOpllBaseNotice(true));
    }

    ~CompositeEditorComponent() override {
        hydrating_ = true;
        clearSccOpllKeyboardRoute();
        scc_opll_conversion_.reset();
        timeline_.cancelPendingDialogs();
        // The comparison adapter belongs to the EditorSession. Destroy this
        // owned modal window before the plugin editor destroys its context.
        envelope_patchslide_loop_confirmation_.close();
        delete envelope_patchslide_window_.getComponent();
        envelope_patchslide_session_.reset();
        delete patchslide_apply_dialog_.getComponent();
        delete wave_converter_window_.getComponent();
        UiScale::removeGlobalListener(ui_scale_listener_);
        scope_display_timer_.stopTimer();
        stopTimer();
        stopAudition();
        composite_favorite_only_.setLookAndFeel(nullptr);
        for (std::size_t index = 0; index < enabled_.size(); ++index) {
            enabled_[index].setLookAndFeel(nullptr);
            mute_[index].setLookAndFeel(nullptr);
            solo_[index].setLookAndFeel(nullptr);
        }
    }

    [[nodiscard]] const mgstc::engine::CompositeTimbre& workingTimbre()
        const noexcept {
        if (import_preview_saved_) return *import_preview_saved_;
        if (library_manager_saved_timbre_) return *library_manager_saved_timbre_;
        return timbre_;
    }

    // Hydrate an already committed host document without resubmitting it.
    void restoreHostState(const mgstc::engine::CompositeTimbre& sound) {
        const juce::ScopedValueSetter<bool> guard(hydrating_, true);
        ++host_restore_generation_;
        if (scc_opll_conversion_) {
            scc_opll_conversion_->poll();
            clearSccOpllKeyboardRoute();
            scc_opll_conversion_.reset();
            timeline_.setEnabled(true);
        }
        envelope_patchslide_loop_confirmation_.close();
        if (envelope_patchslide_window_) delete envelope_patchslide_window_.getComponent();
        envelope_patchslide_session_.reset();
        timeline_preview_pending_ = false;
        if (wave_converter_window_) delete wave_converter_window_.getComponent();
        wave_conversion_preview_.reset();
        wave_preview_audition_pending_ = false;
        performance_keyboard_.setInputActiveOverride(satellite_session_ || spectrogram_input_active_);
        timeline_.cancelPendingDialogs();
        performance_keyboard_.allNotesOff();
        silenceAuditionNotes();
        import_preview_saved_.reset();
        library_manager_saved_timbre_.reset();
        library_manager_performance_id_.reset();
        library_manager_imported_ = false;
        composite_preview_.reset();
        selected_composite_id_.reset();
        link_.owned_target.reset();
        link_.owned_published.reset();
        owned_edit_layer_.reset();
        owned_edit_whole_composite_ = true;
        applied_owned_revision_ = ++link_.owned_revision;
        timbre_ = sound;
        syncControlsFromModel();
        syncTimelineTimbre(true);
        setEditorBaseline();
        resetHistoryToCurrent();
        const auto plan = mgstc::engine::buildCompositePlaybackPlan(timbre_);
        voice_allocator_.setChannelCount(plan.voice_capacity);
        voice_allocator_.setPolyphonic(performance_keyboard_.polyphonic());
        engine_ready_ = session_.snapshot().audio_running;
        composite_program_stale_ = false;
    }

    void startSccConversion(juce::Component& anchor, SccWaveform waveform, std::uint8_t note) {
        if (scc_opll_conversion_) {
            scc_opll_conversion_->dialog().toFront(true);
            return;
        }
        auto* tasks = session_.backgroundTasks();
        if (!tasks || wave_converter_window_ || envelope_patchslide_window_) return;
        auto reservation = session_.reserveOpllConversion();
        if (!reservation) {
            updateStatus(juce::String::fromUTF8("進行中の音色変換を終了してください"));
            return;
        }
        const juce::Component::SafePointer<juce::Component> source(&anchor);
        const auto original = workingTimbre();
        const auto restore = session_.stateRestoreRevision();
        const auto owned = link_.owned_revision;
        scc_opll_conversion_ = std::make_unique<OpllConversionSession>(anchor, *tasks,
            std::move(reservation), prepareSccConversion(waveform, note), note, OpllConversionSession::Target{
                .valid = [this, source, original, restore, owned] {
                    return source && source->isShowing() && session_.stateRestoreRevision() == restore
                        && link_.owned_revision == owned && workingTimbre() == original;
                },
                .listen_original = [this](auto pcm) {
                    if (!scc_opll_pcm_) scc_opll_pcm_ = std::make_unique<CompositeWavPcmPlayer>(session_.pcmPreview());
                    const auto count = pcm->mono_samples.size();
                    const auto error = scc_opll_pcm_->play(std::move(pcm), 0, count);
                    if (error.isNotEmpty()) {
                        updateStatus(error);
                        return false;
                    }
                    scc_opll_original_end_ = juce::Time::getMillisecondCounterHiRes() + singleAuditionMilliseconds;
                    return true;
                },
                .listen_candidate = [this, note](const auto& candidate) {
                    if (!session_.snapshot().audio_running) return false;
                    installSccOpllPreview(candidate, true);
                    scc_opll_preview_note_ = note;
                    wave_preview_audition_pending_ = true;
                    startWaveConversionAuditionIfReady();
                    return true;
                },
                .stop = [this](bool release_keys) { stopSccOpllAudition(true, release_keys); },
                .apply = [this](const auto& patch) { return applyOpllConversionCandidate(patch); },
                .status = [this](const auto& message) { updateStatus(message); },
            });
        link_.conversion_note_on = [this](std::uint8_t pitch) { startSccOpllPerformanceNote(pitch); };
        link_.conversion_note_off = [this](std::uint8_t pitch) { stopSccOpllPerformanceNote(pitch); };
        timeline_.setEnabled(false);
    }

    bool applyOpllConversionCandidate(const mgstc::engine::OpllPatchParameters& patch) {
        auto original = timbre_;
        if (std::none_of(timbre_.layers.begin(), timbre_.layers.end(),
                [](const auto& value) { return value.source == mgstc::engine::TimbreSource::Opll; })) {
            const auto channel = mgstc::engine::firstAvailableChannel(
                timbre_, mgstc::engine::TimbreSource::Opll);
            if (!channel) {
                stopSccOpllAudition(true, true);
                return false;
            }
            auto added = mgstc::engine::defaultCompositeTimbre().layers[2];
            added.channel = *channel;
            added.envelope_number = mgstc::engine::nextFreeEnvelopeNumber(timbre_);
            timbre_.layers.push_back(std::move(added));
        }
        const auto layer = std::find_if(timbre_.layers.begin(), timbre_.layers.end(),
            [](const auto& value) { return value.source == mgstc::engine::TimbreSource::Opll; });
        if (layer == timbre_.layers.end()) return false;
        const auto index = static_cast<std::size_t>(layer - timbre_.layers.begin());
        preserveReferencedBaseSnapshot(index);
        mgstc::engine::SavedTimbreReference base;
        base.library_id = mgstc::engine::allocateCompositeOwnedTimbreId(timbre_);
        base.source = mgstc::engine::TimbreSource::Opll;
        base.name = "SCC to OPLL";
        base.opll_registers = mgstc::engine::encodeOpllPatch(patch);
        layer->base_timbre = std::move(base);
        layer->base_opll_rom.reset();
        stopSccOpllAudition(false, true);
        if (!commitConversionTimbre(std::move(original))) return false;
        openOwnedLayerTimbreEditor(index);
        return true;
    }

    bool commitOwnedOpllConversion(const engine::SavedTimbreReference& snapshot) {
        if (wave_conversion_preview_ || manual_y_preview_timbre_ || library_manager_saved_timbre_) return false;
        auto original = workingTimbre();
        auto replacement = original;
        if (!engine::replaceOwnedTimbreSnapshot(replacement, snapshot)) return false;
        silenceAuditionNotes();
        import_preview_saved_.reset();
        timbre_ = std::move(replacement);
        if (!commitConversionTimbre(std::move(original))) return false;
        link_.publishOwned(snapshot);
        applied_owned_revision_ = link_.owned_revision;
        return true;
    }

    bool commitConversionTimbre(engine::CompositeTimbre original) {
        composite_program_stale_ = true;
        if (!configureEngine()) {
            timbre_ = std::move(original);
            static_cast<void>(configureEngine(true));
            return false;
        }
        std::swap(timbre_, original);
        recordHistory();
        std::swap(timbre_, original);
        recordHistory();
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre();
        return true;
    }

    void prepareVisualInspection() {
        if (mgstcDiagnosticDataDirectory() != juce::File{} && timbre_.layers.empty()) {
            timbre_ = mgstc::engine::defaultCompositeTimbre();
            timbre_.name = "Composite Demo";
            for (auto& layer : timbre_.layers)
                mgstc::engine::seedDefaultLayerTimbre(timbre_, layer);
            composite_program_stale_ = true;
            syncControlsFromModel();
            syncTimelineTimbre(true);
            setEditorBaseline();
            resetHistoryToCurrent();
        }
        startAudition();
    }

    [[nodiscard]] SnapshotResult captureSettingsTab(
        int initial_tab,
        const juce::File& output_file) {
        return performance_keyboard_.captureSettingsTab(
            initial_tab, output_file);
    }

    void refreshExternalState() {
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        const bool libraries_reloaded = loadCompositeLibrary();
        if (!libraries_reloaded) {
            refreshCompositeSelector();
            refreshTimbreSelectors();
            return;
        }
        if (selected_composite_id_
            && composite_library_.find(*selected_composite_id_)
                == nullptr) {
            selected_composite_id_.reset();
        }
        refreshCompositeSelector();
        refreshTimbreSelectors();
    }

    void requestLibraryEntry(std::uint64_t id) {
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<CompositeEditorComponent> safe(
                this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("ライブラリ音色の読込"),
                [safe, id] {
                    if (safe != nullptr) {
                        safe->performLoadCompositeTimbre(id);
                    }
                });
            return;
        }
        performLoadCompositeTimbre(id);
    }

    void requestSingleTimbreLibraryEntry(
        mgstc::engine::TimbreSource source, std::uint64_t id) {
        mgstc::engine::ImportedToneCandidate candidate;
        {
            ScopedLibraryIpcLock lock(library_lock_);
            if (!lock.isLocked()) return;
            const auto library = loadSharedTimbreLibrary();
            const auto* entry = library ? library->find(id) : nullptr;
            if (entry == nullptr) return;
            const bool scc = source == mgstc::engine::TimbreSource::Scc;
            if ((!scc && source != mgstc::engine::TimbreSource::Opll)
                || (entry->category == mgstc::engine::TimbreCategory::Scc) != scc) return;
            candidate.name = entry->name;
            candidate.favorite = entry->favorite;
            candidate.tags = entry->tags;
            candidate.memo = entry->memo;
            candidate.type = scc ? mgstc::engine::ImportedToneType::Scc
                                 : mgstc::engine::ImportedToneType::Opll;
            candidate.default_register_as = scc ? mgstc::engine::ImportRegisterAs::Scc
                                                : mgstc::engine::ImportRegisterAs::Opll;
            if (scc) {
                mgstc::engine::SccWaveform wave;
                for (std::size_t i = 0; i < wave.size(); ++i)
                    wave[i] = static_cast<std::int8_t>(entry->scc_waveform[i]);
                candidate.data = wave;
            } else {
                candidate.data = mgstc::engine::decodeOpllPatch(entry->opll_registers);
            }
        }
        loadSingleImportedCandidate(candidate);
    }

    void loadSingleImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        libraryManagerAllNotesOff();
        if (candidate.default_register_as == mgstc::engine::ImportRegisterAs::Composite) {
            loadImportedCandidate(candidate);
            return;
        }
        stopAudition();
        const auto source = candidate.default_register_as == mgstc::engine::ImportRegisterAs::Scc
            ? mgstc::engine::TimbreSource::Scc : mgstc::engine::TimbreSource::Opll;
        auto layer = std::find_if(timbre_.layers.begin(), timbre_.layers.end(),
            [source](const auto& value) { return value.source == source; });
        const auto before = timbre_;
        if (layer == timbre_.layers.end()) {
            const auto channel = mgstc::engine::firstAvailableChannel(timbre_, source);
            if (!channel) return;
            auto added = mgstc::engine::defaultCompositeTimbre().layers[
                source == mgstc::engine::TimbreSource::Scc ? 1 : 2];
            added.channel = *channel;
            added.envelope_number = mgstc::engine::nextFreeEnvelopeNumber(timbre_);
            timbre_.layers.push_back(std::move(added));
            layer = std::prev(timbre_.layers.end());
        }
        const auto index = static_cast<std::size_t>(layer - timbre_.layers.begin());
        const auto entry = mgstc::engine::makeImportedLibraryEntry(
            candidate, candidate.default_register_as);
        auto reference = mgstc::engine::adoptLibraryTimbre(timbre_, entry);
        if (layer->base_timbre) {
            reference.number_mode = layer->base_timbre->number_mode;
            reference.manual_number = layer->base_timbre->manual_number;
        }
        preserveReferencedBaseSnapshot(index);
        layer->base_opll_rom.reset();
        layer->base_timbre = std::move(reference);
        static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
        composite_program_stale_ = true;
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre();
        recordHistory();
        static_cast<void>(configureEngine());
        openOwnedLayerTimbreEditor(index);
    }

    void auditionLibraryPreview(std::uint64_t id) {
        MGSTC_UI_ACTIVITY("library: composite audition preview");
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) {
            return;
        }
        const auto* entry = composite_library_.find(id);
        if (entry == nullptr) {
            return;
        }
        last_audition_note_ = loadLastAuditionNoteSetting();
        auditionCompositeModel(entry->timbre);
        static_cast<void>(
            composite_library_.touch(id, unixTimeNow()));
        static_cast<void>(
            persistCompositeTimbreLibrary(composite_library_));
    }

    void libraryManagerNoteOn(std::uint64_t id, std::uint8_t note) {
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) {
            return;
        }
        const auto* entry = composite_library_.find(id);
        if (entry == nullptr) {
            return;
        }
        if (library_manager_performance_id_ != id) {
            stopAudition();
            if (!library_manager_saved_timbre_) {
                library_manager_saved_timbre_ = timbre_;
            }
            timbre_ = entry->timbre;
            const bool completed = mgstc::engine::completeMissingOpllBase(timbre_);
            composite_program_stale_ = true;
            library_manager_performance_id_ = id;
            if (!configureEngine()) {
                restoreLibraryManagerTimbre();
                return;
            }
            startCompositeNote(note, false, true);
            if (completed) updateStatus(missingOpllBaseNotice(true));
            return;
        }
        startCompositeNote(note, false);
    }

    void libraryManagerNoteOff(std::uint8_t note) {
        stopCompositeNote(note);
        if (voice_allocator_.activeVoiceCount() == 0) {
            restoreLibraryManagerTimbre();
        }
    }

    void libraryManagerAllNotesOff() {
        stopAudition();
        restoreLibraryManagerTimbre();
    }

    [[nodiscard]] bool polyphonic() const noexcept {
        return performance_keyboard_.polyphonic();
    }

    void setSpectrogramInputActive(bool active) noexcept {
        spectrogram_input_active_ = active;
        performance_keyboard_.setInputActiveOverride(
            satellite_session_ || spectrogram_input_active_ || wave_conversion_preview_.has_value());
    }

    void auditionImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        auto timbre = mgstc::engine::makeImportedComposite(
            candidate, mgstc::engine::ImportRegisterAs::Composite);
        if (!timbre) {
            return;
        }
        static_cast<void>(reloadCompositeLibraryFromDisk());
        last_audition_note_ = loadLastAuditionNoteSetting();
        if (!import_preview_saved_ && !library_manager_imported_) {
            import_preview_saved_ = timbre_;
        }
        timbre_ = std::move(*timbre);
        composite_program_stale_ = true;
        if (!session_.snapshot().audio_running) {
            engine_ready_ = false;
            restoreImportPreviewTimbre();
            return;
        }
        if (!configureEngine()) {
            restoreImportPreviewTimbre();
            return;
        }
        prepareEngineForProgramEdit();
        if (candidate.source_format == "OPLL PatchSlide"
            || immediate_audition_.getToggleState()) {
            startCompositeNote(last_audition_note_, true, true, false);
        }
    }

    void requestApplyPatchSlide(const engine::CompositeTimbre& sound, juce::Component* parent = nullptr) {
        if (patchslide_apply_dialog_) { patchslide_apply_dialog_->toFront(true); return; }
        if (sound.layers.size() != 1 || sound.layers.front().source != engine::TimbreSource::Opll) return;
        libraryManagerAllNotesOff();
        stopImportedPreview();
        const auto original = workingTimbre();
        std::vector<PatchSlideApplyTarget> targets;
        for (std::size_t i = 0; i < original.layers.size(); ++i) {
            const auto& layer = original.layers[i];
            if (layer.source == engine::TimbreSource::Opll)
                targets.push_back({i, juce::String::fromUTF8("置換: OPLL Ch.")
                    + juce::String(static_cast<int>(layer.channel) + 1)
                    + " " + juce::String::fromUTF8(layer.name.c_str()), true});
        }
        if (engine::firstAvailableChannel(original, engine::TimbreSource::Opll))
            targets.push_back({original.layers.size(), juce::String::fromUTF8("新しいOPLLレイヤーを追加"), false});
        if (targets.empty()) return;
        UiScale::forceGlobalForNonEditorUi();
        auto content = std::make_unique<PatchSlideApplyContent>(juce::String::fromUTF8(sound.name.c_str()), targets, parent);
        auto* dialog = new ModalDialogWindow(juce::String::fromUTF8("パッチスライドを適用"), juce::Colour(UiLayout::panelFill));
        patchslide_apply_dialog_ = dialog;
        dialog->setUsingNativeTitleBar(true);
        dialog->setResizable(false, false);
        dialog->setContentOwned(content.release(), true);
        dialog->centreAroundComponent(parent ? parent : this, dialog->getWidth(), dialog->getHeight());
        const auto restore_generation = host_restore_generation_;
        juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        dialog->enterModalState(true, juce::ModalCallbackFunction::create(
            [safe, original, sound, targets, restore_generation](int result) {
                if (!safe) return;
                safe->patchslide_apply_dialog_ = nullptr;
                if (result <= 0 || result > static_cast<int>(targets.size())) return;
                if (safe->host_restore_generation_ != restore_generation || safe->workingTimbre() != original) {
                    safe->updateStatus(juce::String::fromUTF8("編集中の音色が変更されました。適用先を選び直してください。"));
                    return;
                }
                static_cast<void>(safe->applyPatchSlideAt(sound, targets[static_cast<std::size_t>(result - 1)].layer_index));
            }), true);
    }

    // Confirmed author edit. Preview never calls this boundary.
    bool applyPatchSlideAt(const engine::CompositeTimbre& sound, std::size_t index) {
        libraryManagerAllNotesOff();
        stopImportedPreview();
        if (sound.layers.size() != 1
            || sound.layers.front().source != engine::TimbreSource::Opll
            || index > timbre_.layers.size()
            || (index < timbre_.layers.size()
                && timbre_.layers[index].source != engine::TimbreSource::Opll)) return false;
        auto replacement = sound.layers.front();
        replacement.envelope_number = engine::nextFreeEnvelopeNumber(timbre_);
        if (index < timbre_.layers.size()) {
            replacement.channel = timbre_.layers[index].channel;
            replacement.envelope_number = timbre_.layers[index].envelope_number;
        } else {
            const auto channel = engine::firstAvailableChannel(timbre_, engine::TimbreSource::Opll);
            if (!channel) return false;
            replacement.channel = *channel;
        }
        recordHistory();
        if (index < timbre_.layers.size()) timbre_.layers[index] = std::move(replacement);
        else timbre_.layers.push_back(std::move(replacement));
        composite_program_stale_ = true;
        recordHistory();
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre(true);
        resized();
        static_cast<void>(configureEngine());
        return true;
    }

    bool applyPublishedOwnedSnapshot() {
        const auto& snap =
            link_.owned_published;
        if (!snap) {
            return false;
        }
        if (!mgstc::engine::replaceOwnedTimbreSnapshot(timbre_, *snap)) {
            return false;
        }
        syncTimelineTimbre();
        syncControlsFromModel();
        composite_program_stale_ = true;
        applied_owned_revision_ =
            link_.owned_revision;
        return true;
    }

    void syncOwnedEditProgram() {
        if (!applyPublishedOwnedSnapshot()) {
            return;
        }
        static_cast<void>(configureEngine());
    }

    void setLibraryReplaceOpener(
        std::function<void(
            mgstc::engine::TimbreSource,
            std::function<void(std::uint64_t)>)> opener) {
        library_replace_opener_ = std::move(opener);
    }

    void auditionOwnedEditOneSecond() {
        if (!applyPublishedOwnedSnapshot()) {
            return;
        }
        startCompositeNote(last_audition_note_, true, false, true, ownedEditAuditionLayer());
    }

    void ownedEditNoteOn(std::uint8_t note) {
        if (!applyPublishedOwnedSnapshot()) {
            return;
        }
        startCompositeNote(note, false, false, true, ownedEditAuditionLayer());
    }

    void ownedEditNoteOff(std::uint8_t note) {
        stopCompositeNote(note);
        if (import_preview_saved_ && voice_allocator_.activeVoiceCount() == 0)
            restoreImportPreviewTimbre();
    }

    bool previewOwnedTimbre(
        const mgstc::engine::SavedTimbreReference& snapshot,
        std::optional<std::uint8_t> note, bool one_second) {
        auto preview = workingTimbre();
        if (!mgstc::engine::replaceOwnedTimbreSnapshot(preview, snapshot)) return false;
        if (!import_preview_saved_ || timbre_ != preview) {
            libraryManagerAllNotesOff();
            stopAudition();
            import_preview_saved_ = timbre_;
            timbre_ = std::move(preview);
            composite_program_stale_ = true;
            if (!configureEngine()) {
                restoreImportPreviewTimbre();
                return false;
            }
        }
        if (note) startCompositeNote(*note, one_second, true, true, ownedEditAuditionLayer());
        return true;
    }

    void setOwnedEditWholeComposite(bool whole) { owned_edit_whole_composite_ = whole; }

    std::optional<std::size_t> ownedEditAuditionLayer() const {
        if (owned_edit_whole_composite_) return std::nullopt;
        const auto& target = link_.owned_published ? link_.owned_published : link_.owned_target;
        if (!target) return std::nullopt;
        const auto& sound = workingTimbre();
        const auto references = [&](std::size_t index) {
            const auto& layer = sound.layers[index];
            return (layer.base_timbre && layer.base_timbre->library_id == target->library_id)
                || std::any_of(layer.timbre_automation.begin(), layer.timbre_automation.end(),
                    [&](const auto& event) { return event.kind == engine::EnvelopeEventKind::Timbre
                        && event.target_library_id == target->library_id; });
        };
        if (owned_edit_layer_ && *owned_edit_layer_ < sound.layers.size() && references(*owned_edit_layer_))
            return owned_edit_layer_;
        for (std::size_t index = 0; index < sound.layers.size(); ++index)
            if (references(index)) return index;
        return std::nullopt;
    }

    void stopImportedPreview() {
        stopAudition();
    }

    void loadImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        auto timbre = mgstc::engine::makeImportedComposite(
            candidate, mgstc::engine::ImportRegisterAs::Composite);
        if (!timbre) {
            return;
        }
        const bool completed = std::any_of(candidate.warnings.begin(), candidate.warnings.end(),
            [](const auto& warning) { return warning.message == "Missing OPLL base tone: @2 Piano was set"; });
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<CompositeEditorComponent> safe(this);
            auto pending = std::make_shared<mgstc::engine::CompositeTimbre>(
                std::move(*timbre));
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("インポート音色の編集"),
                [safe, pending, completed] {
                    if (safe != nullptr) {
                        safe->performLoadImportedComposite(*pending, completed);
                    }
                });
            return;
        }
        performLoadImportedComposite(std::move(*timbre), completed);
    }

    void libraryManagerImportedNoteOn(
        const mgstc::engine::ImportedToneCandidate& candidate,
        std::uint8_t note) {
        auto timbre = mgstc::engine::makeImportedComposite(
            candidate, mgstc::engine::ImportRegisterAs::Composite);
        if (!timbre) {
            return;
        }
        if (!library_manager_imported_
            || !library_manager_saved_timbre_
            || timbre_ != *timbre) {
            stopAudition();
            if (!library_manager_saved_timbre_) {
                library_manager_saved_timbre_ = timbre_;
            }
            timbre_ = std::move(*timbre);
            composite_program_stale_ = true;
            library_manager_imported_ = true;
            library_manager_performance_id_.reset();
            if (!configureEngine()) {
                restoreLibraryManagerTimbre();
                return;
            }
            startCompositeNote(note, false, true);
            return;
        }
        startCompositeNote(note, false);
    }

    void applyTagRewrite(
        std::string_view source,
        std::string_view replacement) {
        static_cast<void>(mgstc::engine::rewriteTimbreTag(
            editor_baseline_.tags, source, replacement));
        const bool editing_changed =
            mgstc::engine::rewriteTimbreTag(
                timbre_.tags, source, replacement);
        static_cast<void>(mgstc::engine::rewriteTimbreTag(
            composite_filter_tags_, source, replacement));
        if (composite_preview_) {
            static_cast<void>(mgstc::engine::rewriteTimbreTag(
                composite_preview_->tags, source, replacement));
        }
        refreshExternalState();
        updateTagButtons();
        syncControlsFromModel();
        if (editing_changed && hasUnsavedChanges()) {
            updateStatus(
                juce::String::fromUTF8(
                    "独自タグの変更を編集中の複合音色へ反映しました"
                    "（未保存）"));
        }
    }

    void deactivate() {
        performance_keyboard_.allNotesOff();
        stopAudition();
        restoreLibraryManagerTimbre();
        // Other editors replace the shared engine program while we are idle.
        composite_program_stale_ = true;
    }

    [[nodiscard]] static bool sameCompositeAuthoring(
        const mgstc::engine::CompositeTimbre& before, const mgstc::engine::CompositeTimbre& after) {
        if (before.original_timbre_allocation_starts == after.original_timbre_allocation_starts)
            return before == after;
        auto authored_before = before, authored_after = after;
        authored_before.original_timbre_allocation_starts.reset();
        authored_after.original_timbre_allocation_starts.reset();
        return authored_before == authored_after;
    }

    [[nodiscard]] bool hasUnsavedChanges() const {
        return loaded_missing_opll_base_ || !sameCompositeAuthoring(timbre_, editor_baseline_)
            || selected_composite_id_ != editor_baseline_id_;
    }


    [[nodiscard]] int effectiveUiScalePercent() const noexcept {
        return ui_scale_session_override_.value_or(UiScale::global_percent);
    }

    // Push this editor's effective scale into process metrics (activation /
    // Ctrl±). Unlike paint/resized, this does not require isActiveWindow —
    // the caller is making this editor the scale owner.
    void syncProcessUiScale() {
        UiScale::setActivePercent(effectiveUiScalePercent());
    }

    // Size content + host window from effective metrics (global unless this
    // editor has a Ctrl± session override). Used when creating/showing.
    void applyPreferredSizeForEffectiveScale() {
        applyEditorUiScale(effectiveUiScalePercent());
    }

    void applyEditorUiScale(int percent) {
        UiScale::setActivePercent(percent);
        title_.setFont(UiFonts::title());
        description_.setFont(UiFonts::body());
        master_volume_label_.setFont(UiFonts::body());
        composite_library_title_.setFont(UiFonts::heading());
        UiFonts::styleBodyField(name_);
        UiFonts::styleBodyField(composite_filter_);
        for (auto& editor : layer_name_) {
            UiFonts::styleBodyField(editor);
        }
        timeline_.refreshUiScaleFonts();
        applyScaledContentSize(
            *this,
            UiLayout::editorWindowW,
            UiLayout::editorWindowH,
            true);
    }

    void onGlobalUiScaleChanged() {
        ui_scale_session_override_.reset();
        applyEditorUiScale(UiScale::global_percent);
    }

    void paint(juce::Graphics& graphics) override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        paintPageBackground(graphics, getLocalBounds());
        paintRoundedPanelFrame(graphics, editor_panel_bounds_);
        paintRoundedPanelFrame(graphics, composite_library_bounds_);
    }

    void resized() override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        using namespace UiLayout;
        auto area = getLocalBounds().reduced(pageMargin);
        const auto header = layoutEditorHeader(getWidth(), title_, description_,
            open_scc_, open_opll_, spectrogram_, output_switch_,
            immediate_audition_, master_volume_, master_volume_label_, settings_);
        area.removeFromTop(header.bottom - area.getY() + sm);
        auto file_row = area.removeFromTop(toolbarH);
        for (auto* button : {&mgsc_open_, &mgsc_save_, &clipboard_paste_, &clipboard_copy_}) {
            button->setBounds(file_row.removeFromLeft(iconButton));
            file_row.removeFromLeft(controlGap);
        }
        for (auto* button : {&undo_, &redo_}) {
            button->setBounds(file_row.removeFromLeft(iconButton));
            file_row.removeFromLeft(controlGap);
        }
        import_wave_.setBounds(file_row.removeFromLeft(UiScale::sx(112)));
        file_row.removeFromLeft(controlGap);
        area.removeFromTop(sm);

        auto keyboard_area = area.removeFromBottom(keyboardH);
        area.removeFromBottom(keyboardGap);
        performance_keyboard_.setBounds(keyboard_area);

        const bool library_open = library_toggle_.getToggleState();
        auto library_column = library_open ? area.removeFromRight(libraryWidth) : juce::Rectangle<int>{};
        if (library_open) area.removeFromRight(panelGap);
        timeline_.setInspectorVisible(true);
        for (auto* c : std::initializer_list<juce::Component*>{
                &composite_library_title_, &composite_filter_, &composite_set_filter_,
                &composite_tag_filter_,
                &tag_manage_, &composite_favorite_only_, &composite_ab_, &composite_sort_,
                &composite_select_, &load_, &delete_, &rename_, &tags_, &favorite_,
                &save_, &save_as_, &new_, &duplicate_}) {
            c->setVisible(library_open);
        }
        composite_library_bounds_ = library_column;
        layoutCompositeLibraryPanel(
            composite_library_bounds_,
            CompositeLibraryWidgets{
                composite_library_title_,
                composite_filter_,
                composite_set_filter_,
                composite_tag_filter_,
                tag_manage_,
                composite_favorite_only_,
                composite_ab_,
                composite_sort_,
                composite_select_,
                load_,
                delete_,
                name_,
                rename_,
                tags_,
                favorite_,
                save_,
                save_as_,
                new_,
                duplicate_});
        library_toggle_.setBounds(file_row.removeFromRight(compositeSelectorW));
        file_row.removeFromRight(sm);
        file_row.removeFromLeft(sm);
        name_.setBounds(file_row.withHeight(fieldH));
        name_.setTooltip(juce::String::fromUTF8("編集中の複合音色名"));

        editor_panel_bounds_ = area;
        auto editor = area.reduced(panelPad);
        const int footer_height = statusH + sm;
        auto footer = editor.removeFromBottom(footer_height);
        footer.removeFromBottom(sm);
        footer.removeFromLeft(panelPad);
        audition_.setBounds(footer.removeFromLeft(compositeAuditionW));
        footer.removeFromLeft(controlGap);
        stop_.setBounds(footer.removeFromLeft(compositeStopW));
        footer.removeFromLeft(controlGap);
        status_.setBounds(footer.withTrimmedRight(
            compositeInspectorColumnW + panelPad + panelGap));
        editor.removeFromBottom(sm);
        auto summary = editor.removeFromTop(fieldH);
        resource_.setBounds(summary.removeFromLeft(summary.getWidth() / 2));
        summary.removeFromLeft(sm);
        warning_.setBounds(summary);
        editor.removeFromTop(sm);
        // The timeline already supplies its bottom panel inset. Share one
        // control gap with the audition row instead of stacking both margins.
        timeline_.setInspectorFooterExtension(juce::jmax(
            0, footer_height + controlGap - panelPad));
        timeline_.setBounds(editor.withBottom(
            editor.getBottom() + footer_height + sm));
        audition_.toFront(false);
        stop_.toFront(false);
        status_.toFront(false);
        applyCompositeFocusOrder();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (UiScale::tryHandleEditorScaleKey(
                key,
                ui_scale_session_override_,
                [this](int percent) { applyEditorUiScale(percent); })) {
            return true;
        }
        if (textEntryHasFocusWithin(*this)) {
            return false;
        }
        if (isCommandLetter(key, 'v')) {
            pasteCompositeProgram();
            return true;
        }
        if (isCommandLetter(key, 'c')) {
            copyCompositeProgram();
            return true;
        }
        if (isCommandLetter(key, 'y')
            || (isCommandLetter(key, 'z')
                && key.getModifiers().isShiftDown())) {
            redo();
            return true;
        }
        if (isCommandLetter(key, 'z')) {
            undo();
            return true;
        }
        if (performance_keyboard_.shouldConsumeKeyPress(key)) {
            performance_keyboard_.pollPerformanceInput();
            return true;
        }
        return false;
    }

    bool keyStateChanged(bool) override {
        if (!textEntryHasFocusWithin(*this)) {
            performance_keyboard_.pollPerformanceInput();
        }
        return false;
    }

private:
    void configureIconButton(
        juce::DrawableButton& button,
        EditorIcon icon,
        const juce::String& tooltip,
        std::function<void()> action) {
        const auto normal = makeEditorIcon(
            icon, juce::Colour(0xFFE6EDF3));
        const auto over = makeEditorIcon(
            icon, juce::Colour(0xFF53E3A6));
        const auto down = makeEditorIcon(
            icon, juce::Colour(0xFF2AD6C9));
        const auto disabled = makeEditorIcon(
            icon, juce::Colour(0xFF68737E));
        button.setImages(
            normal.get(),
            over.get(),
            down.get(),
            disabled.get());
        button.setTooltip(tooltip);
        button.setTitle(tooltip);
        button.setDescription(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void configureButton(
        juce::TextButton& button,
        const juce::String& text,
        const juce::String& tooltip,
        std::function<void()> action) {
        button.setButtonText(text);
        button.setTooltip(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void applyCompositeFocusOrder() {
        int library_order = 100;
        for (juce::Component* component :
             std::initializer_list<juce::Component*>{
                 &composite_filter_,
                 &composite_tag_filter_,
                 &tag_manage_,
                 &composite_favorite_only_,
                 &composite_ab_,
                 &composite_sort_,
                 &composite_select_,
                 &load_,
                 &delete_,
                 &name_,
                 &rename_,
                 &tags_,
                 &favorite_,
                 &save_,
                 &save_as_,
                 &new_,
                 &duplicate_}) {
            component->setExplicitFocusOrder(library_order++);
        }
        int editor_order = 200;
        for (juce::Component* component :
             std::initializer_list<juce::Component*>{
                 &undo_,
                 &redo_,
                 &timeline_,
                 &stop_,
                 &status_}) {
            component->setExplicitFocusOrder(editor_order++);
        }
        performance_keyboard_.setExplicitFocusOrder(400);
        open_scc_.setExplicitFocusOrder(60);
        open_opll_.setExplicitFocusOrder(61);
        spectrogram_.setExplicitFocusOrder(62);
        settings_.setExplicitFocusOrder(63);
        mgsc_open_.setExplicitFocusOrder(70);
        mgsc_save_.setExplicitFocusOrder(71);
        clipboard_paste_.setExplicitFocusOrder(72);
        clipboard_copy_.setExplicitFocusOrder(73);
        undo_.setExplicitFocusOrder(74);
        redo_.setExplicitFocusOrder(75);
        import_wave_.setExplicitFocusOrder(76);
        name_.setExplicitFocusOrder(80);
        library_toggle_.setExplicitFocusOrder(90);
        audition_.setExplicitFocusOrder(199);
    }

    void resetHistoryToCurrent() {
        history_.clear();
        history_.push_back(timbre_);
        history_cursor_ = 0;
        updateHistoryButtons();
    }

    struct EnvelopePatchSlideSession {
        engine::CompositeTimbre original;
        std::size_t layer_index{};
        std::uint64_t generation{};
        std::string approved_candidate;
        std::optional<engine::EnvelopeTimeline> approved_timeline;
        bool confirmation_pending{};
    };

    [[nodiscard]] bool envelopePatchSlideCurrent(const std::shared_ptr<EnvelopePatchSlideSession>& state) const {
        return state && envelope_patchslide_session_ == state
            && state->generation == host_restore_generation_ && workingTimbre() == state->original;
    }

    void setEnvelopePatchSlideNotice(const juce::String& text) {
        if (envelope_patchslide_window_)
            if (auto* content = dynamic_cast<EnvelopePatchSlideContent*>(envelope_patchslide_window_->getContentComponent()))
                content->setNotice(text);
    }

    void stopEnvelopePatchSlidePreview(const std::shared_ptr<EnvelopePatchSlideSession>& state) {
        if (envelope_patchslide_session_ != state || !wave_conversion_preview_) return;
        setWaveConversionPreview(nullptr);
    }

    void finishEnvelopePatchSlide(const std::shared_ptr<EnvelopePatchSlideSession>& state) {
        if (envelope_patchslide_session_ != state) return;
        envelope_patchslide_loop_confirmation_.close();
        stopEnvelopePatchSlidePreview(state);
        envelope_patchslide_session_.reset();
    }

    void useEnvelopePatchSlide(const std::shared_ptr<EnvelopePatchSlideSession>& state,
        const engine::PatchSlideCandidate& candidate, bool whole, bool one_second, bool commit) {
        if (!envelopePatchSlideCurrent(state)) {
            setEnvelopePatchSlideNotice(juce::String::fromUTF8("編集中の音色が変更されました。閉じて検索し直してください。"));
            return;
        }
        std::optional<engine::CompositeTimbre> sound;
        if (whole || commit) {
            const auto approved = state->approved_candidate == candidate.candidate_id
                ? state->approved_timeline : std::nullopt;
            auto prepared = engine::preparePatchSlideEnvelopeApply(state->original, state->layer_index, candidate, approved);
            if (prepared.loop_conflict) {
                stopEnvelopePatchSlidePreview(state);
                setEnvelopePatchSlideNotice(juce::String::fromUTF8("ループ調整の確認前は複合試聴を保留します。試聴または適用で確認できます。"));
                if ((!one_second && !commit) || state->confirmation_pending) return;
                state->confirmation_pending = true;
                const auto conflict = *prepared.loop_conflict;
                const auto counts = [](const auto& values) {
                    juce::StringArray text;
                    for (const auto count : values) text.add(juce::String(static_cast<int>(count)));
                    return text.joinIntoString(", ");
                };
                const auto& before = state->original.layers[state->layer_index].envelope_timeline;
                const auto& after = conflict.proposed_timeline;
                const auto position = [](const auto& value) { return value ? juce::String(static_cast<int>(*value)) : juce::String("-"); };
                auto message = juce::String::fromUTF8("候補の音色変更が既存ループと衝突します。\n");
                if (!conflict.repeated_counts.empty()) message += juce::String::fromUTF8("繰り返される @ のカウント: ") + counts(conflict.repeated_counts) + "\n";
                if (!conflict.unreachable_counts.empty()) message += juce::String::fromUTF8("到達できない @ のカウント: ") + counts(conflict.unreachable_counts) + "\n";
                message += juce::String::fromUTF8("ループ開始 ") + position(before.loop_start_count) + " → " + position(after.loop_start_count)
                    + juce::String::fromUTF8("、終了 ") + position(before.loop_end_count) + " → " + position(after.loop_end_count)
                    + juce::String::fromUTF8("、END ") + juce::String(static_cast<int>(before.length_counts)) + " → " + juce::String(static_cast<int>(after.length_counts))
                    + juce::String::fromUTF8(" に調整しますか？\n承認した調整は試聴と適用で共通です。取消では編集内容を変更しません。");
                const juce::Component::SafePointer<CompositeEditorComponent> safe(this);
                const juce::Component::SafePointer<ModalDialogWindow> dialog(envelope_patchslide_window_);
                envelope_patchslide_loop_confirmation_ = juce::AlertWindow::showScopedAsync(juce::MessageBoxOptions()
                    .withIconType(juce::MessageBoxIconType::QuestionIcon)
                    .withTitle(juce::String::fromUTF8("パッチスライドのループ調整"))
                    .withMessage(message)
                    .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("この調整を承認"), 1}.withPreferredAction())
                    .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                    .withAssociatedComponent(dialog.getComponent()),
                    [safe, dialog, state, candidate, conflict, whole, one_second, commit](int result) {
                        state->confirmation_pending = false;
                        if (!safe || !dialog || !safe->envelopePatchSlideCurrent(state) || result != 1) return;
                        state->approved_candidate = candidate.candidate_id;
                        state->approved_timeline = conflict.proposed_timeline;
                        safe->useEnvelopePatchSlide(state, candidate, whole, one_second, commit);
                    });
                return;
            }
            if (!prepared.timbre) {
                stopEnvelopePatchSlidePreview(state);
                setEnvelopePatchSlideNotice(juce::String::fromUTF8(prepared.error.c_str()));
                return;
            }
            sound = std::move(prepared.timbre);
        } else {
            sound = engine::makePatchSlideTimbre(candidate);
        }
        if (!sound) return;
        setEnvelopePatchSlideNotice({});
        if (commit) {
            // Preview and authoring consume the identical validated model.
            setWaveConversionPreview(nullptr, false);
            recordHistory();
            timbre_ = std::move(*sound);
            composite_program_stale_ = true;
            recordHistory();
            refreshTimbreSelectors();
            syncControlsFromModel();
            syncTimelineTimbre(true);
            resized();
            static_cast<void>(configureEngine());
            updateStatus(juce::String::fromUTF8("選択OPLLレイヤーの音色変更をパッチスライドへ置換しました（未保存）"));
            if (envelope_patchslide_window_) envelope_patchslide_window_->exitModalState(1);
            return;
        }
        if (!wave_conversion_preview_ || *wave_conversion_preview_ != *sound)
            setWaveConversionPreview(&*sound);
        if (one_second) {
            wave_preview_audition_pending_ = true;
            startWaveConversionAuditionIfReady();
        }
    }

    void registerEnvelopePatchSlide(const engine::CompositeTimbre& sound) {
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) return;
        auto copy = sound;
        copy.name = composite_library_.uniqueName(copy.name);
        composite_library_.add(std::move(copy), unixTimeNow());
        if (!persistCompositeTimbreLibrary(composite_library_)) {
            static_cast<void>(reloadCompositeLibraryFromDisk());
            setEnvelopePatchSlideNotice(juce::String::fromUTF8("音色ライブラリへ保存できませんでした。"));
            return;
        }
        refreshCompositeSelector();
        if (libraries_changed_) libraries_changed_();
    }

    void previewEnvelopePatchSlideOriginal(const std::shared_ptr<EnvelopePatchSlideSession>& state,
        bool whole, bool one_second) {
        if (!envelopePatchSlideCurrent(state)) return;
        auto sound = whole ? std::optional<engine::CompositeTimbre>(state->original)
            : envelopePatchSlideQuerySource(state->original, state->layer_index);
        if (!sound) return;
        setEnvelopePatchSlideNotice({});
        if (!wave_conversion_preview_ || *wave_conversion_preview_ != *sound)
            setWaveConversionPreview(&*sound);
        if (one_second) {
            wave_preview_audition_pending_ = true;
            startWaveConversionAuditionIfReady();
        }
    }

    [[nodiscard]] std::optional<engine::CompositeTimbre> envelopePatchSlideQuerySource(
        const engine::CompositeTimbre& original, std::size_t index) const {
        if (index >= original.layers.size()) return std::nullopt;
        auto source = original;
        const auto numbers = engine::resolveTimbreNumbers(original);
        for (const auto& assignment : numbers.assignments) {
            if (original.layers[assignment.layer_index].source != engine::TimbreSource::Opll) continue;
            std::optional<engine::SavedTimbreReference> snapshot;
            if (const auto* saved = engine::findEmbeddedTimbreSnapshot(original, assignment.library_id)) snapshot = *saved;
            else if (const auto* entry = timbre_library_.find(assignment.library_id);
                entry && entry->category == engine::TimbreCategory::Opll) snapshot = engine::makeSavedTimbreReference(*entry);
            if (snapshot && std::none_of(source.embedded_timbres.begin(), source.embedded_timbres.end(),
                [&](const auto& item) { return item.library_id == assignment.library_id; })) source.embedded_timbres.push_back(*snapshot);
        }
        source.layers = {source.layers[index]};
        auto& layer = source.layers.front();
        for (auto& event : layer.timbre_automation) {
            if (event.kind != engine::EnvelopeEventKind::Timbre || event.timbre_pick != engine::TimbrePick::Library) continue;
            if (!event.target_library_id && event.value >= 16) {
                for (const auto& assignment : numbers.assignments) {
                    if (original.layers[assignment.layer_index].source != engine::TimbreSource::Opll) continue;
                    const auto* snapshot = engine::findEmbeddedTimbreSnapshot(source, assignment.library_id);
                    if (snapshot && (event.value == assignment.number || snapshot->manual_number == event.value)) {
                        event.target_library_id = assignment.library_id;
                        break;
                    }
                }
                if (!event.target_library_id) return std::nullopt;
            }
            if (event.target_library_id && !engine::findEmbeddedTimbreSnapshot(source, event.target_library_id)) return std::nullopt;
        }
        layer.enabled = true;
        layer.muted = false;
        layer.solo = false;
        return source;
    }

    void showEnvelopePatchSlide(std::size_t index, std::filesystem::path directory = {}) {
        if (scc_opll_conversion_) {
            scc_opll_conversion_->dialog().toFront(true);
            return;
        }
        if (session_.opllConversionReserved()) return;
        if (envelope_patchslide_window_) { envelope_patchslide_window_->toFront(true); return; }
        if (wave_converter_window_ || index >= workingTimbre().layers.size()
            || workingTimbre().layers[index].source != engine::TimbreSource::Opll
            || workingTimbre().layers[index].volume_envelope.kind != engine::EnvelopeKind::Sequence) return;
        libraryManagerAllNotesOff();
        stopImportedPreview();
        stopAudition();
        auto state = std::make_shared<EnvelopePatchSlideSession>();
        state->original = workingTimbre();
        state->layer_index = index;
        state->generation = host_restore_generation_;
        auto source = envelopePatchSlideQuerySource(state->original, index);
        if (!source) {
            updateStatus(juce::String::fromUTF8("選択OPLLレイヤーの音色参照を解決できません。音色設定を確認してください。"));
            return;
        }
        envelope_patchslide_session_ = state;
        const juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        UiScale::forceGlobalForNonEditorUi();
        auto* dialog = new ModalDialogWindow(juce::String::fromUTF8("パッチスライド — 選択OPLLレイヤー"), juce::Colour(UiLayout::panelFill));
        envelope_patchslide_window_ = dialog;
        auto* content = new EnvelopePatchSlideContent(session_, std::move(*source), EnvelopePatchSlideContent::Callbacks{
            [safe, state](const auto& candidate, bool whole, bool one_second) {
                if (safe) safe->useEnvelopePatchSlide(state, candidate, whole, one_second, false);
            },
            [safe, state](const auto& candidate) { if (safe) safe->useEnvelopePatchSlide(state, candidate, true, false, true); },
            [safe, state](const auto& sound) { if (safe && safe->envelopePatchSlideCurrent(state)) safe->registerEnvelopePatchSlide(sound); },
            [safe, state](bool retain_program) {
                if (!safe || safe->envelope_patchslide_session_ != state) return;
                if (!retain_program) safe->stopEnvelopePatchSlidePreview(state);
                else {
                    safe->wave_preview_audition_pending_ = false;
                    safe->performance_keyboard_.allNotesOff();
                    safe->silenceAuditionNotes();
                }
            },
            [safe, state] { return safe && safe->envelopePatchSlideCurrent(state); },
            [safe, state] { if (safe && safe->envelopePatchSlideCurrent(state) && safe->wave_conversion_preview_) safe->performance_keyboard_.pollPerformanceInput(); },
            [safe, state](const juce::KeyPress& key) {
                if (!safe || !safe->envelopePatchSlideCurrent(state) || !safe->wave_conversion_preview_) return false;
                safe->performance_keyboard_.pollPerformanceInput();
                return safe->performance_keyboard_.shouldConsumeKeyPress(key);
            },
            [safe, state](bool whole, bool one_second) {
                if (safe) safe->previewEnvelopePatchSlideOriginal(state, whole, one_second);
            }}, std::move(directory));
        dialog->setUsingNativeTitleBar(true);
        dialog->setResizable(true, false);
        dialog->setContentOwned(content, true);
        dialog->setResizeLimits(PatchSlideBrowserComponent::minimumContentWidth(), UiScale::sx(600), UiScale::sx(1800), UiScale::sx(1400));
        dialog->centreAroundComponent(this, content->getWidth(), content->getHeight() + UiLayout::fieldH);
        clampWindowToDisplayWorkArea(*dialog);
        dialog->enterModalState(true, juce::ModalCallbackFunction::create([safe, state](int) {
            if (safe) safe->finishEnvelopePatchSlide(state);
        }), true);
    }

    void openWaveConverter() {
        const juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        const auto generation = host_restore_generation_;
        auto open = [safe, generation] {
            if (safe && safe->host_restore_generation_ == generation) safe->showWaveConverter();
        };
        if (!hasUnsavedChanges()) { open(); return; }
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle(juce::String::fromUTF8("未保存の変更があります"))
            .withMessage(juce::String::fromUTF8("WAV変換結果を適用すると、現在編集中の複合音色はすべて置き換えられます。未保存の編集内容は失われます。"))
            .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("続行"), 1}.withPreferredAction())
            .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
            .withAssociatedComponent(this),
            [open = std::move(open)](int result) { if (result == 1) open(); });
    }

    void setWaveConversionPreview(const mgstc::engine::CompositeTimbre* candidate,
        bool restore_authoring = true, bool release_keys = true) {
        if (!candidate && !wave_conversion_preview_) return;
        wave_submission_deferred_ = false;
        wave_preview_audition_pending_ = false;
        if (release_keys) performance_keyboard_.allNotesOff();
        silenceAuditionNotes();
        if (candidate) {
            manual_y_preview_timbre_.reset();
            wave_conversion_preview_ = *candidate;
        } else {
            wave_conversion_preview_.reset();
        }
        performance_keyboard_.setInputActiveOverride(
            satellite_session_ || spectrogram_input_active_ || wave_conversion_preview_.has_value());
        composite_program_stale_ = true;
        // Apply immediately submits the converted authoring sound. Avoid an
        // obsolete restore between the pending candidate and that commit:
        // the bounded program slots may not be retired until the next block.
        if (hydrating_ || (!candidate && !restore_authoring)) return;
        // Both installing the candidate and restoring the authoring sound are
        // runtime-only submissions. A cancelled dialog must not commit state.
        engine_ready_ = session_.snapshot().audio_running && configureEngine(!candidate);
    }

    void bindWaveConversionAudition(CompositeWavConversionContent& content) {
        const juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        const auto generation = host_restore_generation_;
        content.setAuditionCallbacks(
            [safe, generation](const mgstc::engine::CompositeTimbre* candidate) {
                if (safe && safe->host_restore_generation_ == generation)
                    safe->setWaveConversionPreview(candidate);
            },
            [safe, generation](const juce::KeyPress& key) {
                if (!safe || safe->host_restore_generation_ != generation || !safe->wave_conversion_preview_) return false;
                safe->performance_keyboard_.pollPerformanceInput();
                return safe->performance_keyboard_.shouldConsumeKeyPress(key);
            },
            [safe, generation] {
                if (safe && safe->host_restore_generation_ == generation)
                    safe->performance_keyboard_.pollPerformanceInput();
            },
            [safe, generation] {
                if (!safe || safe->host_restore_generation_ != generation || !safe->wave_conversion_preview_) return;
                safe->wave_preview_audition_pending_ = true;
                safe->startWaveConversionAuditionIfReady();
            },
            [safe, generation] {
                if (!safe || safe->host_restore_generation_ != generation || !safe->wave_conversion_preview_) return;
                safe->wave_preview_audition_pending_ = false;
                safe->performance_keyboard_.allNotesOff();
                safe->silenceAuditionNotes();
            });
    }

    void installSccOpllPreview(const engine::OpllContinuousCandidate& candidate, bool release_keys) {
        auto preview = engine::defaultCompositeTimbre();
        auto layer = preview.layers[2];
        layer.base_opll_rom.reset();
        engine::SavedTimbreReference base;
        base.library_id = engine::allocateCompositeOwnedTimbreId(preview);
        base.source = engine::TimbreSource::Opll;
        base.name = "OPLL";
        base.opll_registers = candidate.registers;
        layer.base_timbre = std::move(base);
        preview.layers = {std::move(layer)};
        setWaveConversionPreview(&preview, true, release_keys);
    }

    void startSccOpllPerformanceNote(std::uint8_t note) {
        if (scc_opll_conversion_) {
            if (!scc_opll_conversion_->beginKeyboardAudition()) return;
            if (!scc_opll_keyboard_patch_) {
                scc_opll_keyboard_patch_ = scc_opll_conversion_->keyboardCandidate();
                if (scc_opll_keyboard_patch_) installSccOpllPreview(*scc_opll_keyboard_patch_, false);
            }
        }
        startCompositeNote(note, false);
    }

    void stopSccOpllPerformanceNote(std::uint8_t note) {
        stopCompositeNote(note);
        if (scc_opll_conversion_ && voice_allocator_.activeVoiceCount() == 0) {
            scc_opll_conversion_->keyboardEnded();
            scc_opll_keyboard_patch_.reset();
        }
    }

    void clearSccOpllKeyboardRoute() {
        if (!scc_opll_conversion_) return;
        link_.conversion_note_on = {};
        link_.conversion_note_off = {};
    }

    void stopSccOpllAudition(bool restore_authoring, bool release_keys) {
        if (scc_opll_original_end_ && scc_opll_pcm_) scc_opll_pcm_->stop();
        scc_opll_original_end_.reset();
        scc_opll_preview_note_.reset();
        scc_opll_keyboard_patch_.reset();
        setWaveConversionPreview(nullptr, restore_authoring, release_keys);
    }

    void pollSccOpllConversion(double now) {
        if (!scc_opll_conversion_) return;
        if ((scc_opll_original_end_ && now >= *scc_opll_original_end_)
            || (scc_opll_preview_note_ && audition_stop_time_ms_ && now >= *audition_stop_time_ms_))
            scc_opll_conversion_->auditionEnded();
        scc_opll_conversion_->poll();
        if (scc_opll_conversion_->closed()) {
            clearSccOpllKeyboardRoute();
            scc_opll_conversion_.reset();
            timeline_.setEnabled(true);
        }
        performance_keyboard_.setInputActiveOverride(satellite_session_ || spectrogram_input_active_
            || wave_conversion_preview_.has_value()
            || (scc_opll_conversion_ && scc_opll_conversion_->dialog().isActiveWindow()));
    }

    void startWaveConversionAuditionIfReady() {
        // A queued candidate must never trigger a note on the preceding program.
        // The existing bounded-slot retry completes publication before audition.
        if (!wave_preview_audition_pending_ || !wave_conversion_preview_
            || !engine_ready_ || composite_program_stale_ || wave_submission_deferred_) return;
        wave_preview_audition_pending_ = false;
        if (scc_opll_preview_note_) startCompositeNote(*scc_opll_preview_note_, true);
        else startAudition();
    }

    void applyWaveConversion(const mgstc::engine::CompositeTimbre& converted) {
        setWaveConversionPreview(nullptr, false);
        // Capture pending text edits before replacement, preserving the entire
        // authoring state as the immediately preceding Undo state.
        stopAudition();
        recordHistory();
        timbre_ = converted;
        if (hydrate_from_host_) timbre_.editor_layer_ids.emplace();
        selected_composite_id_.reset();
        composite_select_.setSelectedId(0, juce::dontSendNotification);
        composite_program_stale_ = true;
        recordHistory();
        restoreHistory();
        updateStatus(juce::String::fromUTF8("WAV変換結果を適用しました（未保存）"));
    }

    [[nodiscard]] bool waveConversionSnapshotMatches(
        const mgstc::engine::CompositeTimbre& snapshot,
        const std::optional<std::uint64_t>& selected) const {
        return sameCompositeAuthoring(timbre_, snapshot) && selected_composite_id_ == selected;
    }

    void showWaveConverter() {
        if (scc_opll_conversion_) {
            scc_opll_conversion_->dialog().toFront(true);
            return;
        }
        if (session_.opllConversionReserved()) return;
        if (envelope_patchslide_window_) { envelope_patchslide_window_->toFront(true); return; }
        if (wave_converter_window_) { wave_converter_window_->toFront(true); return; }
        stopAudition();
        const auto generation = host_restore_generation_;
        const auto snapshot = timbre_;
        const auto selected = selected_composite_id_;
        const juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        UiScale::forceGlobalForNonEditorUi();
        auto* dialog = new ModalDialogWindow(juce::String::fromUTF8("WAV → 複合モーフィング音色"), juce::Colour(0xFF1B222C));
        wave_converter_window_ = dialog;
        auto* content = new CompositeWavConversionContent(
            [safe, snapshot, selected, generation](const mgstc::engine::CompositeTimbre& converted, std::function<void()> close) {
                if (!safe || safe->host_restore_generation_ != generation) return;
                auto apply = [safe, converted, generation, close = std::move(close)] {
                    if (!safe || safe->host_restore_generation_ != generation) return;
                    safe->applyWaveConversion(converted);
                    if (close) close();
                };
                if (safe->waveConversionSnapshotMatches(snapshot, selected)) { apply(); return; }
                juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                    .withIconType(juce::MessageBoxIconType::WarningIcon)
                    .withTitle(juce::String::fromUTF8("編集中の音色が変更されました"))
                    .withMessage(juce::String::fromUTF8("変換開始後に複合音色が変更されています。現在の編集内容をWAV変換結果へ置き換えますか？"))
                    .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("置き換える"), 1}.withPreferredAction())
                    .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                    .withAssociatedComponent(safe.getComponent()),
                    [apply = std::move(apply)](int result) { if (result == 1) apply(); });
            }, session_.pcmPreview(), session_.backgroundTasks());
        bindWaveConversionAudition(*content);
        dialog->setUsingNativeTitleBar(true);
        dialog->setResizable(true, false);
        dialog->setContentOwned(content, true);
        dialog->setResizeLimits(UiScale::sx(900), UiScale::sx(900), UiScale::sx(1800), UiScale::sx(1400));
        dialog->centreAroundComponent(this, content->getWidth(), content->getHeight() + UiLayout::fieldH);
        clampWindowToDisplayWorkArea(*dialog);
        dialog->enterModalState(true, nullptr, true);
    }

    void recordHistory() {
        if (history_.empty()) {
            history_.push_back(timbre_);
            history_cursor_ = 0;
            updateHistoryButtons();
            return;
        }
        if (sameCompositeAuthoring(history_[history_cursor_], timbre_)) {
            return;
        }
        history_.erase(
            history_.begin()
                + static_cast<std::ptrdiff_t>(history_cursor_ + 1),
            history_.end());
        history_.push_back(timbre_);
        if (history_.size() > 257) {
            history_.erase(history_.begin());
        } else {
            ++history_cursor_;
        }
        updateHistoryButtons();
    }

    void updateHistoryButtons() {
        undo_.setEnabled(history_cursor_ > 0);
        redo_.setEnabled(
            history_cursor_ + 1 < history_.size());
    }

    void restoreHistory() {
        if (history_cursor_ >= history_.size()) {
            return;
        }
        timbre_ = history_[history_cursor_];
        composite_program_stale_ = true;
        name_.setText(
            authorTextFromUtf8(timbre_.name), false);
        favorite_.setToggleState(
            timbre_.favorite, juce::dontSendNotification);
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre();
        updateHistoryButtons();
        resized();
        composite_program_stale_ = true;
        static_cast<void>(configureEngine());
        updateStatus(
            juce::String::fromUTF8(
                "履歴から複合音色を復元しました"));
    }

    void undo() {
        if (history_cursor_ == 0) {
            return;
        }
        --history_cursor_;
        restoreHistory();
    }

    void redo() {
        if (history_cursor_ + 1 >= history_.size()) {
            return;
        }
        ++history_cursor_;
        restoreHistory();
    }

    [[nodiscard]] juce::String compositeProgramFileText() const {
        const auto text =
            mgstc::engine::CompositeTimbreLibrary::serializeTimbreFile(
                timbre_, unixTimeNow());
        return juce::String::fromUTF8(
            text.data(), static_cast<int>(text.size()));
    }

    [[nodiscard]] std::optional<juce::String>
    compositeMgsSourceText() {
        const auto formatted =
            mgstc::engine::formatMgsComposite(
                timbre_, &timbre_library_);
        if (!formatted.valid()) {
            showCompositeError(
                juce::String::fromUTF8(
                    formatted.issues.empty()
                        ? "MGSCへ書き出せません"
                        : formatted.issues.front().c_str()));
            return std::nullopt;
        }
        return juce::String::fromUTF8(
            formatted.source.data(),
            static_cast<int>(formatted.source.size()));
    }

    void requestLoadCompositeProgram(
        mgstc::engine::CompositeTimbre loaded, const juce::String& status,
        bool completed = false,
        const std::function<void(juce::Component*, const juce::String&,
                                 std::function<void()>)>& confirm = showDiscardConfirmation) {
        if (!hasUnsavedChanges()) {
            applyLoadedCompositeProgram(std::move(loaded), status, completed);
            return;
        }
        juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        confirm(this, juce::String::fromUTF8("複合音色の読込"),
            [safe, loaded = std::move(loaded), status, completed]() mutable {
                if (safe != nullptr)
                    safe->applyLoadedCompositeProgram(std::move(loaded), status, completed);
            });
    }

    void applyLoadedCompositeProgram(
        mgstc::engine::CompositeTimbre loaded,
        const juce::String& status,
        bool already_completed_opll_base = false) {
        const bool completed = mgstc::engine::completeMissingOpllBase(loaded)
            || already_completed_opll_base;
        timbre_ = std::move(loaded);
        if (hydrate_from_host_) timbre_.editor_layer_ids.emplace();
        selected_composite_id_.reset();
        composite_preview_.reset();
        composite_ab_.setEnabled(false);
        composite_program_stale_ = true;
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre(true);
        resetHistoryToCurrent();
        setEditorBaseline();
        loaded_missing_opll_base_ = completed;
        resized();
        static_cast<void>(configureEngine());
        updateStatus(status + missingOpllBaseNotice(completed));
    }

    void openCompositeFile() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("複合音色を開く"),
            {},
            "*.mgstc");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto text = chooser.getResult().loadFileAsString();
        const auto source = utf8Text(text);
        if (mgstc::engine::detectMgstcFileKind(source)
            == mgstc::engine::MgstcPortableKind::ToneSet) {
            showCompositeError(juce::String::fromUTF8(
                "ライブラリ管理のインポートで読み込んでください"));
            return;
        }
        std::string error;
        auto loaded =
            mgstc::engine::CompositeTimbreLibrary::deserializeTimbreFile(
                source, &error);
        if (!loaded) {
            showCompositeError(
                juce::String::fromUTF8(
                    "複合音色ファイルを読み取れませんでした"));
            return;
        }
        requestLoadCompositeProgram(
            std::move(*loaded),
            juce::String::fromUTF8("複合音色ファイルを開きました"));
    }

    void saveCompositeFile() {
        if (const auto conflict = mgstc::engine::mgsCompositeAuthoringIssue(timbre_, &timbre_library_)) {
            showCompositeError(juce::String::fromUTF8(conflict->c_str()));
            return;
        }
        const auto validation =
            mgstc::engine::validateCompositeTimbre(timbre_);
        if (!validation.valid()) {
            showCompositeError(
                juce::String::fromUTF8(
                    validation.warnings.empty()
                        ? "複合音色を保存できません"
                        : validation.warnings.front().c_str()));
            return;
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8("複合音色を保存する"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("composite-timbre.mgstc"),
            "*.mgstc");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        const auto output =
            chooser.getResult().withFileExtension(".mgstc");
        const auto contents = compositeProgramFileText();
        if (!output.replaceWithText(contents)) {
            showCompositeError(
                juce::String::fromUTF8(
                    "複合音色ファイルを書き込めませんでした"));
            return;
        }
        if (loaded_missing_opll_base_ && !selected_composite_id_) setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8("複合音色をファイルへ保存しました"));
    }

    void openMgsCompositeFile() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("MGSC複合音色を開く"),
            {},
            "*.mgs;*.mus;*.txt");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto result = mgstc::engine::parseMgsComposite(
            utf8Text(chooser.getResult().loadFileAsString()));
        if (!result.valid()) {
            showCompositeError(
                juce::String::fromUTF8(
                    result.issues.empty()
                        ? "MGSCソースを読み取れませんでした"
                        : result.issues.front().c_str()));
            return;
        }
        requestLoadCompositeProgram(
            result.timbre,
            juce::String::fromUTF8(
                "MGSC複合音色を開きました（編集用メタデータは既定値）"),
            result.completed_missing_opll_base);
    }

    void saveMgsCompositeFile() {
        const auto source = compositeMgsSourceText();
        if (!source) {
            return;
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8("MGSC複合音色を書き出す"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("composite-timbre.mgs"),
            "*.mgs;*.mus;*.txt");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        if (!chooser.getResult().replaceWithText(*source)) {
            showCompositeError(
                juce::String::fromUTF8(
                    "MGSCソースを書き込めませんでした"));
            return;
        }
        updateStatus(
            juce::String::fromUTF8(
                "複合音色をMGSCソースへ書き出しました"));
    }

    void copyCompositeProgram() {
        const auto text = compositeMgsSourceText();
        if (!text) {
            return;
        }
        if (!mgstc::platform::copyTextToClipboardUnicodeAndAnsi(
                std::wstring(text->toWideCharPointer()))) {
            juce::SystemClipboard::copyTextToClipboard(*text);
        }
        updateStatus(
            juce::String::fromUTF8(
                "複合音色をクリップボードへコピーしました"));
    }

    void pasteCompositeProgram() {
        const auto text =
            juce::SystemClipboard::getTextFromClipboard();
        if (text.isEmpty()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "クリップボードにMGSC複合音色がありません"));
            return;
        }
        const auto loaded =
            mgstc::engine::parseMgsComposite(utf8Text(text));
        if (!loaded.valid()) {
            showCompositeError(
                juce::String::fromUTF8(
                    loaded.issues.empty()
                        ? "クリップボードのMGSC複合音色を読み取れませんでした"
                        : loaded.issues.front().c_str()));
            return;
        }
        requestLoadCompositeProgram(
            loaded.timbre,
            juce::String::fromUTF8(
                "MGSC複合音色をクリップボードから貼り付けました"),
            loaded.completed_missing_opll_base);
    }

    [[nodiscard]] static std::int64_t unixTimeNow() {
        return static_cast<std::int64_t>(
            juce::Time::getCurrentTime().toMilliseconds() / 1000);
    }

    void showCompositeError(const juce::String& message) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            juce::String::fromUTF8("複合音色ライブラリ"),
            message,
            juce::String::fromUTF8("閉じる"),
            this);
    }

    [[nodiscard]] bool reloadToneLibrariesFromDisk() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        std::string error;
        auto loaded = loadToneLibraries(&error);
        if (!loaded) {
            return false;
        }
        composite_set_filter_state_.sets = std::move(loaded->sets);
        composite_set_filter_state_.members = std::move(loaded->members);
        fillEditorSetFilter(
            composite_set_filter_, composite_set_filter_state_);
        composite_library_ = std::move(loaded->composites);
        timbre_library_ = std::move(loaded->timbres);
        const auto fingerprint = libraryFileFingerprint(toneLibraryFile());
        composite_library_fingerprint_ = fingerprint;
        timbre_library_fingerprint_ = fingerprint;
        composite_library_fingerprint_valid_ = true;
        timbre_library_fingerprint_valid_ = true;
        return true;
    }

    [[nodiscard]] bool reloadCompositeLibraryFromDisk() {
        return reloadToneLibrariesFromDisk();
    }

    // Returns true when the in-memory library was replaced from disk.
    [[nodiscard]] bool loadCompositeLibrary() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        const auto fingerprint =
            libraryFileFingerprint(toneLibraryFile());
        if (composite_library_fingerprint_valid_
            && fingerprint == composite_library_fingerprint_) {
            return false;
        }
        if (!reloadToneLibrariesFromDisk()) {
            composite_library_ = {};
            timbre_library_ = {};
            composite_library_fingerprint_valid_ = false;
            timbre_library_fingerprint_valid_ = false;
            showCompositeError(
                juce::String::fromUTF8(
                    "既存の複合音色ライブラリを読み込めませんでした"));
            return true;
        }
        return true;
    }

    void updateTagButtons() {
        tags_.setButtonText(tagSelectionSummary(
            timbre_.tags, juce::String::fromUTF8("タグを選択")));
        composite_tag_filter_.setButtonText(tagSelectionSummary(
            composite_filter_tags_,
            juce::String::fromUTF8("タグで絞り込み")));
    }

    void showTagEditor() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : composite_library_.entries()) {
            tag_sets.push_back(entry.timbre.tags);
        }
        juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("複合音色のタグ"),
            editorTagChoices(tag_sets, timbre_.tags),
            timbre_.tags,
            true,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->timbre_.tags = std::move(selected);
                    safe->updateTagButtons();
                    safe->recordHistory();
                }
            });
    }

    void showLibraryTagFilter() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : composite_library_.entries()) {
            tag_sets.push_back(entry.timbre.tags);
        }
        juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("複合音色ライブラリのタグ検索"),
            filterTagChoices(tag_sets, composite_filter_tags_),
            composite_filter_tags_,
            false,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->composite_filter_tags_ = std::move(selected);
                    safe->updateTagButtons();
                    safe->refreshCompositeSelector();
                }
            });
    }

    void refreshCompositeSelector() {
        syncing_ = true;
        composite_select_.clear(juce::dontSendNotification);
        composite_library_ids_.clear();
        int item_id = 1;
        int selected_item = 0;
        const auto filter = composite_filter_.getText().trim();
        std::vector<const mgstc::engine::CompositeTimbreLibraryEntry*>
            ordered;
        for (const auto& entry : composite_library_.entries()) {
            if (!composite_favorite_only_.getToggleState()
                || entry.timbre.favorite) {
                ordered.push_back(&entry);
            }
        }
        const int sort_mode = composite_sort_.getSelectedId();
        std::stable_sort(
            ordered.begin(), ordered.end(),
            [sort_mode](const auto* left, const auto* right) {
                if (left->timbre.favorite != right->timbre.favorite) {
                    return left->timbre.favorite;
                }
                if (sort_mode == 2
                    && left->last_used_unix_seconds
                        != right->last_used_unix_seconds) {
                    return left->last_used_unix_seconds
                        > right->last_used_unix_seconds;
                }
                if (sort_mode == 3
                    && left->updated_unix_seconds
                        != right->updated_unix_seconds) {
                    return left->updated_unix_seconds
                        > right->updated_unix_seconds;
                }
                if (sort_mode == 4) {
                    return left->timbre.name < right->timbre.name;
                }
                return false;
            });
        for (const auto* entry_ptr : ordered) {
            if (!entry_ptr) {
                continue;
            }
            const auto& entry = *entry_ptr;
            if (filter.isNotEmpty()) {
                const auto name = juce::String::fromUTF8(
                    entry.timbre.name.c_str());
                const auto tags = juce::String::fromUTF8(
                    mgstc::engine::serializeTimbreTags(
                        entry.timbre.tags).c_str());
                const auto memo = juce::String::fromUTF8(
                    entry.timbre.memo.c_str());
                if (!name.containsIgnoreCase(filter)
                    && !tags.containsIgnoreCase(filter)
                    && !memo.containsIgnoreCase(filter)) {
                    continue;
                }
            }
            if (!mgstc::engine::containsAllTimbreTags(
                    entry.timbre.tags, composite_filter_tags_)) {
                continue;
            }
            if (!mgstc::engine::toneVisibleInSetFilter(
                    0,
                    entry.id,
                    editorSetListFilter(composite_set_filter_),
                    selectedEditorSetId(
                        composite_set_filter_,
                        composite_set_filter_state_),
                    composite_set_filter_state_.members)) {
                continue;
            }
            composite_library_ids_.push_back(entry.id);
            auto label = juce::String::fromUTF8(
                    entry.timbre.name.c_str())
                    + " (r"
                    + juce::String(
                        static_cast<int>(entry.revision))
                    + ")";
            if (entry.timbre.favorite) {
                label = juce::String::fromUTF8("★ ") + label;
            }
            composite_select_.addItem(label, item_id);
            if (selected_composite_id_
                && *selected_composite_id_ == entry.id) {
                selected_item = item_id;
            }
            ++item_id;
        }
        composite_select_.setSelectedId(
            selected_item, juce::dontSendNotification);
        syncing_ = false;
    }

    void newCompositeTimbre() {
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<CompositeEditorComponent> safe(
                this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("新規作成"),
                [safe] {
                    if (safe != nullptr) {
                        safe->performNewCompositeTimbre();
                    }
                });
            return;
        }
        performNewCompositeTimbre();
    }

    void performNewCompositeTimbre() {
        stopAudition();
        timbre_ = mgstc::engine::defaultCompositeTimbre();
        composite_program_stale_ = true;
        timbre_.layers.clear();
        selected_composite_id_.reset();
        composite_select_.setSelectedId(
            0, juce::dontSendNotification);
        syncControlsFromModel();
        syncTimelineTimbre(true);
        setEditorBaseline();
        resetHistoryToCurrent();
        static_cast<void>(configureEngine());
        updateStatus(
            juce::String::fromUTF8(
                "新しい複合音色を作成しました"));
    }

    void performLoadImportedComposite(
        mgstc::engine::CompositeTimbre timbre, bool already_completed = false) {
        const bool completed = mgstc::engine::completeMissingOpllBase(timbre) || already_completed;
        stopAudition();
        restoreLibraryManagerTimbre();
        selected_composite_id_.reset();
        composite_select_.setSelectedId(
            0, juce::dontSendNotification);
        timbre_ = std::move(timbre);
        if (hydrate_from_host_) timbre_.editor_layer_ids.emplace();
        composite_program_stale_ = true;
        syncControlsFromModel();
        syncTimelineTimbre(true);
        editor_baseline_ = mgstc::engine::defaultCompositeTimbre();
        editor_baseline_.layers.clear();
        editor_baseline_id_.reset();
        loaded_missing_opll_base_ = completed;
        resetHistoryToCurrent();
        static_cast<void>(configureEngine());
        updateStatus(
            juce::String::fromUTF8(
                "インポートした複合音色を編集中（未保存）") + missingOpllBaseNotice(completed));
    }

    void selectCompositePreview() {
        if (syncing_) {
            return;
        }
        const auto selected = composite_select_.getSelectedId();
        if (selected <= 0
            || static_cast<std::size_t>(selected)
                > composite_library_ids_.size()) {
            composite_preview_.reset();
            composite_ab_.setEnabled(false);
            return;
        }
        const auto id = composite_library_ids_[
            static_cast<std::size_t>(selected - 1)];
        mgstc::app::ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) {
            composite_preview_.reset();
            composite_ab_.setEnabled(false);
            return;
        }
        const auto* entry = composite_library_.find(id);
        if (!entry) {
            composite_preview_.reset();
            composite_ab_.setEnabled(false);
            return;
        }
        composite_preview_ = entry->timbre;
        const bool completed = mgstc::engine::completeMissingOpllBase(*composite_preview_);
        composite_ab_next_b_ = false;
        composite_ab_.setEnabled(true);
        auditionCompositeModel(*composite_preview_);
        static_cast<void>(
            composite_library_.touch(id, unixTimeNow()));
        static_cast<void>(
            persistCompositeTimbreLibrary(composite_library_));
        updateStatus(
            juce::String::fromUTF8(
                "B 保存済み複合音色を試聴中。「読込」で編集へ反映します") + missingOpllBaseNotice(completed));
    }

    void auditionCompositeModel(
        const mgstc::engine::CompositeTimbre& model) {
        silenceAuditionNotes();
        if (!import_preview_saved_ && !library_manager_imported_) {
            import_preview_saved_ = timbre_;
        }
        timbre_ = model;
        const bool completed = mgstc::engine::completeMissingOpllBase(timbre_);
        composite_program_stale_ = true;
        if (!session_.snapshot().audio_running) {
            engine_ready_ = false;
            restoreImportPreviewTimbre();
            return;
        }
        if (!configureEngine()) {
            restoreImportPreviewTimbre();
            return;
        }
        prepareEngineForProgramEdit();
        startCompositeNote(last_audition_note_, true, true, false);
        if (completed) updateStatus(missingOpllBaseNotice(true));
    }

    void auditionCompositeAb() {
        if (!composite_preview_) {
            return;
        }
        const bool play_b = composite_ab_next_b_;
        composite_ab_next_b_ = !composite_ab_next_b_;
        if (play_b) {
            auditionCompositeModel(*composite_preview_);
        } else {
            startAudition();
        }
        composite_ab_.setButtonText(abNextSideButtonText(play_b));
        updateStatus(
            play_b
                ? juce::String::fromUTF8("B 保存済み複合音色を試聴中")
                : juce::String::fromUTF8("A 編集中複合音色を試聴中"));
    }

    void loadSelectedCompositeTimbre() {
        if (syncing_) {
            return;
        }
        const auto selected = composite_select_.getSelectedId();
        if (selected <= 0
            || static_cast<std::size_t>(selected)
                > composite_library_ids_.size()) {
            return;
        }
        const auto id = composite_library_ids_[
            static_cast<std::size_t>(selected - 1)];
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<CompositeEditorComponent> safe(
                this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("選択音色の読込"),
                [safe, id] {
                    if (safe != nullptr) {
                        safe->performLoadCompositeTimbre(id);
                    }
                });
            return;
        }
        performLoadCompositeTimbre(id);
    }

    void performLoadCompositeTimbre(std::uint64_t id) {
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked()
            || !reloadCompositeLibraryFromDisk()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せませんでした"));
            return;
        }
        const auto* entry = composite_library_.find(id);
        if (!entry) {
            selected_composite_id_.reset();
            refreshCompositeSelector();
            showCompositeError(
                juce::String::fromUTF8(
                    "選択した複合音色は削除されています"));
            return;
        }
        stopAudition();
        selected_composite_id_ = id;
        timbre_ = entry->timbre;
        const bool completed = mgstc::engine::completeMissingOpllBase(timbre_);
        if (hydrate_from_host_) timbre_.editor_layer_ids.emplace();
        composite_program_stale_ = true;
        static_cast<void>(
            composite_library_.touch(id, unixTimeNow()));
        static_cast<void>(
            persistCompositeTimbreLibrary(composite_library_));
        loadTimbreLibrary();
        refreshTimbreSelectors();
        refreshCompositeSelector();
        syncControlsFromModel();
        syncTimelineTimbre(true);
        setEditorBaseline();
        loaded_missing_opll_base_ = completed;
        resetHistoryToCurrent();
        static_cast<void>(configureEngine());
        auditionAfterEdit();
        updateStatus(juce::String::fromUTF8("複合音色を読み込みました")
            + missingOpllBaseNotice(completed));
    }

    void saveCompositeTimbre(bool save_as) {
        if (const auto conflict = mgstc::engine::mgsCompositeAuthoringIssue(timbre_, &timbre_library_)) {
            showCompositeError(juce::String::fromUTF8(conflict->c_str()));
            return;
        }
        timbre_.name = utf8String(name_.getText().trim());
        if (timbre_.name.empty()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "保存する複合音色名を入力してください"));
            name_.grabKeyboardFocus();
            return;
        }
        const auto validation =
            mgstc::engine::validateCompositeTimbre(timbre_);
        const auto numbers =
            mgstc::engine::resolveTimbreNumbers(timbre_);
        if (!validation.valid() || !numbers.valid()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "チャンネルまたは音色番号の競合を解消してから"
                    "保存してください"));
            return;
        }

        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked()
            || !reloadCompositeLibraryFromDisk()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "共有ライブラリを更新できませんでした"));
            return;
        }
        const bool creating = save_as || !selected_composite_id_;
        if (creating) {
            timbre_.name =
                composite_library_.uniqueName(timbre_.name);
            name_.setText(
                authorTextFromUtf8(timbre_.name),
                false);
            selected_composite_id_ = composite_library_.add(
                timbre_, unixTimeNow());
        } else if (!composite_library_.update(
                       *selected_composite_id_,
                       timbre_,
                       unixTimeNow())) {
            selected_composite_id_.reset();
            refreshCompositeSelector();
            showCompositeError(
                juce::String::fromUTF8(
                    "選択中の複合音色は削除されています"));
            return;
        }
        if (!persistCompositeTimbreLibrary(composite_library_)) {
            showCompositeError(
                juce::String::fromUTF8(
                    "複合音色ライブラリを書き込めませんでした"));
            return;
        }
        const bool assigned = !creating || !selected_composite_id_
            || assignNewToneToSelectedSet(
                composite_set_filter_,
                composite_set_filter_state_,
                0,
                *selected_composite_id_);
        notifyLibraryContentsChanged();
        refreshCompositeSelector();
        setEditorBaseline();
        updateStatus(
            save_as
                ? juce::String::fromUTF8(
                    "新しい複合音色として保存しました")
                : juce::String::fromUTF8(
                    "複合音色を保存しました"));
        if (!assigned) {
            showCompositeError(setAssignmentFailedMessage());
        }
    }

    void duplicateSelectedCompositeTimbre() {
        if (!selected_composite_id_) {
            showCompositeError(
                juce::String::fromUTF8(
                    "複製する複合音色を選択してください"));
            return;
        }
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せませんでした"));
            return;
        }
        const auto* source =
            composite_library_.find(*selected_composite_id_);
        if (!source) {
            showCompositeError(
                juce::String::fromUTF8(
                    "選択した複合音色は削除されています"));
            return;
        }
        auto copy = source->timbre;
        const bool completed = mgstc::engine::completeMissingOpllBase(copy);
        copy.name = composite_library_.uniqueName(copy.name);
        selected_composite_id_ =
            composite_library_.add(copy, unixTimeNow());
        if (!persistCompositeTimbreLibrary(composite_library_)) {
            showCompositeError(
                juce::String::fromUTF8("複製を保存できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        timbre_ = std::move(copy);
        refreshCompositeSelector();
        syncControlsFromModel();
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8("複合音色を複製しました") + missingOpllBaseNotice(completed));
    }

    void renameSelectedCompositeTimbre() {
        if (!selected_composite_id_) {
            showCompositeError(
                juce::String::fromUTF8(
                    "名前を変更する複合音色を選択してください"));
            return;
        }
        const auto requested = utf8String(name_.getText().trim());
        if (requested.empty()) {
            showCompositeError(
                juce::String::fromUTF8("新しい名前を入力してください"));
            return;
        }
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadCompositeLibraryFromDisk()) {
            showCompositeError(
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せませんでした"));
            return;
        }
        const auto* source =
            composite_library_.find(*selected_composite_id_);
        if (!source) {
            showCompositeError(
                juce::String::fromUTF8(
                    "選択した複合音色は削除されています"));
            return;
        }
        auto renamed = source->timbre;
        renamed.name = requested;
        if (!composite_library_.update(
                *selected_composite_id_, renamed, unixTimeNow())
            || !persistCompositeTimbreLibrary(composite_library_)) {
            showCompositeError(
                juce::String::fromUTF8(
                    "名前の変更を保存できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        timbre_.name = requested;
        refreshCompositeSelector();
        syncControlsFromModel();
        const bool pending_completion = loaded_missing_opll_base_;
        setEditorBaseline();
        loaded_missing_opll_base_ = pending_completion;
        updateStatus(
            juce::String::fromUTF8("複合音色名を変更しました"));
    }

    void deleteSelectedCompositeTimbre() {
        if (!selected_composite_id_) {
            showCompositeError(
                juce::String::fromUTF8(
                    "削除する複合音色を選択してください"));
            return;
        }
        const auto id = *selected_composite_id_;
        juce::Component::SafePointer<CompositeEditorComponent> safe(this);
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions()
                .withIconType(
                    juce::MessageBoxIconType::WarningIcon)
                .withTitle(
                    juce::String::fromUTF8("複合音色ライブラリ"))
                .withMessage(
                    juce::String::fromUTF8(
                        "選択した複合音色を削除しますか？"))
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("削除"), 1}.withPreferredAction())
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                .withAssociatedComponent(this),
            [safe, id](int result) {
                if (safe == nullptr || result != 1) {
                    return;
                }
                ScopedLibraryIpcLock lock(
                    safe->library_lock_);
                if (!lock.isLocked()
                    || !safe->reloadCompositeLibraryFromDisk()
                    || !safe->composite_library_.erase(id)
                    || !persistCompositeTimbreLibrary(
                        safe->composite_library_)) {
                    safe->showCompositeError(
                        juce::String::fromUTF8(
                            "削除結果を保存できませんでした"));
                    return;
                }
                safe->notifyLibraryContentsChanged();
                safe->performNewCompositeTimbre();
                safe->refreshCompositeSelector();
            });
    }

    void notifyLibraryContentsChanged() {
        if (libraries_changed_) {
            libraries_changed_();
        }
    }

    static juce::String missingOpllBaseNotice(bool completed) {
        return completed ? juce::String::fromUTF8(
            " / 基本音色なしのため @2 Piano を設定しました") : juce::String{};
    }

    void setEditorBaseline() {
        loaded_missing_opll_base_ = false;
        editor_baseline_ = timbre_;
        editor_baseline_id_ = selected_composite_id_;
    }

    [[nodiscard]] juce::File timbreLibraryFile() const {
        return toneLibraryFile();
    }

    [[nodiscard]] static std::string utf8Text(
        const juce::String& text) {
        const auto utf8 = text.toUTF8();
        return {
            utf8.getAddress(),
            static_cast<std::size_t>(utf8.sizeInBytes() - 1)};
    }

    // Returns true when the in-memory library was replaced from disk.
    [[nodiscard]] bool loadTimbreLibrary() {
        return loadCompositeLibrary();
    }

    [[nodiscard]] std::vector<EnvelopeTimbreCatalogItem>
    envelopeTimbreCatalog(mgstc::engine::TimbreSource source) const {
        std::vector<EnvelopeTimbreCatalogItem> items;
        if (source == mgstc::engine::TimbreSource::Psg) {
            return items;
        }
        const auto category = source == mgstc::engine::TimbreSource::Scc
            ? mgstc::engine::TimbreCategory::Scc
            : mgstc::engine::TimbreCategory::Opll;
        const auto numbers = mgstc::engine::resolveTimbreNumbers(timbre_);
        for (const auto& entry : timbre_library_.entries()) {
            if (entry.category != category) {
                continue;
            }
            EnvelopeTimbreCatalogItem item;
            item.library_id = entry.id;
            item.name = juce::String::fromUTF8(entry.name.c_str());
            item.revision = entry.revision;
            item.favorite = entry.favorite;
            item.assigned_number =
                mgstc::engine::assignedNumberForLibraryId(numbers, entry.id);
            item.tags = entry.tags;
            item.memo = juce::String::fromUTF8(entry.memo.c_str());
            item.last_used_unix_seconds = entry.last_used_unix_seconds;
            item.updated_unix_seconds = entry.updated_unix_seconds;
            items.push_back(std::move(item));
        }
        return items;
    }

    bool mutateSharedTimbreEntry(
        std::uint64_t id,
        const std::function<void(mgstc::engine::TimbreLibraryEntry&)>& mutator) {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked()) {
            return false;
        }
        std::string error;
        auto loaded = loadSharedTimbreLibrary(&error);
        if (!loaded) {
            return false;
        }
        auto* entry = loaded->find(id);
        if (entry == nullptr) {
            return false;
        }
        auto copy = *entry;
        mutator(copy);
        if (!loaded->update(id, copy, unixTimeNow())
            || !persistTimbreLibrary(*loaded)) {
            return false;
        }
        timbre_library_ = std::move(*loaded);
        timbre_library_fingerprint_valid_ = false;
        return true;
    }

    bool mutateSharedTimbreName(std::uint64_t id, juce::String name) {
        const auto requested = utf8Text(name.trim());
        if (requested.empty()) {
            return false;
        }
        return mutateSharedTimbreEntry(id, [&](auto& entry) {
            entry.name = requested;
        });
    }

    bool mutateSharedTimbreTags(
        std::uint64_t id, std::vector<std::string> tags) {
        return mutateSharedTimbreEntry(id, [&](auto& entry) {
            entry.tags = std::move(tags);
        });
    }

    bool mutateSharedTimbreMemo(std::uint64_t id, juce::String memo) {
        const auto text = utf8Text(memo);
        return mutateSharedTimbreEntry(id, [&](auto& entry) {
            entry.memo = text;
        });
    }

    void openOwnedTimbreEditor(
        const juce::String& kind,
        std::optional<std::uint64_t> library_id,
        std::optional<std::size_t> layer_index = {}) {
        owned_edit_layer_ = layer_index;
        owned_edit_whole_composite_ = true;
        if (library_id) {
            if (*library_id == mgstc::engine::kSccTrianglePresetLibraryId) {
                for (auto& layer : timbre_.layers) {
                    if (layer.base_timbre
                        && layer.base_timbre->library_id
                            == *library_id) {
                        layer.base_timbre->library_id =
                            mgstc::engine::allocateCompositeOwnedTimbreId(
                                timbre_);
                        library_id = layer.base_timbre->library_id;
                        recordHistory();
                        break;
                    }
                }
            }
            if (const auto* snap =
                    mgstc::engine::findEmbeddedTimbreSnapshot(
                        timbre_, *library_id)) {
                link_.owned_target = *snap;
            } else {
                link_.owned_target.reset();
            }
        } else {
            link_.owned_target.reset();
        }
        open_editor_(kind, library_id);
    }

    void openOwnedLayerTimbreEditor(std::size_t index) {
        if (index >= timbre_.layers.size()) {
            return;
        }
        auto& layer = timbre_.layers[index];
        if (!layer.base_timbre
            || mgstc::engine::layerUsesOpllRomBase(layer)) {
            return;
        }
        if (layer.base_timbre->library_id
            == mgstc::engine::kSccTrianglePresetLibraryId) {
            layer.base_timbre->library_id =
                mgstc::engine::allocateCompositeOwnedTimbreId(timbre_);
            recordHistory();
        }
        const auto kind =
            layer.source == mgstc::engine::TimbreSource::Scc
                ? juce::String("scc-envelope")
                : juce::String("opll-envelope");
        openOwnedTimbreEditor(kind, layer.base_timbre->library_id, index);
    }

    void preserveReferencedBaseSnapshot(std::size_t index,
        std::optional<std::uint64_t> replacement_id = {}) {
        const auto& current = timbre_.layers[index].base_timbre;
        if (!current || replacement_id == current->library_id) return;
        const auto id = current->library_id;
        // Explicit @ commands retain their authored sources even when the
        // note-start base changes. Keep a snapshot only when no other owner
        // will continue to resolve that source after this assignment.
        for (const auto& snapshot : timbre_.embedded_timbres)
            if (snapshot.library_id == id) return;
        for (std::size_t layer = 0; layer < timbre_.layers.size(); ++layer)
            if (layer != index && timbre_.layers[layer].base_timbre
                && timbre_.layers[layer].base_timbre->library_id == id) return;
        const auto assigned = mgstc::engine::assignedNumberForLibraryId(
            mgstc::engine::resolveTimbreNumbers(timbre_), id);
        for (const auto& layer : timbre_.layers) {
            for (const auto& event : layer.timbre_automation) {
                if (event.kind != mgstc::engine::EnvelopeEventKind::Timbre
                    || event.timbre_pick != mgstc::engine::TimbrePick::Library) continue;
                if (event.target_library_id == id
                    || (!event.target_library_id && layer.source == current->source
                        && ((assigned && event.value == *assigned)
                            || (current->manual_number && event.value == *current->manual_number)))) {
                    timbre_.embedded_timbres.push_back(*current);
                    return;
                }
            }
        }
    }

    void assignLayerLibraryId(
        std::size_t index,
        std::optional<std::uint64_t> library_id) {
        if (index >= timbre_.layers.size()) {
            return;
        }
        const auto before = timbre_;
        composite_program_stale_ = true;
        if (!library_id) {
            preserveReferencedBaseSnapshot(index);
            timbre_.layers[index].base_timbre.reset();
            timbre_.layers[index].base_opll_rom.reset();
            const bool completed = mgstc::engine::completeMissingOpllBase(timbre_.layers[index]);
            static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
            refreshTimbreSelectors();
            syncControlsFromModel();
            syncTimelineTimbre();
            recordHistory();
            static_cast<void>(configureEngine());
            if (completed) updateStatus(missingOpllBaseNotice(true));
            return;
        }
        const auto* entry = timbre_library_.find(*library_id);
        if (entry == nullptr) {
            const auto* snap = mgstc::engine::findEmbeddedTimbreSnapshot(
                timbre_, *library_id);
            if (snap == nullptr) {
                return;
            }
            auto reference = *snap;
            if (const auto& current = timbre_.layers[index].base_timbre) {
                reference.number_mode = current->number_mode;
                reference.manual_number = current->manual_number;
            }
            preserveReferencedBaseSnapshot(index, reference.library_id);
            timbre_.layers[index].base_opll_rom.reset();
            timbre_.layers[index].base_timbre = std::move(reference);
            static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
            refreshTimbreSelectors();
            syncControlsFromModel();
            syncTimelineTimbre();
            recordHistory();
            static_cast<void>(configureEngine());
            auditionAfterEdit();
            return;
        }
        auto reference = mgstc::engine::adoptLibraryTimbre(timbre_, *entry);
        if (const auto& current = timbre_.layers[index].base_timbre) {
            reference.number_mode = current->number_mode;
            reference.manual_number = current->manual_number;
        }
        preserveReferencedBaseSnapshot(index, reference.library_id);
        timbre_.layers[index].base_opll_rom.reset();
        timbre_.layers[index].base_timbre = std::move(reference);
        static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre();
        recordHistory();
        static_cast<void>(configureEngine());
        auditionAfterEdit();
    }

    void assignLayerOpllRom(std::size_t index, std::uint8_t rom) {
        if (index >= timbre_.layers.size()
            || timbre_.layers[index].source
                != mgstc::engine::TimbreSource::Opll
            || rom > 14) {
            return;
        }
        composite_program_stale_ = true;
        preserveReferencedBaseSnapshot(index);
        timbre_.layers[index].base_timbre.reset();
        timbre_.layers[index].base_opll_rom = rom;
        refreshTimbreSelectors();
        syncControlsFromModel();
        syncTimelineTimbre();
        recordHistory();
        static_cast<void>(configureEngine());
        auditionAfterEdit();
    }

    void refreshTimbreSelectors() {
        for (std::size_t index = 0;
             index < timbre_select_.size();
             ++index) {
            timbre_select_[index].clear(
                juce::dontSendNotification);
            timbre_library_ids_[index].clear();
            if (index >= timbre_.layers.size()
                || timbre_.layers[index].source
                    == mgstc::engine::TimbreSource::Psg) {
                continue;
            }
            const auto category = timbre_.layers[index].source
                    == mgstc::engine::TimbreSource::Scc
                ? mgstc::engine::TimbreCategory::Scc
                : mgstc::engine::TimbreCategory::Opll;
            std::vector<const mgstc::engine::TimbreLibraryEntry*> ordered;
            for (const auto& entry : timbre_library_.entries()) {
                if (entry.category == category) {
                    ordered.push_back(&entry);
                }
            }
            std::stable_sort(
                ordered.begin(), ordered.end(),
                [](const auto* left, const auto* right) {
                    return left->favorite && !right->favorite;
                });
            int item_id = 1;
            for (const auto* entry_ptr : ordered) {
                if (!entry_ptr) {
                    continue;
                }
                const auto& entry = *entry_ptr;
                timbre_library_ids_[index].push_back(entry.id);
                auto label = juce::String::fromUTF8(entry.name.c_str())
                        + " (r"
                        + juce::String(
                            static_cast<int>(entry.revision))
                        + ")";
                if (entry.favorite) {
                    label = juce::String::fromUTF8("★ ") + label;
                }
                timbre_select_[index].addItem(label, item_id++);
            }
        }
    }

    void selectSavedTimbre(std::size_t index) {
        if (syncing_ || index >= timbre_.layers.size()) {
            return;
        }
        const auto before = timbre_;
        const auto selected =
            timbre_select_[index].getSelectedId();
        if (selected <= 0
            || static_cast<std::size_t>(selected)
                > timbre_library_ids_[index].size()) {
            if (timbre_.layers[index].source == mgstc::engine::TimbreSource::Opll) {
                assignLayerLibraryId(index, std::nullopt);
                return;
            }
            preserveReferencedBaseSnapshot(index);
            timbre_.layers[index].base_timbre.reset();
            timbre_.layers[index].base_opll_rom.reset();
            static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
            number_mode_[index].setEnabled(false);
            timbre_number_[index].setEnabled(false);
            refreshModelViews();
            return;
        }
        const auto id =
            timbre_library_ids_[index][
                static_cast<std::size_t>(selected - 1)];
        const auto* entry = timbre_library_.find(id);
        if (!entry) {
            return;
        }
        auto reference =
            mgstc::engine::adoptLibraryTimbre(timbre_, *entry);
        if (const auto& current =
                timbre_.layers[index].base_timbre) {
            reference.number_mode = current->number_mode;
            reference.manual_number = current->manual_number;
        }
        preserveReferencedBaseSnapshot(index, reference.library_id);
        timbre_.layers[index].base_opll_rom.reset();
        timbre_.layers[index].base_timbre =
            std::move(reference);
        static_cast<void>(invalidateEditedSccMorphPlans(before, timbre_));
        number_mode_[index].setEnabled(true);
        syncNumberControlsFromModel(index);
        refreshModelViews();
        auditionAfterEdit();
    }

    void syncNumberControlsFromModel(std::size_t index) {
        if (index >= timbre_.layers.size()) {
            return;
        }
        if (mgstc::engine::layerUsesOpllRomBase(timbre_.layers[index])) {
            number_mode_[index].setSelectedId(
                1, juce::dontSendNotification);
            number_mode_[index].setEnabled(false);
            timbre_number_[index].setEnabled(false);
            return;
        }
        const auto& reference =
            timbre_.layers[index].base_timbre;
        if (!reference) {
            number_mode_[index].setSelectedId(
                1, juce::dontSendNotification);
            number_mode_[index].setEnabled(false);
            timbre_number_[index].setEnabled(false);
            return;
        }
        const bool manual =
            reference->number_mode
            == mgstc::engine::TimbreNumberMode::Manual;
        number_mode_[index].setSelectedId(
            manual ? 2 : 1, juce::dontSendNotification);
        number_mode_[index].setEnabled(true);
        timbre_number_[index].setValue(
            reference->manual_number.value_or(15),
            juce::dontSendNotification);
        timbre_number_[index].setEnabled(manual);
    }

    void syncNumberAssignment(std::size_t index) {
        if (syncing_ || index >= timbre_.layers.size()
            || !timbre_.layers[index].base_timbre) {
            return;
        }
        auto& reference =
            *timbre_.layers[index].base_timbre;
        const bool manual =
            number_mode_[index].getSelectedId() == 2;
        reference.number_mode = manual
            ? mgstc::engine::TimbreNumberMode::Manual
            : mgstc::engine::TimbreNumberMode::Automatic;
        reference.manual_number = manual
            ? std::optional<std::uint8_t>{
                  static_cast<std::uint8_t>(
                      timbre_number_[index].getValue())}
            : std::nullopt;
        timbre_number_[index].setEnabled(manual);
        refreshModelViews();
    }

    [[nodiscard]] static juce::Colour sourceColour(
        mgstc::engine::TimbreSource source) {
        switch (source) {
        case mgstc::engine::TimbreSource::Psg:
            return juce::Colour(0xFFB990FF);
        case mgstc::engine::TimbreSource::Scc:
            return juce::Colour(0xFF53E3A6);
        case mgstc::engine::TimbreSource::Opll:
            return juce::Colour(0xFFFFA75E);
        }
        return juce::Colours::white;
    }

    void configureLayerSlider(
        juce::Slider& slider,
        double minimum,
        double maximum,
        const juce::String& suffix,
        std::size_t index) {
        slider.setRange(minimum, maximum, 1.0);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(
            juce::Slider::TextBoxBelow, false, 58, 20);
        slider.setTextValueSuffix(suffix);
        slider.onValueChange = [this, index] {
            syncLayerToModel(index);
        };
        addAndMakeVisible(slider);
    }

    void configureLayerLabel(
        juce::Label& label,
        const juce::String& text) {
        label.setText(text, juce::dontSendNotification);
        label.setFont(UiFonts::body());
        label.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(label);
    }

    static void layoutLayerSlider(
        juce::Rectangle<int> area,
        juce::Label& label,
        juce::Slider& slider) {
        label.setBounds(area.removeFromTop(18));
        slider.setBounds(area);
    }

    void setLayerControlsVisible(std::size_t index, bool visible) {
        source_[index].setVisible(visible);
        enabled_[index].setVisible(visible);
        mute_[index].setVisible(visible);
        solo_[index].setVisible(visible);
        layer_name_[index].setVisible(visible);
        timbre_select_[index].setVisible(visible);
        channel_[index].setVisible(visible);
        number_mode_[index].setVisible(visible);
        timbre_number_[index].setVisible(visible);
        pitch_[index].setVisible(visible);
        detune_[index].setVisible(visible);
        delay_[index].setVisible(visible);
        volume_[index].setVisible(visible);
        pitch_label_[index].setVisible(visible);
        detune_label_[index].setVisible(visible);
        delay_label_[index].setVisible(visible);
        volume_label_[index].setVisible(visible);
        edit_[index].setVisible(visible);
    }

    void syncControlsFromModel() {
        syncing_ = true;
        name_.setText(
            authorTextFromUtf8(timbre_.name), false);
        updateTagButtons();
        favorite_.setToggleState(
            timbre_.favorite, juce::dontSendNotification);
        for (std::size_t index = 0; index < source_.size(); ++index) {
            setLayerControlsVisible(index, false);
        }
        for (std::size_t index = 0;
             index < juce::jmin(timbre_.layers.size(), source_.size());
             ++index) {
            const auto& layer = timbre_.layers[index];
            const char* source_name =
                layer.source == mgstc::engine::TimbreSource::Psg
                ? "PSG"
                : layer.source == mgstc::engine::TimbreSource::Scc
                    ? "SCC" : "OPLL";
            source_[index].setText(
                source_name, juce::dontSendNotification);
            source_[index].setColour(
                juce::Label::textColourId, sourceColour(layer.source));
            const int channel_count =
                layer.source == mgstc::engine::TimbreSource::Psg
                ? 3
                : layer.source == mgstc::engine::TimbreSource::Scc ? 5 : 9;
            channel_[index].clear(juce::dontSendNotification);
            for (int channel = 0; channel < channel_count; ++channel) {
                channel_[index].addItem(
                    juce::String::fromUTF8("Ch.")
                        + juce::String(channel + 1),
                    channel + 1);
            }
            const bool has_saved_timbre =
                layer.source != mgstc::engine::TimbreSource::Psg;
            timbre_select_[index].setEnabled(has_saved_timbre);
            timbre_select_[index].setTextWhenNothingSelected(
                has_saved_timbre
                    ? juce::String::fromUTF8("保存音色を選択")
                    : juce::String::fromUTF8("PSG音色は準備中"));
            edit_[index].setButtonText(
                layer.source == mgstc::engine::TimbreSource::Psg
                    ? juce::String::fromUTF8("PSG設定")
                    : layer.base_timbre
                        ? juce::String::fromUTF8("編集: ")
                            + juce::String::fromUTF8(
                                layer.base_timbre->name.c_str())
                    : juce::String::fromUTF8("単音色編集"));
            edit_[index].setEnabled(
                has_saved_timbre && layer.base_timbre.has_value()
                    && !mgstc::engine::layerUsesOpllRomBase(layer));
            enabled_[index].setToggleState(
                layer.enabled, juce::dontSendNotification);
            mute_[index].setToggleState(
                layer.muted, juce::dontSendNotification);
            solo_[index].setToggleState(
                layer.solo, juce::dontSendNotification);
            layer_name_[index].setText(
                juce::String::fromUTF8(layer.name.c_str()), false);
            int selected_timbre = 0;
            if (layer.base_timbre) {
                const auto found = std::find(
                    timbre_library_ids_[index].begin(),
                    timbre_library_ids_[index].end(),
                    layer.base_timbre->library_id);
                if (found != timbre_library_ids_[index].end()) {
                    selected_timbre = static_cast<int>(
                        std::distance(
                            timbre_library_ids_[index].begin(),
                            found))
                        + 1;
                }
            }
            timbre_select_[index].setSelectedId(
                selected_timbre,
                juce::dontSendNotification);
            syncNumberControlsFromModel(index);
            channel_[index].setSelectedId(
                static_cast<int>(layer.channel) + 1,
                juce::dontSendNotification);
            pitch_[index].setValue(
                layer.relative_semitones,
                juce::dontSendNotification);
            detune_[index].setValue(
                layer.detune, juce::dontSendNotification);
            delay_[index].setValue(
                layer.start_delay_value,
                juce::dontSendNotification);
            volume_[index].setValue(
                layer.volume, juce::dontSendNotification);
        }
        syncing_ = false;
        refreshModelViews();
    }

    void syncLayerToModel(std::size_t index) {
        if (syncing_ || index >= timbre_.layers.size()) {
            return;
        }
        auto& layer = timbre_.layers[index];
        layer.enabled = enabled_[index].getToggleState();
        layer.muted = mute_[index].getToggleState();
        layer.solo = solo_[index].getToggleState();
        layer.name = layer_name_[index].getText().toStdString();
        layer.channel = static_cast<std::uint8_t>(
            juce::jmax(1, channel_[index].getSelectedId()) - 1);
        layer.relative_semitones = static_cast<std::int8_t>(
            pitch_[index].getValue());
        layer.detune = static_cast<std::int16_t>(
            detune_[index].getValue());
        layer.start_delay_value = static_cast<std::uint32_t>(
            delay_[index].getValue());
        // Legacy chrome sliders (hidden) keep r% step form.
        layer.start_delay_form =
            mgstc::engine::StartDelayForm::AbsoluteTicks;
        layer.volume = static_cast<std::uint8_t>(
            volume_[index].getValue());
        refreshModelViews();
    }

    void refreshModelViews() {
        syncTimelineTimbre();
        publishSpectrogramSourceMask();
        refreshValidationSummary();
    }

    void refreshValidationSummary() {
        const auto validation =
            mgstc::engine::validateCompositeTimbre(timbre_);
        const auto numbers =
            mgstc::engine::resolveTimbreNumbers(timbre_);
        juce::String number_summary;
        for (const auto& assignment : numbers.assignments) {
            const auto& layer =
                timbre_.layers[assignment.layer_index];
            number_summary
                += "  "
                + juce::String::fromUTF8(layer.name.c_str())
                + ":"
                + juce::String(
                    static_cast<int>(assignment.number))
                + (assignment.manually_assigned ? "M" : "A");
        }
        resource_.setText(
            juce::String::fromUTF8("使用チャンネル  PSG ")
                + juce::String(
                    static_cast<int>(validation.psg_channels))
                + " / 3    SCC "
                + juce::String(
                    static_cast<int>(validation.scc_channels))
                + " / 5    OPLL "
                + juce::String(
                    static_cast<int>(validation.opll_channels))
                + " / 9"
                + number_summary,
            juce::dontSendNotification);
        juce::String warning_text =
            juce::String::fromUTF8(
                "共有資源・チャンネル競合なし");
        juce::StringArray envelope_limit_notices;
        bool envelope_limit_error = false;
        for (const auto& layer : timbre_.layers) {
            if (layer.volume_envelope.kind
                != mgstc::engine::EnvelopeKind::Sequence) {
                continue;
            }
            const auto formatted =
                mgstc::engine::formatMgsCompositeEnvelope(
                    layer, layer.envelope_number,
                    mgstc::engine::kMgscEnvelopeCompiledByteLimit,
                    &numbers, &timbre_library_, timbre_.name);
            const bool exceeds_limit = formatted.hasIssue(
                mgstc::engine::MgsEnvelopeIssue::DefinitionLengthExceeded);
            if (formatted.valid() && !formatted.output_cutoff_count) {
                continue;
            }
            const auto track = layer.source == mgstc::engine::TimbreSource::Psg
                ? static_cast<char>('1' + layer.channel)
                : layer.source == mgstc::engine::TimbreSource::Scc
                    ? static_cast<char>('4' + layer.channel)
                    : layer.channel == 0
                        ? '9'
                        : static_cast<char>('A' + layer.channel - 1);
            if (exceeds_limit) {
                envelope_limit_error = true;
                envelope_limit_notices.add(
                    juce::String::charToString(track)
                    + juce::String::fromUTF8("ch のエンベロープ設定が上限超過 (")
                    + juce::String(static_cast<int>(formatted.compiled_bytes))
                    + "/"
                    + juce::String(static_cast<int>(
                        mgstc::engine::kMgscEnvelopeCompiledByteLimit))
                    + juce::String::fromUTF8("バイト)"));
            } else if (!formatted.valid()) {
                envelope_limit_error = true;
                envelope_limit_notices.add(
                    juce::String::charToString(track)
                    + (formatted.command_conflicts.empty()
                        ? juce::String::fromUTF8("ch のエンベロープ設定を@eに変換できません。試聴を停止します")
                        : juce::String::fromUTF8("ch: ") + juce::String::fromUTF8(
                            mgstc::engine::describeMgsEnvelopeCommandConflict(
                                formatted.command_conflicts.front()).c_str())));
            } else {
                envelope_limit_notices.add(
                    juce::String::charToString(track)
                    + juce::String::fromUTF8("ch は ct ")
                    + juce::String(static_cast<int>(*formatted.output_cutoff_count))
                    + juce::String::fromUTF8(" 以降が@e出力不可。試聴は生成した@eに従います"));
            }
        }
        if (timbre_.layers.empty()) {
            warning_text = juce::String::fromUTF8(
                "上の追加ボタンから必要なチャンネルを追加してください");
        } else if (!envelope_limit_notices.isEmpty()) {
            warning_text = envelope_limit_notices.joinIntoString(", ");
        } else if (!validation.warnings.empty()) {
            warning_text = juce::String::fromUTF8(
                validation.warnings.front().c_str());
        } else if (!numbers.warnings.empty()) {
            warning_text = juce::String::fromUTF8(
                numbers.warnings.front().c_str());
        }
        warning_.setText(
            warning_text,
            juce::dontSendNotification);
        warning_.setColour(
            juce::Label::textColourId,
            !envelope_limit_error
                ? juce::Colour(0xFFFFC56B)
                : juce::Colours::red);
        resource_.setTooltip(resource_.getText());
        warning_.setTooltip(warning_text);
    }

    void publishSpectrogramSourceMask() const {
        if (!spectrogram_source_mask_changed_) {
            return;
        }
        std::uint8_t mask = 0;
        for (const auto& layer : timbre_.layers) {
            switch (layer.source) {
            case mgstc::engine::TimbreSource::Psg:
                mask |= 1U << 0U;
                break;
            case mgstc::engine::TimbreSource::Scc:
                mask |= 1U << 1U;
                break;
            case mgstc::engine::TimbreSource::Opll:
                mask |= 1U << 2U;
                break;
            }
        }
        spectrogram_source_mask_changed_(mask);
    }

    void prepareEngineForProgramEdit() {
        session_.audition().flushPending();
    }

    void applyHostCapabilities() {
        const auto caps = session_.snapshot().capabilities;
        scope_display_enabled_ = caps.composite_playback_waveform;
        if (!caps.spectrum_analyzer && !caps.spectrogram) {
            greyOutHostControl(spectrogram_);
        }
        if (!caps.independent_scc_opll_workbench) {
            open_scc_.setVisible(false);
            open_opll_.setVisible(false);
        }
        if (!caps.tone_library) {
            greyOutHostControl(composite_library_title_);
            greyOutHostControl(composite_filter_);
            greyOutHostControl(composite_set_filter_);
            greyOutHostControl(composite_tag_filter_);
            greyOutHostControl(tag_manage_);
            greyOutHostControl(composite_favorite_only_);
            greyOutHostControl(composite_sort_);
            greyOutHostControl(composite_select_);
            greyOutHostControl(new_);
            greyOutHostControl(load_);
            greyOutHostControl(save_);
            greyOutHostControl(save_as_);
            greyOutHostControl(composite_ab_);
            greyOutHostControl(duplicate_);
            greyOutHostControl(rename_);
            greyOutHostControl(delete_);
        }
    }

    void syncTimelineTimbre(bool reset_scroll_extent = false) {
        timeline_.applySessionAllocationStarts(timbre_);
        timeline_.setTimbre(timbre_, reset_scroll_extent);
    }

    bool configureEngine(bool temporary_restore = false) {
        timeline_.applySessionAllocationStarts(timbre_);
        if (wave_conversion_preview_) timeline_.applySessionAllocationStarts(*wave_conversion_preview_);
        if (manual_y_preview_timbre_) timeline_.applySessionAllocationStarts(*manual_y_preview_timbre_);
        if (hydrating_) {
            return false;
        }
        MGSTC_UI_ACTIVITY("composite: configureEngine (compile + submit)");
        CompositeAuditionRequest request;
        // The submission boundary may normalize register-auto exclusivity.
        // Restore from a copy so merely closing WAV conversion is non-destructive.
        auto restore_copy = temporary_restore
            ? std::optional<mgstc::engine::CompositeTimbre>(timbre_) : std::nullopt;
        request.timbre = wave_conversion_preview_ ? &*wave_conversion_preview_
            : restore_copy ? &*restore_copy
            : manual_y_preview_timbre_ ? &*manual_y_preview_timbre_ : &timbre_;
        request.polyphonic = performance_keyboard_.polyphonic();
        const bool library_preview = import_preview_saved_.has_value()
            || library_manager_saved_timbre_.has_value();
        request.restore_committed = temporary_restore;
        request.temporary = temporary_restore || wave_conversion_preview_.has_value()
            || manual_y_preview_timbre_.has_value() || library_preview;
        request.library = &timbre_library_;
        request.reserve_restore_slot = wave_conversion_preview_.has_value() || library_preview;
        const auto result = session_.audition().submitComposite(request);
        if (result.accepted_layer_ids) {
            timbre_.editor_layer_ids = *result.accepted_layer_ids;
            timbre_.editor_empty_program = result.accepted_empty_program;
            timeline_.setLayerEditIds(*result.accepted_layer_ids);
            if (history_cursor_ < history_.size()
                && sameCompositeAuthoring(history_[history_cursor_], timbre_)) {
                history_[history_cursor_].editor_layer_ids = *result.accepted_layer_ids;
                history_[history_cursor_].editor_empty_program = result.accepted_empty_program;
            }
        }
        wave_submission_deferred_ = wave_conversion_preview_.has_value() && result.deferred;
        if (result.deferred) {
            engine_ready_ = false;
            composite_program_stale_ = true;
            return false;
        }
        if (result.update_allocator) {
            if (result.ok) {
                // The new program resets physical voice ownership. No start
                // or release from the preceding program may reuse its tracks.
                silenceAuditionNotes();
            }
            voice_allocator_.setChannelCount(result.voice_capacity);
            voice_allocator_.setPolyphonic(
                performance_keyboard_.polyphonic());
        }
        if (result.ok) {
            composite_program_stale_ = false;
        } else {
            engine_ready_ = false;
            composite_program_stale_ = true;
            silenceAuditionNotes();
            updateStatus(juce::String::fromUTF8(
                "複合音色を再生できません。設定を確認してください。試聴を停止します。"));
        }
        return result.ok;
    }

    [[nodiscard]] bool ensureEngineReady() {
        if (!session_.snapshot().audio_running) {
            engine_ready_ = false;
            return false;
        }
        if (!engine_ready_) {
            engine_ready_ = configureEngine();
        }
        return engine_ready_;
    }

    void restoreImportPreviewTimbre() {
        if (!import_preview_saved_ || library_manager_imported_) {
            return;
        }
        timbre_ = std::move(*import_preview_saved_);
        timeline_.applySessionAllocationStarts(timbre_);
        import_preview_saved_.reset();
        composite_program_stale_ = true;
        // DAW MIDI reaches the Processor without another editor audition.
        // Restore its runtime program as well as the displayed model.
        static_cast<void>(configureEngine(true));
    }

    void silenceAuditionNotes() {
        timeline_preview_pending_ = false;
        audition_stop_time_ms_.reset();
        for (const auto track : sounding_tracks_) {
            static_cast<void>(
                session_.audition().noteOff(track));
            if (track >= kOpllTrack) {
                session_.audition().armOpllKeyOffSilence(track);
            }
        }
        sounding_tracks_.clear();
        scheduled_layer_notes_.clear();
        static_cast<void>(voice_allocator_.allNotesOff());
        performance_keyboard_.clearPreviewNote();
    }

    void startAudition() {
        startCompositeNote(last_audition_note_, true);
    }

    void auditionAfterEdit() {
        if (immediate_audition_.getToggleState()) {
            startAudition();
        }
    }

    void startCompositeNote(
        std::uint8_t base_note,
        bool stop_after_one_second,
        bool already_configured = false,
        bool silence_notes_first = true,
        std::optional<std::size_t> owned_layer = {}) {
        if (hydrating_) {
            return;
        }
        if (!stop_after_one_second && wave_conversion_preview_)
            wave_preview_audition_pending_ = false; // Explicit keyboard performance supersedes delayed auto-preview.
        if (silence_notes_first
            && (stop_after_one_second
                || !performance_keyboard_.polyphonic())) {
            silenceAuditionNotes();
        }
        const auto& note_timbre = wave_conversion_preview_ ? *wave_conversion_preview_
            : manual_y_preview_timbre_ ? *manual_y_preview_timbre_ : timbre_;
        // Editing a held polyphonic note does not replace its submitted program.
        // A new note must still reject an invalid, currently edited envelope.
        if (!already_configured && composite_program_stale_
            && voice_allocator_.activeVoiceCount() != 0) {
            const auto numbers = mgstc::engine::resolveTimbreNumbers(note_timbre);
            for (std::size_t index = 0; index < note_timbre.layers.size(); ++index) {
                const auto& layer = note_timbre.layers[index];
                if (!mgstc::engine::layerIsAudible(note_timbre, index)
                    || layer.volume_envelope.kind != mgstc::engine::EnvelopeKind::Sequence) {
                    continue;
                }
                if (!mgstc::engine::formatMgsCompositeEnvelope(
                        layer, layer.envelope_number,
                        mgstc::engine::kMgscEnvelopeCompiledByteLimit,
                        &numbers, &timbre_library_).valid()) {
                    engine_ready_ = false;
                    silenceAuditionNotes();
                    refreshValidationSummary();
                    updateStatus(juce::String::fromUTF8(
                        "エンベロープ設定を@eに変換できません。試聴を停止します。"));
                    return;
                }
            }
        }
        if (!ensureEngineReady()
            || (!already_configured
                && voice_allocator_.activeVoiceCount() == 0
                && composite_program_stale_
                && !configureEngine())) {
            clearScopeSelection();
            return;
        }
        const double now =
            juce::Time::getMillisecondCounterHiRes();
        const auto assignment = voice_allocator_.noteOn(base_note);
        if (assignment.stolen_note) {
            stopCompositeVoice(assignment.channel);
        }
        const auto plan =
            mgstc::engine::buildCompositePlaybackPlan(note_timbre);
        std::array<int, 17> scope_tracks;
        scope_tracks.fill(-1);
        std::uint32_t scope_mask = 0;
        for (const auto& binding : plan.audible_layers) {
            if (binding.layer_index >= scope_tracks.size()
                || (owned_layer && binding.layer_index != *owned_layer)
                || (audition_layer_filter_ && !wave_conversion_preview_
                    && binding.layer_index != *audition_layer_filter_)
                || !mgstc::engine::layerMidiNote(note_timbre.layers[binding.layer_index], base_note)) continue;
            const auto track = plan.physicalTrack(binding, assignment.channel);
            if (track >= 17) continue;
            scope_tracks[binding.layer_index] = track;
            scope_mask |= std::uint32_t{1} << track;
        }
        const auto scope_context = requestScopeContext(scope_mask);
        if (scope_context == 0) {
            scope_tracks.fill(-1);
        }
        double maximum_delay_ms = 0.0;
        for (const auto& binding : plan.audible_layers) {
            if (owned_layer && binding.layer_index != *owned_layer) continue;
            if (audition_layer_filter_ && !wave_conversion_preview_
                && binding.layer_index != *audition_layer_filter_) {
                continue;
            }
            const auto& layer = note_timbre.layers[binding.layer_index];
            const auto note = mgstc::engine::layerMidiNote(
                layer, base_note);
            if (!note) {
                continue;
            }
            const auto track =
                plan.physicalTrack(binding, assignment.channel);
            const double delay_ms = binding.start_delay_ms;
            maximum_delay_ms =
                juce::jmax(maximum_delay_ms, delay_ms);
            // Keep the complete layer lifetime on the UI thread. Releasing
            // the input key shifts key-off by the same delay as key-on,
            // including when the key is released before this layer starts.
            scheduled_layer_notes_.push_back({
                .voice = assignment.channel,
                .base_note = base_note,
                .track = track,
                .note = *note,
                .delay_ms = delay_ms,
                .start_time_ms = now + delay_ms,
                .stop_time_ms = stop_after_one_second
                    ? std::optional<double>(now + delay_ms + 1000.0)
                    : std::nullopt,
                .started = delay_ms <= 0.0,
            });
            if (delay_ms <= 0.0) {
                startLayerNote(track, *note);
            }
        }
        if (std::none_of(scheduled_layer_notes_.begin(),
                scheduled_layer_notes_.end(),
                [voice = assignment.channel](const ScheduledLayerNote& layer) {
                    return layer.voice == voice;
                })) {
            static_cast<void>(voice_allocator_.noteOff(base_note));
        }
        timeline_.setScopeTracks(scope_tracks, scope_context);
        if (stop_after_one_second) {
            audition_stop_time_ms_ =
                now + maximum_delay_ms + 1000.0;
            if (!audition_layer_filter_) {
                performance_keyboard_.showPreviewNote(base_note);
            }
        } else {
            audition_stop_time_ms_.reset();
            performance_keyboard_.clearPreviewNote();
        }
        last_audition_note_ = base_note;
        saveLastAuditionNoteSetting(last_audition_note_);
        ensureCompositeTimerRate();
    }

    void restoreLibraryManagerTimbre() {
        if (!library_manager_saved_timbre_) {
            library_manager_performance_id_.reset();
            library_manager_imported_ = false;
            return;
        }
        timbre_ = std::move(*library_manager_saved_timbre_);
        library_manager_saved_timbre_.reset();
        library_manager_performance_id_.reset();
        library_manager_imported_ = false;
        static_cast<void>(configureEngine());
    }

    void stopAudition() {
        silenceAuditionNotes();
        restoreImportPreviewTimbre();
    }

    void stopCompositeVoice(std::uint8_t voice) {
        // Force-stop for retrigger/voice stealing uses the captured physical
        // tracks, even if the edited layer plan has changed since key-on.
        std::erase_if(scheduled_layer_notes_,
            [this, voice](const ScheduledLayerNote& layer) {
                if (layer.voice != voice) {
                    return false;
                }
                if (layer.started) {
                    stopLayerNote(layer.track);
                }
                return true;
            });
    }

    void stopCompositeNote(std::uint8_t note) {
        audition_stop_time_ms_.reset();
        releaseCompositeNote(note, juce::Time::getMillisecondCounterHiRes());
        ensureCompositeTimerRate();
    }

    void releaseCompositeNote(std::uint8_t note, double now) {
        for (auto& layer : scheduled_layer_notes_) {
            if (layer.base_note == note && !layer.stop_time_ms) {
                layer.stop_time_ms = now + layer.delay_ms;
            }
        }
        dispatchScheduledLayerNotes(now);
    }

    void stopLayerNote(std::uint8_t track) {
        static_cast<void>(session_.audition().noteOff(track));
        if (track >= kOpllTrack) {
            session_.audition().armOpllKeyOffSilence(track);
        }
        std::erase(sounding_tracks_, track);
    }

    void dispatchScheduledLayerNotes(double now) {
        for (auto layer = scheduled_layer_notes_.begin();
             layer != scheduled_layer_notes_.end();) {
            if (!layer->started && now >= layer->start_time_ms) {
                startLayerNote(layer->track, layer->note);
                layer->started = true;
            }
            if (!layer->stop_time_ms || now < *layer->stop_time_ms) {
                ++layer;
                continue;
            }
            if (layer->started) {
                stopLayerNote(layer->track);
            }
            const auto voice = layer->voice;
            const auto note = layer->base_note;
            layer = scheduled_layer_notes_.erase(layer);
            const bool voice_pending = std::any_of(
                scheduled_layer_notes_.begin(), scheduled_layer_notes_.end(),
                [voice](const ScheduledLayerNote& other) {
                    return other.voice == voice;
                });
            if (!voice_pending) {
                static_cast<void>(voice_allocator_.noteOff(note));
            }
        }
    }

    void startLayerNote(std::uint8_t track, std::uint8_t note) {
        if (track >= kOpllTrack) {
            session_.audition().cancelOpllKeyOffSilence(track);
        }
        if (session_.audition().noteOn(track, note)) {
            sounding_tracks_.push_back(track);
        }
    }

    [[nodiscard]] juce::File settingsFile() const {
        return mgstcApplicationDataDirectory()
            .getChildFile("settings-v1.ini");
    }

    [[nodiscard]] bool loadCompositeImmediateAuditionSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().composite_immediate;
        }
        const auto file = settingsFile();
        if (!file.existsAsFile()) {
            return true;
        }
        return GetPrivateProfileIntW(
                   L"Application",
                   L"CompositeImmediateAudition",
                   1,
                   file.getFullPathName().toWideCharPointer())
            != 0;
    }

    void saveCompositeImmediateAuditionSetting(bool enabled) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            session_.auditionPreferences().composite_immediate = enabled;
            return;
        }
        const auto file = settingsFile();
        if (file.getParentDirectory().createDirectory().failed()) {
            return;
        }
        WritePrivateProfileStringW(
            L"Application",
            L"CompositeImmediateAudition",
            enabled ? L"1" : L"0",
            file.getFullPathName().toWideCharPointer());
    }

    [[nodiscard]] std::uint8_t
    loadLastAuditionNoteSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().last_note;
        }
        return LastAuditionNoteStore::instance().get();
    }

    void saveLastAuditionNoteSetting(std::uint8_t note) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            session_.auditionPreferences().last_note = note;
            return;
        }
        LastAuditionNoteStore::instance().mark(note);
    }

    void timerCallback() override {
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        const double now =
            juce::Time::getMillisecondCounterHiRes();
        pollSccOpllConversion(now);
        if (wave_submission_deferred_ && wave_conversion_preview_)
            engine_ready_ = configureEngine();
        startWaveConversionAuditionIfReady();
        dispatchScheduledLayerNotes(now);
        if ((library_manager_performance_id_ || library_manager_imported_)
            && voice_allocator_.activeVoiceCount() == 0) {
            restoreLibraryManagerTimbre();
        }
        if (++settings_poll_ticks_ >= 30) {
            settings_poll_ticks_ = 0;
            immediate_audition_.setToggleState(
                loadCompositeImmediateAuditionSetting(),
                juce::dontSendNotification);
            const auto note = loadLastAuditionNoteSetting();
            if (!performance_keyboard_.hasActiveNote()
                && note != last_audition_note_) {
                last_audition_note_ = note;
            }
        }
        if (timeline_preview_pending_
            && now >= timeline_preview_due_ms_) {
            if (configureEngine()) {
                timeline_preview_pending_ = false;
                startCompositeNote(last_audition_note_, true, true);
            }
        }
        const auto owned_rev = link_.owned_revision;
        if (owned_rev != applied_owned_revision_) {
            applied_owned_revision_ = owned_rev;
            if (const auto& snap =
                    link_.owned_published) {
                const auto before = timbre_;
                if (mgstc::engine::replaceOwnedTimbreSnapshot(timbre_, *snap)) {
                    const bool invalidated = invalidateEditedSccMorphPlans(before, timbre_);
                    recordHistory();
                    syncTimelineTimbre();
                    syncControlsFromModel();
                    static_cast<void>(configureEngine());
                    if (invalidated) updateStatus(juce::String::fromUTF8(
                        "編集した区間はWAV確定配置を解除し、共通モーフ処理で再生成します"));
                }
            }
        }
        if (audition_stop_time_ms_
            && now >= *audition_stop_time_ms_) {
            stopAudition();
        }
        ensureCompositeTimerRate();
    }

    static std::uint64_t nextScopeContext() noexcept {
        static std::atomic<std::uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }

    std::uint64_t requestScopeContext(std::uint32_t mask) {
        const auto context = nextScopeContext();
        return scope_display_enabled_ && session_.setScopeSelection(mask, context) ? context : 0;
    }

    void clearScopeSelection() {
        std::array<int, 17> tracks;
        tracks.fill(-1);
        const auto context = requestScopeContext(0);
        timeline_.setScopeTracks(tracks, context);
    }

    // Message-thread display work never dispatches notes or updates the model.
    void updateScopeDisplay() {
        if (!isShowing() || !scope_display_enabled_) return;
        const double update_started = juce::Time::getMillisecondCounterHiRes();
        mgstc::engine::OpllScopeFrame frame{};
        // Bound catch-up while retaining consecutive low-note history.
        for (std::size_t count = 0; count < 32; ++count) {
            if (!session_.pollOpllScope(frame)) break;
            static_cast<void>(timeline_.appendScopeFrame(frame, last_audition_note_));
        }
        timeline_.setScopeOutputGain(static_cast<float>(master_volume_.getValue()) / 100.0F);
        static_cast<void>(timeline_.refreshScopeDisplayIfDue(update_started));
    }

    class ScopeDisplayTimer final : public juce::Timer {
    public:
        explicit ScopeDisplayTimer(CompositeEditorComponent& owner) : owner_(owner) {}
        void timerCallback() override { owner_.updateScopeDisplay(); }
    private:
        CompositeEditorComponent& owner_;
    };
    ScopeDisplayTimer scope_display_timer_{*this};
    bool scope_display_enabled_{};

    void ensureCompositeTimerRate() {
        const bool needs_fast_timer =
            std::any_of(scheduled_layer_notes_.begin(),
                scheduled_layer_notes_.end(),
                [](const ScheduledLayerNote& layer) {
                    return !layer.started || layer.stop_time_ms.has_value();
                })
            || timeline_preview_pending_
            || audition_stop_time_ms_.has_value();
        const int interval_ms = needs_fast_timer ? 16 : 100;
        last_composite_timer_ms_ = interval_ms;
        if (!isTimerRunning() || getTimerInterval() != interval_ms) {
            startTimer(interval_ms);
        }
    }

    void updateStatus(const juce::String& text) {
        status_.setText(text, juce::dontSendNotification);
    }

    EditorOpenCallback open_editor_;
    SpectrogramOpenCallback open_spectrogram_;
    SpectrogramSourceMaskCallback spectrogram_source_mask_changed_;
    TagManagementCallback manage_tags_;
    std::function<void(
        mgstc::engine::TimbreSource,
        std::function<void(std::uint64_t)>)> library_replace_opener_;
    LibrariesChangedCallback libraries_changed_;
    EditorSession& session_;
    EditorLink& link_;
    std::uint64_t ui_scale_listener_{};
    juce::TooltipWindow tooltip_window_;
    SwitchLookAndFeel switch_look_and_feel_;
    mgstc::engine::CompositeTimbre timbre_;
    std::optional<mgstc::engine::CompositeTimbre> manual_y_preview_timbre_;
    std::optional<mgstc::engine::CompositeTimbre> wave_conversion_preview_;
    std::unique_ptr<CompositeWavPcmPlayer> scc_opll_pcm_;
    std::unique_ptr<OpllConversionSession> scc_opll_conversion_;
    OpllConversionTask::Candidate scc_opll_keyboard_patch_;
    std::optional<double> scc_opll_original_end_;
    std::optional<std::uint8_t> scc_opll_preview_note_;
    bool wave_submission_deferred_{false};
    bool wave_preview_audition_pending_{false};
    juce::Label title_;
    juce::Label description_;
    juce::Label composite_library_title_;
    juce::Label name_label_;
    juce::TextEditor name_;
    juce::TextButton tags_;
    juce::TextButton tag_manage_;
    juce::ToggleButton favorite_;
    juce::TextEditor composite_filter_;
    juce::ComboBox composite_set_filter_;
    EditorSetFilterState composite_set_filter_state_;
    juce::TextButton composite_tag_filter_;
    juce::ToggleButton composite_favorite_only_;
    juce::ComboBox composite_sort_;
    juce::ComboBox composite_select_;
    juce::TextButton new_;
    juce::TextButton load_;
    juce::TextButton save_;
    juce::TextButton save_as_;
    juce::TextButton composite_ab_;
    juce::TextButton duplicate_;
    juce::TextButton rename_;
    juce::TextButton delete_;
    std::array<juce::Label, 3> source_;
    std::array<juce::ToggleButton, 3> enabled_;
    std::array<juce::ToggleButton, 3> mute_;
    std::array<juce::ToggleButton, 3> solo_;
    std::array<juce::TextEditor, 3> layer_name_;
    std::array<juce::ComboBox, 3> timbre_select_;
    std::array<juce::ComboBox, 3> channel_;
    std::array<juce::ComboBox, 3> number_mode_;
    std::array<juce::Slider, 3> timbre_number_;
    std::array<juce::Slider, 3> pitch_;
    std::array<juce::Slider, 3> detune_;
    std::array<juce::Slider, 3> delay_;
    std::array<juce::Slider, 3> volume_;
    std::array<juce::Label, 3> pitch_label_;
    std::array<juce::Label, 3> detune_label_;
    std::array<juce::Label, 3> delay_label_;
    std::array<juce::Label, 3> volume_label_;
    std::array<juce::TextButton, 3> edit_;
    juce::TextButton library_toggle_;
    juce::TextButton audition_;
    juce::TextButton stop_;
    juce::Label resource_;
    juce::Label warning_;
    juce::Label status_;
    CompositeTimeline timeline_;
    juce::Rectangle<int> editor_panel_bounds_;
    juce::Rectangle<int> composite_library_bounds_;
    EditorNavigationButton open_scc_{2};
    EditorNavigationButton open_opll_{1};
    juce::TextButton spectrogram_;
    juce::DrawableButton immediate_audition_{
        "immediate audition",
        juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton settings_{
        "settings", juce::DrawableButton::ImageOnButtonBackground};
    SoundOutputSwitch output_switch_;
    juce::Slider master_volume_;
    juce::Label master_volume_label_;
    juce::DrawableButton mgsc_open_{"MGSC open", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton mgsc_save_{"MGSC save", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton clipboard_paste_{"paste", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton clipboard_copy_{"copy", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton undo_{
        "undo", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton redo_{
        "redo", juce::DrawableButton::ImageOnButtonBackground};
    juce::TextButton import_wave_;
    juce::Component::SafePointer<ModalDialogWindow> wave_converter_window_;
    juce::Component::SafePointer<ModalDialogWindow> patchslide_apply_dialog_;
    juce::ScopedMessageBox envelope_patchslide_loop_confirmation_;
    juce::Component::SafePointer<ModalDialogWindow> envelope_patchslide_window_;
    std::shared_ptr<EnvelopePatchSlideSession> envelope_patchslide_session_;
    std::vector<mgstc::engine::CompositeTimbre> history_;
    std::size_t history_cursor_{};
    PerformanceKeyboard performance_keyboard_;
    mgstc::engine::SequentialVoiceAllocator voice_allocator_{9};
    mgstc::engine::TimbreLibrary timbre_library_;
    mgstc::engine::CompositeTimbreLibrary composite_library_;
    std::vector<std::uint64_t> composite_library_ids_;
    std::optional<std::uint64_t> selected_composite_id_;
    std::uint64_t applied_owned_revision_{1};
    std::optional<mgstc::engine::CompositeTimbre>
        composite_preview_;
    std::optional<std::uint64_t> library_manager_performance_id_;
    std::optional<mgstc::engine::CompositeTimbre>
        library_manager_saved_timbre_;
    std::optional<mgstc::engine::CompositeTimbre> import_preview_saved_;
    bool library_manager_imported_{};
    bool composite_ab_next_b_{true};
    std::vector<std::string> composite_filter_tags_;
    mgstc::engine::CompositeTimbre editor_baseline_;
    bool loaded_missing_opll_base_{};
    std::optional<int> ui_scale_session_override_;
    std::optional<std::uint64_t> editor_baseline_id_;
    std::array<std::vector<std::uint64_t>, 3>
        timbre_library_ids_;
    juce::InterProcessLock library_lock_{
        "MgsToneCraftTimbreLibraryV1"};
    struct ScheduledLayerNote {
        std::uint8_t voice{};
        std::uint8_t base_note{};
        std::uint8_t track{};
        std::uint8_t note{};
        double delay_ms{};
        double start_time_ms{};
        std::optional<double> stop_time_ms;
        bool started{};
    };
    std::vector<std::uint8_t> sounding_tracks_;
    std::vector<ScheduledLayerNote> scheduled_layer_notes_;
    std::uint8_t last_audition_note_{kPreviewNote};
    int settings_poll_ticks_{};
    int last_composite_timer_ms_{100};
    std::uint64_t master_volume_revision_{};
    bool syncing_{};
    bool hydrate_from_host_{};
    bool hydrating_{};
    std::uint64_t host_restore_generation_{};
    bool engine_ready_{};
    bool composite_program_stale_{true};
    LibraryFileFingerprint composite_library_fingerprint_{};
    LibraryFileFingerprint timbre_library_fingerprint_{};
    bool composite_library_fingerprint_valid_{};
    bool timbre_library_fingerprint_valid_{};
    std::optional<double> audition_stop_time_ms_;
        bool timeline_preview_pending_{};
    double timeline_preview_due_ms_{};
    bool satellite_session_{};
    bool spectrogram_input_active_{};
    std::optional<std::size_t> audition_layer_filter_{};
    std::optional<std::size_t> owned_edit_layer_;
    bool owned_edit_whole_composite_{true};
};

class PresetWavePreview final
    : public juce::Component,
      public juce::SettableTooltipClient {
public:
    PresetWavePreview() {
        setTooltip(
            juce::String::fromUTF8(
                "選択中のプリセットと倍音を適用した後の波形"));
    }

    void setWaveform(const SccWaveform& waveform) {
        waveform_ = waveform;
        has_waveform_ = true;
        repaint();
    }

    void clear() {
        waveform_ = {};
        has_waveform_ = false;
        repaint();
    }

    void paint(juce::Graphics& graphics) override {
        const auto bounds = getLocalBounds().toFloat().reduced(1.0F);
        graphics.setColour(juce::Colour(0xFF182028));
        graphics.fillRoundedRectangle(bounds, 5.0F);
        graphics.setColour(juce::Colour(0xFF435160));
        graphics.drawRoundedRectangle(bounds, 5.0F, 1.0F);

        const auto graph = bounds.reduced(5.0F, 4.0F);
        graphics.setColour(juce::Colour(0xFF586675));
        graphics.drawHorizontalLine(
            juce::roundToInt(graph.getCentreY()),
            graph.getX(),
            graph.getRight());

        if (!has_waveform_) {
            graphics.setColour(juce::Colour(0xFF8A97A4));
            graphics.setFont(UiFonts::body());
            graphics.drawFittedText(
                juce::String::fromUTF8("未選択"),
                getLocalBounds(),
                juce::Justification::centred,
                1);
            return;
        }

        juce::Path path;
        for (std::size_t index = 0; index < waveform_.size(); ++index) {
            const auto x = juce::jmap(
                static_cast<float>(index),
                0.0F,
                static_cast<float>(waveform_.size() - 1),
                graph.getX(),
                graph.getRight());
            const auto y = juce::jmap(
                static_cast<float>(waveform_[index]),
                -128.0F,
                127.0F,
                graph.getBottom(),
                graph.getY());
            if (index == 0) {
                path.startNewSubPath(x, y);
            } else {
                path.lineTo(x, y);
            }
        }
        graphics.setColour(juce::Colour(0xFF53E3A6));
        graphics.strokePath(
            path,
            juce::PathStrokeType(
                1.4F,
                juce::PathStrokeType::curved,
                juce::PathStrokeType::rounded));
    }

private:
    SccWaveform waveform_{};
    bool has_waveform_{};
};

class SccPresetMenuItem final : public juce::PopupMenu::CustomComponent {
public:
    SccPresetMenuItem(
        juce::String name,
        std::optional<SccWaveform> waveform = std::nullopt)
        : juce::PopupMenu::CustomComponent(true),
          name_(std::move(name)), waveform_(waveform) {}

    void getIdealSize(int& width, int& height) override {
        width = 292;
        height = 46;
    }

    void paint(juce::Graphics& graphics) override {
        if (isItemHighlighted()) {
            graphics.fillAll(juce::Colour(0xFF31414B));
        }
        auto area = getLocalBounds().reduced(9, 5);
        auto label = area.removeFromLeft(104);
        graphics.setColour(juce::Colour(0xFFE6EDF3));
        graphics.setFont(UiFonts::body(true));
        graphics.drawText(
            name_, label, juce::Justification::centredLeft, false);

        const auto graph = area.toFloat().reduced(4.0F, 2.0F);
        graphics.setColour(juce::Colour(0xFF172028));
        graphics.fillRoundedRectangle(graph, 4.0F);
        graphics.setColour(juce::Colour(0xFF53616D));
        graphics.drawHorizontalLine(
            juce::roundToInt(graph.getCentreY()),
            graph.getX(), graph.getRight());
        if (!waveform_) {
            graphics.setColour(juce::Colour(0xFF53E3A6));
            graphics.setFont(UiFonts::heading());
            graphics.drawText(
                juce::String::fromUTF8("？"),
                graph.toNearestInt(),
                juce::Justification::centred,
                false);
            return;
        }
        juce::Path path;
        for (std::size_t index = 0; index < waveform_->size(); ++index) {
            const float x = juce::jmap(
                static_cast<float>(index), 0.0F,
                static_cast<float>(waveform_->size() - 1),
                graph.getX(), graph.getRight());
            const float y = juce::jmap(
                static_cast<float>((*waveform_)[index]),
                -128.0F, 127.0F,
                graph.getBottom(), graph.getY());
            if (index == 0) {
                path.startNewSubPath(x, y);
            } else {
                path.lineTo(x, y);
            }
        }
        graphics.setColour(juce::Colour(0xFF53E3A6));
        graphics.strokePath(path, juce::PathStrokeType(1.5F));
    }

private:
    juce::String name_;
    std::optional<SccWaveform> waveform_;
};

// Keep native selection/cut/copy behaviour, but route waveform undo and shared
// numeric paste through the owning editor. Text changes are delivered synchronously
// so key boundaries cannot overtake TextEditor's queued change notifications.
class SccNumericTextEditor final : public juce::TextEditor {
public:
    std::function<void()> changed;
    std::function<void()> boundary;
    std::function<void(bool)> history;
    std::function<void(const juce::String&)> shared_paste;
    std::function<bool()> escape;

    void insertTextAtCaret(const juce::String& text) override {
        if (text.trimStart().startsWith("SCCWAV")) {
            if (boundary) boundary();
            if (shared_paste) shared_paste(text);
            return;
        }
        const bool batch = text.length() > 1;
        if (batch && boundary) boundary();
        juce::TextEditor::insertTextAtCaret(text);
        if (changed) changed();
        if (batch && boundary) boundary();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        const auto mods = key.getModifiers();
        if (key.getKeyCode() == juce::KeyPress::escapeKey && escape && escape()) return true;
        if (key.getKeyCode() == juce::KeyPress::tabKey) {
            if (boundary) boundary();
            return juce::TextEditor::keyPressed(key);
        }
        if (mods.isCommandDown() && (key.getKeyCode() == 'Z' || key.getKeyCode() == 'Y')) {
            if (boundary) boundary();
            if (history) history(key.getKeyCode() == 'Y' || mods.isShiftDown());
            return true;
        }
        const bool paste = (mods.isCommandDown() && key.getKeyCode() == 'V')
            || (mods.isShiftDown() && key.getKeyCode() == juce::KeyPress::insertKey);
        const auto c = key.getTextCharacter();
        if (paste || !getHighlightedRegion().isEmpty()
            || !((c >= '0' && c <= '9') || key == juce::KeyPress::backspaceKey
                || key == juce::KeyPress::deleteKey)) {
            if (boundary) boundary();
        }
        const auto handled = juce::TextEditor::keyPressed(key);
        if (changed) changed();
        if ((paste || c == ' ') && boundary) boundary();
        // Never let a text-entry key bubble into PC-keyboard performance.
        return handled || !mods.isCommandDown();
    }

    void mouseDown(const juce::MouseEvent& event) override {
        if (boundary) boundary();
        juce::TextEditor::mouseDown(event);
    }

    void focusLost(FocusChangeType cause) override {
        if (boundary) boundary();
        juce::TextEditor::focusLost(cause);
    }

    void addPopupMenuItems(juce::PopupMenu& menu, const juce::MouseEvent*) override {
        menu.addItem(1, "Cut", !getHighlightedRegion().isEmpty());
        menu.addItem(2, "Copy", !getHighlightedRegion().isEmpty());
        menu.addItem(3, "Paste");
        menu.addSeparator();
        menu.addItem(4, "Undo");
        menu.addItem(5, "Redo");
        menu.addItem(6, "Select All");
    }

    void performPopupMenuAction(int id) override {
        if (boundary) boundary();
        if (id == 1) { copyToClipboard(); cut(); }
        else if (id == 2) copyToClipboard();
        else if (id == 3) insertTextAtCaret(juce::SystemClipboard::getTextFromClipboard());
        else if (id == 4 || id == 5) { if (history) history(id == 5); }
        else if (id == 6) selectAll();
        if (changed) changed();
        if (boundary) boundary();
    }
};

class SccNumericHelp final : public juce::Component {
public:
    friend struct SatelliteEditorParityTestAccess;
    SccNumericHelp() {
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        text_.setMultiLine(true);
        text_.setReadOnly(true);
        text_.setWantsKeyboardFocus(false);
        text_.setMouseClickGrabsKeyboardFocus(false);
        text_.setScrollbarsShown(true);
        UiFonts::styleBodyField(text_);
        text_.setText(juce::String::fromUTF8(
            "SCC数値波形入力\n\n"
            "0 15          値を保持（矩形波）\n"
            "0-15          線形補間\n"
            "0>15          左緩・右急\n"
            "0<15          左急・右緩\n"
            "0><15         両端緩・中央急\n"
            "0<>15         両端急・中央緩\n\n"
            "0-15-0        三角波\n"
            "8<15>8<0>8    サイン波近似\n\n"
            "( )           時間幅をグループ化\n"
            "0 (15 0)      後半を2分割\n"
            "0 (15 (0-15)) 括弧の入れ子\n\n"
            "0>(15 0) と 0(>15 0) は同じ波形です。\n"
            "端数配分は自動です。CopyでSCCWAVを共有できます。\n"
            "Escまたは外側クリックで閉じます。"), false);
        addAndMakeVisible(text_);
        juce::Desktop::getInstance().addGlobalMouseListener(this);
    }
    ~SccNumericHelp() override {
        juce::Desktop::getInstance().removeGlobalMouseListener(this);
    }
    void paint(juce::Graphics& graphics) override {
        paintPageBackground(graphics, getLocalBounds());
        paintRoundedPanelFrame(graphics, getLocalBounds());
    }
    void resized() override { text_.setBounds(getLocalBounds().reduced(UiLayout::panelPad)); }
private:
    void mouseDown(const juce::MouseEvent& event) override {
        if (isVisible() && event.originalComponent != this && !isParentOf(event.originalComponent))
            setVisible(false);
    }
    juce::TextEditor text_;
};

class SccEditorViewport final : public juce::Viewport {
public:
    void focusOfChildComponentChanged(FocusChangeType) override {
        auto* content = getViewedComponent();
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        if (content == nullptr || focused == nullptr || !content->isParentOf(focused)) return;
        const auto bounds = content->getLocalArea(focused, focused->getLocalBounds());
        const auto view = getViewArea();
        const auto x = bounds.getX() < view.getX() ? bounds.getX()
            : juce::jmax(view.getX(), bounds.getRight() - view.getWidth());
        const auto y = bounds.getY() < view.getY() ? bounds.getY()
            : juce::jmax(view.getY(), bounds.getBottom() - view.getHeight());
        setViewPosition(x, y);
    }
};

class SccEditorCanvas final : public juce::Component {
public:
    std::function<void(juce::Graphics&)> draw;
    void paint(juce::Graphics& graphics) override { if (draw) draw(graphics); }
};

class SccEditorComponent final
    : public juce::Component,
      private juce::Timer {
public:
    friend struct SatelliteEditorParityTestAccess;
    explicit SccEditorComponent(
        EditorSession& session,
        EditorLink& link,
        EditorOpenCallback open_editor,
        SpectrogramOpenCallback open_spectrogram,
        SccToOpllCallback convert_scc_to_opll,
        TagManagementCallback manage_tags,
        bool envelope_context = false,
        LibrariesChangedCallback libraries_changed = {})
        : open_editor_(std::move(open_editor)),
          open_spectrogram_(std::move(open_spectrogram)),
          convert_scc_to_opll_(std::move(convert_scc_to_opll)),
          manage_tags_(std::move(manage_tags)),
          libraries_changed_(std::move(libraries_changed)),
          session_(session),
          link_(link),
          tooltip_window_(this, 450),
          performance_keyboard_(session_),
          envelope_context_(envelope_context) {
        setWantsKeyboardFocus(true);
        scc_wave_ = mgstc::engine::generateSccPreset(
            mgstc::engine::SccWavePreset::Sine,
            mgstc::engine::SccHarmonic::One);
        numeric_state_ = SccNumericWave::fromWaveform(scc_wave_);
        history_.push_back({scc_wave_, numeric_state_, juce::String(numeric_state_.text())});
        last_audition_note_ = loadLastAuditionNoteSetting();

        title_.setText(
            juce::String::fromUTF8(
                envelope_context_
                    ? "複合音色編集"
                    : "SCC音色エディタ"),
            juce::dontSendNotification);
        title_.setFont(UiFonts::title());
        addAndMakeVisible(title_);
        configureSettingsButton(
            settings_, [this] {
                performance_keyboard_.showSettingsDialog();
            });
        addAndMakeVisible(settings_);
        output_switch_.bind(session_);
        addAndMakeVisible(output_switch_);
        configureMasterVolumeSlider(
            master_volume_, session_, this);
        master_volume_revision_ =
            session_.snapshot().master_volume_revision;
        addAndMakeVisible(master_volume_);
        configureMasterVolumeLabel(master_volume_label_);
        addAndMakeVisible(master_volume_label_);
        configureImmediateAuditionButton(
            immediate_audition_,
            loadSccImmediateAuditionSetting(),
            [this] {
                saveSccImmediateAuditionSetting(
                    immediate_audition_.getToggleState());
                updateStatus(
                    immediate_audition_.getToggleState()
                        ? juce::String::fromUTF8(
                              "SCCの即時発音をONにしました")
                        : juce::String::fromUTF8(
                              "SCCの即時発音をOFFにしました"));
            });
        addAndMakeVisible(immediate_audition_);

        description_.setText(
            juce::String::fromUTF8(
                "32サンプルの波形を直接編集できます。"),
            juce::dontSendNotification);
        addAndMakeVisible(description_);

        configureIconButton(
            load_,
            EditorIcon::Open,
            juce::String::fromUTF8("ファイル読込"),
            [this] { loadDefinition(); });
        configureIconButton(
            save_,
            EditorIcon::Save,
            juce::String::fromUTF8("ファイル保存"),
            [this] { saveDefinition(); });
        configureIconButton(
            paste_,
            EditorIcon::Paste,
            juce::String::fromUTF8(
                "貼り付け（音声、画像背景、WAV、SCC定義）"),
            [this] { pasteClipboard(); });
        configureIconButton(
            copy_,
            EditorIcon::Copy,
            juce::String::fromUTF8("SCC定義をコピー"),
            [this] { copyDefinition(); });
        configureButton(
            import_wave_,
            juce::String::fromUTF8("WAV変換"),
            juce::String::fromUTF8("WAVファイルから変換"),
            [this] { importWaveFile(); });
        configureButton(
            import_audacity_,
            juce::String::fromUTF8("Audacityから変換"),
            juce::String::fromUTF8(
                "Audacityの選択範囲から変換します。"
                "事前にmod-script-pipeを有効にしてください。"
                "有効中は同じPC上の他のプログラムからも"
                "Audacityを操作できるため、信頼できる環境で"
                "使用してください"),
            [this] { importAudacitySelection(); });
        open_composite_.setButtonText(juce::String::fromUTF8("\xE8\xA4\x87\xE5\x90\x88\xE9\x9F\xB3\xE8\x89\xB2"));
        open_composite_.setTooltip(juce::String::fromUTF8(
            "\xE8\xA4\x87\xE5\x90\x88\xE9\x9F\xB3\xE8\x89\xB2\xE3\x82\xA8\xE3\x83\x87\xE3\x82\xA3\xE3\x82\xBF\xE3\x82\x92\xE5\x88\xA5\xE3\x82\xA6\xE3\x82\xA3\xE3\x83\xB3\xE3\x83\x89\xE3\x82\xA6\xE3\x81\xA7\xE9\x96\x8B\xE3\x81\x8D\xE3\x81\xBE\xE3\x81\x99"));
        open_composite_.onClick = [this] {
            if (open_editor_) open_editor_("main", std::nullopt);
        };
        addAndMakeVisible(open_composite_);
        configureButton(
            open_opll_,
            juce::String::fromUTF8("OPLL音色"),
            juce::String::fromUTF8(
                "OPLL音色エディタを別ウィンドウで開きます"),
            [this] { open_editor_("opll", std::nullopt); });
        configureButton(
            spectrogram_,
            juce::String::fromUTF8("\xE3\x82\xB0\xE3\x83\xA9\xE3\x83\x95"),
            juce::String::fromUTF8(
                "共通スペクトログラムウィンドウを開きます"),
            [this] {
                const auto caps = session_.snapshot().capabilities;
                if (!caps.spectrum_analyzer && !caps.spectrogram) {
                    return;
                }
                if (open_spectrogram_) {
                    open_spectrogram_();
                }
            });
        configureIconButton(
            convert_to_opll_, EditorIcon::Convert,
            juce::String::fromUTF8(
                "現在のSCC波形をOPLL音色として近似変換"),
            [this] { convertToOpll(); });

        rebuildPresetMenu();
        preset_.setTextWhenNothingSelected(
            juce::String::fromUTF8("プリセット未選択"));
        preset_.setTooltip(
            juce::String::fromUTF8("適用するプリセット波形"));
        preset_.onChange = [this] {
            if (isRandomPresetSelected()) {
                rollRandomPresetRecipe();
            } else {
                random_preset_recipe_.reset();
            }
            updatePresetModeControlState();
            refreshPresetPreview();
        };
        addAndMakeVisible(preset_);
        preset_preview_.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(preset_preview_);
        configureButton(
            random_reroll_,
            juce::String::fromUTF8("再抽選"),
            juce::String::fromUTF8(
                "Randomのプリセット、倍音、反転、マージ条件、適用範囲を再抽選します"),
            [this] {
                rollRandomPresetRecipe();
                refreshPresetPreview();
            });
        random_reroll_.setVisible(false);

        harmonic_.setSliderStyle(juce::Slider::LinearHorizontal);
        harmonic_.setRange(0.0, 4.0, 1.0);
        harmonic_.setTextBoxStyle(
            juce::Slider::TextBoxRight, false, 54, 24);
        harmonic_.textFromValueFunction = [](double value) {
            constexpr std::array<const char*, 5> labels{
                "1x", "1.5x", "2x", "3x", "4x"};
            return juce::String(
                labels[static_cast<std::size_t>(
                    juce::jlimit(0, 4, juce::roundToInt(value)))]);
        };
        harmonic_.valueFromTextFunction =
            [](const juce::String& text) {
                if (text.startsWith("1.5")) {
                    return 1.0;
                }
                if (text.startsWith("2")) {
                    return 2.0;
                }
                if (text.startsWith("3")) {
                    return 3.0;
                }
                if (text.startsWith("4")) {
                    return 4.0;
                }
                return 0.0;
            };
        harmonic_.setValue(0.0, juce::dontSendNotification);
        harmonic_.setTooltip(
            juce::String::fromUTF8(
                "プリセットの倍音。1.5xは1xと2xの"
                "位相を揃えた50%ブレンドです"));
        harmonic_.onValueChange = [this] {
            rebuildPresetMenu();
            refreshPresetPreview();
        };
        addAndMakeVisible(harmonic_);

        apply_range_.addItem(
            juce::String::fromUTF8("全体"), 1);
        apply_range_.addItem(
            juce::String::fromUTF8("左半分"), 2);
        apply_range_.addItem(
            juce::String::fromUTF8("右半分"), 3);
        apply_range_.setSelectedId(1, juce::dontSendNotification);
        apply_range_.setTooltip(
            juce::String::fromUTF8("プリセットの適用範囲"));
        apply_range_.onChange = [this] { refreshPresetPreview(); };
        addAndMakeVisible(apply_range_);

        merge_enabled_.setButtonText(
            juce::String::fromUTF8("現在波形とマージ"));
        merge_enabled_.setTooltip(
            juce::String::fromUTF8(
                "プリセットで置換せず、現在波形へ混ぜます"));
        merge_enabled_.setLookAndFeel(&switch_look_and_feel_);
        merge_enabled_.onClick = [this] {
            updateMergeControlState();
            refreshPresetPreview();
        };
        addAndMakeVisible(merge_enabled_);

        merge_amount_.setSliderStyle(juce::Slider::LinearHorizontal);
        merge_amount_.setRange(0.0, 100.0, 1.0);
        merge_amount_.setValue(50.0, juce::dontSendNotification);
        merge_amount_.setTextBoxStyle(
            juce::Slider::TextBoxRight, false, 54, 24);
        merge_amount_.setTextValueSuffix("%");
        merge_amount_.setTooltip(
            juce::String::fromUTF8("プリセットを混ぜる量"));
        merge_amount_.onValueChange =
            [this] { refreshPresetPreview(); };
        addAndMakeVisible(merge_amount_);

        auto_phase_.setButtonText(
            juce::String::fromUTF8("位相自動"));
        polarity_.setButtonText(
            juce::String::fromUTF8("極性反転可"));
        preserve_volume_.setButtonText(
            juce::String::fromUTF8("音量維持"));
        auto_phase_.setToggleState(true, juce::dontSendNotification);
        polarity_.setToggleState(true, juce::dontSendNotification);
        preserve_volume_.setToggleState(
            true, juce::dontSendNotification);
        for (auto* option :
             {&auto_phase_, &polarity_, &preserve_volume_}) {
            option->setLookAndFeel(&switch_look_and_feel_);
            option->onClick = [this] { refreshPresetPreview(); };
            addAndMakeVisible(*option);
        }
        updateMergeControlState();

        preset_flip_h_.setButtonText(
            juce::String::fromUTF8("左右反転"));
        preset_flip_h_.setTooltip(
            juce::String::fromUTF8(
                "プリセット候補を左右反転（サンプル順の反転）します"));
        preset_flip_h_.setLookAndFeel(&switch_look_and_feel_);
        preset_flip_h_.onClick = [this] { refreshPresetPreview(); };
        addAndMakeVisible(preset_flip_h_);
        preset_flip_v_.setButtonText(
            juce::String::fromUTF8("上下反転"));
        preset_flip_v_.setTooltip(
            juce::String::fromUTF8(
                "プリセット候補を上下反転（極性反転）します。"
                "Saw の向き切替にも使えます"));
        preset_flip_v_.setLookAndFeel(&switch_look_and_feel_);
        preset_flip_v_.onClick = [this] { refreshPresetPreview(); };
        addAndMakeVisible(preset_flip_v_);

        configureButton(
            apply_preset_,
            juce::String::fromUTF8("適用"),
            juce::String::fromUTF8(
                "選択したプリセットを波形へ適用します"),
            [this] { applyPreset(); });
        configureButton(
            cancel_preview_,
            juce::String::fromUTF8("取消"),
            juce::String::fromUTF8(
                "プレビュー候補を破棄し、確定波形へ戻します"),
            [this] { cancelPreview(); });
        cancel_preview_.setEnabled(false);

        configureIconButton(
            undo_,
            EditorIcon::Undo,
            "Undo (Ctrl+Z)",
            [this] { undo(); });
        configureIconButton(
            redo_,
            EditorIcon::Redo,
            "Redo (Ctrl+Y)",
            [this] { redo(); });
        configureButton(
            ab_audition_,
            "A/B",
            juce::String::fromUTF8(
                "候補があるとき、確定波形(A)と候補(B)を交互に試聴します"),
            [this] { auditionAbCompare(); });
        ab_audition_.setEnabled(false);
        configureIconButton(
            average_,
            EditorIcon::Average,
            juce::String::fromUTF8("平均化"),
            [this] {
                commitWave(
                    mgstc::engine::averageSccWaveform(scc_wave_));
            });
        configureIconButton(
            normalize_,
            EditorIcon::Normalize,
            juce::String::fromUTF8("正規化"),
            [this] {
                commitWave(
                    mgstc::engine::normalizeSccWaveform(scc_wave_));
            });
        configureIconButton(
            invert_,
            EditorIcon::Invert,
            juce::String::fromUTF8("反転"),
            [this] {
                commitWave(
                    mgstc::engine::invertSccWaveform(scc_wave_));
            });
        configureIconButton(
            shift_up_,
            EditorIcon::Up,
            juce::String::fromUTF8("波形全体を上へ移動"),
            [this] {
                commitWave(
                    mgstc::engine::shiftSccWaveformVertically(
                        scc_wave_, 1));
            });
        configureIconButton(
            rotate_left_,
            EditorIcon::Left,
            juce::String::fromUTF8("位相-1"),
            [this] {
                commitWave(
                    mgstc::engine::rotateSccWaveform(scc_wave_, -1));
            });
        configureIconButton(
            rotate_right_,
            EditorIcon::Right,
            juce::String::fromUTF8("位相+1"),
            [this] {
                commitWave(
                    mgstc::engine::rotateSccWaveform(scc_wave_, 1));
            });
        configureIconButton(
            shift_down_,
            EditorIcon::Down,
            juce::String::fromUTF8("波形全体を下へ移動"),
            [this] {
                commitWave(
                    mgstc::engine::shiftSccWaveformVertically(
                        scc_wave_, -1));
            });

        vertical_scale_.setSliderStyle(
            juce::Slider::LinearVertical);
        vertical_scale_.setRange(0.0, 200.0, 1.0);
        vertical_scale_.setValue(
            100.0, juce::dontSendNotification);
        vertical_scale_.setTextBoxStyle(
            juce::Slider::NoTextBox, false, 0, 0);
        vertical_scale_.setTooltip(
            juce::String::fromUTF8(
                "波形の縦倍率。バーを離した時点で適用します"));
        vertical_scale_.onDragStart = [this] {
            if (preview_active_) {
                dismissPreviewState(false);
            }
            scale_source_ = scc_wave_;
            scale_previewing_ = true;
        };
        vertical_scale_.onValueChange = [this] {
            scale_reset_.setText(
                juce::String(
                    juce::roundToInt(vertical_scale_.getValue()))
                + "%", juce::dontSendNotification);
            if (!scale_previewing_
                && !vertical_scale_.isMouseButtonDown()) {
                return;
            }
            const auto scaled =
                mgstc::engine::scaleSccWaveformVertically(
                    scale_source_,
                    juce::roundToInt(vertical_scale_.getValue()));
            graph_.setPreview(scc_wave_, scaled);
            if (immediate_audition_.getToggleState()
                && engine_ready_) {
                static_cast<void>(auditionAfterEdit(&scaled));
            }
        };
        vertical_scale_.onDragEnd = [this] {
            scale_previewing_ = false;
            const auto percent =
                juce::roundToInt(vertical_scale_.getValue());
            commitWave(
                mgstc::engine::scaleSccWaveformVertically(
                    scale_source_, percent));
            vertical_scale_.setValue(
                100.0, juce::dontSendNotification);
            scale_reset_.setText("100%", juce::dontSendNotification);
        };
        addAndMakeVisible(vertical_scale_);

        scale_reset_.setText("100%", juce::dontSendNotification);
        scale_reset_.setJustificationType(juce::Justification::centred);
        scale_reset_.setInterceptsMouseClicks(false, false);
        scale_reset_.setFont(UiFonts::body());
        addAndMakeVisible(scale_reset_);

        graph_.setWaveform(scc_wave_);
        graph_.setCommitCallback(
            [this](
                const SccWaveform& before,
                const SccWaveform& after) {
                if (before != after) {
                    commitWave(after);
                }
            });
        graph_.setLiveEditCallback(
            [this](const SccWaveform& waveform) {
                if (!immediate_audition_.getToggleState()
                    || !engine_ready_) {
                    return;
                }
                // 鍵盤押し中に hardReset 付き1秒試聴へ入ると、押し中ノートが
                // 消えてPCキーの立ち上がり判定とも食い違う。波形だけ差し替え、
                // 押し中ノートを同じキーのまま張り直す。
                if (performance_keyboard_.hasActiveNote()) {
                    if (!configureEngine(false, &waveform)) {
                        return;
                    }
                    const juce::ScopedValueSetter<bool> keep(
                        keep_temporary_program_on_note_on_, true);
                    performance_keyboard_.retriggerHeldNotes();
                    return;
                }
                static_cast<void>(auditionOneSecond(&waveform));
            });
        graph_.setValueCommitCallback(
            [this](const SccWaveform& waveform) {
                commitWave(waveform);
            });
        graph_.setPreviewClearedCallback([this] {
            dismissPreviewState(false);
        });
        addAndMakeVisible(graph_);

        for (const auto resolution : kSccNumericResolutions)
            numeric_resolution_.addItem(juce::String(resolution), resolution);
        numeric_resolution_.setSelectedId(256, juce::dontSendNotification);
        numeric_resolution_.setTooltip(juce::String::fromUTF8("数値波形の縦分解能（変更時は数値を変換します）"));
        numeric_resolution_.onChange = [this] { changeNumericResolution(); };
        addAndMakeVisible(numeric_resolution_);
        numeric_input_.setMultiLine(false);
        numeric_input_.setScrollbarsShown(false);
        UiFonts::styleBodyField(numeric_input_);
        numeric_input_.setTooltip(juce::String::fromUTF8("整数1～32個、補間 - > < >< <> と括弧を入力できます。SCCWAVヘッダにも対応"));
        numeric_input_.boundary = [this] { finishNumericEdit(); };
        numeric_input_.changed = [this] { numericTextChanged(); };
        numeric_input_.onTextChange = [this] { numericTextChanged(); };
        numeric_input_.history = [this](bool forward) { if (forward) redo(); else undo(); };
        numeric_input_.shared_paste = [this](const juce::String& text) { pasteNumericText(text); };
        numeric_input_.escape = [this] { return closeNumericHelp(); };
        configureButton(numeric_help_button_, "?", juce::String::fromUTF8("SCC数値波形式のヘルプ"),
            [this] { showNumericHelp(); });
        numeric_help_button_.setMouseClickGrabsKeyboardFocus(false);
        numeric_input_.onReturnKey = [this] { finishNumericEdit(); };
        addAndMakeVisible(numeric_input_);
        const auto configure_numeric_icon = [this](
            juce::DrawableButton& button,
            EditorIcon icon,
            const juce::String& tooltip,
            std::function<void()> action) {
            const auto normal = makeEditorIcon(icon, juce::Colour(0xFFE6EDF3));
            const auto over = makeEditorIcon(icon, juce::Colour(0xFF53E3A6));
            const auto down = makeEditorIcon(icon, juce::Colour(0xFF2AD6C9));
            const auto disabled = makeEditorIcon(icon, juce::Colour(0xFF68737E));
            button.setImages(normal.get(), over.get(), down.get(), disabled.get());
            button.setTooltip(tooltip);
            button.setTitle(tooltip);
            button.setDescription(tooltip);
            button.onClick = std::move(action);
            waveform_content_.addAndMakeVisible(button);
        };
        configure_numeric_icon(numeric_copy_, EditorIcon::Copy,
            juce::String::fromUTF8("分解能付き数値波形をコピー"), [this] {
                const auto parsed = parseSccNumericWave(numeric_input_.getText().toStdString(), numeric_resolution_.getSelectedId(), true);
                if (parsed.value) juce::SystemClipboard::copyTextToClipboard(juce::String(parsed.value->sharedText()));
            });
        configure_numeric_icon(numeric_paste_, EditorIcon::Paste,
            juce::String::fromUTF8("数値波形式またはSCCWAVを貼り付け"),
            [this] { pasteNumericText(juce::SystemClipboard::getTextFromClipboard()); });
        numeric_resolution_.setExplicitFocusOrder(350);
        numeric_input_.setExplicitFocusOrder(351);
        numeric_help_button_.setExplicitFocusOrder(352);
        numeric_copy_.setExplicitFocusOrder(353);
        numeric_paste_.setExplicitFocusOrder(354);
        syncNumericControls();
        waveform_content_.addAndMakeVisible(graph_);
        waveform_content_.addAndMakeVisible(numeric_resolution_);
        waveform_content_.addAndMakeVisible(numeric_input_);
        waveform_content_.addAndMakeVisible(numeric_help_button_);
        waveform_content_.addAndMakeVisible(numeric_copy_);
        waveform_content_.addAndMakeVisible(numeric_paste_);
        numeric_copy_.toFront(false);
        numeric_paste_.toFront(false);
        waveform_viewport_.setViewedComponent(&waveform_content_, false);
        waveform_viewport_.setScrollBarsShown(true, false);
        waveform_viewport_.setExplicitFocusOrder(300);
        addAndMakeVisible(waveform_viewport_);

        background_load_.setButtonText(
            juce::String::fromUTF8("背景読込"));
        background_load_.setTooltip(
            juce::String::fromUTF8(
                "波形トレース用の背景画像を読み込みます。"
                "音色値は変更しません"));
        background_load_.onClick = [this] { chooseBackgroundImage(); };
        addAndMakeVisible(background_load_);
        background_clear_.setButtonText(
            juce::String::fromUTF8("背景消去"));
        background_clear_.setTooltip(
            juce::String::fromUTF8(
                "背景画像の参照をクリアします"));
        background_clear_.onClick = [this] {
            background_path_.clear();
            background_image_ = {};
            applyBackgroundToGraph();
            updateBackgroundControlState();
            saveBackgroundSettings();
            updateStatus(
                juce::String::fromUTF8("背景画像をクリアしました"));
        };
        addAndMakeVisible(background_clear_);
        background_visible_.setButtonText(
            juce::String::fromUTF8("背景表示"));
        background_visible_.setLookAndFeel(&switch_look_and_feel_);
        background_visible_.setToggleState(
            true, juce::dontSendNotification);
        background_visible_.onClick = [this] {
            applyBackgroundToGraph();
            saveBackgroundSettings();
        };
        addAndMakeVisible(background_visible_);
        const auto configure_bg_slider = [this](
            juce::Slider& slider,
            double minimum,
            double maximum,
            double initial,
            const juce::String& tip) {
            slider.setRange(minimum, maximum, 1.0);
            slider.setValue(initial, juce::dontSendNotification);
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle(
                juce::Slider::TextBoxRight,
                false,
                UiScale::sx(56),
                UiScale::sx(22));
            slider.setTooltip(tip);
            slider.onValueChange = [this] {
                applyBackgroundToGraph();
            };
            slider.onDragEnd = [this] {
                saveBackgroundSettings();
            };
            addAndMakeVisible(slider);
        };
        configure_bg_slider(
            background_opacity_,
            0.0,
            100.0,
            35.0,
            juce::String::fromUTF8("背景の不透明度 %"));
        configure_bg_slider(
            background_x_,
            -512.0,
            512.0,
            0.0,
            juce::String::fromUTF8("背景のX位置（px）"));
        configure_bg_slider(
            background_y_,
            -512.0,
            512.0,
            0.0,
            juce::String::fromUTF8("背景のY位置（px）"));
        configure_bg_slider(
            background_width_,
            8.0,
            2048.0,
            320.0,
            juce::String::fromUTF8("背景の表示幅（px）"));
        configure_bg_slider(
            background_height_,
            8.0,
            2048.0,
            160.0,
            juce::String::fromUTF8("背景の表示高さ（px）"));
        background_opacity_label_.setText(
            "Op%", juce::dontSendNotification);
        background_x_label_.setText("X", juce::dontSendNotification);
        background_y_label_.setText("Y", juce::dontSendNotification);
        background_w_label_.setText("W", juce::dontSendNotification);
        background_h_label_.setText("H", juce::dontSendNotification);
        for (auto* label :
             {&background_opacity_label_,
              &background_x_label_,
              &background_y_label_,
              &background_w_label_,
              &background_h_label_}) {
            label->setFont(UiFonts::body());
            label->setJustificationType(
                juce::Justification::centredRight);
            addAndMakeVisible(*label);
        }

        library_title_.setText(
            juce::String::fromUTF8("音色ライブラリ"),
            juce::dontSendNotification);
        library_title_.setFont(UiFonts::heading());
        addAndMakeVisible(library_title_);

        library_list_.setTextWhenNothingSelected(
            juce::String::fromUTF8("保存済み音色を選択"));
        library_list_.setTooltip(
            juce::String::fromUTF8("SCC音色ライブラリ"));
        library_list_.onChange = [this] {
            selectLibraryEntryFromList();
        };
        addAndMakeVisible(library_list_);

        library_filter_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("名前・タグ・メモを検索"),
            juce::Colour(0xFF7F8993));
        library_filter_.setTooltip(
            juce::String::fromUTF8("SCC音色ライブラリを絞り込みます"));
        library_filter_.onTextChange = [this] {
            refreshLibraryList();
        };
        UiFonts::styleBodyField(numeric_input_);
        UiFonts::styleBodyField(library_filter_);
        addAndMakeVisible(library_filter_);
        library_tag_filter_.setButtonText(
            juce::String::fromUTF8("タグで絞り込み"));
        library_tag_filter_.setTooltip(
            juce::String::fromUTF8(
                "保存済み音色で使われているタグを複数選択します"));
        library_tag_filter_.onClick = [this] {
            showLibraryTagFilter();
        };
        addAndMakeVisible(library_tag_filter_);
        tag_manage_.setButtonText(
            juce::String::fromUTF8("ライブラリ管理"));
        tag_manage_.setTooltip(
            juce::String::fromUTF8(
                "音色ライブラリの一覧・複製・削除・タグ管理を行います"));
        tag_manage_.onClick = [this] {
            if (!session_.snapshot().capabilities.tone_library) {
                return;
            }
            if (manage_tags_) {
                manage_tags_(this);
            }
        };
        addAndMakeVisible(tag_manage_);
        favorite_only_.setButtonText(
            juce::String::fromUTF8("★のみ"));
        favorite_only_.setLookAndFeel(&switch_look_and_feel_);
        favorite_only_.onClick = [this] { refreshLibraryList(); };
        addAndMakeVisible(favorite_only_);
        library_ab_.setButtonText("A/B");
        library_ab_.setTooltip(
            juce::String::fromUTF8(
                "編集中(A)と選択した保存音色(B)を交互に試聴します"));
        library_ab_.setEnabled(false);
        library_ab_.onClick = [this] { auditionLibraryAb(); };
        addAndMakeVisible(library_ab_);
        library_sort_.addItem(
            juce::String::fromUTF8("★優先"), 1);
        library_sort_.addItem(
            juce::String::fromUTF8("最近使った順"), 2);
        library_sort_.addItem(
            juce::String::fromUTF8("更新日時順"), 3);
        library_sort_.addItem(
            juce::String::fromUTF8("名前順"), 4);
        library_sort_.setSelectedId(1, juce::dontSendNotification);
        library_sort_.onChange = [this] { refreshLibraryList(); };
        addAndMakeVisible(library_sort_);
        configureEditorSetFilter(library_set_filter_, [this] {
            refreshLibraryList();
        });
        addAndMakeVisible(library_set_filter_);

        name_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("音色名"),
            juce::Colour(0xFF7F8993));
        name_.onTextChange = [this] { updateDefinitionPreview(); };
        tags_.setButtonText(juce::String::fromUTF8("タグを選択"));
        tags_.setTooltip(
            juce::String::fromUTF8(
                "標準タグを複数選択、または独自タグを追加します"));
        tags_.onClick = [this] { showTagEditor(); };
        memo_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("メモ"),
            juce::Colour(0xFF7F8993));
        memo_.setMultiLine(true);
        memo_.setReturnKeyStartsNewLine(true);
        UiFonts::styleBodyField(name_);
        addAndMakeVisible(name_);
        addAndMakeVisible(tags_);
        UiFonts::styleBodyField(memo_);
        addAndMakeVisible(memo_);

        favorite_.setButtonText(
            juce::String::fromUTF8("★お気に入り"));
        favorite_.setLookAndFeel(&switch_look_and_feel_);
        addAndMakeVisible(favorite_);
        configureButton(
            library_new_,
            juce::String::fromUTF8("新規"),
            juce::String::fromUTF8("新しいSCC音色を作成します"),
            [this] { newLibraryEntry(); });
        configureButton(
            library_load_,
            juce::String::fromUTF8("読込"),
            juce::String::fromUTF8("選択音色を編集値へ読み込みます"),
            [this] { loadSelectedLibraryEntry(); });
        configureButton(
            library_save_,
            juce::String::fromUTF8("保存"),
            juce::String::fromUTF8("選択音色を更新します"),
            [this] { saveLibraryEntry(false); });
        configureButton(
            library_save_as_,
            juce::String::fromUTF8("別名保存"),
            juce::String::fromUTF8("新しい音色として保存します"),
            [this] { saveLibraryEntry(true); });
        configureButton(
            library_rename_,
            juce::String::fromUTF8("名前変更"),
            juce::String::fromUTF8(
                "名前欄の内容へ選択音色の名前だけを変更します"),
            [this] { renameSelectedLibraryEntry(); });
        configureButton(
            library_delete_,
            juce::String::fromUTF8("削除"),
            juce::String::fromUTF8("選択音色を削除します"),
            [this] { deleteSelectedLibraryEntry(); });
        configureButton(
            library_import_,
            juce::String::fromUTF8("取込"),
            juce::String::fromUTF8("外部.mgstcライブラリを取り込みます"),
            [this] { importLibraryFile(); });
        configureButton(
            library_export_,
            juce::String::fromUTF8("書出"),
            juce::String::fromUTF8("選択音色を.mgstcへ書き出します"),
            [this] { exportSelectedLibraryEntry(); });

        mgsc_title_.setText(
            juce::String::fromUTF8("MGSC @s 定義プレビュー"),
            juce::dontSendNotification);
        mgsc_title_.setFont(UiFonts::heading());
        addAndMakeVisible(mgsc_title_);
        output_number_label_.setText(
            juce::String::fromUTF8("一時出力番号"),
            juce::dontSendNotification);
        addAndMakeVisible(output_number_label_);
        UiFonts::styleBodyField(output_number_);
        output_number_.setInputRestrictions(2, "0123456789");
        output_number_.setText("0", false);
        output_number_.setTooltip(
            juce::String::fromUTF8(
                "SCCのMGSC出力番号 0～31。"
                "ライブラリには保存されません"));
        output_number_.onTextChange =
            [this] { updateDefinitionPreview(); };
        addAndMakeVisible(output_number_);
        mgsc_preview_.setMultiLine(true);
        mgsc_preview_.setReadOnly(true);
        mgsc_preview_.setWantsKeyboardFocus(false);
        mgsc_preview_.setScrollbarsShown(true);
        mgsc_preview_.setFont(UiFonts::mono());
        mgsc_preview_.setTooltip(
            juce::String::fromUTF8(
                "確定済み波形から生成したMGSC定義"));
        addAndMakeVisible(mgsc_preview_);

        status_.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(status_);
        performance_keyboard_.setCallbacks(
            [this](std::uint8_t note) {
                startPerformanceNote(note);
            },
            [this](std::uint8_t note) {
                stopPerformanceNote(note);
            });
        performance_keyboard_.setModeCallback(
            [this](bool polyphonic) {
                voice_allocator_.setPolyphonic(polyphonic);
            });
        if (envelope_context_) performance_keyboard_.setCompositeScopeCallback([this](bool whole) {
            const auto preview = owned_preview_snapshot_;
            silenceAllVoices();
            if (link_.owned_audition.set_whole_composite) link_.owned_audition.set_whole_composite(whole);
            if (usesCompositeAudition()) {
                if (preview && link_.owned_audition.preview)
                    static_cast<void>(link_.owned_audition.preview(*preview, {}, false));
                else static_cast<void>(configureEngine(false));
            }
        });
        performance_keyboard_.setSuppressPcInputCallback(
            [this] { return textEntryHasFocusWithin(*this); });
        addAndMakeVisible(performance_keyboard_);
        updateHistoryButtons();

        loadLibrary();
        setEditorBaseline();
        updateDefinitionPreview();
        loadBackgroundSettings();
        updateBackgroundControlState();
        clearPresetSelectionState();
        // Tab: Library (100+) → editor/toolbar (200+) → wave (300+) → keyboard (400+).
        // Contiguous ranges so Y/X layout cannot interleave library with left column.
        assignExplicitFocusOrders(
            {
                &library_filter_,
                &library_set_filter_,
                &library_tag_filter_,
                &tag_manage_,
                &favorite_only_,
                &library_ab_,
                &library_sort_,
                &library_list_,
                &library_load_,
                &library_delete_,
                &name_,
                &library_rename_,
                &tags_,
                &memo_,
                &favorite_,
                &library_save_,
                &library_save_as_,
                &library_new_,
                &library_import_,
                &library_export_,
                &output_number_,
            },
            100);
        assignExplicitFocusOrders(
            {
                &spectrogram_,
                &open_composite_,
                &open_opll_,
                &immediate_audition_,
                &master_volume_,
                &settings_,
                &load_,
                &save_,
                &paste_,
                &copy_,
                &undo_,
                &redo_,
                &import_wave_,
                &import_audacity_,
                &convert_to_opll_,
                &preset_,
                &random_reroll_,
                &harmonic_,
                &apply_range_,
                &apply_preset_,
                &cancel_preview_,
                &ab_audition_,
                &merge_enabled_,
                &merge_amount_,
                &auto_phase_,
                &polarity_,
                &preserve_volume_,
                &preset_flip_h_,
                &preset_flip_v_,
            },
            200);
        assignExplicitFocusOrders(
            {
                &graph_,
                &average_,
                &normalize_,
                &invert_,
                &shift_up_,
                &rotate_left_,
                &rotate_right_,
                &shift_down_,
                &vertical_scale_,
                &scale_reset_,
                &background_load_,
                &background_clear_,
                &background_visible_,
                &background_opacity_,
                &background_x_,
                &background_y_,
                &background_width_,
                &background_height_,
            },
            300);
        assignExplicitFocusOrders(
            {
                &performance_keyboard_,
            },
            400);
        editor_canvas_.draw = [this](juce::Graphics& graphics) {
            paintPageBackground(graphics, editor_canvas_.getLocalBounds());
            paintRoundedPanelFrame(graphics, editor_panel_bounds_);
            paintRoundedPanelFrame(graphics, library_panel_bounds_);
        };
        while (getNumChildComponents() > 0)
            editor_canvas_.addChildComponent(getChildComponent(0));
        for (auto* component : std::initializer_list<juce::Component*>{
                 &title_, &description_, &open_composite_, &open_opll_,
                 &spectrogram_, &output_switch_, &immediate_audition_,
                 &master_volume_, &master_volume_label_, &settings_}) {
            addChildComponent(component);
        }
        editor_viewport_.setViewedComponent(&editor_canvas_, false);
        editor_viewport_.setScrollBarsShown(true, true);
        addAndMakeVisible(editor_viewport_);
        setSize(UiLayout::editorWindowW, UiLayout::editorWindowH);
        {
            juce::Component::SafePointer<SccEditorComponent> safe(this);
            ui_scale_listener_ = UiScale::addGlobalListener([safe] {
                if (safe != nullptr) {
                    safe->onGlobalUiScaleChanged();
                }
            });
        }
        engine_ready_ = session_.snapshot().audio_running;
        applyHostCapabilities();
        resized();
        startTimerHz(60);
        updateStatus(
            engine_ready_
                ? juce::String::fromUTF8("準備完了")
                : juce::String::fromUTF8(
                    "音声出力を開始できませんでした"));
        static_cast<void>(consumePendingSccConversion());
    }

    void prepareVisualInspection() {
        preset_.setSelectedId(1, juce::dontSendNotification);
        refreshPresetPreview(false);
        updateStatus(
            juce::String::fromUTF8(
                "確定（緑）と候補（橙破線）を重ね表示"));
    }

    [[nodiscard]] SnapshotResult captureSettingsTab(
        int initial_tab,
        const juce::File& output_file) {
        return performance_keyboard_.captureSettingsTab(
            initial_tab, output_file);
    }

    void refreshExternalState() {
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        loadLibrary();
        if (selected_library_id_ && library_.find(*selected_library_id_) == nullptr) {
            selected_library_id_.reset();
        }
        updateTagButtons();
        // pending取込が試聴を始めた直後に configureEngine(false) すると
        // hardResetで音が消えるため、取込成功時は再構成しない。
        if (consumePendingSccConversion() || !engine_ready_) {
            return;
        }
        if (!needsSharedEngineReconfigure()) {
            return;
        }
        static_cast<void>(configureEngine(false));
    }

    [[nodiscard]] bool needsSharedEngineReconfigure() const {
        if (engine_holds_temporary_program_) {
            return true;
        }
        if (!session_.snapshot().shared_program_active) {
            return true;
        }
        if (scc_wave_ != session_.snapshot().shared_scc_waveform) {
            return true;
        }
        return applied_shared_scc_revision_
                != session_.snapshot().shared_scc_revision
            || applied_shared_opll_revision_
                != session_.snapshot().shared_opll_revision;
    }

    void applyTagRewrite(
        std::string_view source,
        std::string_view replacement) {
        if (editor_baseline_valid_) {
            static_cast<void>(mgstc::engine::rewriteTimbreTag(
                editor_baseline_.tags, source, replacement));
        }
        const bool editing_changed =
            mgstc::engine::rewriteTimbreTag(
                selected_tags_, source, replacement);
        static_cast<void>(mgstc::engine::rewriteTimbreTag(
            selected_filter_tags_, source, replacement));
        if (library_preview_) {
            static_cast<void>(mgstc::engine::rewriteTimbreTag(
                library_preview_->tags, source, replacement));
        }
        loadLibrary();
        updateTagButtons();
        refreshLibraryList();
        if (editing_changed && hasUnsavedChanges()) {
            updateStatus(
                juce::String::fromUTF8(
                    "独自タグの変更を編集中のSCC音色へ反映しました"
                    "（未保存）"));
        }
    }

    [[nodiscard]] bool tryLoadOwnedSnapshot(std::uint64_t id) {
        const auto& target = link_.owned_target;
        if (!target
            || target->library_id != id
            || target->source != mgstc::engine::TimbreSource::Scc) {
            return false;
        }
        owned_preview_snapshot_.reset();
        owned_edit_snapshot_ = *target;
        if (envelope_context_) performance_keyboard_.setWholeComposite(true, false);
        selected_library_id_.reset();
        SccWaveform waveform{};
        std::transform(
            target->scc_waveform.begin(),
            target->scc_waveform.end(),
            waveform.begin(),
            [](std::uint8_t value) {
                return static_cast<std::int8_t>(value);
            });
        name_.setText(
            juce::String::fromUTF8(target->name.c_str()),
            juce::dontSendNotification);
        commitWave(waveform);
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "複合音色のオリジナルコピーを編集中"));
        syncOwnedLibraryActions();
        return true;
    }

    void publishOwnedSnapshot() {
        if (link_.owned_audition.set_whole_composite)
            link_.owned_audition.set_whole_composite(performance_keyboard_.wholeComposite());
        if (!owned_edit_snapshot_) {
            return;
        }
        auto snapshot = *owned_edit_snapshot_;
        std::transform(
            scc_wave_.begin(),
            scc_wave_.end(),
            snapshot.scc_waveform.begin(),
            [](std::int8_t value) {
                return static_cast<std::uint8_t>(value);
            });
        const auto owned_name = utf8Text(name_.getText().trim());
        if (!owned_name.empty()) {
            snapshot.name = owned_name;
        }
        if (owned_preview_snapshot_) {
            owned_preview_snapshot_.reset();
            link_.owned_audition.stop_preview();
        }
        // A reused editor may publish during activation before the next
        // tone loads. Keep its snapshot separate from the pending target.
        owned_edit_snapshot_ = snapshot;
        link_.publishOwned(std::move(snapshot));
    }

    void syncOwnedLibraryActions() {
        const bool owned = owned_edit_snapshot_.has_value();
        library_new_.setEnabled(!owned);
        library_save_as_.setEnabled(!owned);
        library_delete_.setEnabled(!owned);
        library_save_.setTooltip(juce::String::fromUTF8(
            owned
                ? "この複合音色のオリジナルへ保存します。"
                  "単音色ライブラリには書きません"
                : "選択音色を更新します"));
    }

    void requestLibraryEntry(std::uint64_t id) {
        if (tryLoadOwnedSnapshot(id)) {
            return;
        }
        {
            ScopedLibraryIpcLock lock(library_lock_);
            if (!lock.isLocked() || !reloadLibraryFromDisk()
                || !library_.find(id)) {
                showError(
                    juce::String::fromUTF8("音色ライブラリ"),
                    juce::String::fromUTF8(
                        "割当音色を読み込めませんでした"));
                return;
            }
        }
        owned_edit_snapshot_.reset();
        syncOwnedLibraryActions();
        selected_library_id_ = id;
        refreshLibraryList();
        loadSelectedLibraryEntry();
    }

    void auditionLibraryPreview(std::uint64_t id) {
        MGSTC_UI_ACTIVITY("library: scc audition preview");
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            return;
        }
        const auto* entry = library_.find(id);
        if (entry == nullptr
            || entry->category != mgstc::engine::TimbreCategory::Scc) {
            return;
        }
        last_audition_note_ = loadLastAuditionNoteSetting();
        SccWaveform preview{};
        std::transform(
            entry->scc_waveform.begin(),
            entry->scc_waveform.end(),
            preview.begin(),
            [](std::uint8_t value) {
                return static_cast<std::int8_t>(value);
            });
        static_cast<void>(auditionOneSecond(&preview));
        static_cast<void>(library_.touch(id, unixTimeNow()));
        static_cast<void>(persistLibrary());
    }

    void libraryManagerNoteOn(std::uint64_t id, std::uint8_t note) {
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            return;
        }
        const auto* entry = library_.find(id);
        if (entry == nullptr
            || entry->category != mgstc::engine::TimbreCategory::Scc) {
            return;
        }
        SccWaveform preview{};
        std::transform(
            entry->scc_waveform.begin(),
            entry->scc_waveform.end(),
            preview.begin(),
            [](std::uint8_t value) {
                return static_cast<std::int8_t>(value);
            });
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        if (!engine_ready_) {
            return;
        }
        if (library_manager_performance_id_ != id
            || voice_allocator_.activeVoiceCount() == 0) {
            if (!configureEngine(false, &preview)) {
                return;
            }
            library_manager_performance_id_ = id;
            library_manager_preview_wave_ = preview;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kSccTrack + assignment.channel);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
            return;
        }
    }

    void libraryManagerNoteOff(std::uint8_t note) {
        stopPerformanceNote(note);
        if (voice_allocator_.activeVoiceCount() == 0) {
            library_manager_performance_id_.reset();
            library_manager_preview_wave_.reset();
        }
    }

    void libraryManagerAllNotesOff() {
        silenceAllVoices();
        library_manager_performance_id_.reset();
        library_manager_preview_wave_.reset();
    }

    [[nodiscard]] bool polyphonic() const noexcept {
        return performance_keyboard_.polyphonic();
    }

    void setSpectrogramInputActive(bool active) noexcept {
        performance_keyboard_.setInputActiveOverride(active);
    }

    void auditionImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        const auto* wave =
            std::get_if<mgstc::engine::SccWaveform>(&candidate.data);
        if (wave == nullptr) {
            return;
        }
        last_audition_note_ = loadLastAuditionNoteSetting();
        static_cast<void>(auditionAfterEdit(wave));
    }

    void stopImportedPreview() {
        silenceAllVoices();
        engine_holds_temporary_program_ = false;
        dismissPreviewState(false);
    }

    void loadImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        const auto* wave =
            std::get_if<mgstc::engine::SccWaveform>(&candidate.data);
        if (wave == nullptr) {
            return;
        }
        auto pending = *wave;
        const auto name = candidate.name;
        const bool favorite = candidate.favorite;
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<SccEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("インポート音色の編集"),
                [safe, pending, name, favorite] {
                    if (safe != nullptr) {
                        safe->performLoadImportedScc(
                            pending, name, favorite);
                    }
                });
            return;
        }
        performLoadImportedScc(pending, name, favorite);
    }

    void libraryManagerImportedNoteOn(
        const mgstc::engine::ImportedToneCandidate& candidate,
        std::uint8_t note) {
        const auto* wave =
            std::get_if<mgstc::engine::SccWaveform>(&candidate.data);
        if (wave == nullptr) {
            return;
        }
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        if (!engine_ready_) {
            return;
        }
        if (!library_manager_preview_wave_
            || *library_manager_preview_wave_ != *wave
            || voice_allocator_.activeVoiceCount() == 0) {
            if (!configureEngine(false, wave)) {
                return;
            }
            library_manager_performance_id_.reset();
            library_manager_preview_wave_ = *wave;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kSccTrack + assignment.channel);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
        }
    }

    [[nodiscard]] bool hasUnsavedChanges() const {
        return editor_baseline_valid_
            && (selected_library_id_ != editor_baseline_id_
                || !sameEditableTimbreLibraryEntry(
                    captureLibraryEntry(), editor_baseline_));
    }

    void deactivate() {
        performance_keyboard_.allNotesOff();
        silenceAllVoices();
        library_manager_performance_id_.reset();
        library_manager_preview_wave_.reset();
    }

    void prepareToHide() {
        saveBackgroundSettings();
        deactivate();
    }

    ~SccEditorComponent() override {
        UiScale::removeGlobalListener(ui_scale_listener_);
        if (standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            saveBackgroundSettings();
        }
        stopTimer();
        performance_keyboard_.allNotesOff();
        merge_enabled_.setLookAndFeel(nullptr);
        auto_phase_.setLookAndFeel(nullptr);
        polarity_.setLookAndFeel(nullptr);
        preserve_volume_.setLookAndFeel(nullptr);
        preset_flip_h_.setLookAndFeel(nullptr);
        preset_flip_v_.setLookAndFeel(nullptr);
        favorite_.setLookAndFeel(nullptr);
        favorite_only_.setLookAndFeel(nullptr);
        background_visible_.setLookAndFeel(nullptr);
    }


    [[nodiscard]] int effectiveUiScalePercent() const noexcept {
        return ui_scale_session_override_.value_or(UiScale::global_percent);
    }

    void syncProcessUiScale() {
        UiScale::setActivePercent(effectiveUiScalePercent());
    }

    void applyPreferredSizeForEffectiveScale() {
        applyEditorUiScale(effectiveUiScalePercent());
    }

    void applyEditorUiScale(int percent) {
        UiScale::setActivePercent(percent);
        title_.setFont(UiFonts::title());
        description_.setFont(UiFonts::body());
        master_volume_label_.setFont(UiFonts::body());
        library_title_.setFont(UiFonts::heading());
        mgsc_title_.setFont(UiFonts::heading());
        UiFonts::styleBodyField(numeric_input_);
        UiFonts::styleBodyField(library_filter_);
        UiFonts::styleBodyField(name_);
        UiFonts::styleBodyField(memo_);
        UiFonts::styleBodyField(output_number_);
        for (auto* label :
             {&background_opacity_label_,
              &background_x_label_,
              &background_y_label_,
              &background_w_label_,
              &background_h_label_}) {
            label->setFont(UiFonts::body());
        }
        for (auto* slider :
             {&background_opacity_,
              &background_x_,
              &background_y_,
              &background_width_,
              &background_height_}) {
            slider->setTextBoxStyle(
                juce::Slider::TextBoxRight,
                false,
                UiScale::sx(56),
                UiScale::sx(22));
        }
        UiFonts::refreshMgscPreviewFont(mgsc_preview_);
        applyScaledContentSize(
            *this,
            UiLayout::editorWindowW,
            UiLayout::editorWindowH,
            true);
    }

    void onGlobalUiScaleChanged() {
        ui_scale_session_override_.reset();
        applyEditorUiScale(UiScale::global_percent);
    }

    void paint(juce::Graphics& graphics) override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        paintPageBackground(graphics, getLocalBounds());
    }

    void resized() override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        using namespace UiLayout;
        const auto header = layoutEditorHeader(getWidth(), title_, description_,
            open_composite_, open_opll_, spectrogram_, output_switch_,
            immediate_audition_, master_volume_, master_volume_label_, settings_);
        // The canvas owns only the body; the fixed header must stay outside
        // its clipping/background region, including when the body is scrolled.
        const int viewport_top = header.bottom + md;
        editor_viewport_.setBounds(getLocalBounds().withTrimmedTop(viewport_top));
        const int chrome_height = pageMargin
            + keyboardH + keyboardGap + statusH + sm + fieldH * 3 + xs * 2 + sm
            + toolbarH + sm + textButtonH + sm + textButtonH + md + panelPad * 2;
        const int minimum_height = chrome_height + 256 + 26 + 52 + fieldH + xs;
        editor_canvas_.setSize(juce::jmax(editor_viewport_.getWidth(), UiLayout::editorWindowW),
            juce::jmax(editor_viewport_.getHeight(), minimum_height));
        editor_canvas_.setSize(juce::jmax(editor_viewport_.getMaximumVisibleWidth(), UiLayout::editorWindowW),
            juce::jmax(editor_viewport_.getMaximumVisibleHeight(), minimum_height));
        auto area = editor_canvas_.getLocalBounds()
            .withTrimmedLeft(pageMargin).withTrimmedRight(pageMargin)
            .withTrimmedBottom(pageMargin);

        auto keyboard_area = area.removeFromBottom(keyboardH);
        area.removeFromBottom(keyboardGap);
        performance_keyboard_.setBounds(keyboard_area);

        auto library_area = area.removeFromRight(libraryWidth);
        library_panel_bounds_ = library_area;
        area.removeFromRight(panelGap);

        status_.setBounds(area.removeFromBottom(statusH));
        area.removeFromBottom(sm);

        const int background_block_h =
            fieldH + xs + fieldH + xs + fieldH;
        auto background_block = area.removeFromBottom(background_block_h);
        area.removeFromBottom(sm);

        auto file_row = area.removeFromTop(toolbarH);
        load_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(controlGap);
        save_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(controlGap);
        paste_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(controlGap);
        copy_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(controlGap);
        undo_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(controlGap);
        redo_.setBounds(file_row.removeFromLeft(iconButton));
        file_row.removeFromLeft(lg - xs);
        import_wave_.setBounds(file_row.removeFromLeft(UiScale::sx(112)));
        file_row.removeFromLeft(sm);
        import_audacity_.setBounds(file_row.removeFromLeft(UiScale::sx(184)));
        file_row.removeFromLeft(sm);
        convert_to_opll_.setBounds(file_row.removeFromLeft(iconButton));
        area.removeFromTop(sm);

        auto preset_row = area.removeFromTop(textButtonH);
        auto preset_bounds = preset_row.removeFromLeft(UiScale::sx(240));
        preset_.setBounds(preset_bounds);
        auto preview_bounds = preset_bounds;
        preview_bounds.removeFromRight(UiScale::sx(24));
        preset_preview_.setBounds(
            preview_bounds.removeFromRight(UiScale::sx(76)).reduced(xs, xs));
        preset_preview_.toFront(false);
        preset_row.removeFromLeft(sm);
        if (random_reroll_.isVisible()) {
            random_reroll_.setBounds(
                preset_row.removeFromLeft(libraryButtonMinW));
            preset_row.removeFromLeft(controlGap);
        } else {
            random_reroll_.setBounds({});
        }
        harmonic_.setBounds(preset_row.removeFromLeft(UiScale::sx(230)));
        preset_row.removeFromLeft(sm);
        apply_range_.setBounds(preset_row.removeFromLeft(UiScale::sx(110)));
        preset_row.removeFromLeft(sm);
        apply_preset_.setBounds(preset_row.removeFromLeft(UiScale::sx(70)));
        preset_row.removeFromLeft(controlGap);
        cancel_preview_.setBounds(preset_row.removeFromLeft(UiScale::sx(56)));
        preset_row.removeFromLeft(sm);
        ab_audition_.setBounds(preset_row.removeFromLeft(UiScale::sx(52)));

        area.removeFromTop(sm);
        auto merge_row = area.removeFromTop(textButtonH);
        // Switch widths from measured label + shared track/pad (75/100/125).
        auto place_merge_switch = [&](juce::ToggleButton& toggle) {
            toggle.setBounds(merge_row.removeFromLeft(
                switchControlWidth(
                    toggle.getButtonText(), textButtonH)));
        };
        place_merge_switch(merge_enabled_);
        merge_row.removeFromLeft(sm);
        merge_amount_.setBounds(merge_row.removeFromLeft(UiScale::sx(210)));
        merge_row.removeFromLeft(sm);
        place_merge_switch(auto_phase_);
        merge_row.removeFromLeft(controlGap);
        place_merge_switch(polarity_);
        merge_row.removeFromLeft(controlGap);
        place_merge_switch(preserve_volume_);
        merge_row.removeFromLeft(md);
        place_merge_switch(preset_flip_h_);
        merge_row.removeFromLeft(controlGap);
        place_merge_switch(preset_flip_v_);

        area.removeFromTop(md);
        editor_panel_bounds_ = area;
        const int button_size = iconButton;
        const int cursor_pad_w = button_size * 2 + controlGap;
        const int scale_bar_w = UiScale::sx(62);
        const int tool_column_w =
            cursor_pad_w + controlGap + scale_bar_w;
        auto editor_row = area.reduced(panelPad);
        waveform_viewport_.setBounds(editor_row.withTrimmedRight(tool_column_w + panelGap));
        // Keep every signed sample reachable even when the host clamps its
        // window to a small display. Only this waveform area scrolls vertically.
        const auto waveform_height = juce::jmax(waveform_viewport_.getHeight(),
            256 + 26 + 52 + fieldH + xs);
        waveform_content_.setSize(waveform_viewport_.getMaximumVisibleWidth(), waveform_height);
        waveform_content_.setSize(waveform_viewport_.getMaximumVisibleWidth(), waveform_height);
        graph_.setBounds(waveform_content_.getLocalBounds());
        auto numeric_row = graph_.getBounds().withTrimmedLeft(30).withTrimmedRight(2);
        numeric_row = numeric_row.removeFromBottom(fieldH);
        numeric_resolution_.setBounds(numeric_row.removeFromLeft(UiScale::sx(78)));
        numeric_row.removeFromLeft(controlGap);
        numeric_paste_.setBounds(numeric_row.removeFromRight(fieldH));
        numeric_paste_.setEdgeIndent(xs);
        numeric_row.removeFromRight(controlGap);
        numeric_copy_.setBounds(numeric_row.removeFromRight(fieldH));
        numeric_copy_.setEdgeIndent(xs);
        numeric_row.removeFromRight(controlGap);
        numeric_help_button_.setBounds(numeric_row.removeFromRight(fieldH));
        numeric_row.removeFromRight(controlGap);
        numeric_input_.setBounds(numeric_row);
        auto tool_area = editor_row.removeFromRight(tool_column_w);
        auto wave_tools = tool_area.removeFromBottom(button_size)
            .withSizeKeepingCentre(
                button_size * 3 + controlGap * 2, button_size);
        tool_area.removeFromBottom(md);
        average_.setBounds(wave_tools.removeFromLeft(button_size));
        wave_tools.removeFromLeft(controlGap);
        normalize_.setBounds(wave_tools.removeFromLeft(button_size));
        wave_tools.removeFromLeft(controlGap);
        invert_.setBounds(wave_tools.removeFromLeft(button_size));

        // Cross-pad sits immediately above Average / Normalize / Invert.
        const int pad_h = button_size * 3 + controlGap * 2;
        auto cursor_strip = tool_area.removeFromBottom(pad_h);
        auto cursor_area = cursor_strip.removeFromLeft(cursor_pad_w);
        const int pad_step = button_size + controlGap;
        shift_up_.setBounds(
            cursor_area.getCentreX() - button_size / 2,
            cursor_area.getY(),
            button_size,
            button_size);
        rotate_left_.setBounds(
            cursor_area.getX(),
            cursor_area.getY() + pad_step,
            button_size,
            button_size);
        rotate_right_.setBounds(
            cursor_area.getRight() - button_size,
            cursor_area.getY() + pad_step,
            button_size,
            button_size);
        shift_down_.setBounds(
            cursor_area.getCentreX() - button_size / 2,
            cursor_area.getY() + pad_step * 2,
            button_size,
            button_size);

        auto scale_area =
            tool_area.removeFromRight(scale_bar_w).reduced(
                UiScale::sx(5), UiScale::sx(8));
        // Extend the scale bar beside the cross-pad strip.
        scale_area.setBottom(cursor_strip.getBottom());
        scale_reset_.setBounds(scale_area.removeFromBottom(textButtonH));
        scale_area.removeFromBottom(sm);
        vertical_scale_.setBounds(scale_area);

        auto background_tools = background_block.removeFromTop(fieldH);
        background_load_.setBounds(
            background_tools.removeFromLeft(UiScale::sx(96)));
        background_tools.removeFromLeft(controlGap);
        background_clear_.setBounds(
            background_tools.removeFromLeft(UiScale::sx(96)));
        background_tools.removeFromLeft(sm);
        background_visible_.setBounds(
            background_tools.removeFromLeft(
                switchControlWidth(
                    background_visible_.getButtonText(), fieldH)));
        background_tools.removeFromLeft(sm);
        background_opacity_label_.setBounds(
            background_tools.removeFromLeft(UiScale::sx(56)));
        background_opacity_.setBounds(background_tools);
        background_block.removeFromTop(xs);
        auto background_pos = background_block.removeFromTop(fieldH);
        const auto pos_half =
            (background_pos.getWidth() - md) / 2;
        auto x_area = background_pos.removeFromLeft(pos_half);
        background_x_label_.setBounds(x_area.removeFromLeft(UiScale::sx(22)));
        background_x_.setBounds(x_area);
        background_pos.removeFromLeft(md);
        background_y_label_.setBounds(
            background_pos.removeFromLeft(UiScale::sx(22)));
        background_y_.setBounds(background_pos);
        background_block.removeFromTop(xs);
        auto background_size = background_block;
        const auto size_half =
            (background_size.getWidth() - md) / 2;
        auto w_area = background_size.removeFromLeft(size_half);
        background_w_label_.setBounds(w_area.removeFromLeft(UiScale::sx(22)));
        background_width_.setBounds(w_area);
        background_size.removeFromLeft(md);
        background_h_label_.setBounds(
            background_size.removeFromLeft(UiScale::sx(22)));
        background_height_.setBounds(background_size);

        layoutTimbreLibraryPanel(
            library_area,
            TimbreLibraryWidgets{
                library_title_,
                library_filter_,
                library_set_filter_,
                library_tag_filter_,
                tag_manage_,
                favorite_only_,
                library_ab_,
                library_sort_,
                library_list_,
                library_load_,
                library_delete_,
                name_,
                library_rename_,
                tags_,
                memo_,
                favorite_,
                library_save_,
                library_save_as_,
                library_new_,
                library_import_,
                library_export_,
                mgsc_title_,
                output_number_label_,
                output_number_,
                mgsc_preview_});
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (key.getKeyCode() == juce::KeyPress::escapeKey && closeNumericHelp()) return true;
        if (UiScale::tryHandleEditorScaleKey(
                key,
                ui_scale_session_override_,
                [this](int percent) { applyEditorUiScale(percent); })) {
            return true;
        }
        if (isCommandLetter(key, 'v')) {
            pasteClipboard();
            return true;
        }
        if (isCommandLetter(key, 'c')) {
            copyDefinition();
            return true;
        }
        if (isCommandLetter(key, 'y')
            || (isCommandLetter(key, 'z')
                && key.getModifiers().isShiftDown())) {
            redo();
            return true;
        }
        if (isCommandLetter(key, 'z')) {
            undo();
            return true;
        }
        if (performance_keyboard_.shouldConsumeKeyPress(key)) {
            performance_keyboard_.pollPerformanceInput();
            return true;
        }
        return false;
    }

    bool keyStateChanged(bool) override {
        if (!textEntryHasFocusWithin(*this)) {
            performance_keyboard_.pollPerformanceInput();
        }
        return false;
    }

private:
    void configureIconButton(
        juce::DrawableButton& button,
        EditorIcon icon,
        const juce::String& tooltip,
        std::function<void()> action) {
        const auto normal = makeEditorIcon(
            icon, juce::Colour(0xFFE6EDF3));
        const auto over = makeEditorIcon(
            icon, juce::Colour(0xFF53E3A6));
        const auto down = makeEditorIcon(
            icon, juce::Colour(0xFF2AD6C9));
        const auto disabled = makeEditorIcon(
            icon, juce::Colour(0xFF68737E));
        button.setImages(
            normal.get(),
            over.get(),
            down.get(),
            disabled.get());
        button.setTooltip(tooltip);
        button.setTitle(tooltip);
        button.setDescription(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void configureButton(
        juce::TextButton& button,
        const juce::String& text,
        const juce::String& tooltip,
        std::function<void()> action) {
        button.setButtonText(text);
        button.setTooltip(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void rebuildPresetMenu() {
        constexpr std::array<const char*, 6> names{
            "Sine", "Square", "Triangle", "Saw",
            "Pulse 25%", "Pulse 12.5%"};
        // 0 は未選択。倍音変更で作り直しても選択なしのまま保つ。
        const int selected = hasPresetSelection()
            ? juce::jlimit(1, 7, preset_.getSelectedId())
            : 0;
        auto* menu = preset_.getRootMenu();
        menu->clear();
        const auto harmonic = selectedHarmonic();
        for (std::size_t index = 0; index < names.size(); ++index) {
            const auto preset = static_cast<mgstc::engine::SccWavePreset>(index);
            auto item = std::make_unique<SccPresetMenuItem>(
                names[index],
                mgstc::engine::generateSccPreset(preset, harmonic));
            menu->addCustomItem(
                static_cast<int>(index) + 1,
                std::move(item), nullptr,
                juce::String(names[index]));
        }
        menu->addCustomItem(
            7,
            std::make_unique<SccPresetMenuItem>(
                juce::String::fromUTF8("Random")),
            nullptr,
            juce::String::fromUTF8("Random"));
        preset_.setSelectedId(selected, juce::dontSendNotification);
    }

    [[nodiscard]] bool hasPresetSelection() const noexcept {
        const auto value = preset_.getSelectedId();
        return value >= 1 && value <= 7;
    }

    [[nodiscard]] bool isRandomPresetSelected() const noexcept {
        return preset_.getSelectedId() == 7;
    }

    void rollRandomPresetRecipe() {
        const auto seed =
            static_cast<std::uint32_t>(
                juce::Random::getSystemRandom().nextInt())
            ^ static_cast<std::uint32_t>(
                ++random_roll_serial_ * 0x9E3779B9U)
            ^ juce::Time::getMillisecondCounter();
        random_preset_recipe_ =
            mgstc::engine::makeSccRandomPresetRecipe(seed);
        const auto range =
            random_preset_recipe_->apply_range
            == mgstc::engine::SccApplyRange::LeftHalf
                ? 2
            : random_preset_recipe_->apply_range
                    == mgstc::engine::SccApplyRange::RightHalf
                ? 3
                : 1;
        apply_range_.setSelectedId(
            range, juce::dontSendNotification);
    }

    [[nodiscard]] mgstc::engine::SccWavePreset
    selectedPreset() const noexcept {
        const auto value = juce::jlimit(1, 6, preset_.getSelectedId());
        return static_cast<mgstc::engine::SccWavePreset>(value - 1);
    }

    [[nodiscard]] mgstc::engine::SccHarmonic
    selectedHarmonic() const noexcept {
        const auto value = juce::jlimit(
            0, 4, juce::roundToInt(harmonic_.getValue()));
        return static_cast<mgstc::engine::SccHarmonic>(value);
    }

    [[nodiscard]] mgstc::engine::SccApplyRange
    selectedApplyRange() const noexcept {
        switch (apply_range_.getSelectedId()) {
        case 2:
            return mgstc::engine::SccApplyRange::LeftHalf;
        case 3:
            return mgstc::engine::SccApplyRange::RightHalf;
        default:
            return mgstc::engine::SccApplyRange::All;
        }
    }

    [[nodiscard]] std::optional<std::uint8_t>
    outputNumber() const {
        const auto text = utf8Text(output_number_.getText().trim());
        if (text.empty()) {
            return std::nullopt;
        }
        int value{};
        const auto parsed = std::from_chars(
            text.data(), text.data() + text.size(), value, 10);
        if (parsed.ec != std::errc{}
            || parsed.ptr != text.data() + text.size()
            || value < 0
            || value > 31) {
            return std::nullopt;
        }
        return static_cast<std::uint8_t>(value);
    }

    [[nodiscard]] juce::String definitionText() const {
        const auto number = outputNumber();
        if (!number) {
            return {};
        }
        const auto text =
            mgstc::engine::formatMgsSccDefinition(
                scc_wave_,
                *number,
                utf8Text(name_.getText().trim()));
        return juce::String::fromUTF8(
            text.data(),
            static_cast<int>(text.size()));
    }

    void updateDefinitionPreview() {
        if (!outputNumber()) {
            UiFonts::setMgscPreviewText(
                mgsc_preview_,
                juce::String::fromUTF8(
                    "一時出力番号は0～31で入力してください。"));
            return;
        }
        UiFonts::setMgscPreviewText(mgsc_preview_, definitionText());
    }

    void showError(
        const juce::String& title,
        const juce::String& message) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            title,
            message);
    }


    void loadDefinition() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("SCC音色を読み込む"),
            {},
            "*.mgs;*.txt;*.scc");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto text = chooser.getResult().loadFileAsString();
        const auto utf8 = text.toRawUTF8();
        const auto parsed = mgstc::engine::parseMgsSccDefinition(
            std::string_view(
                utf8,
                static_cast<std::size_t>(text.getNumBytesAsUTF8())));
        if (!parsed) {
            showError(
                juce::String::fromUTF8("ファイル読込"),
                juce::String::fromUTF8(
                    "SCC音色定義を読み取れませんでした"));
            return;
        }
        output_number_.setText(
            juce::String(static_cast<int>(parsed->number)), false);
        commitWave(parsed->waveform);
        updateStatus(
            juce::String::fromUTF8("SCC音色を読み込みました"));
    }

    void saveDefinition() {
        const auto definition = definitionText();
        if (definition.isEmpty()) {
            showError(
                juce::String::fromUTF8("ファイル保存"),
                juce::String::fromUTF8(
                    "一時出力番号を0～31で入力してください"));
            output_number_.grabKeyboardFocus();
            return;
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8("SCC音色を保存する"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("scc-tone.txt"),
            "*.txt");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        const auto output_file =
            chooser.getResult().withFileExtension(".txt");
        if (!output_file.replaceWithText(
                definition, false, false, "\r\n")) {
            showError(
                juce::String::fromUTF8("ファイル保存"),
                juce::String::fromUTF8(
                    "SCC音色ファイルを保存できませんでした"));
            return;
        }
        updateStatus(
            juce::String::fromUTF8("SCC音色を保存しました"));
    }

    void copyDefinition() {
        const auto definition = definitionText();
        if (definition.isEmpty()) {
            showError(
                juce::String::fromUTF8("コピー"),
                juce::String::fromUTF8(
                    "一時出力番号を0～31で入力してください"));
            output_number_.grabKeyboardFocus();
            return;
        }
        if (!mgstc::platform::copyTextToClipboardUnicodeAndAnsi(
                std::wstring(definition.toWideCharPointer()))) {
            juce::SystemClipboard::copyTextToClipboard(definition);
        }
        updateStatus(
            juce::String::fromUTF8(
                "SCC音色定義をコピーしました"));
    }

    [[nodiscard]] bool consumePendingSccConversion() {
        const auto file = pendingConversionFile("scc");
        if (!file.existsAsFile()) {
            return false;
        }
        const auto text = utf8Text(file.loadFileAsString());
        const auto parsed =
            mgstc::engine::parseMgsSccDefinition(text);
        if (!parsed) {
            static_cast<void>(file.deleteFile());
            updateStatus(juce::String::fromUTF8(
                "受信したSCC近似波形を読み込めませんでした"));
            return false;
        }
        static_cast<void>(file.deleteFile());
        commitWave(parsed->waveform);
        updateStatus(juce::String::fromUTF8(
            "OPLLから近似変換したSCC波形を読み込みました"));
        return true;
    }

    bool importWaveBytes(
        const std::vector<std::uint8_t>& bytes,
        const juce::String& source_name) {
        mgstc::engine::WavePcm pcm;
        std::string error;
        if (!mgstc::engine::parseWavePcm(
                std::span<const std::uint8_t>(bytes),
                pcm,
                &error)) {
            showError(
                source_name,
                juce::String::fromUTF8(
                    "WAVを読み込めませんでした。"
                    "PCM 8/16/24/32bitまたは32bit floatの"
                    "WAVEを使用してください"));
            return false;
        }
        const auto analysis = mgstc::engine::analyzeWaveCycle(pcm);
        if (analysis.cycle.size() < 2) {
            showError(
                source_name,
                juce::String::fromUTF8(
                    "波形の1周期を抽出できませんでした"));
            return false;
        }
        commitWave(
            mgstc::engine::waveCycleToScc(analysis.cycle));
        updateStatus(
            source_name
            + juce::String::fromUTF8("完了: 約 ")
            + juce::String(
                analysis.estimated_frequency_hz, 1)
            + " Hz");
        return true;
    }

    void pasteClipboard() {
        if (const auto wave =
                mgstc::platform::clipboardWaveBytes()) {
            static_cast<void>(importWaveBytes(
                *wave,
                juce::String::fromUTF8("音声の貼り付け変換")));
            return;
        }

        if (const auto image_bytes =
                mgstc::platform::clipboardImageBytes()) {
            auto image = loadImageBytesForBackground(*image_bytes);
            if (image.isValid()) {
                background_path_.clear();
                background_image_ = std::move(image);
                background_visible_.setToggleState(
                    true, juce::dontSendNotification);
                if (background_width_.getValue() < 8.0
                    || background_height_.getValue() < 8.0) {
                    background_width_.setValue(
                        static_cast<double>(
                            background_image_.getWidth()),
                        juce::dontSendNotification);
                    background_height_.setValue(
                        static_cast<double>(
                            background_image_.getHeight()),
                        juce::dontSendNotification);
                }
                applyBackgroundToGraph();
                updateBackgroundControlState();
                saveBackgroundSettings();
                updateStatus(
                    juce::String::fromUTF8(
                        "クリップボード画像を背景へ貼り付けました"));
                return;
            }
        }

        const auto text =
            juce::SystemClipboard::getTextFromClipboard();
        const auto utf8 = text.toRawUTF8();
        const auto parsed = mgstc::engine::parseMgsSccDefinition(
            std::string_view(
                utf8,
                static_cast<std::size_t>(text.getNumBytesAsUTF8())));
        if (!parsed) {
            showError(
                juce::String::fromUTF8("貼り付け"),
                juce::String::fromUTF8(
                    "クリップボードにWAV音声、画像、"
                    "またはSCC音色定義がありません"));
            return;
        }
        output_number_.setText(
            juce::String(static_cast<int>(parsed->number)), false);
        commitWave(parsed->waveform);
        updateStatus(
            juce::String::fromUTF8(
                "SCC音色定義を貼り付けました"));
    }

    void chooseBackgroundImage() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("背景画像を開く"),
            juce::File(),
            "*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        setBackgroundFromFile(chooser.getResult());
    }

    void setBackgroundFromFile(const juce::File& file) {
        auto image = loadImageFileForBackground(file);
        background_path_ = file.getFullPathName();
        if (!image.isValid()) {
            background_image_ = {};
            applyBackgroundToGraph();
            updateBackgroundControlState();
            saveBackgroundSettings();
            updateStatus(
                juce::String::fromUTF8(
                    "背景画像を開けませんでした（パスは保持）"));
            return;
        }
        background_image_ = std::move(image);
        background_visible_.setToggleState(
            true, juce::dontSendNotification);
        background_width_.setValue(
            static_cast<double>(background_image_.getWidth()),
            juce::dontSendNotification);
        background_height_.setValue(
            static_cast<double>(background_image_.getHeight()),
            juce::dontSendNotification);
        applyBackgroundToGraph();
        updateBackgroundControlState();
        saveBackgroundSettings();
        updateStatus(
            juce::String::fromUTF8("背景画像を読み込みました"));
    }

    void applyBackgroundToGraph() {
        graph_.setBackgroundImage(
            background_image_,
            background_visible_.getToggleState(),
            static_cast<float>(background_opacity_.getValue())
                / 100.0F,
            juce::roundToInt(background_x_.getValue()),
            juce::roundToInt(background_y_.getValue()),
            juce::roundToInt(background_width_.getValue()),
            juce::roundToInt(background_height_.getValue()));
    }

    void updateBackgroundControlState() {
        const bool has_background = background_image_.isValid()
            || background_path_.isNotEmpty();
        background_load_.setEnabled(true);
        background_clear_.setEnabled(has_background);
        background_visible_.setEnabled(has_background);
        background_opacity_label_.setEnabled(has_background);
        background_opacity_.setEnabled(has_background);
        background_x_label_.setEnabled(has_background);
        background_x_.setEnabled(has_background);
        background_y_label_.setEnabled(has_background);
        background_y_.setEnabled(has_background);
        background_w_label_.setEnabled(has_background);
        background_width_.setEnabled(has_background);
        background_h_label_.setEnabled(has_background);
        background_height_.setEnabled(has_background);
    }

    void loadBackgroundSettings() {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            background_path_.clear();
            background_image_ = {};
            applyBackgroundToGraph();
            updateBackgroundControlState();
            return;
        }
        const auto file = settingsFile();
        background_path_.clear();
        background_image_ = {};
        if (!file.existsAsFile()) {
            applyBackgroundToGraph();
            updateBackgroundControlState();
            return;
        }
        const auto path = file.getFullPathName();
        wchar_t path_buffer[1024]{};
        static_cast<void>(GetPrivateProfileStringW(
            L"SccBackground",
            L"Path",
            L"",
            path_buffer,
            static_cast<DWORD>(std::size(path_buffer)),
            path.toWideCharPointer()));
        background_path_ = juce::String(path_buffer);
        background_visible_.setToggleState(
            GetPrivateProfileIntW(
                L"SccBackground",
                L"Visible",
                1,
                path.toWideCharPointer())
                != 0,
            juce::dontSendNotification);
        background_opacity_.setValue(
            GetPrivateProfileIntW(
                L"SccBackground",
                L"Opacity",
                35,
                path.toWideCharPointer()),
            juce::dontSendNotification);
        background_x_.setValue(
            static_cast<int>(GetPrivateProfileIntW(
                L"SccBackground",
                L"X",
                0,
                path.toWideCharPointer())),
            juce::dontSendNotification);
        background_y_.setValue(
            static_cast<int>(GetPrivateProfileIntW(
                L"SccBackground",
                L"Y",
                0,
                path.toWideCharPointer())),
            juce::dontSendNotification);
        background_width_.setValue(
            GetPrivateProfileIntW(
                L"SccBackground",
                L"Width",
                320,
                path.toWideCharPointer()),
            juce::dontSendNotification);
        background_height_.setValue(
            GetPrivateProfileIntW(
                L"SccBackground",
                L"Height",
                160,
                path.toWideCharPointer()),
            juce::dontSendNotification);

        if (background_path_.isNotEmpty()) {
            background_image_ = loadImageFileForBackground(
                juce::File(background_path_));
            if (!background_image_.isValid()) {
                updateStatus(
                    juce::String::fromUTF8(
                        "背景画像ファイルが見つかりません"
                        "（設定は保持）"));
            }
        }
        applyBackgroundToGraph();
        updateBackgroundControlState();
    }

    void saveBackgroundSettings() {
        const auto file = settingsFile();
        if (file.getParentDirectory()
                .createDirectory()
                .failed()) {
            return;
        }
        const auto path = file.getFullPathName();
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"SchemaVersion",
            L"1",
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Path",
            background_path_.toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Visible",
            background_visible_.getToggleState() ? L"1" : L"0",
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Opacity",
            juce::String(
                juce::roundToInt(background_opacity_.getValue()))
                .toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"X",
            juce::String(
                juce::roundToInt(background_x_.getValue()))
                .toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Y",
            juce::String(
                juce::roundToInt(background_y_.getValue()))
                .toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Width",
            juce::String(
                juce::roundToInt(background_width_.getValue()))
                .toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            L"SccBackground",
            L"Height",
            juce::String(
                juce::roundToInt(background_height_.getValue()))
                .toWideCharPointer(),
            path.toWideCharPointer()));
        static_cast<void>(WritePrivateProfileStringW(
            nullptr, nullptr, nullptr, path.toWideCharPointer()));
    }

    void convertToOpll() {
        if (convert_scc_to_opll_) convert_scc_to_opll_(scc_wave_, loadLastAuditionNoteSetting());
    }

    void importWaveFile() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("WAVからSCC音色へ変換"),
            {},
            "*.wav;*.wave");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto file = chooser.getResult();
        const auto wave = mgstc::platform::readWaveFileBytes(
            std::filesystem::path(
                file.getFullPathName().toWideCharPointer()));
        if (!wave) {
            showError(
                "WAV",
                juce::String::fromUTF8(
                    "WAVファイルを読み込めませんでした"));
            return;
        }
        static_cast<void>(importWaveBytes(*wave, "WAV"));
    }

    void importAudacitySelection() {
        juce::MouseCursor::showWaitCursor();
        auto imported =
            mgstc::platform::exportAudacitySelectionToWave();
        juce::MouseCursor::hideWaitCursor();
        if (!imported.wave) {
            showError(
                juce::String::fromUTF8("Audacityから変換"),
                juce::String(imported.error.c_str()));
            return;
        }
        static_cast<void>(
            importWaveBytes(
                *imported.wave,
                juce::String::fromUTF8("Audacity変換")));
    }

    [[nodiscard]] static std::string utf8Text(
        const juce::String& text) {
        const auto utf8 = text.toUTF8();
        return {
            utf8.getAddress(),
            static_cast<std::size_t>(utf8.sizeInBytes() - 1)};
    }

    [[nodiscard]] static std::int64_t unixTimeNow() {
        return static_cast<std::int64_t>(
            juce::Time::getCurrentTime().toMilliseconds() / 1000);
    }

    [[nodiscard]] juce::File libraryFile() const {
        return toneLibraryFile();
    }

    [[nodiscard]] juce::File settingsFile() const {
        return mgstcApplicationDataDirectory()
            .getChildFile("settings-v1.ini");
    }

    [[nodiscard]] bool loadSccImmediateAuditionSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().scc_immediate;
        }
        const auto file = settingsFile();
        if (!file.existsAsFile()) {
            return true;
        }
        return GetPrivateProfileIntW(
                   L"Application",
                   L"SccImmediateAudition",
                   1,
                   file.getFullPathName()
                       .toWideCharPointer())
            != 0;
    }

    void saveSccImmediateAuditionSetting(bool enabled) {
        if (!standaloneHostPreferences(session_.snapshot().capabilities)) {
            session_.auditionPreferences().scc_immediate = enabled;
            return;
        }
        saveApplicationSetting(
            L"SccImmediateAudition", enabled ? L"1" : L"0");
    }

    [[nodiscard]] std::uint8_t
    loadLastAuditionNoteSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().last_note;
        }
        return LastAuditionNoteStore::instance().get();
    }

    void saveLastAuditionNoteSetting(std::uint8_t midi_note) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            session_.auditionPreferences().last_note = midi_note;
            return;
        }
        LastAuditionNoteStore::instance().mark(midi_note);
    }

    void saveApplicationSetting(
        const wchar_t* key,
        const wchar_t* value) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return;
        }
        const auto file = settingsFile();
        if (file.getParentDirectory()
                .createDirectory()
                .failed()) {
            return;
        }
        const auto path_text = file.getFullPathName();
        const auto path = path_text.toWideCharPointer();
        static_cast<void>(WritePrivateProfileStringW(
            L"Application", L"SchemaVersion", L"1", path));
        static_cast<void>(WritePrivateProfileStringW(
            L"Application", key, value, path));
        static_cast<void>(WritePrivateProfileStringW(
            nullptr, nullptr, nullptr, path));
    }

    void loadLibrary() {
        if (!session_.snapshot().capabilities.tone_library) {
            refreshLibraryList();
            return;
        }
        std::string error;
        if (!takeTimbreLibraryAndSets(
                library_,
                set_filter_state_,
                library_set_filter_,
                &error)) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "既存の音色ライブラリを読み込めませんでした"));
        }
        refreshLibraryList();
    }

    [[nodiscard]] bool persistLibrary() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        return persistTimbreLibrary(library_);
    }

    [[nodiscard]] bool reloadLibraryFromDisk() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        std::string error;
        return takeTimbreLibraryAndSets(
            library_, set_filter_state_, library_set_filter_, &error);
    }

    void updateTagButtons() {
        tags_.setButtonText(tagSelectionSummary(
            selected_tags_, juce::String::fromUTF8("タグを選択")));
        library_tag_filter_.setButtonText(tagSelectionSummary(
            selected_filter_tags_,
            juce::String::fromUTF8("タグで絞り込み")));
    }

    void showTagEditor() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Scc) {
                tag_sets.push_back(entry.tags);
            }
        }
        juce::Component::SafePointer<SccEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("SCC音色のタグ"),
            editorTagChoices(tag_sets, selected_tags_),
            selected_tags_,
            true,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->selected_tags_ = std::move(selected);
                    safe->updateTagButtons();
                }
            });
    }

    void showLibraryTagFilter() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Scc) {
                tag_sets.push_back(entry.tags);
            }
        }
        juce::Component::SafePointer<SccEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("SCCライブラリのタグ検索"),
            filterTagChoices(tag_sets, selected_filter_tags_),
            selected_filter_tags_,
            false,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->selected_filter_tags_ = std::move(selected);
                    safe->updateTagButtons();
                    safe->refreshLibraryList();
                }
            });
    }

    void refreshLibraryList() {
        library_list_.clear(juce::dontSendNotification);
        library_ids_.clear();
        const auto filter = library_filter_.getText().trim();
        int item_id = 1;
        int selected_item = 0;
        std::vector<const mgstc::engine::TimbreLibraryEntry*> ordered;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Scc
                && (!favorite_only_.getToggleState()
                    || entry.favorite)) {
                ordered.push_back(&entry);
            }
        }
        const int sort_mode = library_sort_.getSelectedId();
        std::stable_sort(
            ordered.begin(), ordered.end(),
            [sort_mode](const auto* left, const auto* right) {
                if (left->favorite != right->favorite) {
                    return left->favorite;
                }
                if (sort_mode == 2
                    && left->last_used_unix_seconds
                        != right->last_used_unix_seconds) {
                    return left->last_used_unix_seconds
                        > right->last_used_unix_seconds;
                }
                if (sort_mode == 3
                    && left->updated_unix_seconds
                        != right->updated_unix_seconds) {
                    return left->updated_unix_seconds
                        > right->updated_unix_seconds;
                }
                if (sort_mode == 4) {
                    return left->name < right->name;
                }
                return false;
            });
        for (const auto* entry_ptr : ordered) {
            if (!entry_ptr) {
                continue;
            }
            const auto& entry = *entry_ptr;
            if (filter.isNotEmpty()) {
                const auto name =
                    juce::String::fromUTF8(entry.name.c_str());
                const auto tags =
                    juce::String::fromUTF8(
                        mgstc::engine::serializeTimbreTags(
                            entry.tags).c_str());
                const auto memo =
                    juce::String::fromUTF8(entry.memo.c_str());
                if (!name.containsIgnoreCase(filter)
                    && !tags.containsIgnoreCase(filter)
                    && !memo.containsIgnoreCase(filter)) {
                    continue;
                }
            }
            if (!mgstc::engine::containsAllTimbreTags(
                    entry.tags, selected_filter_tags_)) {
                continue;
            }
            if (!mgstc::engine::toneVisibleInSetFilter(
                    entry.id,
                    0,
                    editorSetListFilter(library_set_filter_),
                    selectedEditorSetId(
                        library_set_filter_, set_filter_state_),
                    set_filter_state_.members)) {
                continue;
            }
            library_ids_.push_back(entry.id);
            auto label = juce::String::fromUTF8(entry.name.c_str())
                + " (r"
                + juce::String(static_cast<int>(entry.revision))
                + ")";
            if (entry.favorite) {
                label = juce::String::fromUTF8("★ ") + label;
            }
            library_list_.addItem(label, item_id);
            if (selected_library_id_
                && *selected_library_id_ == entry.id) {
                selected_item = item_id;
            }
            ++item_id;
        }
        library_list_.setSelectedId(
            selected_item, juce::dontSendNotification);
    }

    [[nodiscard]] const mgstc::engine::TimbreLibraryEntry*
    selectedLibraryEntry() const {
        if (!selected_library_id_) {
            return nullptr;
        }
        return library_.find(*selected_library_id_);
    }

    void selectLibraryEntryFromList() {
        const auto selected = library_list_.getSelectedId();
        if (selected <= 0
            || static_cast<std::size_t>(selected)
                > library_ids_.size()) {
            selected_library_id_.reset();
            return;
        }
        const auto id =
            library_ids_[static_cast<std::size_t>(selected - 1)];
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            selected_library_id_.reset();
            return;
        }
        selected_library_id_ = id;
        const auto* entry = selectedLibraryEntry();
        if (!entry) {
            selected_library_id_.reset();
            refreshLibraryList();
            return;
        }
        if (!usesCompositeAudition()) {
        name_.setText(
            juce::String::fromUTF8(entry->name.c_str()), false);
        updateDefinitionPreview();
        selected_tags_ = entry->tags;
        updateTagButtons();
        memo_.setText(
            juce::String::fromUTF8(entry->memo.c_str()), false);
        favorite_.setToggleState(
            entry->favorite, juce::dontSendNotification);
        }
        library_preview_ = *entry;
        library_ab_.setEnabled(true);
        library_ab_next_b_ = false;
        SccWaveform preview{};
        std::transform(
            entry->scc_waveform.begin(),
            entry->scc_waveform.end(),
            preview.begin(),
            [](std::uint8_t value) {
                return static_cast<std::int8_t>(value);
            });
        static_cast<void>(auditionOneSecond(&preview));
        static_cast<void>(
            library_.touch(entry->id, unixTimeNow()));
        static_cast<void>(persistLibrary());
        updateStatus(
            juce::String::fromUTF8("音色を選択しました。"
                                   "「読込」で波形へ反映します"));
    }

    void auditionLibraryAb() {
        if (!library_preview_) {
            return;
        }
        const bool play_b = library_ab_next_b_;
        library_ab_next_b_ = !library_ab_next_b_;
        if (play_b) {
            SccWaveform preview{};
            std::transform(
                library_preview_->scc_waveform.begin(),
                library_preview_->scc_waveform.end(),
                preview.begin(),
                [](std::uint8_t value) {
                    return static_cast<std::int8_t>(value);
                });
            static_cast<void>(auditionOneSecond(&preview));
        } else {
            static_cast<void>(auditionOneSecond());
        }
        library_ab_.setButtonText(abNextSideButtonText(play_b));
        updateStatus(
            play_b
                ? juce::String::fromUTF8("B 保存音色を試聴中")
                : juce::String::fromUTF8("A 編集中音色を試聴中"));
    }

    void newLibraryEntry() {
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<SccEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("新規作成"),
                [safe] {
                    if (safe != nullptr) {
                        safe->performNewLibraryEntry();
                    }
                });
            return;
        }
        performNewLibraryEntry();
    }

    void performNewLibraryEntry() {
        selected_library_id_.reset();
        library_list_.setSelectedId(0, juce::dontSendNotification);
        name_.clear();
        selected_tags_.clear();
        updateTagButtons();
        memo_.clear();
        favorite_.setToggleState(false, juce::dontSendNotification);
        commitWave({});
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8("新しいSCC音色を編集中"));
    }

    void performLoadImportedScc(
        const SccWaveform& wave,
        const std::string& name,
        bool favorite) {
        silenceAllVoices();
        dismissPreviewState(false);
        scale_previewing_ = false;
        selected_library_id_.reset();
        library_list_.setSelectedId(0, juce::dontSendNotification);
        selected_tags_.clear();
        updateTagButtons();
        memo_.clear();
        finishNumericEdit();
        if (scc_wave_ != wave) {
            numeric_state_ = SccNumericWave::fromWaveform(wave);
            syncNumericControls();
        }
        scc_wave_ = wave;
        graph_.setWaveform(scc_wave_);
        history_.clear();
        history_.push_back({scc_wave_, numeric_state_, numeric_input_.getText()});
        history_cursor_ = 0;
        updateHistoryButtons();
        if (engine_ready_) {
            static_cast<void>(configureEngine(false));
        }
        name_.setText(
            juce::String::fromUTF8(name.c_str()),
            juce::dontSendNotification);
        favorite_.setToggleState(favorite, juce::dontSendNotification);
        updateDefinitionPreview();
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "インポートしたSCC音色を編集中（未保存）"));
    }

    void loadSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "読み込む音色を選択してください"));
            return;
        }
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<SccEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("選択音色の読込"),
                [safe] {
                    if (safe != nullptr) {
                        safe->performLoadSelectedLibraryEntry();
                    }
                });
            return;
        }
        performLoadSelectedLibraryEntry();
    }

    void performLoadSelectedLibraryEntry() {
        if (!selected_library_id_) {
            return;
        }
        const auto id = *selected_library_id_;
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せません"));
            return;
        }
        const auto* entry = library_.find(id);
        if (!entry) {
            selected_library_id_.reset();
            refreshLibraryList();
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択音色は他の画面で削除されています"));
            return;
        }
        SccWaveform waveform{};
        std::transform(
            entry->scc_waveform.begin(),
            entry->scc_waveform.end(),
            waveform.begin(),
            [](std::uint8_t value) {
                return static_cast<std::int8_t>(value);
            });
        commitWave(waveform);
        static_cast<void>(
            library_.touch(id, unixTimeNow()));
        static_cast<void>(persistLibrary());
        refreshLibraryList();
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8("ライブラリ音色を読み込みました"));
    }

    [[nodiscard]] mgstc::engine::TimbreLibraryEntry
    captureLibraryEntry() const {
        mgstc::engine::TimbreLibraryEntry entry;
        entry.category = mgstc::engine::TimbreCategory::Scc;
        entry.name = utf8Text(name_.getText().trim());
        entry.tags = selected_tags_;
        entry.memo = utf8Text(memo_.getText());
        entry.favorite = favorite_.getToggleState();
        std::transform(
            scc_wave_.begin(),
            scc_wave_.end(),
            entry.scc_waveform.begin(),
            [](std::int8_t value) {
                return static_cast<std::uint8_t>(value);
            });
        return entry;
    }

    void saveOwnedCompositeSnapshot() {
        if (utf8Text(name_.getText().trim()).empty()) {
            showError(
                juce::String::fromUTF8("複合音色"),
                juce::String::fromUTF8(
                    "保存する音色名を入力してください"));
            name_.grabKeyboardFocus();
            return;
        }
        publishOwnedSnapshot();
        setEditorBaseline();
        updateStatus(juce::String::fromUTF8(
            "複合音色のオリジナルへ保存しました"));
    }

    void saveLibraryEntry(bool save_as) {
        if (owned_edit_snapshot_) {
            if (!save_as) {
                saveOwnedCompositeSnapshot();
            }
            return;
        }
        if (save_as || !selected_library_id_) {
            performSaveLibraryEntry(save_as);
            return;
        }
        const auto* current = selectedLibraryEntry();
        const auto name = current
            ? juce::String::fromUTF8(current->name.c_str())
            : juce::String::fromUTF8("選択中の音色");
        const auto revision = current ? current->revision : 1;
        juce::Component::SafePointer<SccEditorComponent> safe(this);
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions()
                .withIconType(
                    juce::MessageBoxIconType::WarningIcon)
                .withTitle(
                    juce::String::fromUTF8("SCC音色の上書き"))
                .withMessage(
                    juce::String::fromUTF8("「")
                    + name
                    + juce::String::fromUTF8(
                        "」を上書きしてリビジョンを更新します。\n\n現在: r")
                    + juce::String(static_cast<int>(revision))
                    + juce::String::fromUTF8("  更新後: r")
                    + juce::String(static_cast<int>(revision + 1)))
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("更新して上書き"), 1}.withPreferredAction())
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                .withAssociatedComponent(this),
            [safe](int result) {
                if (safe != nullptr && result == 1) {
                    safe->performSaveLibraryEntry(false);
                }
            });
    }

    void performSaveLibraryEntry(bool save_as) {
        auto entry = captureLibraryEntry();
        if (entry.name.empty()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "保存する音色名を入力してください"));
            name_.grabKeyboardFocus();
            return;
        }
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを更新できません"));
            return;
        }
        const bool creating = save_as || !selected_library_id_;
        if (creating) {
            entry.name = library_.uniqueName(
                mgstc::engine::TimbreCategory::Scc, entry.name);
            selected_library_id_ =
                library_.add(std::move(entry), unixTimeNow());
        } else if (!library_.update(
                       *selected_library_id_,
                       entry,
                       unixTimeNow())) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択中の音色を更新できませんでした"));
            return;
        }
        const auto saved = persistLibrary();
        const bool assigned = !saved || !creating || !selected_library_id_
            || assignNewToneToSelectedSet(
                library_set_filter_,
                set_filter_state_,
                *selected_library_id_,
                0);
        refreshLibraryList();
        selectLibraryEntryFromList();
        if (!saved) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "音色はセッションへ保存されましたが、"
                    "ライブラリファイルを更新できませんでした"));
            return;
        }
        if (!assigned) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                setAssignmentFailedMessage());
        }
        notifyLibraryContentsChanged();
        setEditorBaseline();
        updateStatus(
            save_as
                ? juce::String::fromUTF8(
                    "新しい音色として保存しました")
                : juce::String::fromUTF8("音色を保存しました"));
    }

    void notifyLibraryContentsChanged() {
        if (libraries_changed_) {
            libraries_changed_();
        }
    }

    void setEditorBaseline() {
        editor_baseline_ = captureLibraryEntry();
        editor_baseline_id_ = selected_library_id_;
        editor_baseline_valid_ = true;
    }

    void renameSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "名前を変更する音色を選択してください"));
            return;
        }
        const auto requested = utf8Text(name_.getText().trim());
        if (requested.empty()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8("新しい名前を入力してください"));
            return;
        }
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せませんでした"));
            return;
        }
        const auto* source = library_.find(*selected_library_id_);
        if (!source) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択した音色は削除されています"));
            return;
        }
        auto renamed = *source;
        renamed.name = requested;
        if (!library_.update(
                *selected_library_id_, renamed, unixTimeNow())
            || !persistLibrary()) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "名前の変更を保存できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        refreshLibraryList();
        selectLibraryEntryFromList();
        setEditorBaseline();
        updateStatus(juce::String::fromUTF8("音色名を変更しました"));
    }

    void deleteSelectedLibraryEntry() {
        const auto* entry = selectedLibraryEntry();
        if (!entry) {
            showError(
                juce::String::fromUTF8("音色ライブラリ"),
                juce::String::fromUTF8(
                    "削除する音色を一覧から選択してください"));
            return;
        }
        const auto id = entry->id;
        const auto name =
            juce::String::fromUTF8(entry->name.c_str());
        juce::Component::SafePointer<SccEditorComponent> safe(this);
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions()
                .withIconType(
                    juce::MessageBoxIconType::WarningIcon)
                .withTitle(
                    juce::String::fromUTF8("音色ライブラリ"))
                .withMessage(
                    juce::String::fromUTF8("「")
                    + name
                    + juce::String::fromUTF8(
                        "」をライブラリから削除しますか？"))
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("削除"), 1}.withPreferredAction())
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                .withAssociatedComponent(this),
            [safe, id](int result) {
                if (safe == nullptr || result != 1) {
                    return;
                }
                ScopedLibraryIpcLock lock(
                    safe->library_lock_);
                if (!lock.isLocked()
                    || !safe->reloadLibraryFromDisk()
                    || !safe->library_.erase(id)
                    || !safe->persistLibrary()) {
                    safe->showError(
                        juce::String::fromUTF8(
                            "音色ライブラリ"),
                        juce::String::fromUTF8(
                            "削除結果を保存できませんでした"));
                    return;
                }
                safe->selected_library_id_.reset();
                safe->name_.clear();
                safe->selected_tags_.clear();
                safe->updateTagButtons();
                safe->memo_.clear();
                safe->favorite_.setToggleState(
                    false, juce::dontSendNotification);
                safe->refreshLibraryList();
                safe->notifyLibraryContentsChanged();
                safe->setEditorBaseline();
                safe->updateStatus(
                    juce::String::fromUTF8(
                        "音色をライブラリから削除しました"));
            });
    }

    void importLibraryFile() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("音色ライブラリを取り込む"),
            {},
            "*.mgstc;*.dat");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto text = chooser.getResult().loadFileAsString();
        const auto source = utf8Text(text);
        if (mgstc::engine::detectMgstcFileKind(source)
            == mgstc::engine::MgstcPortableKind::ToneSet) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "ライブラリ管理のインポートで読み込んでください"));
            return;
        }
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "共有ライブラリを更新できません"));
            return;
        }
        std::string error;
        const auto imported_ids = library_.importSerialized(
            source, unixTimeNow(), &error);
        if (!imported_ids) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "対応する音色ライブラリを読み込めませんでした"));
            return;
        }
        std::optional<std::uint64_t> first_scc;
        for (const auto id : *imported_ids) {
            const auto* imported = library_.find(id);
            if (imported
                && imported->category
                    == mgstc::engine::TimbreCategory::Scc) {
                first_scc = id;
                break;
            }
        }
        if (first_scc) {
            selected_library_id_ = first_scc;
        }
        refreshLibraryList();
        if (first_scc && selected_library_id_) {
            selectLibraryEntryFromList();
        }
        if (!persistLibrary()) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "音色は追加されましたが、ローカルファイルを更新できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        updateStatus(
            juce::String(static_cast<int>(imported_ids->size()))
            + juce::String::fromUTF8(
                "件の音色を取り込みました（同名は自動改名）"));
    }

    void exportSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8("ライブラリ書出"),
                juce::String::fromUTF8(
                    "書き出す音色を一覧から選択してください"));
            return;
        }
        const auto id = *selected_library_id_;
        std::optional<std::string> contents;
        {
            ScopedLibraryIpcLock lock(
                library_lock_);
            if (!lock.isLocked() || !reloadLibraryFromDisk()) {
                showError(
                    juce::String::fromUTF8("ライブラリ書出"),
                    juce::String::fromUTF8(
                        "共有ライブラリを読み直せません"));
                return;
            }
            contents = library_.serializeEntry(id);
            if (!contents) {
                selected_library_id_.reset();
                refreshLibraryList();
                showError(
                    juce::String::fromUTF8("ライブラリ書出"),
                    juce::String::fromUTF8(
                        "選択音色は他の画面で削除されています"));
                return;
            }
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8("選択音色を書き出す"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("scc-timbre.mgstc"),
            "*.mgstc");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        if (!chooser.getResult().replaceWithData(
                contents->data(), contents->size())) {
            showError(
                juce::String::fromUTF8("ライブラリ書出"),
                juce::String::fromUTF8(
                    "音色ライブラリファイルを書き出せませんでした"));
            return;
        }
        updateStatus(
            juce::String::fromUTF8("選択音色を書き出しました"));
    }

    void applyPreset() {
        if (!hasPresetSelection()) {
            updateStatus(
                juce::String::fromUTF8(
                    "プリセットを選んでから適用してください"));
            return;
        }
        const auto candidate = makePresetCandidate();
        dismissPreviewState(false);
        commitWave(candidate);
    }

    [[nodiscard]] SccWaveform makePresetCandidate() const {
        auto mergeAndApplyRange =
            [this](SccWaveform generated) {
                if (merge_enabled_.getToggleState()) {
                    generated = mgstc::engine::mergeSccWaveforms(
                        scc_wave_,
                        generated,
                        {
                            .amount = merge_amount_.getValue() / 100.0,
                            .auto_phase = auto_phase_.getToggleState(),
                            .allow_polarity_inversion =
                                polarity_.getToggleState(),
                            .preserve_volume =
                                preserve_volume_.getToggleState(),
                        })
                        .waveform;
                }
                return mgstc::engine::applySccWaveformRange(
                    scc_wave_, generated, selectedApplyRange());
            };
        if (isRandomPresetSelected() && random_preset_recipe_) {
            return mergeAndApplyRange(
                mgstc::engine::generateSccRandomPreset(
                    *random_preset_recipe_));
        }
        auto generated = mgstc::engine::generateSccPreset(
            selectedPreset(), selectedHarmonic());
        if (preset_flip_h_.getToggleState()) {
            generated = mgstc::engine::mirrorSccWaveform(generated);
        }
        if (preset_flip_v_.getToggleState()) {
            generated = mgstc::engine::invertSccWaveform(generated);
        }
        return mergeAndApplyRange(std::move(generated));
    }

    [[nodiscard]] SccWaveform makePresetPreviewWave() const {
        if (isRandomPresetSelected() && random_preset_recipe_) {
            return mgstc::engine::generateSccRandomPreset(
                *random_preset_recipe_);
        }
        auto generated = mgstc::engine::generateSccPreset(
            selectedPreset(), selectedHarmonic());
        if (preset_flip_h_.getToggleState()) {
            generated = mgstc::engine::mirrorSccWaveform(generated);
        }
        if (preset_flip_v_.getToggleState()) {
            generated = mgstc::engine::invertSccWaveform(generated);
        }
        return generated;
    }

    [[nodiscard]] mgstc::engine::SccApplyRange
    previewApplyRange() const noexcept {
        return selectedApplyRange();
    }

    [[nodiscard]] juce::String randomPresetDescription() const {
        if (!random_preset_recipe_) {
            return juce::String::fromUTF8("Random");
        }
        constexpr std::array<const char*, 6> preset_names{
            "Sine", "Square", "Triangle", "Saw",
            "Pulse 25%", "Pulse 12.5%"};
        constexpr std::array<const char*, 5> harmonic_names{
            "1x", "1.5x", "2x", "3x", "4x"};
        juce::String result = juce::String::fromUTF8("Random: ");
        for (std::size_t index = 0;
             index < random_preset_recipe_->stage_count;
             ++index) {
            if (index != 0) {
                result += " + ";
            }
            const auto& stage = random_preset_recipe_->stages[index];
            result += preset_names[static_cast<std::size_t>(stage.preset)];
            result += " ";
            result += harmonic_names[static_cast<std::size_t>(stage.harmonic)];
            if (stage.flip_horizontal) {
                result += "/左右";
            }
            if (stage.flip_vertical) {
                result += "/上下";
            }
            if (index != 0) {
                result += "/M";
                result += juce::String(
                    juce::roundToInt(stage.merge.amount * 100.0));
                result += "%";
                if (stage.merge.auto_phase) {
                    result += "/位相";
                }
                if (stage.merge.allow_polarity_inversion) {
                    result += "/極性";
                }
                if (stage.merge.preserve_volume) {
                    result += "/音量";
                }
            }
        }
        const char* range = selectedApplyRange()
                == mgstc::engine::SccApplyRange::LeftHalf
            ? "／左半分"
            : selectedApplyRange()
                    == mgstc::engine::SccApplyRange::RightHalf
                ? "／右半分"
                : "／全体";
        return result + juce::String::fromUTF8(range);
    }

    // プリセットが未選択の間は候補波形を作らず、適用もできない状態にする。
    void clearPresetSelectionState() {
        preview_wave_ = scc_wave_;
        dismissPreviewState(true);
        preset_preview_.clear();
        apply_preset_.setEnabled(false);
    }

    void refreshPresetPreview(bool audition = true) {
        if (!hasPresetSelection()) {
            clearPresetSelectionState();
            return;
        }
        if (isRandomPresetSelected() && !random_preset_recipe_) {
            rollRandomPresetRecipe();
        }
        apply_preset_.setEnabled(true);
        preview_wave_ = makePresetCandidate();
        preview_active_ = true;
        // プリセット選択直後は候補(B)を鍵盤でも確認できる状態にする。
        // A/Bボタンの次の操作は原音(A)への切り替えとなる。
        ab_keyboard_plays_b_ = true;
        ab_next_plays_b_ = false;
        cancel_preview_.setEnabled(true);
        ab_audition_.setEnabled(true);
        updateAbAuditionButton();
        preset_preview_.setWaveform(makePresetPreviewWave());
        graph_.setApplyRange(previewApplyRange());
        graph_.setPreview(scc_wave_, preview_wave_);
        if (audition && engine_ready_) {
            static_cast<void>(auditionAfterEdit(&preview_wave_));
        }
        if (isRandomPresetSelected()) {
            updateStatus(
                randomPresetDescription()
                + juce::String::fromUTF8(
                    " をプレビュー中（再抽選／適用／取消）"));
        } else {
            updateStatus(
                merge_enabled_.getToggleState()
                    ? juce::String::fromUTF8(
                        "マージ候補をプレビュー中（適用／取消）")
                    : juce::String::fromUTF8(
                        "プリセット候補をプレビュー中（適用／取消）"));
        }
    }

    void cancelPreview() {
        if (!preview_active_) {
            return;
        }
        dismissPreviewState(true);
        graph_.setWaveform(scc_wave_);
        updateDefinitionPreview();
        if (immediate_audition_.getToggleState()) {
            static_cast<void>(auditionAfterEdit());
        } else {
            stopNote();
            static_cast<void>(configureEngine(false));
        }
        updateStatus(
            juce::String::fromUTF8("プレビューを取り消しました"));
    }

    void auditionAbCompare() {
        if (!preview_active_ || !engine_ready_) {
            return;
        }
        const bool play_b = ab_next_plays_b_;
        const SccWaveform* wave =
            play_b ? &preview_wave_ : &scc_wave_;
        if (!auditionOneSecond(wave)) {
            updateStatus(
                juce::String::fromUTF8(
                    "A/B試聴を開始できませんでした"));
            return;
        }
        ab_keyboard_plays_b_ = play_b;
        ab_next_plays_b_ = !play_b;
        updateAbAuditionButton();
        updateStatus(
            (play_b
                 ? juce::String::fromUTF8("B 候補を試聴中: ")
                 : juce::String::fromUTF8("A 原音を試聴中: "))
            + midiNoteName(last_audition_note_));
    }

    void dismissPreviewState(bool keep_graph_overlay_clear) {
        preview_active_ = false;
        ab_keyboard_plays_b_ = false;
        ab_next_plays_b_ = true;
        cancel_preview_.setEnabled(false);
        ab_audition_.setEnabled(false);
        updateAbAuditionButton();
        graph_.setApplyRange(mgstc::engine::SccApplyRange::All);
        if (keep_graph_overlay_clear) {
            graph_.clearPreviewOverlay();
        }
    }

    void updateAbAuditionButton() {
        const auto tip = !preview_active_
            ? juce::String::fromUTF8(
                  "候補があるとき、確定波形(A)と候補(B)を交互に試聴します")
            : (ab_next_plays_b_
                   ? juce::String::fromUTF8(
                         "次は B（候補）を試聴します")
                   : juce::String::fromUTF8(
                         "次は A（確定）を試聴します"));
        ab_audition_.setButtonText(
            !preview_active_
                ? "A/B"
                : abNextSideButtonText(!ab_next_plays_b_));
        ab_audition_.setTooltip(tip);
        ab_audition_.setTitle(tip);
        ab_audition_.setDescription(tip);
    }

    [[nodiscard]] const SccWaveform* keyboardPreviewWave() const noexcept {
        return preview_active_ && ab_keyboard_plays_b_
            ? &preview_wave_
            : nullptr;
    }

    void updatePresetModeControlState() {
        const bool random = isRandomPresetSelected();
        random_reroll_.setVisible(random);
        random_reroll_.setEnabled(random);
        harmonic_.setEnabled(!random);
        apply_range_.setEnabled(true);
        merge_enabled_.setEnabled(true);
        preset_flip_h_.setEnabled(!random);
        preset_flip_v_.setEnabled(!random);
        updateMergeControlState();
        resized();
    }

    void updateMergeControlState() {
        const auto enabled =
            merge_enabled_.getToggleState();
        merge_amount_.setEnabled(enabled);
        auto_phase_.setEnabled(enabled);
        polarity_.setEnabled(enabled);
        preserve_volume_.setEnabled(enabled);
    }

    bool closeNumericHelp() {
        if (!numeric_help_ || !numeric_help_->isVisible()) return false;
        numeric_help_->setVisible(false);
        return true;
    }

    void showNumericHelp() {
        // A regular overlay: no modal state and no focus transfer from the input.
        if (numeric_help_ && numeric_help_->isVisible()) { closeNumericHelp(); return; }
        numeric_help_ = std::make_unique<SccNumericHelp>();
        const auto anchor = getLocalArea(&numeric_help_button_, numeric_help_button_.getLocalBounds());
        const auto width = juce::jmin(UiScale::sx(540), getWidth() - UiLayout::panelPad * 2);
        const auto height = juce::jmin(UiScale::sx(540), getHeight() - UiLayout::panelPad * 2);
        numeric_help_->setBounds(juce::jlimit(UiLayout::panelPad,
            juce::jmax(UiLayout::panelPad, getWidth() - width - UiLayout::panelPad), anchor.getX()),
            juce::jlimit(UiLayout::panelPad,
                juce::jmax(UiLayout::panelPad, getHeight() - height - UiLayout::panelPad), anchor.getY() - height),
            width, height);
        addAndMakeVisible(*numeric_help_);
        numeric_help_->toFront(false);
    }

    void finishNumericEdit() { numeric_edit_active_ = false; }

    void syncNumericControls(const juce::String& text = {}) {
        numeric_display_resolution_ = numeric_state_.resolution;
        numeric_resolution_.setSelectedId(numeric_state_.resolution, juce::dontSendNotification);
        numeric_input_.setText(text.isEmpty() ? juce::String(numeric_state_.text()) : text, false);
        numeric_last_text_ = numeric_input_.getText();
        numeric_copy_.setEnabled(true);
    }

    void numericError(SccNumericError error) {
        const char* message = "数値波形を解析できません";
        switch (error) {
        case SccNumericError::Empty: message = "数値波形が空です（1～32個の整数を入力してください）"; break;
        case SccNumericError::InvalidResolution: message = "数値波形の分解能が不正です"; break;
        case SccNumericError::InvalidCharacter: message = "数値波形式に使用できない文字があります"; break;
        case SccNumericError::OutOfRange: message = "数値が選択した分解能の範囲外です"; break;
        case SccNumericError::TooManyValues: message = "数値波形は32個までです"; break;
        case SccNumericError::UnsupportedFormat: message = "未対応の数値波形共有形式です"; break;
        case SccNumericError::InvalidSyntax: message = "波形式が未完成か、括弧・補間演算子の接続が不正です"; break;
        case SccNumericError::TooDeep: message = "括弧の入れ子が上限を超えています"; break;
        case SccNumericError::InputTooLong: message = "数値波形式が長すぎます"; break;
        default: break;
        }
        updateStatus(juce::String::fromUTF8(message));
    }

    void applyNumericState(const SccNumericWave& state, const juce::String& text,
                           bool merge, bool sync_controls) {
        const auto wave = state.waveform();
        const bool wave_changed = wave != scc_wave_;
        const bool had_preview = preview_active_ || scale_previewing_;
        dismissPreviewState(false);
        scale_previewing_ = false;
        numeric_state_ = state;
        numeric_display_resolution_ = state.resolution;
        scc_wave_ = wave;
        if (sync_controls) syncNumericControls(text);
        graph_.setWaveform(scc_wave_);
        updateDefinitionPreview();
        history_.erase(history_.begin() + static_cast<std::ptrdiff_t>(history_cursor_ + 1), history_.end());
        const WaveHistory entry{scc_wave_, numeric_state_, text};
        if (merge && history_cursor_ > 0) history_[history_cursor_] = entry;
        else {
            history_.push_back(entry);
            if (history_.size() > 257) history_.erase(history_.begin());
            else ++history_cursor_;
        }
        updateHistoryButtons();
        numeric_copy_.setEnabled(true);
        if (wave_changed || had_preview) {
            const bool audition = wave_changed && immediate_audition_.getToggleState();
            if (configureEngine(audition) && audition) armOneSecondPreview();
            if (wave_changed) publishOwnedSnapshot();
        }
        updateStatus(juce::String::fromUTF8("数値波形を更新しました"));
    }

    void numericTextChanged() {
        const auto text = numeric_input_.getText();
        if (text == numeric_last_text_) return;
        numeric_last_text_ = text;
        const auto parsed = parseSccNumericWave(text.toStdString(), numeric_resolution_.getSelectedId(), true);
        numeric_copy_.setEnabled(parsed.value.has_value());
        if (parsed.header_resolution) {
            numeric_display_resolution_ = *parsed.header_resolution;
            numeric_resolution_.setSelectedId(*parsed.header_resolution, juce::dontSendNotification);
        }
        if (parsed.incomplete) {
            finishNumericEdit();
            updateStatus(juce::String::fromUTF8("SCCWAVヘッダを受け付けました。波形式を続けて入力してください"));
            return;
        }
        if (!parsed.value) { finishNumericEdit(); numericError(parsed.error); return; }
        if (parsed.value->resolution == numeric_state_.resolution
            && parsed.value->values == numeric_state_.values
            && text.removeCharacters(" ") == juce::String(numeric_state_.text()).removeCharacters(" ")) {
            // Space delimiters finish numeric edits without an extra undo step.
            numeric_state_ = *parsed.value;
            history_[history_cursor_].numeric = numeric_state_;
            history_[history_cursor_].text = text;
            updateStatus(juce::String::fromUTF8("数値波形は有効です"));
            return;
        }
        const bool merge = numeric_edit_active_
            && parsed.value->values.size() == numeric_state_.values.size();
        applyNumericState(*parsed.value, text, merge, false);
        numeric_edit_active_ = true;
    }

    void changeNumericResolution() {
        finishNumericEdit();
        const auto parsed = parseSccNumericWave(numeric_input_.getText().toStdString(), numeric_display_resolution_, true);
        if (parsed.incomplete && parsed.header_resolution) {
            auto text = numeric_input_.getText().toStdString();
            text.replace(parsed.header_resolution_offset, parsed.header_resolution_length,
                std::to_string(numeric_resolution_.getSelectedId()));
            numeric_input_.setText(juce::String(text), false);
            numeric_last_text_ = numeric_input_.getText();
            numeric_display_resolution_ = numeric_resolution_.getSelectedId();
            return;
        }
        if (!parsed.value) {
            numeric_display_resolution_ = parsed.header_resolution.value_or(numeric_display_resolution_);
            numeric_resolution_.setSelectedId(numeric_display_resolution_, juce::dontSendNotification);
            numericError(parsed.error);
            return;
        }
        const auto resolution = numeric_resolution_.getSelectedId();
        if (resolution == numeric_state_.resolution) return;
        const auto next = parsed.value->requantized(resolution);
        applyNumericState(next, juce::String(next.text()), false, true);
    }

    void pasteNumericText(const juce::String& text) {
        finishNumericEdit();
        const auto parsed = parseSccNumericWave(text.toStdString(), numeric_resolution_.getSelectedId(), true);
        if (parsed.incomplete && parsed.header_resolution) {
            numeric_display_resolution_ = *parsed.header_resolution;
            numeric_resolution_.setSelectedId(*parsed.header_resolution, juce::dontSendNotification);
            numeric_input_.setText(text, false);
            numeric_last_text_ = text;
            numeric_copy_.setEnabled(false);
            updateStatus(juce::String::fromUTF8("波形式を続けて入力してください"));
            return;
        }
        if (!parsed.value) { numericError(parsed.error); return; }
        if (*parsed.value == numeric_state_ && text == numeric_input_.getText()) return;
        applyNumericState(*parsed.value, juce::String(parsed.value->text()), false, true);
    }

    void commitWave(const SccWaveform& waveform) {
        finishNumericEdit();
        dismissPreviewState(false);
        scale_previewing_ = false;
        if (waveform == scc_wave_) {
            graph_.setWaveform(scc_wave_);
            updateDefinitionPreview();
            // 縦スケール100%でもドラッグ中の一時試聴を確定音色へ戻す。
            if (engine_ready_) {
                static_cast<void>(configureEngine(false));
            }
            publishOwnedSnapshot();
            return;
        }
        scc_wave_ = waveform;
        numeric_state_ = SccNumericWave::fromWaveform(scc_wave_);
        syncNumericControls();
        graph_.setWaveform(scc_wave_);
        updateDefinitionPreview();
        history_.erase(
            history_.begin()
                + static_cast<std::ptrdiff_t>(history_cursor_ + 1),
            history_.end());
        history_.push_back({scc_wave_, numeric_state_, numeric_input_.getText()});
        if (history_.size() > 257) {
            history_.erase(history_.begin());
        } else {
            ++history_cursor_;
        }
        updateHistoryButtons();
        const bool audition = immediate_audition_.getToggleState();
        const auto refreshed = configureEngine(audition);
        if (audition && refreshed) {
            armOneSecondPreview();
        }
        updateStatus(
            refreshed
                ? juce::String::fromUTF8("波形を更新しました")
                : juce::String::fromUTF8(
                    "音源への波形反映を待機できませんでした"));
        publishOwnedSnapshot();
    }

    void restoreHistory() {
        finishNumericEdit();
        const bool wave_changed = scc_wave_ != history_[history_cursor_].waveform;
        const bool had_preview = preview_active_ || scale_previewing_;
        dismissPreviewState(false);
        scale_previewing_ = false;
        scc_wave_ = history_[history_cursor_].waveform;
        numeric_state_ = history_[history_cursor_].numeric;
        syncNumericControls(history_[history_cursor_].text);
        graph_.setWaveform(scc_wave_);
        updateDefinitionPreview();
        updateHistoryButtons();
        if (wave_changed || had_preview) {
            const bool audition = wave_changed && immediate_audition_.getToggleState();
            if (configureEngine(audition) && audition) armOneSecondPreview();
        }
        updateStatus(
            juce::String::fromUTF8("履歴から波形を復元しました"));
        if (wave_changed) publishOwnedSnapshot();
    }

    void undo() {
        if (history_cursor_ == 0) {
            return;
        }
        --history_cursor_;
        restoreHistory();
    }

    void redo() {
        if (history_cursor_ + 1 >= history_.size()) {
            return;
        }
        ++history_cursor_;
        restoreHistory();
    }

    void updateHistoryButtons() {
        undo_.setEnabled(history_cursor_ > 0);
        redo_.setEnabled(history_cursor_ + 1 < history_.size());
    }

    void clearEngineVoices() {
        for (std::uint8_t channel = 0; channel < 5; ++channel) {
            static_cast<void>(session_.audition().noteOff(static_cast<std::uint8_t>(
                        kSccTrack + channel)));
        }
        static_cast<void>(voice_allocator_.allNotesOff());
    }

    void silenceAllVoices() {
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        if (usesCompositeAudition()) {
            link_.owned_audition.stop_preview();
        }
        clearEngineVoices();
    }

    [[nodiscard]] bool usesCompositeAudition() const noexcept {
        return owned_edit_snapshot_.has_value()
            && link_.owned_audition.ready();
    }

    void applyHostCapabilities() {
        const auto caps = session_.snapshot().capabilities;
        if (!caps.spectrum_analyzer && !caps.spectrogram) {
            greyOutHostControl(spectrogram_);
        }
        if (!caps.independent_scc_opll_workbench) {
            open_composite_.setVisible(false);
            open_opll_.setVisible(false);
        }
        if (!caps.tone_library) {
            greyOutHostControl(library_filter_);
            greyOutHostControl(library_set_filter_);
            greyOutHostControl(library_tag_filter_);
            greyOutHostControl(tag_manage_);
            greyOutHostControl(favorite_only_);
            greyOutHostControl(library_ab_);
            greyOutHostControl(library_sort_);
            greyOutHostControl(library_list_);
            greyOutHostControl(library_load_);
            greyOutHostControl(library_delete_);
            greyOutHostControl(library_rename_);
        }
    }

    bool previewOwnedWave(const SccWaveform& wave,
        std::optional<std::uint8_t> note = {}, bool one_second = false) {
        if (!owned_edit_snapshot_ || !link_.owned_audition.preview) return false;
        auto snapshot = *owned_edit_snapshot_;
        for (std::size_t index = 0; index < wave.size(); ++index)
            snapshot.scc_waveform[index] = static_cast<std::uint8_t>(wave[index]);
        if (link_.owned_audition.set_whole_composite)
            link_.owned_audition.set_whole_composite(performance_keyboard_.wholeComposite());
        owned_preview_snapshot_ = snapshot;
        return link_.owned_audition.preview(snapshot, note, one_second);
    }

    bool configureEngine(
        bool retrigger,
        const SccWaveform* preview = nullptr) {
        if (usesCompositeAudition()) {
            juce::ignoreUnused(retrigger);
            if (preview) return previewOwnedWave(*preview);
            publishOwnedSnapshot();
            link_.owned_audition.sync_program();
            return true;
        }
        MGSTC_UI_ACTIVITY("scc: configureEngine (shared program)");
        clearEngineVoices();
        engine_holds_temporary_program_ = (preview != nullptr);
        const auto& waveform = preview != nullptr ? *preview : scc_wave_;
        const auto shared = session_.snapshot();
        SharedAuditionRequest request;
        request.scc = &waveform;
        request.opll = &shared.shared_opll_patch;
        request.retrigger = retrigger;
        request.track = kSccTrack;
        request.note = last_audition_note_;
        request.commit_scc = preview == nullptr;
        const auto configured = session_.audition().submitShared(request);
        if (configured && preview == nullptr) {
            const auto applied = session_.snapshot();
            applied_shared_scc_revision_ = applied.shared_scc_revision;
            applied_shared_opll_revision_ = applied.shared_opll_revision;
        }
        return configured;
    }

    void startPerformanceNote(std::uint8_t note) {
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        if (usesCompositeAudition()) {
            if (owned_preview_snapshot_ && link_.owned_audition.preview) {
                static_cast<void>(link_.owned_audition.preview(*owned_preview_snapshot_, note, false));
                return;
            }
            publishOwnedSnapshot();
            link_.owned_audition.note_on(note);
            return;
        }
        if (!engine_ready_) {
            return;
        }
        if (preview_active_) {
            // A/Bで現在選ばれている側を鍵盤でも確認する。
            // Polyの追加ノートでは hardReset しない。
            if (voice_allocator_.activeVoiceCount() == 0
                && !configureEngine(false, keyboardPreviewWave())) {
                return;
            }
        } else if (
            engine_holds_temporary_program_
            && !keep_temporary_program_on_note_on_
            && !configureEngine(false)) {
            // 一時試聴（1秒／A/B）が残っていると鍵盤が未確定音色を
            // 鳴らすため、プレビュー中以外は確定へ戻す。
            // 波形ドラッグ中の張り直しでは一時波形を維持する。
            return;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kSccTrack + assignment.channel);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
            return;
        }
    }

    void stopPerformanceNote(std::uint8_t note) {
        audition_stop_time_ms_.reset();
        if (usesCompositeAudition()) {
            link_.owned_audition.note_off(note);
            return;
        }
        const auto channel = voice_allocator_.noteOff(note);
        if (!channel) {
            return;
        }
        static_cast<void>(session_.audition().noteOff(static_cast<std::uint8_t>(kSccTrack + *channel)));
    }

    void stopNote() {
        silenceAllVoices();
        if (preview_active_) {
            // 現在のA/B側を維持し、続けて鍵盤で確認できるようにする。
            static_cast<void>(configureEngine(
                false, keyboardPreviewWave()));
        } else if (engine_holds_temporary_program_) {
            static_cast<void>(configureEngine(false));
        }
        updateStatus(juce::String::fromUTF8("発音を停止しました"));
    }

    [[nodiscard]] bool auditionOneSecond(
        const SccWaveform* preview = nullptr) {
        if (usesCompositeAudition()) {
            if (preview) {
                if (!previewOwnedWave(*preview, last_audition_note_, true)) return false;
                armOneSecondPreview();
                return true;
            }
            publishOwnedSnapshot();
            link_.owned_audition.one_second();
            armOneSecondPreview();
            return true;
        }
        if (!engine_ready_ || !configureEngine(true, preview)) {
            return false;
        }
        armOneSecondPreview();
        return true;
    }

    [[nodiscard]] bool auditionAfterEdit(
        const SccWaveform* preview = nullptr) {
        if (usesCompositeAudition()) {
            if (preview) {
                if (immediate_audition_.getToggleState()) return auditionOneSecond(preview);
                return previewOwnedWave(*preview);
            }
            publishOwnedSnapshot();
            if (immediate_audition_.getToggleState()) {
                link_.owned_audition.one_second();
                armOneSecondPreview();
            } else {
                link_.owned_audition.sync_program();
            }
            return true;
        }
        if (immediate_audition_.getToggleState()) {
            return auditionOneSecond(preview);
        }
        // 即時発声OFFでも候補／確定をエンジンへ載せ、鍵盤で確認できる
        // ようにする。共有SCC波形は確定時だけ更新する。
        if (preview != nullptr) {
            return configureEngine(false, preview);
        }
        return configureEngine(false);
    }

    void armOneSecondPreview() {
        performance_keyboard_.showPreviewNote(last_audition_note_);
        audition_stop_time_ms_ =
            juce::Time::getMillisecondCounterHiRes() + 1000.0;
    }

    void timerCallback() override {
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        if (++settings_poll_ticks_ >= 30) {
            settings_poll_ticks_ = 0;
            immediate_audition_.setToggleState(
                loadSccImmediateAuditionSetting(),
                juce::dontSendNotification);
            const auto shared_note =
                loadLastAuditionNoteSetting();
            if (!performance_keyboard_.hasActiveNote()
                && shared_note != last_audition_note_) {
                last_audition_note_ = shared_note;
            }
        }
        if (audition_stop_time_ms_
            && juce::Time::getMillisecondCounterHiRes()
                >= *audition_stop_time_ms_) {
            silenceAllVoices();
            if (preview_active_) {
                static_cast<void>(configureEngine(
                    false, keyboardPreviewWave()));
            } else if (engine_holds_temporary_program_) {
                static_cast<void>(configureEngine(false));
            }
        }
    }

    void updateStatus(const juce::String& text) {
        status_.setText(text, juce::dontSendNotification);
    }

    EditorOpenCallback open_editor_;
    SpectrogramOpenCallback open_spectrogram_;
    SccToOpllCallback convert_scc_to_opll_;
    TagManagementCallback manage_tags_;
    LibrariesChangedCallback libraries_changed_;
    EditorSession& session_;
    EditorLink& link_;
    std::uint64_t ui_scale_listener_{};
    juce::TooltipWindow tooltip_window_;
    SwitchLookAndFeel switch_look_and_feel_;
    bool envelope_context_{};
    std::optional<mgstc::engine::SavedTimbreReference> owned_edit_snapshot_;
    std::optional<mgstc::engine::SavedTimbreReference> owned_preview_snapshot_;
    SccWaveform scc_wave_{};
    std::optional<int> ui_scale_session_override_;
    struct WaveHistory {
        SccWaveform waveform;
        SccNumericWave numeric;
        juce::String text;
    };
    SccNumericWave numeric_state_;
    int numeric_display_resolution_{256};
    bool numeric_edit_active_{};
    juce::String numeric_last_text_;
    juce::ComboBox numeric_resolution_;
    SccNumericTextEditor numeric_input_;
    juce::TextButton numeric_help_button_;
    std::unique_ptr<SccNumericHelp> numeric_help_;
    juce::DrawableButton numeric_copy_{"SCC numeric copy", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton numeric_paste_{"SCC numeric paste", juce::DrawableButton::ImageOnButtonBackground};
    juce::Component waveform_content_;
    SccEditorViewport waveform_viewport_;
    SccEditorCanvas editor_canvas_;
    SccEditorViewport editor_viewport_;
    std::vector<WaveHistory> history_;
    std::size_t history_cursor_{};
    juce::Label title_;
    juce::Label description_;
    juce::DrawableButton load_{
        "load", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton save_{
        "save", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton paste_{
        "paste", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton copy_{
        "copy", juce::DrawableButton::ImageOnButtonBackground};
    juce::TextButton import_wave_;
    juce::TextButton import_audacity_;
    EditorNavigationButton open_opll_{1};
    EditorNavigationButton open_composite_{0};
    juce::TextButton spectrogram_;
    juce::DrawableButton convert_to_opll_{
        "convert-to-opll",
        juce::DrawableButton::ImageOnButtonBackground};
    juce::ComboBox preset_;
    PresetWavePreview preset_preview_;
    juce::TextButton random_reroll_;
    juce::Slider harmonic_;
    juce::ComboBox apply_range_;
    juce::ToggleButton merge_enabled_;
    juce::Slider merge_amount_;
    juce::ToggleButton auto_phase_;
    juce::ToggleButton polarity_;
    juce::ToggleButton preserve_volume_;
    juce::ToggleButton preset_flip_h_;
    juce::ToggleButton preset_flip_v_;
    juce::TextButton apply_preset_;
    juce::TextButton cancel_preview_;
    juce::DrawableButton undo_{
        "undo", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton redo_{
        "redo", juce::DrawableButton::ImageOnButtonBackground};
    juce::TextButton ab_audition_;
    juce::DrawableButton average_{
        "average", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton normalize_{
        "normalize", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton invert_{
        "invert", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton shift_up_{
        "shift up", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton rotate_left_{
        "phase left", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton rotate_right_{
        "phase right", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton shift_down_{
        "shift down", juce::DrawableButton::ImageOnButtonBackground};
    juce::Slider vertical_scale_;
    juce::Label scale_reset_;
    juce::TextButton background_load_;
    juce::TextButton background_clear_;
    juce::ToggleButton background_visible_;
    juce::Label background_opacity_label_;
    juce::Slider background_opacity_;
    juce::Label background_x_label_;
    juce::Slider background_x_;
    juce::Label background_y_label_;
    juce::Slider background_y_;
    juce::Label background_w_label_;
    juce::Slider background_width_;
    juce::Label background_h_label_;
    juce::Slider background_height_;
    juce::DrawableButton immediate_audition_{
        "immediate audition",
        juce::DrawableButton::ImageOnButtonBackground};
    SccWaveGraph graph_;
    juce::Rectangle<int> editor_panel_bounds_;
    juce::Rectangle<int> library_panel_bounds_;
    juce::Label library_title_;
    juce::ComboBox library_list_;
    juce::TextEditor library_filter_;
    juce::ComboBox library_set_filter_;
    EditorSetFilterState set_filter_state_;
    juce::TextButton library_tag_filter_;
    juce::TextButton tag_manage_;
    juce::ToggleButton favorite_only_;
    juce::TextButton library_ab_;
    juce::ComboBox library_sort_;
    juce::TextEditor name_;
    juce::TextButton tags_;
    juce::TextEditor memo_;
    juce::ToggleButton favorite_;
    juce::TextButton library_new_;
    juce::TextButton library_load_;
    juce::TextButton library_save_;
    juce::TextButton library_save_as_;
    juce::TextButton library_rename_;
    juce::TextButton library_delete_;
    juce::TextButton library_import_;
    juce::TextButton library_export_;
    juce::Label mgsc_title_;
    juce::Label output_number_label_;
    juce::TextEditor output_number_;
    juce::TextEditor mgsc_preview_;
    juce::Label status_;
    juce::DrawableButton settings_{
        "settings", juce::DrawableButton::ImageOnButtonBackground};
    SoundOutputSwitch output_switch_;
    juce::Slider master_volume_;
    juce::Label master_volume_label_;
    PerformanceKeyboard performance_keyboard_;
    mgstc::engine::SequentialVoiceAllocator voice_allocator_{5};
    SccWaveform scale_source_{};
    SccWaveform preview_wave_{};
    std::optional<mgstc::engine::SccRandomPresetRecipe>
        random_preset_recipe_;
    std::uint32_t random_roll_serial_{};
    juce::Image background_image_;
    juce::String background_path_;
    mgstc::engine::TimbreLibrary library_;
    std::vector<std::uint64_t> library_ids_;
    std::optional<std::uint64_t> selected_library_id_;
    std::optional<mgstc::engine::TimbreLibraryEntry>
        library_preview_;
    bool library_ab_next_b_{true};
    std::vector<std::string> selected_tags_;
    std::vector<std::string> selected_filter_tags_;
    mgstc::engine::TimbreLibraryEntry editor_baseline_;
    std::optional<std::uint64_t> editor_baseline_id_;
    juce::InterProcessLock library_lock_{
        "MgsToneCraftTimbreLibraryV1"};
    bool editor_baseline_valid_{};
    bool preview_active_{};
    bool ab_keyboard_plays_b_{};
    bool ab_next_plays_b_{true};
    bool scale_previewing_{};
    bool engine_ready_{};
    bool engine_holds_temporary_program_{};
    bool keep_temporary_program_on_note_on_{};
    std::uint64_t applied_shared_scc_revision_{};
    std::uint64_t applied_shared_opll_revision_{};
    std::optional<std::uint64_t> library_manager_performance_id_;
    std::optional<SccWaveform> library_manager_preview_wave_;
    std::uint8_t last_audition_note_{kPreviewNote};
    int settings_poll_ticks_{};
    std::uint64_t master_volume_revision_{};
    std::optional<double> audition_stop_time_ms_;
};

class OpllScopeComponent final : public juce::Component {
public:
    static constexpr std::size_t kHistorySampleCount = 4096;
    static constexpr std::size_t kMaxSynchronizationCandidates = ScopeSynchronizer::kMaxCandidates;

    void setSynchronized(bool synchronized) {
        synchronized_ = synchronized;
        if (synchronized_) {
            rebuildSynchronizedDisplay();
        } else synchronizer_.reset();
        rebuildWaveformPath();
        repaint();
    }

    void appendFrame(
        const mgstc::engine::OpllScopeFrame& frame,
        std::uint8_t midi_note, bool refresh = true) {
        midi_note = scopeDisplayNote(frame.selection_context, frame.selection_note, midi_note);
        latest_ = frame.samples;
        latest_available_ = true;
        const bool gap = (frame.sequence != 0 && last_frame_sequence_ != 0
                && frame.sequence != last_frame_sequence_ + 1)
            || (frame.sample_end != 0 && last_sample_end_ != 0
                && frame.sample_end != last_sample_end_ + frame.kSampleCount);
        const auto note_generation = frame.guide_track < frame.track_note_generation.size()
            ? frame.track_note_generation[frame.guide_track] : 0;
        if (display_note_ != midi_note || gap
            || frame.program_generation != last_program_generation_
            || frame.selection_context != last_selection_context_
            || note_generation != last_note_generation_) {
            if (display_note_ != midi_note
                || frame.program_generation != last_program_generation_
                || frame.selection_context != last_selection_context_
                || note_generation != last_note_generation_)
                display_urgent_ = true;
            history_size_ = 0;
            history_write_ = 0;
            synchronized_available_ = false;
            synchronizer_.reset();
            display_note_ = midi_note;
        }
        last_frame_sequence_ = frame.sequence;
        last_sample_end_ = frame.sample_end;
        last_program_generation_ = frame.program_generation;
        last_selection_context_ = frame.selection_context;
        last_note_generation_ = note_generation;
        for (const float sample : frame.samples) {
            history_[history_write_] = sample;
            history_write_ =
                (history_write_ + 1) % history_.size();
            history_size_ = std::min(
                history_size_ + 1, history_.size());
        }
        display_pending_ = true;
        if (refresh) refreshDisplay();
    }

    bool refreshDisplayIfDue(double update_started_ms) {
        const bool due = cadence_.shouldRefresh(display_urgent_);
        if (!display_pending_ || !due) return false;
        refreshDisplay();
        cadence_.recordRefresh(juce::Time::getMillisecondCounterHiRes() - update_started_ms);
        return true;
    }

    void refreshDisplay() {
        display_pending_ = display_urgent_ = false;
        if (synchronized_) rebuildSynchronizedDisplay();
        rebuildWaveformPath();
        repaint();
    }

    void resized() override { rebuildWaveformPath(); }

    [[nodiscard]] bool synchronizedDisplayAvailable() const {
        return synchronized_available_;
    }

    void paint(juce::Graphics& graphics) override {
        const auto graph =
            getLocalBounds().toFloat().reduced(0.5F);
        graphics.setColour(juce::Colour(0xFF111920));
        graphics.fillRoundedRectangle(graph, 6.0F);
        graphics.setColour(juce::Colour(0xFF435160));
        graphics.drawRoundedRectangle(graph, 6.0F, 1.0F);

        graphics.setColour(juce::Colour(0xFF34434E));
        const float middle = graph.getCentreY();
        graphics.drawHorizontalLine(
            juce::roundToInt(middle),
            graph.getX() + 1.0F,
            graph.getRight() - 1.0F);
        for (int division = 1; division < 6; ++division) {
            const float x = graph.getX()
                + graph.getWidth()
                    * static_cast<float>(division) / 6.0F;
            graphics.drawVerticalLine(
                juce::roundToInt(x),
                graph.getY() + 1.0F,
                graph.getBottom() - 1.0F);
        }

        const bool available = synchronized_
            ? synchronized_available_
            : latest_available_;
        if (!available) {
            graphics.setColour(juce::Colour(0xFF9BA8B2));
            graphics.drawFittedText(
                synchronized_
                    ? juce::String::fromUTF8(
                          "OPLLを発声すると2周期へ同期した実波形を表示します")
                    : juce::String::fromUTF8(
                          "OPLLを発声すると800サンプルの実波形を表示します"),
                getLocalBounds().reduced(12),
                juce::Justification::centred,
                1);
            return;
        }

        graphics.setColour(juce::Colour(0xFF4DD6B2));
        graphics.strokePath(
            waveform_path_,
            juce::PathStrokeType(
                1.6F,
                juce::PathStrokeType::curved,
                juce::PathStrokeType::rounded));

        graphics.setColour(juce::Colour(0xFF9BA8B2));
        graphics.setFont(UiFonts::dense());
        graphics.drawText(
            juce::String::fromUTF8("表示専用 自動スケール"),
            getLocalBounds().reduced(8).removeFromTop(18),
            juce::Justification::topRight);
    }

private:
    [[nodiscard]] float historySample(std::size_t index) const {
        const auto oldest = (history_write_ + history_.size() - history_size_) % history_.size();
        return history_[(oldest + index) % history_.size()];
    }

    void rebuildSynchronizedDisplay() {
        const double period = scopePeriodSamples(display_note_);
        if (history_size_ < static_cast<std::size_t>(std::ceil(period * 2.0)) + 2) {
            synchronized_available_ = false;
            synchronizer_.reset();
            return;
        }
        synchronized_window_ = synchronizer_.select(history_size_,
            [this](std::size_t index) { return historySample(index); }, period, true, last_sample_end_);
        synchronized_available_ = true;
    }

    void rebuildWaveformPath() {
        const auto graph = getLocalBounds().toFloat().reduced(0.5F);
        const juce::Rectangle<float> bounds{graph.getX() + 2.0F, graph.getY() + 3.0F,
            graph.getWidth() - 4.0F, graph.getHeight() - 6.0F};
        if (synchronized_) {
            waveform_path_.clear();
            if (!synchronized_available_) return;
            const auto sample_at = [this](std::size_t index) { return historySample(index); };
            float peak = std::max(std::abs(scopeSampleLinear(history_size_, sample_at, synchronized_window_.start)),
                std::abs(scopeSampleLinear(history_size_, sample_at, synchronized_window_.start + synchronized_window_.span)));
            for (auto i = static_cast<std::size_t>(std::ceil(synchronized_window_.start));
                static_cast<double>(i) <= synchronized_window_.start + synchronized_window_.span; ++i)
                peak = std::max(peak, std::abs(finiteScopeSample(sample_at(i))));
            const float gain = peak > 0.0001F ? 0.9F / peak : 1.0F;
            buildScopeWindowPath(waveform_path_, bounds, history_size_, sample_at,
                synchronized_window_, gain, true);
        } else {
            const auto sample_at = [this](std::size_t index) { return latest_[index]; };
            const auto peak = scopePeak(latest_.size(), sample_at, 0.0F);
            buildScopePath(waveform_path_, bounds, latest_.size(), sample_at,
                peak > 0.0001F ? 0.9F / peak : 1.0F, true);
        }
    }

    std::array<float, kHistorySampleCount> history_{};
    std::array<
        float,
        mgstc::engine::OpllScopeFrame::kSampleCount>
        latest_{};
    ScopeDisplayCadence cadence_;
    bool display_pending_{}, display_urgent_{true};
    ScopeSynchronizer synchronizer_;
    ScopeWindow synchronized_window_;
    juce::Path waveform_path_;
    std::size_t history_size_{};
    std::size_t history_write_{};
    std::uint64_t last_frame_sequence_{};
    std::uint64_t last_sample_end_{};
    std::uint64_t last_program_generation_{};
    std::uint64_t last_selection_context_{};
    std::uint64_t last_note_generation_{};
    std::uint8_t display_note_{kPreviewNote};
    bool synchronized_{true};
    bool latest_available_{};
    bool synchronized_available_{};
};

class OpllEditorComponent final
    : public juce::Component,
      private juce::Timer {
public:
    friend struct SatelliteEditorParityTestAccess;
    explicit OpllEditorComponent(
        EditorSession& session,
        EditorLink& link,
        EditorOpenCallback open_editor,
        SpectrogramOpenCallback open_spectrogram,
        TagManagementCallback manage_tags,
        bool envelope_context = false,
        LibrariesChangedCallback libraries_changed = {})
        : open_editor_(std::move(open_editor)),
          open_spectrogram_(std::move(open_spectrogram)),
          manage_tags_(std::move(manage_tags)),
          libraries_changed_(std::move(libraries_changed)),
          session_(session),
          link_(link),
          tooltip_window_(this, 450),
          patch_panel_(switch_look_and_feel_),
          performance_keyboard_(session_),
          envelope_context_(envelope_context) {
        setWantsKeyboardFocus(true);
        patch_ = mgstc::engine::defaultOpllPatch();
        history_.push_back(patch_);
        last_audition_note_ = loadLastAuditionNoteSetting();

        title_.setText(
            juce::String::fromUTF8(
                envelope_context_
                    ? "複合音色編集"
                    : "OPLL音色エディタ"),
            juce::dontSendNotification);
        title_.setFont(UiFonts::title());
        addAndMakeVisible(title_);
        configureSettingsButton(
            settings_, [this] {
                performance_keyboard_.showSettingsDialog();
            });
        addAndMakeVisible(settings_);
        output_switch_.bind(session_);
        addAndMakeVisible(output_switch_);
        configureMasterVolumeSlider(
            master_volume_, session_, this);
        master_volume_revision_ =
            session_.snapshot().master_volume_revision;
        addAndMakeVisible(master_volume_);
        configureMasterVolumeLabel(master_volume_label_);
        addAndMakeVisible(master_volume_label_);
        configureImmediateAuditionButton(
            immediate_audition_,
            loadOpllImmediateAuditionSetting(),
            [this] {
                saveOpllImmediateAuditionSetting(
                    immediate_audition_.getToggleState());
                updateStatus(
                    immediate_audition_.getToggleState()
                        ? juce::String::fromUTF8(
                              "OPLLの即時発音をONにしました")
                        : juce::String::fromUTF8(
                              "OPLLの即時発音をOFFにしました"));
            });
        addAndMakeVisible(immediate_audition_);
        description_.setText(
            juce::String::fromUTF8(
                "YM2413オリジナル音色のパラメーターを編集します。"),
            juce::dontSendNotification);
        addAndMakeVisible(description_);

        configureIconButton(
            load_,
            EditorIcon::Open,
            juce::String::fromUTF8("ファイル読込"),
            [this] { loadDefinition(); });
        configureIconButton(
            save_,
            EditorIcon::Save,
            juce::String::fromUTF8("ファイル保存"),
            [this] { saveDefinition(); });
        configureIconButton(
            paste_,
            EditorIcon::Paste,
            juce::String::fromUTF8(
                "貼り付け（音声、WAVファイル、OPLL定義）"),
            [this] { pasteClipboard(); });
        configureIconButton(
            copy_,
            EditorIcon::Copy,
            juce::String::fromUTF8("OPLL定義をコピー"),
            [this] { copyDefinition(); });
        configureIconButton(
            undo_,
            EditorIcon::Undo,
            juce::String::fromUTF8("Undo"),
            [this] { undo(); });
        configureIconButton(
            redo_,
            EditorIcon::Redo,
            juce::String::fromUTF8("Redo"),
            [this] { redo(); });
        configureButton(
            import_wave_,
            juce::String::fromUTF8("WAV変換"),
            juce::String::fromUTF8("WAVファイルからOPLL近似変換"),
            [this] { importWaveFile(); });
        configureButton(
            import_audacity_,
            juce::String::fromUTF8("Audacityから変換"),
            juce::String::fromUTF8(
                "Audacityの選択範囲からOPLL近似変換します。"
                "事前にmod-script-pipeを有効にしてください。"
                "有効中は同じPC上の他のプログラムからも"
                "Audacityを操作できるため、信頼できる環境で"
                "使用してください"),
            [this] { importAudacitySelection(); });
        addAndMakeVisible(patch_panel_);
        patch_panel_.setAuditionNote(last_audition_note_);
        patch_panel_.onChange = [this](bool commit) {
            controlsChanged(commit);
        };
        patch_panel_.onEnvelopeCommit = [this] {
            if (syncing_) return;
            recordHistory();
            updateStatus(juce::String::fromUTF8("OPLL音色を更新しました"));
        };

        constexpr std::array<const char*, 15> names{
            "@0  Violin",
            "@1  Guitar",
            "@2  Piano",
            "@3  Flute",
            "@4  Clarinet",
            "@5  Oboe",
            "@6  Trumpet",
            "@7  Organ",
            "@8  Horn",
            "@9  Synthesizer",
            "@10 Harpsichord",
            "@11 Vibraphone",
            "@12 Synthesizer Bass",
            "@13 Acoustic Bass",
            "@14 Electric Guitar"};
        for (int index = 0; index < 15; ++index) {
            rom_preset_.addItem(names[static_cast<std::size_t>(index)],
                                index + 1);
        }
        rom_preset_.setSelectedId(1, juce::dontSendNotification);
        rom_preset_.setTooltip(
            juce::String::fromUTF8(
                "選択変更だけで固定音色を1秒試聴します"));
        rom_preset_.onChange = [this] {
            if (const auto preset = selectedRomPatch()) {
                static_cast<void>(
                    auditionOneSecond(&*preset));
            }
        };
        addAndMakeVisible(rom_preset_);

        rom_load_.setButtonText(
            juce::String::fromUTF8("編集音色へ読込"));
        rom_load_.setTooltip(
            juce::String::fromUTF8(
                "選択中の固定音色を編集可能な音色へコピーします"));
        rom_load_.onClick = [this] {
            if (const auto preset = selectedRomPatch()) {
                commitPatch(*preset);
                updateStatus(
                    juce::String::fromUTF8(
                        "固定音色を編集音色へ読み込みました"));
            }
        };
        addAndMakeVisible(rom_load_);

        updateAuditionNoteLabels();
        open_composite_.setButtonText(juce::String::fromUTF8("\xE8\xA4\x87\xE5\x90\x88\xE9\x9F\xB3\xE8\x89\xB2"));
        open_composite_.setTooltip(juce::String::fromUTF8(
            "\xE8\xA4\x87\xE5\x90\x88\xE9\x9F\xB3\xE8\x89\xB2\xE3\x82\xA8\xE3\x83\x87\xE3\x82\xA3\xE3\x82\xBF\xE3\x82\x92\xE5\x88\xA5\xE3\x82\xA6\xE3\x82\xA3\xE3\x83\xB3\xE3\x83\x89\xE3\x82\xA6\xE3\x81\xA7\xE9\x96\x8B\xE3\x81\x8D\xE3\x81\xBE\xE3\x81\x99"));
        open_composite_.onClick = [this] {
            if (open_editor_) open_editor_("main", std::nullopt);
        };
        addAndMakeVisible(open_composite_);
        open_scc_.setButtonText(
            juce::String::fromUTF8("SCC音色"));
        open_scc_.setTooltip(
            juce::String::fromUTF8(
                "SCC音色エディタを別ウィンドウで開きます"));
        open_scc_.onClick = [this] {
            open_editor_("scc", std::nullopt);
        };
        addAndMakeVisible(open_scc_);
        configureButton(
            spectrogram_,
            juce::String::fromUTF8("\xE3\x82\xB0\xE3\x83\xA9\xE3\x83\x95"),
            juce::String::fromUTF8(
                "共通スペクトログラムウィンドウを開きます"),
            [this] {
                const auto caps = session_.snapshot().capabilities;
                if (!caps.spectrum_analyzer && !caps.spectrogram) {
                    return;
                }
                if (open_spectrogram_) {
                    open_spectrogram_();
                }
            });
        configureIconButton(
            convert_to_scc_, EditorIcon::Convert,
            juce::String::fromUTF8(
                "現在のOPLL音色をSCC波形として近似変換"),
            [this] { showOpllToSccDialog(); });

        scope_title_.setText(
            juce::String::fromUTF8(
                "emu2413 OPLL実波形 — 2周期／自動スケール"),
            juce::dontSendNotification);
        scope_title_.setFont(UiFonts::heading());
        addAndMakeVisible(scope_title_);
        scope_.setSynchronized(true);
        addAndMakeVisible(scope_);

        output_number_label_.setText(
            juce::String::fromUTF8("一時出力番号"),
            juce::dontSendNotification);
        addAndMakeVisible(output_number_label_);
        UiFonts::styleBodyField(output_number_);
        output_number_.setInputRestrictions(2, "0123456789");
        output_number_.setText("15", false);
        output_number_.setTooltip(
            juce::String::fromUTF8(
                "OPLLオリジナル音色のMGSC出力番号 15～31"));
        output_number_.onTextChange =
            [this] { updateDefinitionPreview(); };
        addAndMakeVisible(output_number_);

        mgsc_title_.setText(
            juce::String::fromUTF8(
                "MGSC @v 定義プレビュー"),
            juce::dontSendNotification);
        mgsc_title_.setFont(UiFonts::heading());
        addAndMakeVisible(mgsc_title_);
        mgsc_preview_.setMultiLine(true);
        mgsc_preview_.setReadOnly(true);
        mgsc_preview_.setWantsKeyboardFocus(false);
        mgsc_preview_.setFont(UiFonts::mono());
        addAndMakeVisible(mgsc_preview_);

        library_title_.setText(
            juce::String::fromUTF8("音色ライブラリ"),
            juce::dontSendNotification);
        library_title_.setFont(UiFonts::heading());
        addAndMakeVisible(library_title_);
        library_filter_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("名前・タグ・メモを検索"),
            juce::Colour(0xFF7F8993));
        library_filter_.setTooltip(
            juce::String::fromUTF8("OPLL音色ライブラリを絞り込みます"));
        library_filter_.onTextChange =
            [this] { refreshLibraryList(); };
        UiFonts::styleBodyField(library_filter_);
        addAndMakeVisible(library_filter_);
        library_tag_filter_.setButtonText(
            juce::String::fromUTF8("タグで絞り込み"));
        library_tag_filter_.setTooltip(
            juce::String::fromUTF8(
                "保存済み音色で使われているタグを複数選択します"));
        library_tag_filter_.onClick = [this] {
            showLibraryTagFilter();
        };
        addAndMakeVisible(library_tag_filter_);
        tag_manage_.setButtonText(
            juce::String::fromUTF8("ライブラリ管理"));
        tag_manage_.setTooltip(
            juce::String::fromUTF8(
                "音色ライブラリの一覧・複製・削除・タグ管理を行います"));
        tag_manage_.onClick = [this] {
            if (!session_.snapshot().capabilities.tone_library) {
                return;
            }
            if (manage_tags_) {
                manage_tags_(this);
            }
        };
        addAndMakeVisible(tag_manage_);
        favorite_only_.setButtonText(
            juce::String::fromUTF8("★のみ"));
        favorite_only_.setLookAndFeel(&switch_look_and_feel_);
        favorite_only_.onClick = [this] { refreshLibraryList(); };
        addAndMakeVisible(favorite_only_);
        library_ab_.setButtonText("A/B");
        library_ab_.setTooltip(
            juce::String::fromUTF8(
                "編集中(A)と選択した保存音色(B)を交互に試聴します"));
        library_ab_.setEnabled(false);
        library_ab_.onClick = [this] { auditionLibraryAb(); };
        addAndMakeVisible(library_ab_);
        library_sort_.addItem(
            juce::String::fromUTF8("★優先"), 1);
        library_sort_.addItem(
            juce::String::fromUTF8("最近使った順"), 2);
        library_sort_.addItem(
            juce::String::fromUTF8("更新日時順"), 3);
        library_sort_.addItem(
            juce::String::fromUTF8("名前順"), 4);
        library_sort_.setSelectedId(1, juce::dontSendNotification);
        library_sort_.onChange = [this] { refreshLibraryList(); };
        addAndMakeVisible(library_sort_);
        configureEditorSetFilter(library_set_filter_, [this] {
            refreshLibraryList();
        });
        addAndMakeVisible(library_set_filter_);
        library_list_.setTextWhenNothingSelected(
            juce::String::fromUTF8("保存済み音色を選択"));
        library_list_.setTooltip(
            juce::String::fromUTF8("OPLL音色ライブラリ"));
        library_list_.onChange =
            [this] { selectLibraryEntryFromList(); };
        addAndMakeVisible(library_list_);
        name_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("音色名"),
            juce::Colour(0xFF7F8993));
        name_.onTextChange = [this] { updateDefinitionPreview(); };
        tags_.setButtonText(juce::String::fromUTF8("タグを選択"));
        tags_.setTooltip(
            juce::String::fromUTF8(
                "標準タグを複数選択、または独自タグを追加します"));
        tags_.onClick = [this] { showTagEditor(); };
        memo_.setTextToShowWhenEmpty(
            juce::String::fromUTF8("メモ"),
            juce::Colour(0xFF7F8993));
        memo_.setMultiLine(true);
        memo_.setReturnKeyStartsNewLine(true);
        UiFonts::styleBodyField(name_);
        addAndMakeVisible(name_);
        addAndMakeVisible(tags_);
        UiFonts::styleBodyField(memo_);
        addAndMakeVisible(memo_);
        favorite_.setButtonText(
            juce::String::fromUTF8("★お気に入り"));
        favorite_.setLookAndFeel(&switch_look_and_feel_);
        addAndMakeVisible(favorite_);
        configureButton(
            library_new_, juce::String::fromUTF8("新規"),
            juce::String::fromUTF8("新しいOPLL音色を作成します"),
            [this] { newLibraryEntry(); });
        configureButton(
            library_load_, juce::String::fromUTF8("読込"),
            juce::String::fromUTF8("選択音色を編集値へ読み込みます"),
            [this] { loadSelectedLibraryEntry(); });
        configureButton(
            library_save_, juce::String::fromUTF8("保存"),
            juce::String::fromUTF8("選択音色を更新します"),
            [this] { saveLibraryEntry(false); });
        configureButton(
            library_save_as_,
            juce::String::fromUTF8("別名保存"),
            juce::String::fromUTF8("新しい音色として保存します"),
            [this] { saveLibraryEntry(true); });
        configureButton(
            library_rename_, juce::String::fromUTF8("名前変更"),
            juce::String::fromUTF8(
                "名前欄の内容へ選択音色の名前だけを変更します"),
            [this] { renameSelectedLibraryEntry(); });
        configureButton(
            library_delete_, juce::String::fromUTF8("削除"),
            juce::String::fromUTF8("選択音色を削除します"),
            [this] { deleteSelectedLibraryEntry(); });
        configureButton(
            library_import_, juce::String::fromUTF8("取込"),
            juce::String::fromUTF8("外部.mgstcライブラリを取り込みます"),
            [this] { importLibraryFile(); });
        configureButton(
            library_export_, juce::String::fromUTF8("書出"),
            juce::String::fromUTF8("選択音色を.mgstcへ書き出します"),
            [this] { exportSelectedLibraryEntry(); });

        status_.setJustificationType(
            juce::Justification::centredLeft);
        addAndMakeVisible(status_);
        performance_keyboard_.setCallbacks(
            [this](std::uint8_t note) {
                startPerformanceNote(note);
            },
            [this](std::uint8_t note) {
                stopPerformanceNote(note);
            });
        performance_keyboard_.setModeCallback(
            [this](bool polyphonic) {
                voice_allocator_.setPolyphonic(polyphonic);
            });
        if (envelope_context_) performance_keyboard_.setCompositeScopeCallback([this](bool whole) {
            const auto preview = owned_preview_snapshot_;
            silenceAllVoices();
            if (link_.owned_audition.set_whole_composite) link_.owned_audition.set_whole_composite(whole);
            if (usesCompositeAudition()) {
                if (preview && link_.owned_audition.preview)
                    static_cast<void>(link_.owned_audition.preview(*preview, {}, false));
                else static_cast<void>(configureEngine(false));
            }
        });
        performance_keyboard_.setSuppressPcInputCallback(
            [this] { return textEntryHasFocusWithin(*this); });
        addAndMakeVisible(performance_keyboard_);

        syncControls();
        updateDefinitionPreview();
        loadLibrary();
        setEditorBaseline();
        updateHistoryButtons();
        // Tab: Library (100+) → editor/toolbar (200+) → scope (300+) → keyboard (400+).
        assignExplicitFocusOrders(
            {
                &library_filter_,
                &library_set_filter_,
                &library_tag_filter_,
                &tag_manage_,
                &favorite_only_,
                &library_ab_,
                &library_sort_,
                &library_list_,
                &library_load_,
                &library_delete_,
                &name_,
                &library_rename_,
                &tags_,
                &memo_,
                &favorite_,
                &library_save_,
                &library_save_as_,
                &library_new_,
                &library_import_,
                &library_export_,
                &output_number_,
            },
            100);
        assignExplicitFocusOrders(
            {
                &spectrogram_,
                &open_composite_,
                &open_scc_,
                &immediate_audition_,
                &master_volume_,
                &settings_,
                &load_,
                &save_,
                &paste_,
                &copy_,
                &undo_,
                &redo_,
                &import_wave_,
                &import_audacity_,
                &convert_to_scc_,
                &rom_preset_,
                &rom_load_,
                &patch_panel_,
            },
            200);
        assignExplicitFocusOrders(
            {
                &scope_,
            },
            300);
        assignExplicitFocusOrders(
            {
                &performance_keyboard_,
            },
            400);
        setSize(
            UiLayout::editorWindowW,
            UiLayout::editorWindowH);
        {
            juce::Component::SafePointer<OpllEditorComponent> safe(this);
            ui_scale_listener_ = UiScale::addGlobalListener([safe] {
                if (safe != nullptr) {
                    safe->onGlobalUiScaleChanged();
                }
            });
        }
        engine_ready_ = session_.snapshot().audio_running;
        applyHostCapabilities();
        resized();
        startTimerHz(60);
        updateStatus(
            engine_ready_
                ? juce::String::fromUTF8("準備完了")
                : juce::String::fromUTF8(
                    "音声出力を開始できませんでした"));
    }

    ~OpllEditorComponent() override {
        conversion_.reset();
        UiScale::removeGlobalListener(ui_scale_listener_);
        stopTimer();
        performance_keyboard_.allNotesOff();
        favorite_.setLookAndFeel(nullptr);
        favorite_only_.setLookAndFeel(nullptr);
        silenceAllVoices();
    }

    void prepareVisualInspection() {
        static_cast<void>(auditionOneSecond());
    }

    void startSccConversion(SccWaveform waveform, std::uint8_t note) {
        beginOpllConversion(prepareSccConversion(waveform, note), note,
            juce::String::fromUTF8("SCC → OPLL"));
    }

    [[nodiscard]] SnapshotResult captureSettingsTab(
        int initial_tab,
        const juce::File& output_file) {
        return performance_keyboard_.captureSettingsTab(
            initial_tab, output_file);
    }

    void refreshExternalState() {
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        loadLibrary();
        if (selected_library_id_ && library_.find(*selected_library_id_) == nullptr) {
            selected_library_id_.reset();
        }
        updateTagButtons();
        if (!engine_ready_) {
            return;
        }
        if (!needsSharedEngineReconfigure()) {
            return;
        }
        static_cast<void>(configureEngine(false));
    }

    [[nodiscard]] bool needsSharedEngineReconfigure() const {
        if (engine_holds_temporary_program_) {
            return true;
        }
        if (!session_.snapshot().shared_program_active) {
            return true;
        }
        if (patch_ != session_.snapshot().shared_opll_patch) {
            return true;
        }
        return applied_shared_scc_revision_
                != session_.snapshot().shared_scc_revision
            || applied_shared_opll_revision_
                != session_.snapshot().shared_opll_revision;
    }

    void applyTagRewrite(
        std::string_view source,
        std::string_view replacement) {
        if (editor_baseline_valid_) {
            static_cast<void>(mgstc::engine::rewriteTimbreTag(
                editor_baseline_.tags, source, replacement));
        }
        const bool editing_changed =
            mgstc::engine::rewriteTimbreTag(
                selected_tags_, source, replacement);
        static_cast<void>(mgstc::engine::rewriteTimbreTag(
            selected_filter_tags_, source, replacement));
        if (library_preview_) {
            static_cast<void>(mgstc::engine::rewriteTimbreTag(
                library_preview_->tags, source, replacement));
        }
        loadLibrary();
        updateTagButtons();
        refreshLibraryList();
        if (editing_changed && hasUnsavedChanges()) {
            updateStatus(
                juce::String::fromUTF8(
                    "独自タグの変更を編集中のOPLL音色へ反映しました"
                    "（未保存）"));
        }
    }

    [[nodiscard]] bool tryLoadOwnedSnapshot(std::uint64_t id) {
        const auto& target = link_.owned_target;
        if (!target
            || target->library_id != id
            || target->source != mgstc::engine::TimbreSource::Opll) {
            return false;
        }
        owned_preview_snapshot_.reset();
        owned_edit_snapshot_ = *target;
        if (envelope_context_) performance_keyboard_.setWholeComposite(true, false);
        selected_library_id_.reset();
        name_.setText(
            juce::String::fromUTF8(target->name.c_str()),
            juce::dontSendNotification);
        commitPatch(mgstc::engine::decodeOpllPatch(target->opll_registers));
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "複合音色のオリジナルコピーを編集中"));
        syncOwnedLibraryActions();
        return true;
    }

    void publishOwnedSnapshot() {
        if (link_.owned_audition.set_whole_composite)
            link_.owned_audition.set_whole_composite(performance_keyboard_.wholeComposite());
        if (!owned_edit_snapshot_) {
            return;
        }
        auto snapshot = *owned_edit_snapshot_;
        snapshot.opll_registers = mgstc::engine::encodeOpllPatch(patch_);
        const auto owned_name = utf8Text(name_.getText().trim());
        if (!owned_name.empty()) {
            snapshot.name = owned_name;
        }
        if (owned_preview_snapshot_) {
            owned_preview_snapshot_.reset();
            link_.owned_audition.stop_preview();
        }
        // A reused editor may publish during activation before the next
        // tone loads. Keep its snapshot separate from the pending target.
        owned_edit_snapshot_ = snapshot;
        link_.publishOwned(std::move(snapshot));
    }

    void syncOwnedLibraryActions() {
        const bool owned = owned_edit_snapshot_.has_value();
        library_new_.setEnabled(!owned);
        library_save_as_.setEnabled(!owned);
        library_delete_.setEnabled(!owned);
        library_save_.setTooltip(juce::String::fromUTF8(
            owned
                ? "この複合音色のオリジナルへ保存します。"
                  "単音色ライブラリには書きません"
                : "選択音色を更新します"));
    }

    void requestLibraryEntry(std::uint64_t id) {
        if (conversion_) {
            conversion_->authorChanged();
            pollOpllConversion();
        }
        if (tryLoadOwnedSnapshot(id)) {
            return;
        }
        {
            ScopedLibraryIpcLock lock(library_lock_);
            if (!lock.isLocked() || !reloadLibraryFromDisk()
                || !library_.find(id)) {
                showError(
                    juce::String::fromUTF8("OPLL音色ライブラリ"),
                    juce::String::fromUTF8(
                        "割当音色を読み込めませんでした"));
                return;
            }
        }
        owned_edit_snapshot_.reset();
        syncOwnedLibraryActions();
        selected_library_id_ = id;
        refreshLibraryList();
        loadSelectedLibraryEntry();
    }

    void auditionLibraryPreview(std::uint64_t id) {
        MGSTC_UI_ACTIVITY("library: opll audition preview");
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            return;
        }
        const auto* entry = library_.find(id);
        if (entry == nullptr
            || entry->category != mgstc::engine::TimbreCategory::Opll) {
            return;
        }
        last_audition_note_ = loadLastAuditionNoteSetting();
        const auto preview =
            mgstc::engine::decodeOpllPatch(entry->opll_registers);
        static_cast<void>(auditionOneSecond(&preview));
        static_cast<void>(library_.touch(id, unixTimeNow()));
        static_cast<void>(persistLibrary());
    }

    void libraryManagerNoteOn(std::uint64_t id, std::uint8_t note) {
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            return;
        }
        const auto* entry = library_.find(id);
        if (entry == nullptr
            || entry->category != mgstc::engine::TimbreCategory::Opll) {
            return;
        }
        const auto preview =
            mgstc::engine::decodeOpllPatch(entry->opll_registers);
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        updateAuditionNoteLabels();
        pending_envelope_trace_refresh_ = true;
        if (!engine_ready_) {
            return;
        }
        if (library_manager_performance_id_ != id
            || voice_allocator_.activeVoiceCount() == 0) {
            if (!configureEngine(false, &preview)) {
                return;
            }
            library_manager_performance_id_ = id;
            library_manager_preview_patch_ = preview;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kOpllTrack + assignment.channel);
        session_.audition().cancelOpllKeyOffSilence(track);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
            return;
        }
    }

    void libraryManagerNoteOff(std::uint8_t note) {
        stopPerformanceNote(note);
        if (voice_allocator_.activeVoiceCount() == 0) {
            library_manager_performance_id_.reset();
            library_manager_preview_patch_.reset();
        }
    }

    void libraryManagerAllNotesOff() {
        silenceAllVoices();
        library_manager_performance_id_.reset();
        library_manager_preview_patch_.reset();
    }

    [[nodiscard]] bool polyphonic() const noexcept {
        return performance_keyboard_.polyphonic();
    }

    void setSpectrogramInputActive(bool active) noexcept {
        performance_keyboard_.setInputActiveOverride(active);
    }

    void auditionImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        const auto* patch =
            std::get_if<mgstc::engine::OpllPatchParameters>(&candidate.data);
        if (patch == nullptr) {
            return;
        }
        last_audition_note_ = loadLastAuditionNoteSetting();
        auditionAfterEdit(patch);
    }

    void stopImportedPreview() {
        silenceAllVoices();
        engine_holds_temporary_program_ = false;
    }

    void loadImportedCandidate(
        const mgstc::engine::ImportedToneCandidate& candidate) {
        const auto* patch =
            std::get_if<mgstc::engine::OpllPatchParameters>(&candidate.data);
        if (patch == nullptr) {
            return;
        }
        auto pending = *patch;
        const auto name = candidate.name;
        const bool favorite = candidate.favorite;
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<OpllEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("インポート音色の編集"),
                [safe, pending, name, favorite] {
                    if (safe != nullptr) {
                        safe->performLoadImportedOpll(
                            pending, name, favorite);
                    }
                });
            return;
        }
        performLoadImportedOpll(pending, name, favorite);
    }

    void libraryManagerImportedNoteOn(
        const mgstc::engine::ImportedToneCandidate& candidate,
        std::uint8_t note) {
        const auto* patch =
            std::get_if<mgstc::engine::OpllPatchParameters>(&candidate.data);
        if (patch == nullptr) {
            return;
        }
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        updateAuditionNoteLabels();
        pending_envelope_trace_refresh_ = true;
        if (!engine_ready_) {
            return;
        }
        if (!library_manager_preview_patch_
            || *library_manager_preview_patch_ != *patch
            || voice_allocator_.activeVoiceCount() == 0) {
            if (!configureEngine(false, patch)) {
                return;
            }
            library_manager_performance_id_.reset();
            library_manager_preview_patch_ = *patch;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kOpllTrack + assignment.channel);
        session_.audition().cancelOpllKeyOffSilence(track);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
        }
    }

    [[nodiscard]] bool hasUnsavedChanges() const {
        return editor_baseline_valid_
            && (selected_library_id_ != editor_baseline_id_
                || !sameEditableTimbreLibraryEntry(
                    captureLibraryEntry(), editor_baseline_));
    }

    void deactivate() {
        performance_keyboard_.allNotesOff();
        silenceAllVoices();
        library_manager_performance_id_.reset();
        library_manager_preview_patch_.reset();
    }


    [[nodiscard]] int effectiveUiScalePercent() const noexcept {
        return ui_scale_session_override_.value_or(UiScale::global_percent);
    }

    void syncProcessUiScale() {
        UiScale::setActivePercent(effectiveUiScalePercent());
    }

    void applyPreferredSizeForEffectiveScale() {
        applyEditorUiScale(effectiveUiScalePercent());
    }

    void applyEditorUiScale(int percent) {
        UiScale::setActivePercent(percent);
        title_.setFont(UiFonts::title());
        description_.setFont(UiFonts::body());
        master_volume_label_.setFont(UiFonts::body());
        library_title_.setFont(UiFonts::heading());
        mgsc_title_.setFont(UiFonts::heading());
        scope_title_.setFont(UiFonts::heading());
        UiFonts::styleBodyField(library_filter_);
        UiFonts::styleBodyField(name_);
        UiFonts::styleBodyField(memo_);
        UiFonts::styleBodyField(output_number_);
        UiFonts::refreshMgscPreviewFont(mgsc_preview_);
        applyScaledContentSize(
            *this,
            UiLayout::editorWindowW,
            UiLayout::editorWindowH,
            true);
    }

    void onGlobalUiScaleChanged() {
        ui_scale_session_override_.reset();
        applyEditorUiScale(UiScale::global_percent);
    }

    void paint(juce::Graphics& graphics) override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        paintPageBackground(graphics, getLocalBounds());
        paintRoundedPanelFrame(graphics, library_panel_bounds_);
    }

    void resized() override {
        UiScale::syncEditorDrivenActivePercent(
            *this, effectiveUiScalePercent());
        using namespace UiLayout;
        auto area = getLocalBounds().reduced(pageMargin);
        const auto header = layoutEditorHeader(getWidth(), title_, description_,
            open_composite_, open_scc_, spectrogram_, output_switch_,
            immediate_audition_, master_volume_, master_volume_label_, settings_);
        area.removeFromTop(header.bottom - area.getY() + sm);

        auto keyboard_area = area.removeFromBottom(keyboardH);
        area.removeFromBottom(keyboardGap);
        performance_keyboard_.setBounds(keyboard_area);
        auto library_area = area.removeFromRight(libraryWidth);
        area.removeFromRight(panelGap);
        library_panel_bounds_ = library_area;
        auto toolbar = area.removeFromTop(toolbarH);
        for (auto* button :
             std::array<juce::DrawableButton*, 6>{
                 &load_, &save_, &paste_, &copy_, &undo_, &redo_}) {
            button->setBounds(
                toolbar.removeFromLeft(iconButton));
            toolbar.removeFromLeft(controlGap);
        }
        toolbar.removeFromLeft(controlGap);
        import_wave_.setBounds(
            toolbar.removeFromLeft(UiScale::sx(112)));
        toolbar.removeFromLeft(controlGap);
        import_audacity_.setBounds(
            toolbar.removeFromLeft(UiScale::sx(154)));
        toolbar.removeFromLeft(md);
        convert_to_scc_.setBounds(
            toolbar.removeFromLeft(iconButton));
        area.removeFromTop(sm);

        auto preset_row = area.removeFromTop(textButtonH);
        rom_preset_.setBounds(
            preset_row.removeFromLeft(UiScale::sx(230)));
        preset_row.removeFromLeft(sm);
        rom_load_.setBounds(
            preset_row.removeFromLeft(UiScale::sx(150)));
        area.removeFromTop(md);

        auto operators = area.removeFromTop(UiScale::sx(582));
        patch_panel_.setBounds(operators);

        area.removeFromTop(md);
        scope_title_.setBounds(area.removeFromTop(UiScale::sx(28)));
        scope_.setBounds(area.removeFromTop(UiScale::sx(110)));
        area.removeFromTop(sm);
        status_.setBounds(area.removeFromTop(statusH));

        layoutTimbreLibraryPanel(
            library_area,
            TimbreLibraryWidgets{
                library_title_,
                library_filter_,
                library_set_filter_,
                library_tag_filter_,
                tag_manage_,
                favorite_only_,
                library_ab_,
                library_sort_,
                library_list_,
                library_load_,
                library_delete_,
                name_,
                library_rename_,
                tags_,
                memo_,
                favorite_,
                library_save_,
                library_save_as_,
                library_new_,
                library_import_,
                library_export_,
                mgsc_title_,
                output_number_label_,
                output_number_,
                mgsc_preview_});
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (UiScale::tryHandleEditorScaleKey(
                key,
                ui_scale_session_override_,
                [this](int percent) { applyEditorUiScale(percent); })) {
            return true;
        }
        if (isCommandLetter(key, 'v')) {
            pasteClipboard();
            return true;
        }
        if (isCommandLetter(key, 'c')) {
            copyDefinition();
            return true;
        }
        if (isCommandLetter(key, 'y')
            || (isCommandLetter(key, 'z')
                && key.getModifiers().isShiftDown())) {
            redo();
            return true;
        }
        if (isCommandLetter(key, 'z')) {
            undo();
            return true;
        }
        if (performance_keyboard_.shouldConsumeKeyPress(key)) {
            performance_keyboard_.pollPerformanceInput();
            return true;
        }
        return false;
    }

    bool keyStateChanged(bool) override {
        if (!textEntryHasFocusWithin(*this)) {
            performance_keyboard_.pollPerformanceInput();
        }
        return false;
    }

private:
    void configureIconButton(
        juce::DrawableButton& button,
        EditorIcon icon,
        const juce::String& tooltip,
        std::function<void()> action) {
        const auto normal = makeEditorIcon(
            icon, juce::Colour(0xFFE6EDF3));
        const auto over = makeEditorIcon(
            icon, juce::Colour(0xFF53E3A6));
        const auto down = makeEditorIcon(
            icon, juce::Colour(0xFF2AD6C9));
        const auto disabled = makeEditorIcon(
            icon, juce::Colour(0xFF68737E));
        button.setImages(
            normal.get(),
            over.get(),
            down.get(),
            disabled.get());
        button.setTooltip(tooltip);
        button.setTitle(tooltip);
        button.setDescription(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void configureButton(
        juce::TextButton& button,
        const juce::String& text,
        const juce::String& tooltip,
        std::function<void()> action) {
        button.setButtonText(text);
        button.setTooltip(tooltip);
        button.onClick = std::move(action);
        addAndMakeVisible(button);
    }

    void showError(
        const juce::String& title,
        const juce::String& message) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon,
            title,
            message);
    }

    [[nodiscard]] static std::string utf8Text(
        const juce::String& text) {
        const auto utf8 = text.toUTF8();
        return {
            utf8.getAddress(),
            static_cast<std::size_t>(
                utf8.sizeInBytes() - 1)};
    }

    [[nodiscard]] static std::int64_t unixTimeNow() {
        return static_cast<std::int64_t>(
            juce::Time::getCurrentTime()
                .toMilliseconds()
            / 1000);
    }

    [[nodiscard]] juce::File libraryFile() const {
        return toneLibraryFile();
    }

    [[nodiscard]] juce::File settingsFile() const {
        return mgstcApplicationDataDirectory()
            .getChildFile("settings-v1.ini");
    }

    [[nodiscard]] bool loadOpllImmediateAuditionSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().opll_immediate;
        }
        const auto file = settingsFile();
        if (!file.existsAsFile()) {
            return true;
        }
        return GetPrivateProfileIntW(
                   L"Application",
                   L"OpllImmediateAudition",
                   1,
                   file.getFullPathName()
                       .toWideCharPointer())
            != 0;
    }

    void saveOpllImmediateAuditionSetting(bool enabled) {
        if (!standaloneHostPreferences(session_.snapshot().capabilities)) {
            session_.auditionPreferences().opll_immediate = enabled;
            return;
        }
        saveApplicationSetting(
            L"OpllImmediateAudition", enabled ? L"1" : L"0");
    }

    [[nodiscard]] std::uint8_t
    loadLastAuditionNoteSetting() const {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return session_.auditionPreferences().last_note;
        }
        return LastAuditionNoteStore::instance().get();
    }

    void saveLastAuditionNoteSetting(std::uint8_t midi_note) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            session_.auditionPreferences().last_note = midi_note;
            return;
        }
        LastAuditionNoteStore::instance().mark(midi_note);
    }

    void saveApplicationSetting(
        const wchar_t* key,
        const wchar_t* value) {
        if (!standaloneHostPreferences(
                session_.snapshot().capabilities)) {
            return;
        }
        const auto file = settingsFile();
        if (file.getParentDirectory()
                .createDirectory()
                .failed()) {
            return;
        }
        const auto path_text = file.getFullPathName();
        const auto path = path_text.toWideCharPointer();
        static_cast<void>(WritePrivateProfileStringW(
            L"Application", L"SchemaVersion", L"1", path));
        static_cast<void>(WritePrivateProfileStringW(
            L"Application", key, value, path));
        static_cast<void>(WritePrivateProfileStringW(
            nullptr, nullptr, nullptr, path));
    }

    [[nodiscard]] juce::String definitionText() const {
        const auto number = outputNumber();
        if (!number) {
            return {};
        }
        const auto text =
            mgstc::engine::formatMgsOpllDefinition(
                patch_,
                *number,
                utf8Text(name_.getText().trim()));
        return juce::String::fromUTF8(
            text.data(),
            static_cast<int>(text.size()));
    }

    void loadDefinition() {
        juce::FileChooser chooser(
            juce::String::fromUTF8("OPLL音色を読み込む"),
            {},
            "*.mgs;*.txt;*.opll");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto parsed =
            mgstc::engine::parseMgsOpllDefinition(
                utf8Text(
                    chooser.getResult().loadFileAsString()));
        if (!parsed) {
            showError(
                juce::String::fromUTF8("ファイル読込"),
                juce::String::fromUTF8(
                    "OPLL音色定義を読み取れませんでした"));
            return;
        }
        if (parsed->number < 15) {
            showError(
                juce::String::fromUTF8("ファイル読込"),
                juce::String::fromUTF8(
                    "一時出力番号は15～31の定義だけ読み込めます"));
            return;
        }
        output_number_.setText(
            juce::String(static_cast<int>(parsed->number)),
            false);
        commitPatch(parsed->patch);
        updateStatus(
            juce::String::fromUTF8(
                "OPLL音色を読み込みました"));
    }

    void saveDefinition() {
        const auto definition = definitionText();
        if (definition.isEmpty()) {
            showError(
                juce::String::fromUTF8("ファイル保存"),
                juce::String::fromUTF8(
                    "一時出力番号を15～31で入力してください"));
            output_number_.grabKeyboardFocus();
            return;
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8("OPLL音色を保存する"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("opll-tone.txt"),
            "*.txt");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        const auto output_file =
            chooser.getResult().withFileExtension(".txt");
        if (!output_file.replaceWithText(
                definition, false, false, "\r\n")) {
            showError(
                juce::String::fromUTF8("ファイル保存"),
                juce::String::fromUTF8(
                    "OPLL音色ファイルを保存できませんでした"));
            return;
        }
        updateStatus(
            juce::String::fromUTF8(
                "OPLL音色を保存しました"));
    }

    void copyDefinition() {
        const auto definition = definitionText();
        if (definition.isEmpty()) {
            showError(
                juce::String::fromUTF8("コピー"),
                juce::String::fromUTF8(
                    "一時出力番号を15～31で入力してください"));
            output_number_.grabKeyboardFocus();
            return;
        }
        if (!mgstc::platform::copyTextToClipboardUnicodeAndAnsi(
                std::wstring(definition.toWideCharPointer()))) {
            juce::SystemClipboard::copyTextToClipboard(definition);
        }
        updateStatus(
            juce::String::fromUTF8(
                "OPLL音色定義をコピーしました"));
    }

    void showOpllToSccDialog() {
        auto* dialog = new juce::AlertWindow(
            juce::String::fromUTF8("OPLL → SCC 音色近似"),
            juce::String::fromUTF8(
                "SCC波形として抽出する発音位置を選択してください。"),
            juce::MessageBoxIconType::NoIcon);
        dialog->addComboBox(
            "position",
            {juce::String::fromUTF8("自動（最大音量付近）"),
             juce::String::fromUTF8("アタック直後"),
             juce::String::fromUTF8("サステイン部分"),
             juce::String::fromUTF8("フレーム指定")},
            juce::String::fromUTF8("変換位置"));
        dialog->getComboBoxComponent("position")
            ->setSelectedId(1, juce::dontSendNotification);
        dialog->addTextEditor(
            "frame", "6",
            juce::String::fromUTF8("フレーム（1/60秒）"));
        if (auto* frame_editor = dialog->getTextEditor("frame")) {
            UiFonts::styleBodyField(*frame_editor);
        }
        dialog->addButton(
            juce::String::fromUTF8("変換"), 1,
            juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton(
            juce::String::fromUTF8("キャンセル"), 0,
            juce::KeyPress(juce::KeyPress::escapeKey));
        juce::Component::SafePointer<OpllEditorComponent> safe(this);
        dialog->enterModalState(
            true,
            juce::ModalCallbackFunction::create(
                [safe, dialog](int result) {
                    if (safe == nullptr || result != 1) {
                        return;
                    }
                    const int selection =
                        dialog->getComboBoxComponent("position")
                            ->getSelectedId();
                    int frame = 6;
                    if (selection == 2) {
                        frame = 1;
                    } else if (selection == 3) {
                        frame = 30;
                    } else if (selection == 4) {
                        frame = dialog->getTextEditor("frame")
                                    ->getText().getIntValue();
                    }
                    safe->convertToScc(juce::jlimit(0, 120, frame));
                }),
            true);
    }

    void convertToScc(int frame) {
        session_.audition().publishSharedOpll(patch_);
        static_cast<void>(configureEngine(false));
        updateStatus(juce::String::fromUTF8(
            "OPLL音色をSCC波形へ近似変換しています…"));
        const auto pcm = makeOpllReferencePcm(
            patch_, static_cast<std::size_t>(frame) * 800U);
        const auto analysis = mgstc::engine::analyzeWaveCycle(pcm);
        if (analysis.cycle.size() < 2) {
            updateStatus(juce::String::fromUTF8(
                "SCC用の周期波形を抽出できませんでした"));
            return;
        }
        const auto waveform =
            mgstc::engine::waveCycleToScc(analysis.cycle);
        const auto definition =
            mgstc::engine::formatMgsSccDefinition(waveform, 0, {});
        const auto file = pendingConversionFile("scc");
        if (!file.getParentDirectory().createDirectory()
            || !file.replaceWithText(
                juce::String::fromUTF8(definition.c_str()))) {
            updateStatus(juce::String::fromUTF8(
                "SCC変換データを保存できませんでした"));
            return;
        }
        open_editor_("scc", std::nullopt);
        updateStatus(juce::String::fromUTF8(
            "SCC近似波形を生成し、SCCエディタへ送りました"));
    }

    bool importWaveBytes(std::vector<std::uint8_t> bytes, const juce::String& source_name) {
        return beginOpllConversion(
            [bytes = std::move(bytes)](auto& pcm, auto& original, auto& error) {
                return OpllConversionTask::decodeWave(bytes, pcm, original, error);
            }, {}, source_name);
    }

    bool beginOpllConversion(OpllConversionTask::Prepare prepare,
                             std::optional<std::uint8_t> note, const juce::String& source_name) {
        if (conversion_) {
            conversion_->dialog().toFront(true);
            return false;
        }
        auto* tasks = session_.backgroundTasks();
        if (!tasks) return false;
        auto reservation = session_.reserveOpllConversion();
        if (!reservation) {
            updateStatus(juce::String::fromUTF8("進行中の音色変換を終了してください"));
            return false;
        }
        const auto restore_revision = session_.stateRestoreRevision();
        const auto author_revision = author_revision_;
        const auto owned_revision = link_.owned_revision;
        const auto authored = engine::encodeOpllPatch(patch_);
        conversion_ = std::make_unique<OpllConversionSession>(*this, *tasks, std::move(reservation), std::move(prepare),
            note, OpllConversionSession::Target{
                .valid = [this, restore_revision, author_revision, owned_revision, authored] {
                    return isShowing() && session_.stateRestoreRevision() == restore_revision
                        && author_revision_ == author_revision && link_.owned_revision == owned_revision
                        && engine::encodeOpllPatch(patch_) == authored;
                },
                .listen_original = [this](auto original) { return listenConversionOriginal(std::move(original)); },
                .listen_candidate = [this](const auto& candidate) {
                    performance_keyboard_.allNotesOff();
                    return auditionOneSecond(&candidate.patch, candidate.fixed_midi_note);
                },
                .preview_note = [this] { return last_audition_note_; },
                .stop = [this](bool release_keyboard) { stopConversionAudition(release_keyboard); },
                .apply = [this](const auto& patch) { return applyConversionPatch(patch); },
                .status = [this, source_name](const auto& message) { updateStatus(source_name + " — " + message); },
            });
        conversion_edit_controls_.clear();
        for (auto* component : conversionEditControls()) {
            conversion_edit_controls_.emplace_back(component, component->isEnabled());
            component->setEnabled(false);
        }
        return true;
    }

    [[nodiscard]] std::array<juce::Component*, 25> conversionEditControls() {
        return std::array<juce::Component*, 25>{
            &patch_panel_, &load_, &save_, &paste_, &undo_, &redo_, &rom_preset_, &rom_load_,
            &import_wave_, &import_audacity_, &convert_to_scc_, &library_list_, &library_load_,
            &library_new_, &library_save_, &library_save_as_, &library_rename_, &library_delete_,
            &library_import_, &name_, &memo_, &tags_, &favorite_, &output_number_, &library_ab_,
        };
    }

    bool applyConversionPatch(const engine::OpllPatchParameters& patch) {
        if (!usesCompositeAudition()) {
            stopConversionAudition();
            commitPatch(patch, true);
            return true;
        }
        auto replacement = *owned_edit_snapshot_;
        replacement.opll_registers = engine::encodeOpllPatch(patch);
        if (!link_.owned_audition.commit_opll_conversion
            || !link_.owned_audition.commit_opll_conversion(replacement)) {
            stopConversionAudition();
            return false;
        }
        stopConversionAudition();
        owned_edit_snapshot_ = std::move(replacement);
        patch_ = patch;
        ++author_revision_;
        syncControls();
        updateDefinitionPreview();
        recordHistory(true);
        if (immediate_audition_.getToggleState())
            static_cast<void>(auditionOneSecond());
        return true;
    }

    bool listenConversionOriginal(OpllConversionTask::Original original) {
        stopConversionAudition();
        if (!conversion_pcm_) conversion_pcm_ = std::make_unique<CompositeWavPcmPlayer>(session_.pcmPreview());
        const auto length = original->mono_samples.size();
        const auto rate = original->sample_rate;
        const auto error = conversion_pcm_->play(std::move(original), 0, length);
        if (error.isNotEmpty()) {
            updateStatus(error);
            return false;
        }
        conversion_original_end_ = juce::Time::getMillisecondCounterHiRes()
            + 1000.0 * static_cast<double>(length) / static_cast<double>(rate);
        return true;
    }

    void stopConversionAudition(bool release_keyboard = true) {
        if (conversion_pcm_ && conversion_original_end_) conversion_pcm_->stop();
        conversion_original_end_.reset();
        owned_preview_snapshot_.reset();
        if (release_keyboard) performance_keyboard_.allNotesOff();
        silenceAllVoices();
        conversion_keyboard_patch_.reset();
        if (engine_holds_temporary_program_ && !usesCompositeAudition())
            static_cast<void>(configureEngine(false));
    }

    void pollOpllConversion() {
        if (!conversion_) return;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if ((conversion_original_end_ && now >= *conversion_original_end_)
            || (audition_stop_time_ms_ && now >= *audition_stop_time_ms_))
            conversion_->auditionEnded();
        conversion_->poll();
        if (!conversion_->closed()) {
            performance_keyboard_.setInputActiveOverride(conversion_->dialog().isActiveWindow());
            return;
        }
        performance_keyboard_.setInputActiveOverride(false);
        conversion_.reset();
        for (const auto& [component, enabled] : conversion_edit_controls_) component->setEnabled(enabled);
        conversion_edit_controls_.clear();
        updateHistoryButtons();
    }

    void pasteClipboard() {
        if (conversion_) return;
        if (const auto wave =
                mgstc::platform::clipboardWaveBytes()) {
            static_cast<void>(importWaveBytes(
                *wave,
                juce::String::fromUTF8(
                    "音声の貼り付け変換")));
            return;
        }
        const auto parsed =
            mgstc::engine::parseMgsOpllDefinition(
                utf8Text(
                    juce::SystemClipboard::
                        getTextFromClipboard()));
        if (!parsed) {
            showError(
                juce::String::fromUTF8("貼り付け"),
                juce::String::fromUTF8(
                    "クリップボードにWAV音声、WAVファイル、"
                    "またはOPLL音色定義がありません"));
            return;
        }
        output_number_.setText(
            juce::String(static_cast<int>(parsed->number)),
            false);
        commitPatch(parsed->patch);
        updateStatus(
            juce::String::fromUTF8(
                "OPLL音色定義を貼り付けました"));
    }

    void importWaveFile() {
        if (conversion_) return;
        juce::FileChooser chooser(
            juce::String::fromUTF8(
                "WAVからOPLL音色へ近似変換"),
            {},
            "*.wav;*.wave");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto file = std::filesystem::path(chooser.getResult().getFullPathName().toWideCharPointer());
        beginOpllConversion([file](auto& pcm, auto& original, auto& error) {
            const auto wave = mgstc::platform::readWaveFileBytes(file);
            if (!wave) {
                error = "WAVファイルを読み込めませんでした";
                return false;
            }
            return OpllConversionTask::decodeWave(*wave, pcm, original, error);
        }, {}, "WAV");
    }

    void importAudacitySelection() {
        if (conversion_) return;
        beginOpllConversion([](auto& pcm, auto& original, auto& error) {
            auto imported = mgstc::platform::exportAudacitySelectionToWave();
            if (!imported.wave) {
                error = utf8Text(juce::String(imported.error.c_str()));
                return false;
            }
            return OpllConversionTask::decodeWave(*imported.wave, pcm, original, error);
        }, {}, juce::String::fromUTF8("Audacity変換"));
    }

    void loadLibrary() {
        if (!session_.snapshot().capabilities.tone_library) {
            refreshLibraryList();
            return;
        }
        std::string error;
        if (!takeTimbreLibraryAndSets(
                library_,
                set_filter_state_,
                library_set_filter_,
                &error)) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "既存ライブラリを読み込めませんでした"));
        }
        refreshLibraryList();
    }

    [[nodiscard]] bool reloadLibraryFromDisk() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        std::string error;
        return takeTimbreLibraryAndSets(
            library_, set_filter_state_, library_set_filter_, &error);
    }

    [[nodiscard]] bool persistLibrary() {
        if (!session_.snapshot().capabilities.tone_library) {
            return false;
        }
        return persistTimbreLibrary(library_);
    }

    void updateTagButtons() {
        tags_.setButtonText(tagSelectionSummary(
            selected_tags_, juce::String::fromUTF8("タグを選択")));
        library_tag_filter_.setButtonText(tagSelectionSummary(
            selected_filter_tags_,
            juce::String::fromUTF8("タグで絞り込み")));
    }

    void showTagEditor() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Opll) {
                tag_sets.push_back(entry.tags);
            }
        }
        juce::Component::SafePointer<OpllEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("OPLL音色のタグ"),
            editorTagChoices(tag_sets, selected_tags_),
            selected_tags_,
            true,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->selected_tags_ = std::move(selected);
                    safe->updateTagButtons();
                }
            });
    }

    void showLibraryTagFilter() {
        std::vector<std::vector<std::string>> tag_sets;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Opll) {
                tag_sets.push_back(entry.tags);
            }
        }
        juce::Component::SafePointer<OpllEditorComponent> safe(this);
        showTagSelectionDialog(
            this,
            juce::String::fromUTF8("OPLLライブラリのタグ検索"),
            filterTagChoices(tag_sets, selected_filter_tags_),
            selected_filter_tags_,
            false,
            [safe](std::vector<std::string> selected) {
                if (safe != nullptr) {
                    safe->selected_filter_tags_ = std::move(selected);
                    safe->updateTagButtons();
                    safe->refreshLibraryList();
                }
            });
    }

    void refreshLibraryList() {
        library_list_.clear(juce::dontSendNotification);
        library_ids_.clear();
        const auto filter =
            library_filter_.getText().trim();
        int item_id = 1;
        int selected_item = 0;
        std::vector<const mgstc::engine::TimbreLibraryEntry*> ordered;
        for (const auto& entry : library_.entries()) {
            if (entry.category == mgstc::engine::TimbreCategory::Opll
                && (!favorite_only_.getToggleState()
                    || entry.favorite)) {
                ordered.push_back(&entry);
            }
        }
        const int sort_mode = library_sort_.getSelectedId();
        std::stable_sort(
            ordered.begin(), ordered.end(),
            [sort_mode](const auto* left, const auto* right) {
                if (left->favorite != right->favorite) {
                    return left->favorite;
                }
                if (sort_mode == 2
                    && left->last_used_unix_seconds
                        != right->last_used_unix_seconds) {
                    return left->last_used_unix_seconds
                        > right->last_used_unix_seconds;
                }
                if (sort_mode == 3
                    && left->updated_unix_seconds
                        != right->updated_unix_seconds) {
                    return left->updated_unix_seconds
                        > right->updated_unix_seconds;
                }
                if (sort_mode == 4) {
                    return left->name < right->name;
                }
                return false;
            });
        for (const auto* entry_ptr : ordered) {
            if (!entry_ptr) {
                continue;
            }
            const auto& entry = *entry_ptr;
            if (filter.isNotEmpty()) {
                const auto name =
                    juce::String::fromUTF8(
                        entry.name.c_str());
                const auto tags =
                    juce::String::fromUTF8(
                        mgstc::engine::serializeTimbreTags(
                            entry.tags).c_str());
                const auto memo =
                    juce::String::fromUTF8(
                        entry.memo.c_str());
                if (!name.containsIgnoreCase(filter)
                    && !tags.containsIgnoreCase(filter)
                    && !memo.containsIgnoreCase(filter)) {
                    continue;
                }
            }
            if (!mgstc::engine::containsAllTimbreTags(
                    entry.tags, selected_filter_tags_)) {
                continue;
            }
            if (!mgstc::engine::toneVisibleInSetFilter(
                    entry.id,
                    0,
                    editorSetListFilter(library_set_filter_),
                    selectedEditorSetId(
                        library_set_filter_, set_filter_state_),
                    set_filter_state_.members)) {
                continue;
            }
            library_ids_.push_back(entry.id);
            auto label =
                juce::String::fromUTF8(entry.name.c_str())
                + " (r"
                + juce::String(static_cast<int>(entry.revision))
                + ")";
            if (entry.favorite) {
                label =
                    juce::String::fromUTF8("★ ") + label;
            }
            library_list_.addItem(label, item_id);
            if (selected_library_id_
                && *selected_library_id_ == entry.id) {
                selected_item = item_id;
            }
            ++item_id;
        }
        library_list_.setSelectedId(
            selected_item, juce::dontSendNotification);
    }

    [[nodiscard]] const
        mgstc::engine::TimbreLibraryEntry*
    selectedLibraryEntry() const {
        if (!selected_library_id_) {
            return nullptr;
        }
        return library_.find(*selected_library_id_);
    }

    void selectLibraryEntryFromList() {
        const auto selected =
            library_list_.getSelectedId();
        if (selected <= 0
            || static_cast<std::size_t>(selected)
                > library_ids_.size()) {
            selected_library_id_.reset();
            return;
        }
        const auto id = library_ids_[
            static_cast<std::size_t>(selected - 1)];
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            selected_library_id_.reset();
            return;
        }
        selected_library_id_ = id;
        const auto* entry = selectedLibraryEntry();
        if (!entry) {
            selected_library_id_.reset();
            refreshLibraryList();
            return;
        }
        if (!usesCompositeAudition()) {
        name_.setText(
            juce::String::fromUTF8(entry->name.c_str()),
            false);
        updateDefinitionPreview();
        selected_tags_ = entry->tags;
        updateTagButtons();
        memo_.setText(
            juce::String::fromUTF8(entry->memo.c_str()),
            false);
        favorite_.setToggleState(
            entry->favorite, juce::dontSendNotification);
        }
        library_preview_ = *entry;
        library_ab_.setEnabled(true);
        library_ab_next_b_ = false;
        const auto preview =
            mgstc::engine::decodeOpllPatch(entry->opll_registers);
        static_cast<void>(auditionOneSecond(&preview));
        static_cast<void>(
            library_.touch(entry->id, unixTimeNow()));
        static_cast<void>(persistLibrary());
        updateStatus(
            juce::String::fromUTF8(
                "音色を選択しました。「読込」で編集値へ反映します"));
    }

    void auditionLibraryAb() {
        if (!library_preview_) {
            return;
        }
        const bool play_b = library_ab_next_b_;
        library_ab_next_b_ = !library_ab_next_b_;
        if (play_b) {
            const auto preview = mgstc::engine::decodeOpllPatch(
                library_preview_->opll_registers);
            static_cast<void>(auditionOneSecond(&preview));
        } else {
            static_cast<void>(auditionOneSecond());
        }
        library_ab_.setButtonText(abNextSideButtonText(play_b));
        updateStatus(
            play_b
                ? juce::String::fromUTF8("B 保存音色を試聴中")
                : juce::String::fromUTF8("A 編集中音色を試聴中"));
    }

    [[nodiscard]] mgstc::engine::TimbreLibraryEntry
    captureLibraryEntry() const {
        mgstc::engine::TimbreLibraryEntry entry;
        entry.category =
            mgstc::engine::TimbreCategory::Opll;
        entry.name = utf8Text(name_.getText().trim());
        entry.tags = selected_tags_;
        entry.memo = utf8Text(memo_.getText());
        entry.favorite = favorite_.getToggleState();
        entry.opll_registers =
            mgstc::engine::encodeOpllPatch(patch_);
        return entry;
    }

    void newLibraryEntry() {
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<OpllEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("新規作成"),
                [safe] {
                    if (safe != nullptr) {
                        safe->performNewLibraryEntry();
                    }
                });
            return;
        }
        performNewLibraryEntry();
    }

    void performNewLibraryEntry() {
        selected_library_id_.reset();
        library_list_.setSelectedId(
            0, juce::dontSendNotification);
        name_.clear();
        selected_tags_.clear();
        updateTagButtons();
        memo_.clear();
        favorite_.setToggleState(
            false, juce::dontSendNotification);
        commitPatch(
            mgstc::engine::defaultOpllPatch());
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "新しいOPLL音色を編集中"));
    }

    void performLoadImportedOpll(
        const mgstc::engine::OpllPatchParameters& patch,
        const std::string& name,
        bool favorite) {
        silenceAllVoices();
        selected_library_id_.reset();
        library_list_.setSelectedId(
            0, juce::dontSendNotification);
        selected_tags_.clear();
        updateTagButtons();
        memo_.clear();
        patch_ = patch;
        history_.clear();
        history_.push_back(patch_);
        history_cursor_ = 0;
        updateHistoryButtons();
        syncControls();
        if (engine_ready_) {
            static_cast<void>(configureEngine(false));
        }
        name_.setText(
            juce::String::fromUTF8(name.c_str()),
            juce::dontSendNotification);
        favorite_.setToggleState(favorite, juce::dontSendNotification);
        updateDefinitionPreview();
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "インポートしたOPLL音色を編集中（未保存）"));
    }

    void loadSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "読み込む音色を選択してください"));
            return;
        }
        if (hasUnsavedChanges()) {
            juce::Component::SafePointer<OpllEditorComponent> safe(this);
            showDiscardConfirmation(
                this,
                juce::String::fromUTF8("選択音色の読込"),
                [safe] {
                    if (safe != nullptr) {
                        safe->performLoadSelectedLibraryEntry();
                    }
                });
            return;
        }
        performLoadSelectedLibraryEntry();
    }

    void performLoadSelectedLibraryEntry() {
        if (!selected_library_id_) {
            return;
        }
        const auto id = *selected_library_id_;
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せません"));
            return;
        }
        const auto* entry = library_.find(id);
        if (!entry) {
            selected_library_id_.reset();
            refreshLibraryList();
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択音色は他の画面で削除されています"));
            return;
        }
        commitPatch(
            mgstc::engine::decodeOpllPatch(
                entry->opll_registers));
        static_cast<void>(
            library_.touch(id, unixTimeNow()));
        static_cast<void>(persistLibrary());
        refreshLibraryList();
        setEditorBaseline();
        updateStatus(
            juce::String::fromUTF8(
                "ライブラリ音色を読み込みました"));
    }

    void saveOwnedCompositeSnapshot() {
        if (utf8Text(name_.getText().trim()).empty()) {
            showError(
                juce::String::fromUTF8("複合音色"),
                juce::String::fromUTF8(
                    "保存する音色名を入力してください"));
            name_.grabKeyboardFocus();
            return;
        }
        publishOwnedSnapshot();
        setEditorBaseline();
        updateStatus(juce::String::fromUTF8(
            "複合音色のオリジナルへ保存しました"));
    }

    void saveLibraryEntry(bool save_as) {
        if (owned_edit_snapshot_) {
            if (!save_as) {
                saveOwnedCompositeSnapshot();
            }
            return;
        }
        if (save_as || !selected_library_id_) {
            performSaveLibraryEntry(save_as);
            return;
        }
        const auto* current = selectedLibraryEntry();
        const auto name = current
            ? juce::String::fromUTF8(current->name.c_str())
            : juce::String::fromUTF8("選択中の音色");
        const auto revision = current ? current->revision : 1;
        juce::Component::SafePointer<OpllEditorComponent> safe(this);
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions()
                .withIconType(
                    juce::MessageBoxIconType::WarningIcon)
                .withTitle(
                    juce::String::fromUTF8("OPLL音色の上書き"))
                .withMessage(
                    juce::String::fromUTF8("「")
                    + name
                    + juce::String::fromUTF8(
                        "」を上書きしてリビジョンを更新します。\n\n現在: r")
                    + juce::String(static_cast<int>(revision))
                    + juce::String::fromUTF8("  更新後: r")
                    + juce::String(static_cast<int>(revision + 1)))
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("更新して上書き"), 1}.withPreferredAction())
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                .withAssociatedComponent(this),
            [safe](int result) {
                if (safe != nullptr && result == 1) {
                    safe->performSaveLibraryEntry(false);
                }
            });
    }

    void performSaveLibraryEntry(bool save_as) {
        auto entry = captureLibraryEntry();
        if (entry.name.empty()) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "保存する音色名を入力してください"));
            name_.grabKeyboardFocus();
            return;
        }
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを更新できません"));
            return;
        }
        const bool creating = save_as || !selected_library_id_;
        if (creating) {
            entry.name = library_.uniqueName(
                mgstc::engine::TimbreCategory::Opll,
                entry.name);
            selected_library_id_ = library_.add(
                std::move(entry), unixTimeNow());
        } else if (!library_.update(
                       *selected_library_id_,
                       entry,
                       unixTimeNow())) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択音色は他の画面で削除されています"));
            selected_library_id_.reset();
            refreshLibraryList();
            return;
        }
        const bool saved = persistLibrary();
        if (!saved) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "ライブラリファイルを更新できませんでした"));
            return;
        }
        const bool assigned = !creating || !selected_library_id_
            || assignNewToneToSelectedSet(
                library_set_filter_,
                set_filter_state_,
                *selected_library_id_,
                0);
        refreshLibraryList();
        selectLibraryEntryFromList();
        notifyLibraryContentsChanged();
        setEditorBaseline();
        updateStatus(
            save_as
                ? juce::String::fromUTF8(
                    "新しいOPLL音色として保存しました")
                : juce::String::fromUTF8(
                    "OPLL音色を保存しました"));
        if (!assigned) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                setAssignmentFailedMessage());
        }
    }

    void notifyLibraryContentsChanged() {
        if (libraries_changed_) {
            libraries_changed_();
        }
    }

    void setEditorBaseline() {
        editor_baseline_ = captureLibraryEntry();
        editor_baseline_id_ = selected_library_id_;
        editor_baseline_valid_ = true;
    }

    void renameSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "名前を変更する音色を選択してください"));
            return;
        }
        const auto requested = utf8Text(name_.getText().trim());
        if (requested.empty()) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                juce::String::fromUTF8("新しい名前を入力してください"));
            return;
        }
        ScopedLibraryIpcLock lock(library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "共有ライブラリを読み直せませんでした"));
            return;
        }
        const auto* source = library_.find(*selected_library_id_);
        if (!source) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "選択した音色は削除されています"));
            return;
        }
        auto renamed = *source;
        renamed.name = requested;
        if (!library_.update(
                *selected_library_id_, renamed, unixTimeNow())
            || !persistLibrary()) {
            showError(
                juce::String::fromUTF8("OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "名前の変更を保存できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        refreshLibraryList();
        selectLibraryEntryFromList();
        setEditorBaseline();
        updateStatus(juce::String::fromUTF8("音色名を変更しました"));
    }

    void deleteSelectedLibraryEntry() {
        const auto* entry = selectedLibraryEntry();
        if (!entry) {
            showError(
                juce::String::fromUTF8(
                    "OPLL音色ライブラリ"),
                juce::String::fromUTF8(
                    "削除する音色を選択してください"));
            return;
        }
        const auto id = entry->id;
        const auto entry_name =
            juce::String::fromUTF8(entry->name.c_str());
        juce::Component::SafePointer<
            OpllEditorComponent> safe(this);
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions()
                .withIconType(
                    juce::MessageBoxIconType::WarningIcon)
                .withTitle(
                    juce::String::fromUTF8(
                        "OPLL音色ライブラリ"))
                .withMessage(
                    juce::String::fromUTF8("「")
                    + entry_name
                    + juce::String::fromUTF8(
                        "」を削除しますか？"))
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("削除"), 1}.withPreferredAction())
                .withButton(juce::MessageBoxButtonOptions{juce::String::fromUTF8("キャンセル"), 0}.withRole(juce::MessageBoxButtonRole::cancel))
                .withAssociatedComponent(this),
            [safe, id](int result) {
                if (safe == nullptr || result != 1) {
                    return;
                }
                ScopedLibraryIpcLock lock(
                    safe->library_lock_);
                if (!lock.isLocked()
                    || !safe->reloadLibraryFromDisk()
                    || !safe->library_.erase(id)
                    || !safe->persistLibrary()) {
                    safe->showError(
                        juce::String::fromUTF8(
                            "OPLL音色ライブラリ"),
                        juce::String::fromUTF8(
                            "削除結果を保存できませんでした"));
                    return;
                }
                safe->selected_library_id_.reset();
                safe->name_.clear();
                safe->selected_tags_.clear();
                safe->updateTagButtons();
                safe->memo_.clear();
                safe->favorite_.setToggleState(
                    false, juce::dontSendNotification);
                safe->refreshLibraryList();
                safe->notifyLibraryContentsChanged();
                safe->setEditorBaseline();
                safe->updateStatus(
                    juce::String::fromUTF8(
                        "OPLL音色を削除しました"));
            });
    }

    void importLibraryFile() {
        juce::FileChooser chooser(
            juce::String::fromUTF8(
                "音色ライブラリを取り込む"),
            {},
            "*.mgstc;*.dat");
        if (!chooser.browseForFileToOpen()) {
            return;
        }
        const auto source =
            utf8Text(chooser.getResult().loadFileAsString());
        if (mgstc::engine::detectMgstcFileKind(source)
            == mgstc::engine::MgstcPortableKind::ToneSet) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "ライブラリ管理のインポートで読み込んでください"));
            return;
        }
        ScopedLibraryIpcLock lock(
            library_lock_);
        if (!lock.isLocked() || !reloadLibraryFromDisk()) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "共有ライブラリを更新できません"));
            return;
        }
        std::string error;
        const auto imported_ids = library_.importSerialized(
            source, unixTimeNow(), &error);
        if (!imported_ids) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "対応するライブラリではありません"));
            return;
        }
        std::optional<std::uint64_t> first_opll;
        for (const auto id : *imported_ids) {
            const auto* imported = library_.find(id);
            if (imported
                && imported->category
                    == mgstc::engine::TimbreCategory::Opll) {
                first_opll = id;
                break;
            }
        }
        if (!persistLibrary()) {
            showError(
                juce::String::fromUTF8("ライブラリ取込"),
                juce::String::fromUTF8(
                    "取込結果を保存できませんでした"));
            return;
        }
        notifyLibraryContentsChanged();
        selected_library_id_ = first_opll;
        refreshLibraryList();
        if (first_opll && selected_library_id_) {
            selectLibraryEntryFromList();
        }
        updateStatus(
            juce::String(
                static_cast<int>(imported_ids->size()))
            + juce::String::fromUTF8(
                "件の音色を取り込みました"));
    }

    void exportSelectedLibraryEntry() {
        if (!selected_library_id_) {
            showError(
                juce::String::fromUTF8("ライブラリ書出"),
                juce::String::fromUTF8(
                    "書き出す音色を選択してください"));
            return;
        }
        const auto id = *selected_library_id_;
        std::optional<std::string> contents;
        {
            ScopedLibraryIpcLock lock(
                library_lock_);
            if (!lock.isLocked() || !reloadLibraryFromDisk()) {
                showError(
                    juce::String::fromUTF8("ライブラリ書出"),
                    juce::String::fromUTF8(
                        "共有ライブラリを読み直せません"));
                return;
            }
            contents = library_.serializeEntry(id);
            if (!contents) {
                selected_library_id_.reset();
                refreshLibraryList();
                showError(
                    juce::String::fromUTF8("ライブラリ書出"),
                    juce::String::fromUTF8(
                        "選択音色は他の画面で削除されています"));
                return;
            }
        }
        juce::FileChooser chooser(
            juce::String::fromUTF8(
                "選択音色を書き出す"),
            juce::File::getCurrentWorkingDirectory()
                .getChildFile("opll-timbre.mgstc"),
            "*.mgstc");
        if (!chooser.browseForFileToSave(true)) {
            return;
        }
        if (!chooser.getResult().replaceWithData(
                contents->data(), contents->size())) {
            showError(
                juce::String::fromUTF8("ライブラリ書出"),
                juce::String::fromUTF8(
                    "音色を書き出せませんでした"));
            return;
        }
        updateStatus(
            juce::String::fromUTF8(
                "選択OPLL音色を書き出しました"));
    }

    [[nodiscard]] static bool samePatch(
        const mgstc::engine::OpllPatchParameters& left,
        const mgstc::engine::OpllPatchParameters& right) {
        return mgstc::engine::encodeOpllPatch(left)
            == mgstc::engine::encodeOpllPatch(right);
    }

    void recordHistory(bool force = false) {
        if (!force && samePatch(history_[history_cursor_], patch_)) {
            return;
        }
        history_.erase(
            history_.begin()
                + static_cast<std::ptrdiff_t>(
                    history_cursor_ + 1),
            history_.end());
        history_.push_back(patch_);
        if (history_.size() > 257) {
            history_.erase(history_.begin());
        } else {
            ++history_cursor_;
        }
        updateHistoryButtons();
    }

    void commitPatch(
        const mgstc::engine::OpllPatchParameters& patch,
        bool force_history = false) {
        if (conversion_ && !force_history) return;
        ++author_revision_;
        const bool changed = !samePatch(patch_, patch);
        patch_ = patch;
        syncControls();
        updateDefinitionPreview();
        if (changed || force_history) {
            recordHistory(force_history);
        }
        auditionAfterEdit();
        publishOwnedSnapshot();
    }

    void restoreHistory() {
        patch_ = history_[history_cursor_];
        syncControls();
        updateDefinitionPreview();
        updateHistoryButtons();
        auditionAfterEdit();
        updateStatus(
            juce::String::fromUTF8(
                "履歴からOPLL音色を復元しました"));
    }

    void undo() {
        if (conversion_) return;
        if (history_cursor_ == 0) {
            return;
        }
        --history_cursor_;
        restoreHistory();
    }

    void redo() {
        if (conversion_) return;
        if (history_cursor_ + 1 >= history_.size()) {
            return;
        }
        ++history_cursor_;
        restoreHistory();
    }

    void updateHistoryButtons() {
        undo_.setEnabled(history_cursor_ > 0);
        redo_.setEnabled(
            history_cursor_ + 1 < history_.size());
    }

    [[nodiscard]] std::optional<
        mgstc::engine::OpllPatchParameters>
    selectedRomPatch() const {
        const auto selected = rom_preset_.getSelectedId();
        if (selected < 1 || selected > 15) {
            return std::nullopt;
        }
        return mgstc::engine::ym2413RomPatch(
            static_cast<std::uint8_t>(selected));
    }

    void syncControls() {
        syncing_ = true;
        patch_panel_.setParameters(patch_);
        syncing_ = false;
        refreshEnvelopeTrace();
    }

    void refreshEnvelopeTrace() {
        patch_panel_.setAuditionNote(last_audition_note_);
        patch_panel_.refreshEnvelopeTrace();
    }

    void updateAuditionNoteLabels() {
        patch_panel_.setAuditionNote(last_audition_note_);
    }

    void auditionAfterEdit(
        const mgstc::engine::OpllPatchParameters*
            preview = nullptr) {
        if (usesCompositeAudition()) {
            if (preview) {
                if (immediate_audition_.getToggleState())
                    static_cast<void>(auditionOneSecond(preview));
                else static_cast<void>(previewOwnedPatch(*preview));
                return;
            }
            publishOwnedSnapshot();
            if (immediate_audition_.getToggleState()) {
                link_.owned_audition.one_second();
                performance_keyboard_.showPreviewNote(last_audition_note_);
                audition_stop_time_ms_ =
                    juce::Time::getMillisecondCounterHiRes() + 1000.0;
            } else {
                link_.owned_audition.sync_program();
            }
            return;
        }
        if (immediate_audition_.getToggleState()) {
            static_cast<void>(auditionOneSecond(preview));
            return;
        }
        // 即時発声OFFでも共有プログラムへ確定音色を反映する。
        if (preview == nullptr) {
            static_cast<void>(configureEngine(false));
        }
    }

    void controlsChanged(bool commit = true) {
        if (syncing_ || conversion_) return;
        ++author_revision_;
        patch_ = patch_panel_.parameters();
        if (commit) {
            recordHistory();
        }
        refreshEnvelopeTrace();
        updateDefinitionPreview();
        auditionAfterEdit();
        updateStatus(
            commit
                ? juce::String::fromUTF8(
                      "OPLL音色を更新しました")
                : juce::String::fromUTF8(
                      "OPLL音色を編集中"));
    }

    void envelopeGraphChanged(bool commit) {
        controlsChanged(commit);
    }

    [[nodiscard]] std::optional<std::uint8_t>
    outputNumber() const {
        const auto text = output_number_.getText().trim();
        if (text.isEmpty()) {
            return std::nullopt;
        }
        const auto value = text.getIntValue();
        if (value < 15 || value > 31) {
            return std::nullopt;
        }
        return static_cast<std::uint8_t>(value);
    }

    void updateDefinitionPreview() {
        const auto number = outputNumber();
        if (!number) {
            UiFonts::setMgscPreviewText(
                mgsc_preview_,
                juce::String::fromUTF8(
                    "一時出力番号は15～31で入力してください。"));
            return;
        }
        const auto definition =
            mgstc::engine::formatMgsOpllDefinition(
                patch_,
                *number,
                utf8Text(name_.getText().trim()));
        UiFonts::setMgscPreviewText(
            mgsc_preview_,
            juce::String::fromUTF8(
                definition.data(),
                static_cast<int>(definition.size())));
    }

    void clearEngineVoices(bool arm_hang_silence = true) {
        for (std::uint8_t channel = 0; channel < 9; ++channel) {
            const auto track = static_cast<std::uint8_t>(
                kOpllTrack + channel);
            static_cast<void>(session_.audition().noteOff(track));
            if (arm_hang_silence) {
                session_.audition().armOpllKeyOffSilence(track);
            } else {
                session_.audition().cancelOpllKeyOffSilence(track);
            }
        }
        static_cast<void>(voice_allocator_.allNotesOff());
    }

    void silenceAllVoices() {
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        if (usesCompositeAudition()) {
            link_.owned_audition.stop_preview();
        }
        clearEngineVoices(true);
    }

    void applyHostCapabilities() {
        const auto caps = session_.snapshot().capabilities;
        if (!caps.spectrum_analyzer && !caps.spectrogram) {
            greyOutHostControl(spectrogram_);
        }
        if (!caps.independent_scc_opll_workbench) {
            open_composite_.setVisible(false);
            open_scc_.setVisible(false);
        }
        if (!caps.waveform_scope) {
            greyOutHostControl(scope_);
        }
        if (!caps.tone_library) {
            greyOutHostControl(library_filter_);
            greyOutHostControl(library_set_filter_);
            greyOutHostControl(library_tag_filter_);
            greyOutHostControl(tag_manage_);
            greyOutHostControl(favorite_only_);
            greyOutHostControl(library_sort_);
            greyOutHostControl(library_list_);
            greyOutHostControl(library_load_);
            greyOutHostControl(library_save_);
            greyOutHostControl(library_save_as_);
            greyOutHostControl(library_rename_);
            greyOutHostControl(library_delete_);
            greyOutHostControl(library_import_);
            greyOutHostControl(library_export_);
        }
    }

    [[nodiscard]] bool usesCompositeAudition() const noexcept {
        return owned_edit_snapshot_.has_value()
            && link_.owned_audition.ready();
    }

    bool previewOwnedPatch(const mgstc::engine::OpllPatchParameters& patch,
        std::optional<std::uint8_t> note = {}, bool one_second = false) {
        if (!owned_edit_snapshot_ || !link_.owned_audition.preview) return false;
        auto snapshot = *owned_edit_snapshot_;
        snapshot.opll_registers = mgstc::engine::encodeOpllPatch(patch);
        if (link_.owned_audition.set_whole_composite)
            link_.owned_audition.set_whole_composite(performance_keyboard_.wholeComposite());
        owned_preview_snapshot_ = snapshot;
        return link_.owned_audition.preview(snapshot, note, one_second);
    }

    bool configureEngine(
        bool retrigger,
        const mgstc::engine::OpllPatchParameters* preview = nullptr,
        std::optional<std::uint8_t> note = {}) {
        if (usesCompositeAudition()) {
            juce::ignoreUnused(retrigger);
            if (preview) return previewOwnedPatch(*preview);
            publishOwnedSnapshot();
            link_.owned_audition.sync_program();
            return true;
        }
        MGSTC_UI_ACTIVITY("opll: configureEngine (shared program)");
        clearEngineVoices(false);
        session_.audition().clearOpllKeyOffSilence();
        engine_holds_temporary_program_ = (preview != nullptr);
        const auto& patch = preview != nullptr ? *preview : patch_;
        const auto shared = session_.snapshot();
        SharedAuditionRequest request;
        request.scc = &shared.shared_scc_waveform;
        request.opll = &patch;
        request.retrigger = retrigger;
        request.track = kOpllTrack;
        request.note = note.value_or(last_audition_note_);
        request.commit_opll = preview == nullptr;
        const auto configured = session_.audition().submitShared(request);
        if (configured && preview == nullptr) {
            const auto applied = session_.snapshot();
            applied_shared_scc_revision_ = applied.shared_scc_revision;
            applied_shared_opll_revision_ = applied.shared_opll_revision;
        }
        return configured;
    }

    void startPerformanceNote(std::uint8_t note) {
        if (link_.conversion_note_on) {
            link_.conversion_note_on(note);
            return;
        }
        auto candidate = conversion_ ? conversion_->keyboardCandidate() : nullptr;
        if (candidate && conversion_keyboard_patch_ && performance_keyboard_.hasActiveNote())
            candidate = conversion_keyboard_patch_;
        if (conversion_ && !conversion_->beginKeyboardAudition()) return;
        if (candidate && conversion_keyboard_patch_ != candidate && !usesCompositeAudition()) {
            if (!configureEngine(false, &candidate->patch)) return;
            conversion_keyboard_patch_ = candidate;
        }
        audition_stop_time_ms_.reset();
        performance_keyboard_.clearPreviewNote();
        last_audition_note_ = note;
        saveLastAuditionNoteSetting(last_audition_note_);
        updateAuditionNoteLabels();
        pending_envelope_trace_refresh_ = true;
        if (usesCompositeAudition()) {
            if (candidate) {
                static_cast<void>(previewOwnedPatch(candidate->patch, note, false));
                return;
            }
            if (owned_preview_snapshot_ && link_.owned_audition.preview) {
                static_cast<void>(link_.owned_audition.preview(*owned_preview_snapshot_, note, false));
                return;
            }
            if (!conversion_) publishOwnedSnapshot();
            link_.owned_audition.note_on(note);
            return;
        }
        if (!engine_ready_) {
            return;
        }
        // 一時試聴が残っていると鍵盤が未確定音色を鳴らすため、確定へ戻す。
        if (engine_holds_temporary_program_ && !candidate
            && !configureEngine(false)) {
            return;
        }
        const auto assignment = voice_allocator_.noteOn(note);
        const auto track = static_cast<std::uint8_t>(
            kOpllTrack + assignment.channel);
        session_.audition().cancelOpllKeyOffSilence(track);
        if (assignment.stolen_note) {
            static_cast<void>(session_.audition().noteOff(track));
        }
        if (!session_.audition().noteOn(track, note)) {
            static_cast<void>(voice_allocator_.noteOff(note));
            return;
        }
    }

    void stopPerformanceNote(std::uint8_t note) {
        if (link_.conversion_note_off) {
            link_.conversion_note_off(note);
            return;
        }
        audition_stop_time_ms_.reset();
        if (conversion_ && !performance_keyboard_.hasActiveNote()) {
            conversion_->keyboardEnded();
            conversion_keyboard_patch_.reset();
        }
        if (usesCompositeAudition()) {
            link_.owned_audition.note_off(note);
            return;
        }
        const auto channel = voice_allocator_.noteOff(note);
        if (!channel) {
            return;
        }
        const auto track = static_cast<std::uint8_t>(
            kOpllTrack + *channel);
        static_cast<void>(session_.audition().noteOff(track));
        session_.audition().armOpllKeyOffSilence(track);
    }

    [[nodiscard]] bool auditionOneSecond(
        const mgstc::engine::OpllPatchParameters* preview = nullptr,
        std::optional<std::uint8_t> note = {}) {
        const auto pitch = note.value_or(last_audition_note_);
        if (usesCompositeAudition()) {
            if (preview) {
                if (!previewOwnedPatch(*preview, pitch, true)) return false;
            } else {
                publishOwnedSnapshot();
                link_.owned_audition.one_second();
            }
            performance_keyboard_.showPreviewNote(pitch);
            audition_stop_time_ms_ =
                juce::Time::getMillisecondCounterHiRes() + 1000.0;
            return true;
        }
        if (!engine_ready_
            || !configureEngine(true, preview, note)) {
            return false;
        }
        performance_keyboard_.showPreviewNote(pitch);
        audition_stop_time_ms_ =
            juce::Time::getMillisecondCounterHiRes() + 1000.0;
        return true;
    }

    void timerCallback() override {
        pollOpllConversion();
        synchronizeMasterVolumeSlider(
            master_volume_, master_volume_revision_, session_);
        if (pending_envelope_trace_refresh_) {
            pending_envelope_trace_refresh_ = false;
            refreshEnvelopeTrace();
        }
        if (++settings_poll_ticks_ >= 30) {
            settings_poll_ticks_ = 0;
            immediate_audition_.setToggleState(
                loadOpllImmediateAuditionSetting(),
                juce::dontSendNotification);
            const auto shared_note =
                loadLastAuditionNoteSetting();
            if (!performance_keyboard_.hasActiveNote()
                && shared_note != last_audition_note_) {
                last_audition_note_ = shared_note;
                updateAuditionNoteLabels();
                pending_envelope_trace_refresh_ = true;
            }
        }
        const double scope_started = juce::Time::getMillisecondCounterHiRes();
        mgstc::engine::OpllScopeFrame frame{};
        if (session_.snapshot().capabilities.waveform_scope
            && componentWindowIsActive(*this)) {
            bool changed = false;
            for (std::size_t count = 0; count < 32; ++count) {
                if (!session_.pollOpllScopeHistory(frame)) break;
                scope_.appendFrame(frame, last_audition_note_, false);
                changed = true;
            }
            if (changed) {
                MGSTC_UI_ACTIVITY("opll: scope history display");
            }
            scope_.refreshDisplayIfDue(scope_started);
        }
        if (audition_stop_time_ms_
            && juce::Time::getMillisecondCounterHiRes()
                >= *audition_stop_time_ms_) {
            silenceAllVoices();
            if (engine_holds_temporary_program_) {
                static_cast<void>(configureEngine(false));
            }
        }
    }

    void updateStatus(const juce::String& text) {
        status_.setText(text, juce::dontSendNotification);
    }

    EditorOpenCallback open_editor_;
    SpectrogramOpenCallback open_spectrogram_;
    TagManagementCallback manage_tags_;
    LibrariesChangedCallback libraries_changed_;
    EditorSession& session_;
    EditorLink& link_;
    std::uint64_t ui_scale_listener_{};
    juce::TooltipWindow tooltip_window_;
    SwitchLookAndFeel switch_look_and_feel_;
    bool envelope_context_{};
    std::optional<mgstc::engine::SavedTimbreReference> owned_edit_snapshot_;
    std::optional<mgstc::engine::SavedTimbreReference> owned_preview_snapshot_;
    mgstc::engine::OpllPatchParameters patch_;
    std::optional<int> ui_scale_session_override_;
    std::vector<mgstc::engine::OpllPatchParameters> history_;
    std::unique_ptr<CompositeWavPcmPlayer> conversion_pcm_;
    std::unique_ptr<OpllConversionSession> conversion_;
    std::vector<std::pair<juce::Component*, bool>> conversion_edit_controls_;
    OpllConversionTask::Candidate conversion_keyboard_patch_;
    std::optional<double> conversion_original_end_;
    std::uint64_t author_revision_{};
    std::size_t history_cursor_{};
    OpllPatchParameterPanel patch_panel_;
    juce::Rectangle<int> library_panel_bounds_;
    juce::Label title_;
    juce::Label description_;
    juce::DrawableButton load_{
        "load", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton save_{
        "save", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton paste_{
        "paste", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton copy_{
        "copy", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton undo_{
        "undo", juce::DrawableButton::ImageOnButtonBackground};
    juce::DrawableButton redo_{
        "redo", juce::DrawableButton::ImageOnButtonBackground};
    juce::TextButton import_wave_;
    juce::TextButton import_audacity_;
    juce::ComboBox rom_preset_;
    juce::TextButton rom_load_;
    juce::DrawableButton immediate_audition_{
        "immediate audition",
        juce::DrawableButton::ImageOnButtonBackground};
    EditorNavigationButton open_scc_{2};
    EditorNavigationButton open_composite_{0};
    juce::TextButton spectrogram_;
    juce::DrawableButton convert_to_scc_{
        "convert-to-scc",
        juce::DrawableButton::ImageOnButtonBackground};
    juce::Label scope_title_;
    OpllScopeComponent scope_;
    juce::Label output_number_label_;
    juce::TextEditor output_number_;
    juce::Label mgsc_title_;
    juce::TextEditor mgsc_preview_;
    juce::Label library_title_;
    juce::TextEditor library_filter_;
    juce::ComboBox library_set_filter_;
    EditorSetFilterState set_filter_state_;
    juce::TextButton library_tag_filter_;
    juce::TextButton tag_manage_;
    juce::ToggleButton favorite_only_;
    juce::TextButton library_ab_;
    juce::ComboBox library_sort_;
    juce::ComboBox library_list_;
    juce::TextEditor name_;
    juce::TextButton tags_;
    juce::TextEditor memo_;
    juce::ToggleButton favorite_;
    juce::TextButton library_new_;
    juce::TextButton library_load_;
    juce::TextButton library_save_;
    juce::TextButton library_save_as_;
    juce::TextButton library_rename_;
    juce::TextButton library_delete_;
    juce::TextButton library_import_;
    juce::TextButton library_export_;
    juce::Label status_;
    juce::DrawableButton settings_{
        "settings", juce::DrawableButton::ImageOnButtonBackground};
    SoundOutputSwitch output_switch_;
    juce::Slider master_volume_;
    juce::Label master_volume_label_;
    PerformanceKeyboard performance_keyboard_;
    mgstc::engine::SequentialVoiceAllocator voice_allocator_{9};
    mgstc::engine::TimbreLibrary library_;
    std::vector<std::uint64_t> library_ids_;
    std::optional<std::uint64_t> selected_library_id_;
    std::optional<mgstc::engine::TimbreLibraryEntry>
        library_preview_;
    bool library_ab_next_b_{true};
    std::vector<std::string> selected_tags_;
    std::vector<std::string> selected_filter_tags_;
    mgstc::engine::TimbreLibraryEntry editor_baseline_;
    std::optional<std::uint64_t> editor_baseline_id_;
    juce::InterProcessLock library_lock_{
        "MgsToneCraftTimbreLibraryV1"};
    bool editor_baseline_valid_{};
    bool syncing_{};
    bool engine_ready_{};
    bool engine_holds_temporary_program_{};
    bool pending_envelope_trace_refresh_{};
    std::uint64_t applied_shared_scc_revision_{};
    std::uint64_t applied_shared_opll_revision_{};
    std::optional<std::uint64_t> library_manager_performance_id_;
    std::optional<mgstc::engine::OpllPatchParameters>
        library_manager_preview_patch_;
    std::uint8_t last_audition_note_{kPreviewNote};
    int settings_poll_ticks_{};
    std::uint64_t master_volume_revision_{};
    std::optional<double> audition_stop_time_ms_;
};


}  // namespace mgstc::app
