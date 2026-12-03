// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/timbre_library.hpp"

namespace mgstc::engine {
struct OpllScopeFrame;
}

namespace mgstc::app {

class EditorSession;

struct EnvelopeTimbreCatalogItem {
    std::uint64_t library_id{};
    juce::String name;
    std::uint32_t revision{1};
    bool favorite{};
    bool current_assignment{};
    std::optional<std::uint8_t> assigned_number;
    std::vector<std::string> tags;
    juce::String memo;
    std::int64_t last_used_unix_seconds{};
    std::int64_t updated_unix_seconds{};
};

struct EnvelopeTimbreChoice {
    engine::TimbrePick pick{engine::TimbrePick::Library};
    std::uint64_t library_id{};
    std::uint8_t rom_number{};
    // UI-only preset selection; committed as an existing owned Library snapshot.
    std::optional<engine::SccWavePreset> scc_preset;
};

[[nodiscard]] inline juce::String envelopeTimbreCatalogLabel(
    const EnvelopeTimbreCatalogItem& item) {
    auto label = item.name;
    if (item.current_assignment) {
        label = juce::String::fromUTF8("現在 ") + label;
    }
    if (item.favorite) {
        label = juce::String::fromUTF8("★ ") + label;
    }
    if (item.revision != 0) {
        label += " (r" + juce::String(static_cast<int>(item.revision)) + ")";
    }
    if (item.assigned_number) {
        label += "  #"
            + juce::String(static_cast<int>(*item.assigned_number));
    }
    return label;
}

struct LayerBaseTimbreAssign {
    std::optional<std::uint64_t> library_id;
    std::optional<std::uint8_t> opll_rom;
};

// Author-edit boundary only. Restoring/loading a complete snapshot must not call
// this: confirmed WAV plans remain authoritative until their inputs are edited.
[[nodiscard]] bool invalidateEditedSccMorphPlans(
    const engine::CompositeTimbre& before, engine::CompositeTimbre& after);

class CompositeTimeline final : public juce::Component {
public:
    using EditCallback = std::function<void(
        const engine::CompositeTimbre&, bool, bool)>;
    using StatusCallback = std::function<void(const juce::String&)>;
    using CatalogCallback = std::function<
        std::vector<EnvelopeTimbreCatalogItem>(engine::TimbreSource)>;
    using OpenTimbreCallback = std::function<void(
        const juce::String&, std::optional<std::uint64_t>)>;
    using PatchSlideCallback = std::function<void(std::size_t)>;
    using AssignTimbreCallback = std::function<void(
        std::size_t, LayerBaseTimbreAssign)>;
    using TimbreNameCallback = std::function<juce::String(std::uint64_t)>;
    using TimbreLibraryCallback =
        std::function<const engine::TimbreLibrary*()>;
    using ManageTagsCallback = std::function<void()>;
    using LibraryReplaceCallback = std::function<void(
        engine::TimbreSource, std::size_t)>;
    using MutateTimbreNameCallback =
        std::function<bool(std::uint64_t, juce::String)>;
    using MutateTimbreTagsCallback =
        std::function<bool(std::uint64_t, std::vector<std::string>)>;
    using MutateTimbreMemoCallback =
        std::function<bool(std::uint64_t, juce::String)>;
    using LfoSessionCallback =
        std::function<void(std::optional<std::size_t>, bool, bool)>;
    using LfoPollKeysCallback = std::function<void()>;
    using ManualYPreviewCallback = std::function<void(
        engine::CompositeTimbre, std::uint8_t, bool)>;

    CompositeTimeline();
    ~CompositeTimeline() override;

    CompositeTimeline(const CompositeTimeline&) = delete;
    CompositeTimeline& operator=(const CompositeTimeline&) = delete;

    void setEditCallback(EditCallback callback);
    void setStatusCallback(StatusCallback callback);
    void setTimbreCatalogCallback(CatalogCallback callback);
    void setOpenTimbreCallback(OpenTimbreCallback callback);
    void setAssignTimbreCallback(AssignTimbreCallback callback);
    void setPatchSlideCallback(PatchSlideCallback callback);
    void setTimbreNameCallback(TimbreNameCallback callback);
    void setTimbreLibraryCallback(TimbreLibraryCallback callback);
    void setManageTagsCallback(ManageTagsCallback callback);
    void setLibraryReplaceCallback(LibraryReplaceCallback callback);
    void setBaseTimbrePerformance(
        std::function<void(std::uint8_t)> note_on,
        std::function<void(std::uint8_t)> note_off,
        std::function<void()> audition);
    void setManualYPerformance(
        ManualYPreviewCallback preview,
        std::function<void(std::uint8_t)> note_off,
        std::function<void()> end);
    void setMutateTimbreNameCallback(MutateTimbreNameCallback callback);
    void setMutateTimbreTagsCallback(MutateTimbreTagsCallback callback);
    void setMutateTimbreMemoCallback(MutateTimbreMemoCallback callback);
    void setLfoSessionCallback(LfoSessionCallback callback);
    void setLfoPollKeysCallback(LfoPollKeysCallback callback);
    void setEditorSession(EditorSession* session) noexcept;
    void setPlaybackTempo(int tempo_bpm);
    void applySessionAllocationStarts(engine::CompositeTimbre& timbre) const;
    void setLayerEditIds(const std::vector<std::uint64_t>& ids);
    void setTimbre(
        const engine::CompositeTimbre& timbre,
        bool reset_scroll_extent = false);
    // Shared commands used by timeline gestures and keyboard/menu actions.
    [[nodiscard]] bool setLoopStart(std::size_t layer, int count);
    void clearLoop(std::size_t layer);
    void cancelPendingDialogs();
    void refreshUiScaleFonts();
    void setInspectorVisible(bool visible);
    void setInspectorFooterExtension(int height);
    [[nodiscard]] static juce::String verifyWorkspace(const juce::File& snapshot_directory);
    [[nodiscard]] bool appendScopeFrame(
        const engine::OpllScopeFrame& frame,
        std::uint8_t midi_note);
    void setScopeTracks(const std::array<int, 17>& tracks, std::uint64_t context);
    void repaintScopeOverlay();
    // Once per display tick, after appending all available frames.
    void refreshScopeDisplay();
    // Timer-only cadence; new note/context changes bypass skipped ticks.
    bool refreshScopeDisplayIfDue(double update_started_ms);
    void setScopeOutputGain(float gain);

    void resized() override;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mgstc::app
