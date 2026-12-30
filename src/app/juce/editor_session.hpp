// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/timbre_library.hpp"
#include "patchslide_stock.hpp"
#include "hardware_output_control.hpp"

namespace mgstc::engine {
struct OpllScopeFrame;
struct SourcePcm;
}

namespace mgstc::app {

// What this host may run. The shared editor reads these flags and must not
// start a backend whose flag is false. Standalone keeps the current set on.
// Plugin hosts audio/MIDI in the DAW; editing, analysis and hardware are shared.
struct EditorCapabilities {
    bool spectrum_analyzer{true};
    bool spectrogram{true};
    bool waveform_scope{true};
    // Composite Editor MIX / lane playback waveform. Distinct from the
    // independent OPLL Waveform Scope workbench (waveform_scope).
    bool composite_playback_waveform{true};
    bool audio_device_settings{true};
    bool midi_device_settings{true};
    bool hardware_output{true};
    bool mamidi{true};
    bool vsif{true};
    bool tone_library{true};
    bool on_screen_keyboard{true};
    // Independent SCC / OPLL workbench windows. Plugin sound authority is the
    // Processor Composite, so these stay off; Composite-owned layer editors stay
    // on.
    bool independent_scc_opll_workbench{true};
};

[[nodiscard]] inline EditorCapabilities standaloneEditorCapabilities() noexcept {
    return {};
}

[[nodiscard]] inline EditorCapabilities pluginEditorCapabilities() noexcept {
    EditorCapabilities caps;
    caps.composite_playback_waveform = true;
    caps.audio_device_settings = false;
    caps.midi_device_settings = false;
    caps.vsif = false;
    caps.independent_scc_opll_workbench = false;
    return caps;
}

// Standalone settings.ini and device lists. Plugin capabilities leave this
// false, so the shared view must not read or write that file.
[[nodiscard]] inline bool standaloneHostPreferences(
    const EditorCapabilities& caps) noexcept {
    return caps.audio_device_settings || caps.midi_device_settings;
}

enum class PcAudioBackend : std::uint8_t {
    Wasapi,
    Asio,
};

// Plain copy of the MAmidi route fields. Defaults match MAmidiMemoSoundOutput.
// The session header does not include RealtimeEngineHost.
struct HardwareOutputSettings {
    std::string host{"localhost"};
    std::uint16_t port{30000};
    std::uint8_t unit_no{0};
    bool scc_plus{false};
    bool waveform_monitor{false};
};

struct EditorSnapshot {
    struct MidiDevice {
        juce::String name;
        juce::String identifier;
    };

    EditorCapabilities capabilities{};
    bool audio_running{false};
    int master_volume_percent{100};
    std::uint64_t master_volume_revision{0};
    int opll_keyoff_silence_seconds{0};
    PcAudioBackend pc_audio_backend{PcAudioBackend::Wasapi};
    std::string asio_driver_name;
    bool asio_control_panel_available{false};
    std::string pc_audio_status;
    bool hardware_output{false};
    bool desired_hardware_output{false};
    bool hardware_owned{false};
    bool hardware_connected{false};
    bool output_switch_pending{false};
    bool output_operation_failed{};
    bool output_silence_unconfirmed{};
    std::string output_status;
    HardwareOutputSettings hardware_settings{};
    std::vector<MidiDevice> midi_devices;
    int midi_selected_combo_id{1};
    juce::String midi_status;
    std::uint64_t midi_revision{0};
    bool shared_program_active{false};
    mgstc::engine::SccWaveform shared_scc_waveform{};
    std::uint64_t shared_scc_revision{0};
    mgstc::engine::OpllPatchParameters shared_opll_patch{};
    std::uint64_t shared_opll_revision{0};
};

struct CompositeAuditionRequest {
    mgstc::engine::CompositeTimbre* timbre{};
    bool polyphonic{true};
    bool temporary{false};
    bool reserve_restore_slot{false};
    bool restore_committed{false};
    const mgstc::engine::TimbreLibrary* library{};
};

struct AuditionResult {
    bool ok{false};
    bool deferred{false};
    bool update_allocator{false};
    std::uint8_t voice_capacity{1};
    std::optional<std::vector<std::uint64_t>> accepted_layer_ids;
    bool accepted_empty_program{};
};

struct SharedAuditionRequest {
    const mgstc::engine::SccWaveform* scc{};
    const mgstc::engine::OpllPatchParameters* opll{};
    bool retrigger{false};
    std::uint8_t track{};
    std::uint8_t note{60};
    bool commit_scc{false};
    bool commit_opll{false};
};

class OutputBoundary {
public:
    virtual ~OutputBoundary() = default;

    virtual void setMasterVolumePercent(int percent) = 0;
    [[nodiscard]] virtual std::vector<std::string> availableAsioDrivers() = 0;
    [[nodiscard]] virtual bool applyPcAudio(
        PcAudioBackend backend,
        std::string driver_name) = 0;
    [[nodiscard]] virtual bool showAsioControlPanel() = 0;
    [[nodiscard]] virtual std::string hardwareStatus() = 0;
    [[nodiscard]] virtual HardwareRequestReceipt applyHardwareSettings(
        HardwareOutputSettings settings,
        int opll_keyoff_silence_seconds) = 0;
    [[nodiscard]] virtual HardwareRequestReceipt requestHardwareMode(bool hardware) = 0;
    [[nodiscard]] virtual HardwareRequestReceipt reconnectHardware() = 0;
};

class MidiDrainListener {
public:
    virtual ~MidiDrainListener() = default;
    virtual void midiMessagesPending() = 0;
};

class MidiInputBoundary {
public:
    virtual ~MidiInputBoundary() = default;

    virtual void addDrainListener(MidiDrainListener* listener) = 0;
    virtual void removeDrainListener(MidiDrainListener* listener) = 0;
    virtual void refreshDevices(bool select_first) = 0;
    virtual void selectDevice(int combo_id, bool persist) = 0;
    [[nodiscard]] virtual std::vector<juce::MidiMessage>
    takePendingMessages() = 0;
    virtual void clearPendingMessages() = 0;
};

class AuditionBoundary {
public:
    virtual ~AuditionBoundary() = default;

    [[nodiscard]] virtual AuditionResult submitComposite(
        const CompositeAuditionRequest& request) = 0;
    [[nodiscard]] virtual bool submitShared(
        const SharedAuditionRequest& request) = 0;
    virtual void publishSharedScc(const mgstc::engine::SccWaveform& waveform) = 0;
    virtual void publishSharedOpll(
        const mgstc::engine::OpllPatchParameters& patch) = 0;
    [[nodiscard]] virtual bool noteOn(
        std::uint8_t track,
        std::uint8_t note) = 0;
    [[nodiscard]] virtual bool noteOff(std::uint8_t track) = 0;
    virtual void armOpllKeyOffSilence(std::uint8_t track) = 0;
    virtual void cancelOpllKeyOffSilence(std::uint8_t track) = 0;
    virtual void clearOpllKeyOffSilence() = 0;
    virtual void flushPending() = 0;
};

// Completed comparison PCM only. Preparation and ownership changes happen on
// the message thread; a plugin renders the immutable range through host audio.
class PcmPreviewBoundary {
public:
    virtual ~PcmPreviewBoundary() = default;
    [[nodiscard]] virtual bool play(std::shared_ptr<const mgstc::engine::SourcePcm> pcm,
        std::size_t begin, std::size_t end, float gain) = 0;
    virtual void stop() noexcept = 0;
};

class EditorBackgroundTask {
public:
    virtual ~EditorBackgroundTask() = default;
    virtual void cancel() noexcept = 0;
    // Non-audio teardown only. Also prevents a registered but not yet started
    // worker from starting after shutdown.
    virtual void join() noexcept = 0;
    [[nodiscard]] virtual bool completed() const noexcept = 0;
};

class BackgroundTaskBoundary {
public:
    virtual ~BackgroundTaskBoundary() = default;
    // Register before starting. The processor retains ownership through shutdown.
    [[nodiscard]] virtual bool registerTask(std::shared_ptr<EditorBackgroundTask> task) = 0;
};

struct OpllConversionReservation {};

// Thin composition root. No engine() accessor. Scope polls consume frames and
// are not audition. Independent OPLL scope uses waveform_scope.
// Composite Editor playback waveform uses composite_playback_waveform.
struct EditorAuditionPreferences {
    bool composite_immediate{true};
    bool scc_immediate{true};
    bool opll_immediate{true};
    std::uint8_t last_note{60};
};

class EditorSession {
public:
    virtual ~EditorSession() = default;
    // UI only. The standalone session lives for the application; plugin
    // adapters delegate to processor-owned memory across editor recreation.
    virtual std::shared_ptr<PatchSlideStock> patchSlideStock() {
        if (!patchslide_stock_) patchslide_stock_ = std::make_shared<PatchSlideStock>();
        return patchslide_stock_;
    }
    // Message-thread UI preferences, separate from the sound document.
    virtual EditorAuditionPreferences& auditionPreferences() noexcept {
        return audition_preferences_;
    }
    virtual std::uint64_t stateRestoreRevision() const noexcept { return 0; }

    // Read-only copy. Must not consume queues or change host state.
    // ASIO driver enumeration and hardware status text are queries on Output.
    [[nodiscard]] virtual EditorSnapshot snapshot() = 0;
    [[nodiscard]] virtual OutputBoundary& output() noexcept = 0;
    [[nodiscard]] virtual MidiInputBoundary& midi() noexcept = 0;
    [[nodiscard]] virtual AuditionBoundary& audition() noexcept = 0;
    [[nodiscard]] virtual PcmPreviewBoundary* pcmPreview() noexcept { return nullptr; }
    [[nodiscard]] virtual BackgroundTaskBoundary* backgroundTasks() noexcept { return nullptr; }
    // Message thread only. The worker retains the reservation until cancellation
    // reaches its final batch boundary.
    [[nodiscard]] virtual std::shared_ptr<OpllConversionReservation> reserveOpllConversion() {
        if (!opll_conversion_.expired()) return {};
        auto reservation = std::make_shared<OpllConversionReservation>();
        opll_conversion_ = reservation;
        return reservation;
    }
    [[nodiscard]] virtual bool opllConversionReserved() const { return !opll_conversion_.expired(); }
    [[nodiscard]] virtual bool pollOpllScope(
        mgstc::engine::OpllScopeFrame& frame) = 0;
    [[nodiscard]] virtual bool pollLatestOpllScope(
        mgstc::engine::OpllScopeFrame& frame) = 0;
    [[nodiscard]] virtual bool pollOpllScopeHistory(mgstc::engine::OpllScopeFrame& frame) {
        return pollLatestOpllScope(frame);
    }
    // Message thread; queue-ordered before the corresponding NoteOn commands.
    // Failure suppresses the display selection, never the musical event.
    [[nodiscard]] virtual bool setScopeSelection(std::uint32_t, std::uint64_t) { return false; }
private:
    std::weak_ptr<OpllConversionReservation> opll_conversion_;
    EditorAuditionPreferences audition_preferences_;
    std::shared_ptr<PatchSlideStock> patchslide_stock_;
};

// Per-instance editor collaboration. Not engine or plugin state authority.
// Reflecting a program into the host goes through EditorSession only.
struct OwnedAuditionHooks {
    std::function<void()> sync_program;
    std::function<void()> one_second;
    std::function<void(std::uint8_t)> note_on;
    std::function<void(std::uint8_t)> note_off;
    std::function<void()> stop_preview;
    // Optional temporary owned-timbre override. No publication or authoring
    // state changes; a missing note only prepares the audition program.
    std::function<bool(const mgstc::engine::SavedTimbreReference&,
        std::optional<std::uint8_t>, bool)> preview;
    std::function<void(bool)> set_whole_composite;
    std::function<bool(const mgstc::engine::SavedTimbreReference&)> commit_opll_conversion;

    [[nodiscard]] bool ready() const noexcept {
        return static_cast<bool>(sync_program)
            && static_cast<bool>(one_second)
            && static_cast<bool>(note_on)
            && static_cast<bool>(note_off)
            && static_cast<bool>(stop_preview);
    }
};

struct EditorLink {
    std::optional<mgstc::engine::SavedTimbreReference> owned_target;
    std::optional<mgstc::engine::SavedTimbreReference> owned_published;
    std::uint64_t owned_revision{1};
    OwnedAuditionHooks owned_audition{};
    // A composite SCC conversion can play through an already-open OPLL
    // satellite without handing its temporary candidate to authoring.
    std::function<void(std::uint8_t)> conversion_note_on;
    std::function<void(std::uint8_t)> conversion_note_off;

    void publishOwned(mgstc::engine::SavedTimbreReference snapshot) {
        owned_published = std::move(snapshot);
        ++owned_revision;
    }
};

}  // namespace mgstc::app
