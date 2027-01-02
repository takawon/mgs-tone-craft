// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

#include "host_engine_timeline.hpp"
#include "layer_delay_scheduler.hpp"
#include "plugin_state.hpp"
#include "plugin_pcm_preview.hpp"
#include "editor_session.hpp"
#include "hardware_output_control.hpp"
#include "scope_frame_distributor.hpp"
#include "vst3_diagnostic.hpp"
#include "mgstc/audio/stereo_sample_rate_converter.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/realtime_engine_host.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/voice_allocator.hpp"

namespace mgstc::plugin {

class MgstcAudioProcessor final : public juce::AudioProcessor,
                                 private juce::AsyncUpdater {
public:
    static constexpr double kEngineSampleRate = 48'000.0;
    static constexpr std::uint8_t kMaxVoices = 16;
    static constexpr int kScratchFrames = 2048;
    static constexpr std::size_t kSrcChunkMaxFrames = 2048;
    static constexpr std::size_t kMappedEventCapacity = 1024;
    static constexpr bool kProcessBlockUsesScopedNoDenormals = false;

    MgstcAudioProcessor();
    ~MgstcAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void numChannelsChanged() override;
    void numBusesChanged() override;
    void processorLayoutsChanged() override;
    void processBlock(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midi) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) noexcept override;
    // Non-audio, after confirmation by the caller. Addresses never follow content.
    [[nodiscard]] bool applyProgramBankOperation(
        mgstc::engine::BankOperation operation, std::size_t source, std::size_t destination,
        std::optional<mgstc::engine::BankProgram> replacement = std::nullopt);
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Message thread. The editor is not the state authority.
    [[nodiscard]] PluginStateDocument copyPluginState() const;
    [[nodiscard]] std::unique_ptr<PluginBankStateDocument> copyPluginBankState() const;
    [[nodiscard]] std::pair<bool, std::vector<std::uint64_t>> copyEditingIdentity() const;
    enum class StateNoticeKind : std::uint8_t { MissingData, Rejected, Partial, SaveFailed, OpllBaseCompleted, AuditionBusy, AuditionOffline, Count };
    struct StateNotice {
        StateNoticeKind kind{};
        std::uint64_t generation{};
        std::uint64_t count{};
        BankAddresses missing;
        PluginStateStatus restore_status{PluginStateStatus::InvalidContent};
    };
    [[nodiscard]] std::optional<StateNotice> pendingStateNotice() const;
    void acknowledgeStateNotice(StateNoticeKind kind, std::uint64_t generation);

    [[nodiscard]] bool replacePluginState(PluginStateDocument document);
    void setEditorStateRestoredCallback(std::function<void()> callback) {
        editor_state_restored_ = std::move(callback);
    }
    std::uint64_t editorStateRestoreRevision() const noexcept {
        return state_restore_revision_.load(std::memory_order_acquire);
    }
    mgstc::app::EditorAuditionPreferences& editorAuditionPreferences() noexcept {
        return audition_preferences_;
    }
    // Message-thread-only transient stock; never part of Plugin State or audio.
    std::shared_ptr<mgstc::app::PatchSlideStock> editorPatchSlideStock() {
        if (!patchslide_stock_) patchslide_stock_ = std::make_shared<mgstc::app::PatchSlideStock>();
        return patchslide_stock_;
    }

    // Message-thread editor delegation. Does not open OS audio or MIDI.
    // Hardware requests reuse the processor-owned engine. Shared-wave audition is runtime only
    // and is not written into Plugin State.
    [[nodiscard]] bool replaceEditorComposite(
        mgstc::engine::CompositeTimbre sound,
        bool polyphonic,
        std::uint8_t& voice_capacity,
        std::optional<std::uint64_t> expected_restore_revision = {});
    [[nodiscard]] bool previewEditorComposite(
        mgstc::engine::CompositeTimbre sound,
        bool polyphonic,
        std::uint8_t& voice_capacity,
        std::optional<std::uint64_t> expected_restore_revision = {},
        bool reserve_restore_slot = false, bool* deferred = nullptr);
    [[nodiscard]] bool editorNoteOn(
        std::uint8_t track,
        std::uint8_t note,
        std::optional<std::uint64_t> expected_restore_revision = {});
    [[nodiscard]] bool editorNoteOff(std::uint8_t track,
        std::optional<std::uint64_t> expected_restore_revision = {});
    void editorSilenceTrack(std::uint8_t track,
        std::optional<std::uint64_t> expected_restore_revision = {});
    void editorFlushPending();
    [[nodiscard]] bool editorPlayPcmPreview(
        std::shared_ptr<const mgstc::engine::SourcePcm> pcm,
        std::size_t begin, std::size_t end, float gain);
    void editorStopPcmPreview() noexcept;
    [[nodiscard]] bool editorRegisterBackgroundTask(
        std::shared_ptr<mgstc::app::EditorBackgroundTask> task);
    [[nodiscard]] std::shared_ptr<mgstc::app::OpllConversionReservation> editorReserveOpllConversion();
    [[nodiscard]] bool editorOpllConversionReserved() const;
    void editorSetMasterVolumePercent(int percent);
    [[nodiscard]] int editorMasterVolumePercent() const noexcept;
    [[nodiscard]] std::uint64_t editorMasterVolumeRevision() const noexcept;
    void editorPublishSharedScc(const mgstc::engine::SccWaveform& waveform);
    void editorPublishSharedOpll(
        const mgstc::engine::OpllPatchParameters& patch);
    [[nodiscard]] bool editorAuditionShared(
        const mgstc::engine::SccWaveform& waveform,
        const mgstc::engine::OpllPatchParameters& patch,
        bool retrigger,
        std::uint8_t track,
        std::uint8_t note,
        bool commit_scc,
        bool commit_opll);
    [[nodiscard]] std::string editorAuditionBlockReason() const;
    [[nodiscard]] bool editorRestoreCommittedProgram();
    [[nodiscard]] const mgstc::engine::SccWaveform&
    editorSharedScc() const noexcept;
    [[nodiscard]] std::uint64_t editorSharedSccRevision() const noexcept;
    [[nodiscard]] const mgstc::engine::OpllPatchParameters&
    editorSharedOpll() const noexcept;
    [[nodiscard]] std::uint64_t editorSharedOpllRevision() const noexcept;
    [[nodiscard]] bool editorSharedProgramActive() const noexcept;
    [[nodiscard]] bool editorProgramReady() const noexcept;
    void editorRetainCompositeScope() noexcept;
    void editorReleaseCompositeScope() noexcept;
    [[nodiscard]] bool editorSetScopeSelection(std::uint32_t mask,
        std::uint64_t context,
        std::optional<std::uint64_t> expected_restore_revision = {});
    [[nodiscard]] bool editorPollCompositeScope(
        mgstc::engine::OpllScopeFrame& frame) noexcept;
    [[nodiscard]] bool editorPollCompositeScope(
        mgstc::engine::OpllScopeFrame& frame, std::uint64_t& cursor) noexcept;
    [[nodiscard]] bool editorPollLatestOpllScope(
        mgstc::engine::OpllScopeFrame& frame, std::uint64_t& cursor) noexcept;
    [[nodiscard]] mgstc::engine::RealtimeEngineHost& editorEngineForAnalysis() noexcept {
        return engine_;
    }
    void editorPopulateOutputSnapshot(mgstc::app::EditorSnapshot& snapshot) const;
    [[nodiscard]] mgstc::app::HardwareRequestReceipt editorApplyHardwareSettings(
        mgstc::app::HardwareOutputSettings settings, int keyoff_seconds);
    [[nodiscard]] mgstc::app::HardwareRequestReceipt editorRequestHardwareMode(bool hardware);
    [[nodiscard]] mgstc::app::HardwareRequestReceipt editorReconnectHardware();
    [[nodiscard]] std::string editorHardwareStatus() const;
    void editorArmOpllKeyoffSilence(std::uint8_t track,
        std::optional<std::uint64_t> expected_restore_revision = {}) noexcept;
    void editorCancelOpllKeyoffSilence(std::uint8_t track,
        std::optional<std::uint64_t> expected_restore_revision = {}) noexcept;
    void editorClearOpllKeyoffSilence(
        std::optional<std::uint64_t> expected_restore_revision = {}) noexcept;
    void editorNoteBlockedBackendCall() noexcept;
    [[nodiscard]] std::uint64_t editorBlockedBackendCalls() const noexcept;

private:
    void loadHardwarePreferences();
    [[nodiscard]] static bool saveHardwarePreferences(
        const mgstc::engine::MAmidiOutputSettings& settings, int keyoff_seconds);
    void refreshHardwareSnapshot() const;
    [[nodiscard]] mgstc::app::HardwareRequestReceipt noteHardwareReceipt(
        mgstc::app::HardwareRequestReceipt receipt) const;
    void updateHostTransport(int num_samples) noexcept;
    void serviceOpllKeyoffSilence() noexcept;
    void armOpllKeyoffSilence(std::uint8_t track,
        std::optional<std::uint64_t> restore_revision = {}) noexcept;
    void publishStateNotice(StateNoticeKind kind, BankAddresses missing = {},
                            PluginStateStatus restore_status = PluginStateStatus::InvalidContent);
    void notifyEditorStateRestored();
    mutable std::mutex state_notice_mu_;
    std::array<StateNotice, static_cast<std::size_t>(StateNoticeKind::Count)> state_notices_{};
    std::uint64_t state_notice_generation_{};
    std::atomic<bool> restored_sound_changed_{false};
    void handleAsyncUpdate() override;
    std::function<void()> editor_state_restored_;
    std::atomic<std::uint64_t> state_restore_revision_{0};
    mgstc::app::EditorAuditionPreferences audition_preferences_;
    std::shared_ptr<mgstc::app::PatchSlideStock> patchslide_stock_;
    friend struct MgstcAudioProcessorTestAccess;

    enum class TrackLayerState : std::uint8_t {
        Inactive = 0,
        Pending,
        Active,
    };

    enum class MappedMidiType : std::uint8_t {
        NoteOn = 0,
        NoteOff,
        AllNotesOff,
        AllSoundOff,
    };

    struct MappedMidiEvent {
        std::uint64_t engine_frame{};
        MappedMidiType type{MappedMidiType::NoteOn};
        std::uint8_t channel{1};
        std::uint8_t midi_note{};
    };

    struct NoteOnLogEntry {
        std::uint64_t frame{};
        std::uint8_t physical_track{};
        std::uint8_t midi_note{};
    };

    void applyMidiMessage(const juce::MidiMessage& message) noexcept;
    void applyMappedEvent(const MappedMidiEvent& event) noexcept;
    void noteOn(std::uint8_t midi_note, int channel) noexcept;
    void startHostNote(std::uint8_t midi_note, int channel) noexcept;
    void serviceWaitingNotes() noexcept;
    bool rejectAudition();
    bool programPending() const noexcept;
    struct WaitingNote {
        std::uint64_t frame;
        std::uint64_t restore;
        std::uint8_t program, note, channel;
    };
    std::array<WaitingNote, 128> waiting_notes_{};
    std::size_t waiting_count_{};
    std::atomic<std::uint64_t> program_note_drops_{0}, host_restore_epoch_{0};
    std::atomic<bool> daw_busy_{false};
    std::array<bool, 3> plan_audition_{};
    void noteOff(std::uint8_t midi_note, int channel) noexcept;
    void stopVoice(std::uint8_t voice, bool hard,
        bool allow_short_note = false) noexcept;
    void stopTrack(std::uint8_t track, bool hard, bool allow_short_note) noexcept;
    void startVoice(std::uint8_t voice, std::uint8_t midi_note) noexcept;
    void fireDueLayers(std::uint64_t frame) noexcept;
    void startLayer(std::uint8_t track, std::uint8_t midi_note,
        bool immediate) noexcept;
    void reconcileSequenceFaults() noexcept;
    void cancelPendingShortNotes(std::uint32_t track_mask) noexcept;
    void recordNoteOn(
        std::uint8_t physical_track,
        std::uint8_t midi_note) noexcept;
    void allNotesOff() noexcept;
    void allSoundOff() noexcept;
    void resetPlaybackState(bool hard_stop) noexcept;
    void resetProgramState() noexcept;
    enum class CommitMode : std::uint8_t;
    void serviceProgramRequestLocked() noexcept;
    bool commitPluginStateLocked(
        PluginStateDocument document, CommitMode mode, bool polyphonic,
        std::uint8_t* voice_capacity, bool host_restore,
        std::unique_ptr<PluginBankStateDocument> restored_bank, bool restore_playback_only,
        std::optional<std::uint64_t> request = {},
        std::optional<mgstc::engine::BankOperationResult> operation = {});
    void renderTo(
        juce::AudioBuffer<float>& buffer,
        int start_frame,
        int frame_count) noexcept;
    void silenceFrom(
        juce::AudioBuffer<float>& buffer,
        int start_frame) noexcept;
    void collectHostMidi(
        const juce::MidiBuffer& midi,
        int num_samples) noexcept;
    void processDirectBlock(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midi,
        int num_samples) noexcept;
    void renderDirectSpan(
        juce::AudioBuffer<float>& buffer,
        std::uint64_t block_start) noexcept;
    void processResampledBlock(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midi,
        int num_samples) noexcept;
    [[nodiscard]] std::uint64_t currentMidiEngineFrame() const noexcept;
    void processEventsAt(std::uint64_t frame) noexcept;
    std::size_t pullSrcSource(std::span<float> interleaved) noexcept;
    void resetBlockDiagnostics() noexcept;
    bool renderEngineFramesToInterleaved(
        std::span<float> interleaved,
        int start_frame,
        int frame_count) noexcept;
    static std::size_t renderSrcFramesCallback(
        void* context,
        std::span<float> interleaved) noexcept;
    static std::size_t renderSrcZeroCallback(
        void* context,
        std::span<float> interleaved) noexcept;
    [[nodiscard]] static int srcLatencyHostSamples(
        std::uint32_t host_rate_hz) noexcept;
    [[nodiscard]] bool pluginQuiescent() const noexcept;
    void reportPluginLatency(int samples) noexcept;
    void recordProcessBlockContract(
        const juce::AudioBuffer<float>& buffer,
        const juce::MidiBuffer& midi) noexcept;
    void writeDiagnosticSnapshot(const char* reason) const noexcept;
    void advanceEngineUntil(std::uint64_t end_frame) noexcept;
    void processEngineOnlyBlock(
        juce::AudioBuffer<float>& buffer,
        juce::MidiBuffer& midi,
        int num_samples) noexcept;
    void processSrcZeroBlock(
        juce::AudioBuffer<float>& buffer,
        int num_samples) noexcept;
    enum class CommitMode : std::uint8_t {
        Initial,
        Offline,
        Live,
    };

    [[nodiscard]] bool onAudioThread() const noexcept;
    void applyMasterVolume(
        juce::AudioBuffer<float>& buffer,
        int num_samples) noexcept;
    [[nodiscard]] bool commitPluginState(
        PluginStateDocument document,
        CommitMode mode,
        bool polyphonic = true,
        std::uint8_t* voice_capacity = nullptr,
        std::optional<std::uint64_t> expected_restore_revision = {},
        bool host_restore = false,
        std::unique_ptr<PluginBankStateDocument> restored_bank = {}, bool restore_playback_only = false);
    [[nodiscard]] bool editorSubmitEngine(
        const mgstc::engine::EngineCommand& command,
        std::optional<std::uint64_t> expected_restore_revision = {});
    void applyCommittedPlaybackPlan() noexcept;
    [[nodiscard]] const mgstc::engine::CompositePlaybackPlan&
    activePlan() const noexcept;
    [[nodiscard]] std::uint8_t pickPlanSlot() const noexcept;
    [[nodiscard]] std::uint8_t queuePlaybackPlan(
        mgstc::engine::ProgramEdit& edit, mgstc::engine::CompositePlaybackPlan plan,
        std::uint64_t silence_epoch, int master_percent, bool mute_for_repair = false, bool temporary = false);
    void publishPlaybackPlan(std::uint8_t index) noexcept;
    void poseAsAudioThreadForTest() noexcept;
    void clearAudioThreadForTest() noexcept;
    [[nodiscard]] bool hostIsEngineRate() const noexcept;

    mgstc::engine::RealtimeEngineHost engine_{};
    mutable mgstc::app::HardwareOutputControl hardware_control_{engine_};
    mutable std::mutex hardware_ui_mutex_;
    mutable mgstc::engine::SoundOutputSnapshot hardware_snapshot_{};
    mutable bool hardware_snapshot_stale_{};
    mutable std::string hardware_notice_;
    mutable std::optional<mgstc::app::HardwareControlResult> hardware_last_result_;
    PluginPcmPreview pcm_preview_{};
    // Message/background control only. Never accessed by processBlock.
    mutable std::mutex background_tasks_mu_;
    // Serializes non-audio program producers; processBlock never takes it.
    std::mutex state_commit_mu_;
    // The wrapper may call from process(). Only a scalar crosses to the producer.
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::atomic<std::uint64_t> program_request_{0}, program_failure_count_{0};
    std::atomic<std::uint64_t> consumer_progress_{0};
    std::uint64_t retry_after_progress_{};
    unsigned program_retries_{};
    bool program_busy_{};
    std::atomic<int> current_program_{0};
    std::uint64_t handled_program_request_{};
    std::jthread program_worker_;
    std::array<int, 3> plan_program_indices_{};
    int applied_program_index_{};
    std::array<std::uint16_t, 128> held_notes_{};
    std::array<std::uint8_t, 128 * 16> retired_notes_{};
    std::array<std::uint64_t, 3> plan_switch_epochs_{};
    std::uint64_t switch_epoch_{};
    std::vector<std::shared_ptr<mgstc::app::EditorBackgroundTask>> background_tasks_;
    std::weak_ptr<mgstc::app::OpllConversionReservation> opll_conversion_;
    bool background_tasks_shutdown_{};
    mgstc::engine::SequentialVoiceAllocator voices_{kMaxVoices};
    std::array<mgstc::engine::CompositePlaybackPlan, 3> plan_slots_{};
    // Published with its plan slot. The serialized producer carries a silence
    // boundary through later repairs even when Audio skips the silent plan.
    std::array<std::uint64_t, 3> plan_silence_epochs_{};
    std::uint64_t next_silence_epoch_{}; // state_commit_mu_ producer only
    std::uint64_t applied_silence_epoch_{}; // Audio consumer only
    // Low two bits select the publication. Bits 2–4 pin slots held by Audio.
    std::atomic<std::uint8_t> plan_publication_{4};
    std::array<std::uint64_t, 3> plan_epochs_{};
    std::array<int, 3> plan_master_percent_{100, 100, 100};
    std::array<bool, 3> plan_authoring_mutes_{};
    bool applied_authoring_mute_{}; // Audio consumer only.
    std::uint64_t publication_epoch_{};
    std::uint8_t applied_plan_{0};
    std::uint64_t consumed_plan_epoch_{};
    mutable std::mutex state_mu_{};
    std::unique_ptr<PluginBankStateDocument> bank_state_{std::make_unique<PluginBankStateDocument>()};
    // Retain the identity of an initial draft undone back to an Empty slot.
    // This working-history state is excluded from plugin serialization.
    std::optional<mgstc::engine::BankProgram> empty_editor_reservation_;
    // DAW State retains the authored document; only its derived program is
    // silent while an acknowledged command conflict remains unresolved.
    std::string authoring_conflict_warning_;
    std::string playback_authoring_warning_;
    std::atomic<bool> authoring_conflict_blocked_{false};
    std::atomic<std::uint64_t> audio_thread_token_{0};
    std::atomic<std::uint64_t> state_compile_count_{0};
    std::atomic<std::uint64_t> state_audio_reject_count_{0};
    std::atomic<bool> host_prepared_{false};
    LayerDelayScheduler scheduler_{};
    mgstc::audio::StereoSampleRateConverter src_{};
    std::array<TrackLayerState, LayerDelayScheduler::kPhysicalTrackCount>
        track_state_{};
    static constexpr auto kNoImmediateOnFrame = UINT64_MAX;
    std::array<std::uint64_t, LayerDelayScheduler::kPhysicalTrackCount>
        immediate_on_frames_{};
    std::array<NoteOnLogEntry, 64> note_on_log_{};
    std::size_t note_on_log_size_{};
    std::uint64_t engine_frame_position_{};
    std::uint64_t host_frame_position_{};
    std::uint32_t host_rate_hz_{};
    std::array<float, static_cast<std::size_t>(kScratchFrames) * 2>
        scratch_{};
    bool sample_rate_ok_{false};
    std::atomic<bool> program_ready_{false};
    bool use_src_{false};

    std::array<MappedMidiEvent, kMappedEventCapacity> mapped_events_{};
    std::size_t mapped_count_{};
    std::size_t mapped_index_{};
    juce::MidiBufferIterator midi_it_{};
    juce::MidiBufferIterator midi_end_{};
    std::uint64_t src_host_block_start_{};
    int src_host_block_samples_{};
    std::uint64_t known_engine_end_{};
    std::uint32_t src_callbacks_{};
    std::uint32_t src_fill_iters_{};
    std::uint32_t src_zero_progress_{};
    std::uint32_t src_known_end_rejects_{};
    std::uint32_t src_watchdog_trips_{};
    std::uint32_t render_audio_calls_{};
    std::uint64_t src_stall_engine_{};
    std::uint64_t src_stall_mapped_{};
    std::uint64_t src_stall_known_end_{};
    std::uint64_t src_process_ns_{};
    std::uint64_t src_fill_ns_{};
    std::uint64_t src_render_ns_{};
    std::uint64_t copy_ns_{};

    bool editor_shared_program_active_{false};
    std::atomic<std::uint64_t> editor_runtime_program_temporary_{0};
    std::atomic<std::uint64_t> preview_stop_epoch_{0};
    std::uint8_t committed_plan_{};
    // Producer only. A pending preview may become the identical accepted sound.
    std::optional<mgstc::engine::CompositeTimbre> preview_sound_;
    bool preview_polyphonic_{};
    std::array<std::uint8_t, 3> plan_return_{};
    // Epoch of the earliest playback plan that may use this target, then percent.
    std::atomic<std::uint64_t> master_target_{100};
    int applied_master_percent_{100};
    float master_volume_gain_{1.0F};
    std::atomic<std::uint64_t> editor_master_volume_revision_{1};
    mgstc::engine::SccWaveform editor_shared_scc_{};
    std::uint64_t editor_shared_scc_revision_{1};
    mgstc::engine::OpllPatchParameters editor_shared_opll_{};
    std::uint64_t editor_shared_opll_revision_{1};
    std::uint64_t editor_blocked_backend_calls_{0};
    std::atomic<int> composite_scope_clients_{0};
    // Message thread only. One SPSC consumer fans out bounded frame history.
    mgstc::app::ScopeFrameDistributor scope_frames_;
    std::uint64_t scope_legacy_cursor_{};
    std::uint64_t daw_scope_selection_serial_{};
    std::atomic<int> opll_keyoff_silence_seconds_{20};
    std::array<std::uint64_t, LayerDelayScheduler::kPhysicalTrackCount> opll_silence_due_{};
    std::array<std::uint64_t, LayerDelayScheduler::kPhysicalTrackCount> opll_silence_revision_{};
    // Low two bits: arm/cancel. Upper bits: host-restore generation.
    std::array<std::atomic<std::uint64_t>, LayerDelayScheduler::kPhysicalTrackCount>
        opll_silence_requests_{};
    bool transport_known_{};
    bool previous_block_offline_{};
    std::uint64_t observed_output_revision_{};
    bool transport_was_playing_{};
    std::optional<juce::int64> expected_transport_sample_;

    bool in_process_block_{false};
    std::atomic<std::uint64_t> diag_process_block_{};
    std::atomic<std::uint64_t> diag_prepare_to_play_{};
    std::atomic<std::uint64_t> diag_release_resources_{};
    std::atomic<std::uint64_t> diag_reset_{};
    std::atomic<std::uint64_t> diag_latency_calls_{};
    std::atomic<std::uint64_t> diag_latency_same_{};
    std::atomic<std::uint64_t> diag_latency_changed_{};
    std::atomic<std::uint64_t> diag_latency_from_process_{};
    mutable std::atomic<std::uint64_t> diag_buses_layout_supported_{};
    std::atomic<std::uint64_t> diag_num_channels_changed_{};
    std::atomic<std::uint64_t> diag_num_buses_changed_{};
    std::atomic<std::uint64_t> diag_layouts_changed_{};
    std::atomic<std::uint32_t> diag_last_num_samples_{};
    std::atomic<std::uint32_t> diag_last_buffer_channels_{};
    std::atomic<std::uint32_t> diag_last_input_channels_{};
    std::atomic<std::uint32_t> diag_last_output_channels_{};
    std::atomic<std::uint32_t> diag_last_midi_events_{};
    std::atomic<std::uint32_t> diag_process_sample_rate_hz_{};
    std::atomic<std::uint64_t> diag_sample_rate_changes_in_process_{};
    std::atomic<int> diag_last_samples_per_block_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MgstcAudioProcessor)
};

}  // namespace mgstc::plugin
