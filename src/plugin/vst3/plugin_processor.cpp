// SPDX-License-Identifier: AGPL-3.0-only

#include "plugin_processor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <new>
#include <span>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "ui_paths.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/engine_command.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/opll_register_auto.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"

namespace mgstc::plugin {
namespace {

[[nodiscard]] std::uint64_t currentThreadToken() noexcept {
    static std::atomic<std::uint64_t> next{1};
    thread_local const std::uint64_t token =
        next.fetch_add(1, std::memory_order_relaxed);
    return token;
}

struct AudioThreadBinding {
    std::atomic<std::uint64_t>& token;
    explicit AudioThreadBinding(std::atomic<std::uint64_t>& token) noexcept
        : token(token) {
        token.store(currentThreadToken(), std::memory_order_relaxed);
    }
    ~AudioThreadBinding() {
        token.store(0, std::memory_order_relaxed);
    }
};

[[nodiscard]] int clampedMidiSample(int sample_position, int num_samples) noexcept {
    if (sample_position < 0) {
        return 0;
    }
    if (sample_position > num_samples) {
        return num_samples;
    }
    return sample_position;
}

[[nodiscard]] bool validPhysicalTrack(std::uint8_t track) noexcept {
    return track < LayerDelayScheduler::kPhysicalTrackCount;
}

[[nodiscard]] std::uint64_t nowNs() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

struct NsAccum {
    std::uint64_t& dest;
    std::uint64_t start;
    explicit NsAccum(std::uint64_t& accumulator) noexcept
        : dest(accumulator), start(nowNs()) {}
    ~NsAccum() { dest += nowNs() - start; }
};

}  // namespace

MgstcAudioProcessor::MgstcAudioProcessor()
    : juce::AudioProcessor(
          BusesProperties().withOutput(
              "Output", juce::AudioChannelSet::stereo(), true)) {
    engine_.setOpllScopeEnabled(false);
    engine_.setSpectrumCaptureEnabled(false);
    engine_.setSpectrogramCaptureEnabled(false);
    loadHardwarePreferences();
    PluginStateDocument document;
    document.sound = mgstc::engine::makePluginDefaultComposite();
    static_cast<void>(commitPluginState(std::move(document), CommitMode::Initial));
    observed_output_revision_ = engine_.outputRoutingRevision();
    refreshHardwareSnapshot();
    program_worker_ = std::jthread([this](std::stop_token stop) {
        std::uint64_t seen = 0, progress = 0;
        bool retry = false;
        while (!stop.stop_requested()) {
            if (program_request_.load(std::memory_order_acquire) != seen
                || (retry && progress != consumer_progress_.load(std::memory_order_acquire))) {
                std::lock_guard lock(state_commit_mu_);
                serviceProgramRequestLocked();
                seen = handled_program_request_;
                retry = program_retries_ != 0;
                progress = retry_after_progress_;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
}

MgstcAudioProcessor::~MgstcAudioProcessor() {
    program_worker_.request_stop();
    program_worker_.join();
    // A hardware request owns its Host borrow and value-based persistence until
    // the native worker has exited; Editor lifetime is deliberately unrelated.
    static_cast<void>(hardware_control_.shutdown());
    cancelPendingUpdate();
    std::vector<std::shared_ptr<mgstc::app::EditorBackgroundTask>> tasks;
    {
        std::lock_guard<std::mutex> lock(background_tasks_mu_);
        background_tasks_shutdown_ = true;
        tasks.swap(background_tasks_);
    }
    // Cancel every worker before waiting for any one worker. The editor can
    // close immediately; processor destruction is the off-audio DLL-unload gate.
    for (const auto& task : tasks) task->cancel();
    for (const auto& task : tasks) task->join();
    writeDiagnosticSnapshot("destructor");
}

void MgstcAudioProcessor::reportPluginLatency(int samples) noexcept {
    diag_latency_calls_.fetch_add(1, std::memory_order_relaxed);
    if (in_process_block_) {
        diag_latency_from_process_.fetch_add(1, std::memory_order_relaxed);
    }
    if (samples == getLatencySamples()) {
        diag_latency_same_.fetch_add(1, std::memory_order_relaxed);
    } else {
        diag_latency_changed_.fetch_add(1, std::memory_order_relaxed);
    }
    setLatencySamples(samples);
}

bool MgstcAudioProcessor::hostIsEngineRate() const noexcept {
    if (host_rate_hz_ != 0) {
        return host_rate_hz_
            == static_cast<std::uint32_t>(kEngineSampleRate);
    }
    const double sr = getSampleRate();
    return std::isfinite(sr) && std::abs(sr - kEngineSampleRate) < 1.0;
}

void MgstcAudioProcessor::recordProcessBlockContract(
    const juce::AudioBuffer<float>& buffer,
    const juce::MidiBuffer& midi) noexcept {
    diag_last_num_samples_.store(
        static_cast<std::uint32_t>(std::max(0, buffer.getNumSamples())),
        std::memory_order_relaxed);
    diag_last_buffer_channels_.store(
        static_cast<std::uint32_t>(std::max(0, buffer.getNumChannels())),
        std::memory_order_relaxed);
    diag_last_input_channels_.store(
        static_cast<std::uint32_t>(
            std::max(0, getTotalNumInputChannels())),
        std::memory_order_relaxed);
    diag_last_output_channels_.store(
        static_cast<std::uint32_t>(
            std::max(0, getTotalNumOutputChannels())),
        std::memory_order_relaxed);
    diag_last_midi_events_.store(
        static_cast<std::uint32_t>(std::max(0, midi.getNumEvents())),
        std::memory_order_relaxed);
    if (host_rate_hz_ != 0) {
        const auto previous = diag_process_sample_rate_hz_.exchange(
            host_rate_hz_, std::memory_order_relaxed);
        if (previous != 0 && previous != host_rate_hz_) {
            diag_sample_rate_changes_in_process_.fetch_add(
                1, std::memory_order_relaxed);
        }
    }
    const double sr = getSampleRate();
    if (std::isfinite(sr) && sr > 0.0 && host_rate_hz_ != 0) {
        const auto rounded = static_cast<std::uint32_t>(std::llround(sr));
        if (rounded != host_rate_hz_) {
            diag_sample_rate_changes_in_process_.fetch_add(
                1, std::memory_order_relaxed);
        }
    }
}

void MgstcAudioProcessor::writeDiagnosticSnapshot(
    const char* reason) const noexcept {
    if constexpr (kVst3DiagMode == kVst3DiagOff) {
        return;
    }
    try {
        auto dir = juce::File::getSpecialLocation(
                       juce::File::windowsLocalAppData)
                       .getChildFile("MgsToneCraft");
        if (!dir.isDirectory() && !dir.createDirectory()) {
            return;
        }
        char text[2048];
        std::snprintf(
            text,
            sizeof(text),
            "mode=%s\n"
            "reason=%s\n"
            "processBlock=%llu\n"
            "prepareToPlay=%llu\n"
            "releaseResources=%llu\n"
            "reset=%llu\n"
            "setLatencySamples_calls=%llu\n"
            "setLatencySamples_same=%llu\n"
            "setLatencySamples_changed=%llu\n"
            "setLatencySamples_from_processBlock=%llu\n"
            "isBusesLayoutSupported=%llu\n"
            "numChannelsChanged=%llu\n"
            "numBusesChanged=%llu\n"
            "processorLayoutsChanged=%llu\n"
            "last_num_samples=%u\n"
            "last_buffer_channels=%u\n"
            "last_input_channels=%u\n"
            "last_output_channels=%u\n"
            "last_midi_events=%u\n"
            "process_sample_rate_hz=%u\n"
            "juce_getSampleRate_hz=%.1f\n"
            "sample_rate_changes_in_processBlock=%llu\n"
            "last_samples_per_block=%d\n"
            "host_rate_hz=%u\n"
            "reported_latency=%d\n"
            "use_src=%d\n"
            "scoped_no_denormals=%d\n",
            vst3DiagnosticModeName(),
            reason != nullptr ? reason : "",
            static_cast<unsigned long long>(
                diag_process_block_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_prepare_to_play_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_release_resources_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_reset_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_latency_calls_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_latency_same_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_latency_changed_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_latency_from_process_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_buses_layout_supported_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_num_channels_changed_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_num_buses_changed_.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(
                diag_layouts_changed_.load(std::memory_order_relaxed)),
            diag_last_num_samples_.load(std::memory_order_relaxed),
            diag_last_buffer_channels_.load(std::memory_order_relaxed),
            diag_last_input_channels_.load(std::memory_order_relaxed),
            diag_last_output_channels_.load(std::memory_order_relaxed),
            diag_last_midi_events_.load(std::memory_order_relaxed),
            diag_process_sample_rate_hz_.load(std::memory_order_relaxed),
            getSampleRate(),
            static_cast<unsigned long long>(
                diag_sample_rate_changes_in_process_.load(
                    std::memory_order_relaxed)),
            diag_last_samples_per_block_.load(std::memory_order_relaxed),
            host_rate_hz_,
            getLatencySamples(),
            use_src_ ? 1 : 0,
            kProcessBlockUsesScopedNoDenormals ? 1 : 0);
        dir.getChildFile("vst3-d2-diag.txt").replaceWithText(text);
    } catch (...) {
    }
}

int MgstcAudioProcessor::srcLatencyHostSamples(
    std::uint32_t host_rate_hz) noexcept {
    if (host_rate_hz == 0
        || host_rate_hz
            == static_cast<std::uint32_t>(kEngineSampleRate)) {
        return 0;
    }
    return static_cast<int>(std::llround(
        static_cast<double>(
            mgstc::audio::StereoSampleRateConverter::kGroupDelaySourceFrames)
        * static_cast<double>(host_rate_hz)
        / kEngineSampleRate));
}

void MgstcAudioProcessor::resetPlaybackState(bool hard_stop) noexcept {
    waiting_count_ = 0;
    held_notes_.fill(0);
    retired_notes_.fill(0);
    scheduler_.reset();
    opll_silence_due_.fill(0);
    std::array<std::uint8_t, kMaxVoices> ignored{};
    static_cast<void>(voices_.allNotesOff(ignored));
    if (hard_stop) {
        engine_.realtimeStop();
    }
    track_state_.fill(TrackLayerState::Inactive);
    immediate_on_frames_.fill(kNoImmediateOnFrame);
    note_on_log_size_ = 0;
}

void MgstcAudioProcessor::resetProgramState() noexcept {
    resetPlaybackState(true);
    engine_frame_position_ = 0;
    host_frame_position_ = 0;
    src_.reset();
    if (use_src_ && sample_rate_ok_) {
        src_.primeWithSilence();
    }
}

void MgstcAudioProcessor::prepareToPlay(
    double sampleRate,
    int samplesPerBlock) {
    std::unique_lock producer(state_commit_mu_);
    serviceProgramRequestLocked();
    pcm_preview_.stop();
    engine_.setRealtimeOfflineRendering(isNonRealtime());
    previous_block_offline_ = isNonRealtime();
    transport_known_ = false;
    expected_transport_sample_.reset();
    diag_prepare_to_play_.fetch_add(1, std::memory_order_relaxed);
    diag_last_samples_per_block_.store(
        samplesPerBlock, std::memory_order_relaxed);
    diag_process_sample_rate_hz_.store(0, std::memory_order_relaxed);
    diag_sample_rate_changes_in_process_.store(0, std::memory_order_relaxed);
    resetPlaybackState(true);
    engine_frame_position_ = 0;
    host_frame_position_ = 0;
    src_.reset();
    use_src_ = false;
    sample_rate_ok_ = false;
    host_rate_hz_ = 0;
    host_prepared_.store(true, std::memory_order_release);
    if (program_ready_.load(std::memory_order_acquire)) {
        applyCommittedPlaybackPlan();
        const auto capacity = activePlan().voice_capacity;
        voices_.setActiveChannelCount(capacity == 0 ? 1 : capacity);
        voices_.setPolyphonic(true);
    }

    int latency = 0;
    if (program_ready_
        && std::isfinite(sampleRate)
        && sampleRate > 0.0) {
        if (std::abs(sampleRate - kEngineSampleRate) < 1.0) {
            sample_rate_ok_ = true;
            use_src_ = false;
            host_rate_hz_ = static_cast<std::uint32_t>(kEngineSampleRate);
            latency = 0;
        } else {
            const auto rounded = std::llround(sampleRate);
            if (rounded > 0
                && rounded <= static_cast<long long>(
                       std::numeric_limits<std::uint32_t>::max())) {
                host_rate_hz_ = static_cast<std::uint32_t>(rounded);
                if (src_.prepare(
                        static_cast<double>(host_rate_hz_),
                        kSrcChunkMaxFrames)) {
                    src_.primeWithSilence();
                    use_src_ = true;
                    sample_rate_ok_ = true;
                    latency = srcLatencyHostSamples(host_rate_hz_);
                } else {
                    host_rate_hz_ = 0;
                    latency = 0;
                }
            }
        }
    }
    if constexpr (vst3DiagForcesZeroLatency()) {
        latency = 0;
    }
    producer.unlock();
    reportPluginLatency(latency);
    const auto setting = master_target_.load(std::memory_order_acquire);
    if ((setting >> 7U) <= consumed_plan_epoch_)
        applied_master_percent_ = static_cast<int>(setting & 127U);
    master_volume_gain_ = static_cast<float>(applied_master_percent_) / 100.0F;
    observed_output_revision_ = engine_.outputRoutingRevision();
}

void MgstcAudioProcessor::releaseResources() {
    std::lock_guard producer(state_commit_mu_);
    pcm_preview_.stop();
    engine_.setRealtimeOfflineRendering(isNonRealtime());
    diag_release_resources_.fetch_add(1, std::memory_order_relaxed);
    resetPlaybackState(true);
    engine_frame_position_ = 0;
    host_frame_position_ = 0;
    src_.reset();
    use_src_ = false;
    sample_rate_ok_ = false;
    host_rate_hz_ = 0;
    // Do not report latency 0 here. 7↔0 on deactivate/activate is the
    // Cubase restartComponent loop isolated in Stage D.2.
    daw_busy_.store(false, std::memory_order_release);
    engine_.setDawPriority(false);
    host_prepared_.store(false, std::memory_order_release);
}

void MgstcAudioProcessor::reset() {
    pcm_preview_.stop();
    engine_.setRealtimeOfflineRendering(isNonRealtime());
    previous_block_offline_ = isNonRealtime();
    resetProgramState();
    transport_known_ = false;
    expected_transport_sample_.reset();
    diag_reset_.fetch_add(1, std::memory_order_relaxed);
    juce::AudioProcessor::reset();
}

bool MgstcAudioProcessor::isBusesLayoutSupported(
    const BusesLayout& layouts) const {
    diag_buses_layout_supported_.fetch_add(1, std::memory_order_relaxed);
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::disabled()) {
        return false;
    }
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void MgstcAudioProcessor::numChannelsChanged() {
    diag_num_channels_changed_.fetch_add(1, std::memory_order_relaxed);
    juce::AudioProcessor::numChannelsChanged();
}

void MgstcAudioProcessor::numBusesChanged() {
    diag_num_buses_changed_.fetch_add(1, std::memory_order_relaxed);
    juce::AudioProcessor::numBusesChanged();
}

void MgstcAudioProcessor::processorLayoutsChanged() {
    diag_layouts_changed_.fetch_add(1, std::memory_order_relaxed);
    juce::AudioProcessor::processorLayoutsChanged();
}

void MgstcAudioProcessor::processBlock(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer& midi) {
    in_process_block_ = true;
    AudioThreadBinding audio_thread_binding(audio_thread_token_);
    diag_process_block_.fetch_add(1, std::memory_order_relaxed);
    recordProcessBlockContract(buffer, midi);
    struct ProcessFlag {
        bool& flag;
        ~ProcessFlag() { flag = false; }
    } clear_flag{in_process_block_};

    const bool offline = isNonRealtime();
    // This audio-only flag suppresses RPC and enables the mirrored emulator;
    // it never changes ownership, the user's selection, or RPC connections.
    engine_.setRealtimeOfflineRendering(offline);
    struct FinalHardwareSilence {
        mgstc::engine::RealtimeEngineHost& engine;
        juce::AudioBuffer<float>& buffer;
        bool offline;
        const bool& authoring_conflict;
        ~FinalHardwareSilence() {
            if (authoring_conflict
                || (!offline && engine.soundOutputKind()
                    == mgstc::engine::SoundOutputKind::MAmidiMemo))
                buffer.clear();
        }
    } hardware_silence{engine_, buffer, offline, applied_authoring_mute_};
    const auto output_revision = engine_.outputRoutingRevision();
    const bool offline_mode_changed = previous_block_offline_ != offline;
    previous_block_offline_ = offline;
    if (output_revision != observed_output_revision_ || offline_mode_changed) {
        // Offline rendering advances runtime register shadows. On returning to
        // realtime, hardReset clears them and queues the physical reset before
        // any new live note, preserving the manually selected route/lease.
        resetPlaybackState(true);
        editorClearOpllKeyoffSilence();
        pcm_preview_.stop();
        src_.reset();
        if (use_src_ && sample_rate_ok_) src_.primeWithSilence();
        observed_output_revision_ = output_revision;
    }
    updateHostTransport(buffer.getNumSamples());

    if constexpr (vst3DiagSilencesNon48Process()) {
        if (!hostIsEngineRate()) {
            buffer.clear();
            midi.clear();
            return;
        }
    }

    if (!sample_rate_ok_ || !program_ready_.load(std::memory_order_acquire)) {
        buffer.clear();
        midi.clear();
        return;
    }

    const int num_samples = buffer.getNumSamples();
    if (num_samples <= 0) {
        midi.clear();
        return;
    }

    if constexpr (vst3DiagEngineOnlyNon48()) {
        if (!hostIsEngineRate()) {
            applyCommittedPlaybackPlan();
            processEngineOnlyBlock(buffer, midi, num_samples);
            applyMasterVolume(buffer, num_samples);
            host_frame_position_ += static_cast<std::uint64_t>(num_samples);
            midi_it_ = {};
            midi_end_ = {};
            mapped_count_ = 0;
            mapped_index_ = 0;
            midi.clear();
            return;
        }
    }

    if constexpr (vst3DiagSrcZeroNon48()) {
        if (!hostIsEngineRate()) {
            processSrcZeroBlock(buffer, num_samples);
            host_frame_position_ += static_cast<std::uint64_t>(num_samples);
            midi.clear();
            return;
        }
    }

    for (const auto event : midi) {
        if (event.numBytes >= 3 && (event.data[0] & 0xf0) == 0x90 && event.data[2] != 0) {
            daw_busy_.store(true, std::memory_order_release);
            break;
        }
    }
    const bool reclaim = offline || daw_busy_.load(std::memory_order_acquire);
    engine_.setDawPriority(reclaim);
    applyCommittedPlaybackPlan();
    const bool stop_audition = plan_audition_[applied_plan_]
        && preview_stop_epoch_.load() == plan_epochs_[applied_plan_];
    if (reclaim || stop_audition) {
        pcm_preview_.stop();
        if (engine_.takeAuditionActivity()) {
            engine_.realtimeStop();
            editorClearOpllKeyoffSilence();
        }
        if (plan_audition_[applied_plan_] && engine_.resumeCommittedProgram()) {
            const auto preview = applied_plan_;
            applied_plan_ = plan_return_[preview];
            applied_program_index_ = plan_program_indices_[applied_plan_];
            applied_authoring_mute_ = plan_authoring_mutes_[applied_plan_];
            const auto capacity = activePlan().voice_capacity;
            voices_.setActiveChannelCount(capacity == 0 ? 1 : capacity);
            auto epoch = plan_epochs_[preview];
            editor_runtime_program_temporary_.compare_exchange_strong(epoch, 0);
            auto state = plan_publication_.load();
            if ((state & 3U) == preview)
                plan_publication_.compare_exchange_strong(state,
                    static_cast<std::uint8_t>((state & ~3U) | applied_plan_));
            plan_publication_.fetch_and(static_cast<std::uint8_t>(~(4U << preview)));
            editorClearOpllKeyoffSilence();
        }
    }

    if (use_src_) {
        processResampledBlock(buffer, midi, num_samples);
    } else {
        processDirectBlock(buffer, midi, num_samples);
    }
    if ((reclaim || stop_audition) && plan_audition_[applied_plan_]) buffer.clear();
    if (!reclaim) pcm_preview_.render(buffer, static_cast<double>(host_rate_hz_));
    if (daw_busy_.load(std::memory_order_acquire) && waiting_count_ == 0
        && scheduler_.pendingCount() == 0 && !engine_.hasRealtimeWork()
        && std::all_of(track_state_.begin(), track_state_.end(),
            [](auto state) { return state == TrackLayerState::Inactive; }))
        daw_busy_.store(false, std::memory_order_release);
    applyMasterVolume(buffer, num_samples);
    host_frame_position_ += static_cast<std::uint64_t>(num_samples);
    midi_it_ = {};
    midi_end_ = {};
    mapped_count_ = 0;
    mapped_index_ = 0;
    midi.clear();
}

void MgstcAudioProcessor::updateHostTransport(int num_samples) noexcept {
    auto* play_head = getPlayHead();
    const auto position = play_head != nullptr ? play_head->getPosition()
                                               : juce::Optional<juce::AudioPlayHead::PositionInfo>{};
    if (!position) {
        transport_known_ = false;
        expected_transport_sample_.reset();
        return;
    }
    const bool playing = position->getIsPlaying();
    bool discontinuity = transport_known_ && transport_was_playing_ && !playing;
    const auto sample = position->getTimeInSamples();
    if (playing && transport_known_ && transport_was_playing_
        && sample && expected_transport_sample_
        && *sample != *expected_transport_sample_)
        discontinuity = true;
    if (discontinuity) {
        // Bounded engine stop queues chip key-offs; no RPC, mutex, or join.
        resetPlaybackState(true);
        pcm_preview_.stop();
        src_.reset();
        if (use_src_ && sample_rate_ok_) src_.primeWithSilence();
    }
    transport_known_ = true;
    transport_was_playing_ = playing;
    if (playing && sample && num_samples >= 0
        && *sample <= std::numeric_limits<juce::int64>::max() - num_samples)
        expected_transport_sample_ = *sample + num_samples;
    else
        expected_transport_sample_.reset();
}

void MgstcAudioProcessor::resetBlockDiagnostics() noexcept {
    src_callbacks_ = 0;
    src_fill_iters_ = 0;
    src_zero_progress_ = 0;
    src_known_end_rejects_ = 0;
    src_watchdog_trips_ = 0;
    render_audio_calls_ = 0;
    src_stall_engine_ = 0;
    src_stall_mapped_ = 0;
    src_stall_known_end_ = 0;
    src_process_ns_ = 0;
    src_fill_ns_ = 0;
    src_render_ns_ = 0;
    copy_ns_ = 0;
}

void MgstcAudioProcessor::processDirectBlock(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer& midi,
    int num_samples) noexcept {
    resetBlockDiagnostics();
    const auto block_start = engine_frame_position_;
    const auto block_end =
        block_start + static_cast<std::uint64_t>(num_samples);

    src_host_block_start_ = block_start;
    src_host_block_samples_ = num_samples;
    known_engine_end_ = block_end;
    collectHostMidi(midi, num_samples);
    renderDirectSpan(buffer, block_start);
}

void MgstcAudioProcessor::renderDirectSpan(
    juce::AudioBuffer<float>& buffer,
    std::uint64_t block_start) noexcept {
    const auto block_end = known_engine_end_;
    processEventsAt(block_start);

    while (engine_frame_position_ < block_end) {
        auto next = block_end;
        if (const auto due_midi = currentMidiEngineFrame();
            due_midi <= known_engine_end_) {
            next = std::min(next, due_midi);
        }
        if (const auto due =
                scheduler_.nextDueFrame(engine_frame_position_, next)) {
            next = std::min(next, *due);
        }

        const auto pos = engine_frame_position_;
        if (next > pos) {
            const int rel = static_cast<int>(pos - block_start);
            const int count = static_cast<int>(next - pos);
            renderTo(buffer, rel, count);
            if (engine_frame_position_ != next) {
                const int produced =
                    static_cast<int>(engine_frame_position_ - pos);
                silenceFrom(buffer, rel + produced);
                return;
            }
        }
        processEventsAt(engine_frame_position_);
    }
}

void MgstcAudioProcessor::processResampledBlock(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer& midi,
    int num_samples) noexcept {
    if (host_rate_hz_ == 0) {
        buffer.clear();
        return;
    }

    resetBlockDiagnostics();

    src_host_block_start_ = host_frame_position_;
    src_host_block_samples_ = num_samples;
    known_engine_end_ = hostFrameToEngineFrame(
        host_frame_position_ + static_cast<std::uint64_t>(num_samples),
        host_rate_hz_);
    collectHostMidi(midi, num_samples);

    processEventsAt(engine_frame_position_);

    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getNumChannels() > 1
        ? buffer.getWritePointer(1)
        : nullptr;
    {
        NsAccum clock(src_process_ns_);
        static_cast<void>(src_.process(
            left,
            right,
            static_cast<std::size_t>(num_samples),
            {
                .context = this,
                .render = nullptr,
                .render_frames = &MgstcAudioProcessor::renderSrcFramesCallback,
            }));
    }
}

std::size_t MgstcAudioProcessor::renderSrcFramesCallback(
    void* context,
    std::span<float> interleaved) noexcept {
    auto* self = static_cast<MgstcAudioProcessor*>(context);
    if (self == nullptr) {
        return 0;
    }
    ++self->src_callbacks_;
    return self->pullSrcSource(interleaved);
}

std::size_t MgstcAudioProcessor::renderSrcZeroCallback(
    void* context,
    std::span<float> interleaved) noexcept {
    auto* self = static_cast<MgstcAudioProcessor*>(context);
    if (self != nullptr) {
        ++self->src_callbacks_;
    }
    std::fill(interleaved.begin(), interleaved.end(), 0.0F);
    return interleaved.size() / 2;
}

void MgstcAudioProcessor::advanceEngineUntil(
    std::uint64_t end_frame) noexcept {
    processEventsAt(engine_frame_position_);
    int stalls = 0;
    while (engine_frame_position_ < end_frame) {
        auto next = end_frame;
        if (const auto due_midi = currentMidiEngineFrame();
            due_midi <= known_engine_end_) {
            next = std::min(next, due_midi);
        }
        if (const auto due =
                scheduler_.nextDueFrame(engine_frame_position_, next)) {
            next = std::min(next, *due);
        }
        const auto pos = engine_frame_position_;
        if (next > pos) {
            stalls = 0;
            int remaining = static_cast<int>(next - pos);
            while (remaining > 0) {
                const int chunk = std::min(remaining, kScratchFrames);
                std::span<float> interleaved(
                    scratch_.data(),
                    static_cast<std::size_t>(chunk) * 2);
                if (!renderEngineFramesToInterleaved(
                        interleaved, 0, chunk)) {
                    return;
                }
                remaining -= chunk;
            }
        } else {
            ++stalls;
            if (stalls >= 4) {
                ++src_watchdog_trips_;
                return;
            }
        }
        processEventsAt(engine_frame_position_);
    }
}

void MgstcAudioProcessor::processEngineOnlyBlock(
    juce::AudioBuffer<float>& buffer,
    juce::MidiBuffer& midi,
    int num_samples) noexcept {
    if (host_rate_hz_ == 0) {
        buffer.clear();
        return;
    }
    resetBlockDiagnostics();
    src_host_block_start_ = host_frame_position_;
    src_host_block_samples_ = num_samples;
    known_engine_end_ = hostFrameToEngineFrame(
        host_frame_position_ + static_cast<std::uint64_t>(num_samples),
        host_rate_hz_);
    collectHostMidi(midi, num_samples);
    advanceEngineUntil(known_engine_end_);
    buffer.clear();
}

void MgstcAudioProcessor::processSrcZeroBlock(
    juce::AudioBuffer<float>& buffer,
    int num_samples) noexcept {
    if (host_rate_hz_ == 0 || !use_src_) {
        buffer.clear();
        return;
    }
    resetBlockDiagnostics();
    auto* left = buffer.getNumChannels() > 0
        ? buffer.getWritePointer(0)
        : nullptr;
    auto* right = buffer.getNumChannels() > 1
        ? buffer.getWritePointer(1)
        : nullptr;
    static_cast<void>(src_.process(
        left,
        right,
        static_cast<std::size_t>(num_samples),
        {
            .context = this,
            .render = nullptr,
            .render_frames = &MgstcAudioProcessor::renderSrcZeroCallback,
        }));
}

void MgstcAudioProcessor::collectHostMidi(
    const juce::MidiBuffer& midi,
    int num_samples) noexcept {
    mapped_count_ = 0;
    mapped_index_ = 0;
    midi_it_ = midi.begin();
    midi_end_ = midi.end();
    while (midi_it_ != midi_end_ && mapped_count_ < mapped_events_.size()) {
        const auto metadata = *midi_it_;
        const auto host = src_host_block_start_
            + static_cast<std::uint64_t>(clampedMidiSample(
                metadata.samplePosition, num_samples));
        const auto engine = use_src_
            ? hostFrameToEngineFrame(host, host_rate_hz_)
            : host;
        const auto message = metadata.getMessage();
        MappedMidiEvent event;
        event.engine_frame = engine;
        event.channel = static_cast<std::uint8_t>(message.getChannel());
        bool stored = true;
        if (message.isNoteOn(false)) {
            if (message.getVelocity() == 0) {
                event.type = MappedMidiType::NoteOff;
            } else {
                event.type = MappedMidiType::NoteOn;
            }
            event.midi_note = static_cast<std::uint8_t>(
                message.getNoteNumber());
        } else if (message.isNoteOff()) {
            event.type = MappedMidiType::NoteOff;
            event.midi_note = static_cast<std::uint8_t>(
                message.getNoteNumber());
        } else if (message.isAllSoundOff()) {
            event.type = MappedMidiType::AllSoundOff;
        } else if (message.isAllNotesOff()) {
            event.type = MappedMidiType::AllNotesOff;
        } else {
            stored = false;
        }
        if (stored) {
            mapped_events_[mapped_count_++] = event;
        }
        ++midi_it_;
    }
}

void MgstcAudioProcessor::applyMappedEvent(
    const MappedMidiEvent& event) noexcept {
    switch (event.type) {
    case MappedMidiType::NoteOn:
        noteOn(event.midi_note, event.channel);
        break;
    case MappedMidiType::NoteOff:
        noteOff(event.midi_note, event.channel);
        break;
    case MappedMidiType::AllSoundOff:
        allSoundOff();
        break;
    case MappedMidiType::AllNotesOff:
        allNotesOff();
        break;
    }
}

bool MgstcAudioProcessor::pluginQuiescent() const noexcept {
    if (waiting_count_ || scheduler_.pendingCount() != 0 || engine_.hasRealtimeWork()) {
        return false;
    }
    for (const auto state : track_state_) {
        if (state != TrackLayerState::Inactive) {
            return false;
        }
    }
    if (mapped_index_ < mapped_count_) {
        return false;
    }
    return true;
}

std::uint64_t MgstcAudioProcessor::currentMidiEngineFrame() const noexcept {
    if (mapped_index_ < mapped_count_) {
        return mapped_events_[mapped_index_].engine_frame;
    }
    if (midi_it_ == midi_end_) {
        return known_engine_end_ + 1;
    }
    const auto host = src_host_block_start_
        + static_cast<std::uint64_t>(clampedMidiSample(
            (*midi_it_).samplePosition, src_host_block_samples_));
    if (!use_src_) {
        return host;
    }
    return hostFrameToEngineFrame(host, host_rate_hz_);
}

void MgstcAudioProcessor::processEventsAt(std::uint64_t frame) noexcept {
    // Queue order is chronological. A head at or before `frame` is applied
    // now; the engine clock is not rewound. Each consumed event advances
    // mapped_index_ or the MIDI cursor, so a past head cannot stall the loop.
    while (mapped_index_ < mapped_count_
        && mapped_events_[mapped_index_].engine_frame <= frame) {
        applyMappedEvent(mapped_events_[mapped_index_]);
        ++mapped_index_;
    }
    if (mapped_index_ >= mapped_count_) {
        while (midi_it_ != midi_end_ && currentMidiEngineFrame() <= frame) {
            applyMidiMessage((*midi_it_).getMessage());
            ++midi_it_;
        }
    }
    serviceWaitingNotes();
    fireDueLayers(frame);
}

std::size_t MgstcAudioProcessor::pullSrcSource(
    std::span<float> interleaved) noexcept {
    NsAccum clock(src_fill_ns_);
    const auto want = static_cast<int>(interleaved.size() / 2);
    if (want <= 0) {
        return 0;
    }
    if (engine_frame_position_ >= known_engine_end_) {
        ++src_known_end_rejects_;
        return 0;
    }
    const auto remaining_known = static_cast<int>(
        known_engine_end_ - engine_frame_position_);
    const int cap = std::min(want, remaining_known);
    if (cap <= 0) {
        ++src_known_end_rejects_;
        return 0;
    }

    processEventsAt(engine_frame_position_);

    int dest = 0;
    int stalls = 0;
    while (dest < cap) {
        ++src_fill_iters_;
        auto next = engine_frame_position_
            + static_cast<std::uint64_t>(cap - dest);
        if (const auto due_midi = currentMidiEngineFrame();
            due_midi <= known_engine_end_) {
            next = std::min(next, due_midi);
        }
        if (const auto due =
                scheduler_.nextDueFrame(engine_frame_position_, next)) {
            next = std::min(next, *due);
        }

        const auto pos = engine_frame_position_;
        if (next > pos) {
            stalls = 0;
            const int count = static_cast<int>(next - pos);
            if (!renderEngineFramesToInterleaved(
                    interleaved, dest, count)) {
                return static_cast<std::size_t>(std::max(dest, 0));
            }
            dest += static_cast<int>(engine_frame_position_ - pos);
            if (engine_frame_position_ != next) {
                return static_cast<std::size_t>(std::max(dest, 0));
            }
        } else {
            ++src_zero_progress_;
            src_stall_engine_ = pos;
            src_stall_mapped_ = currentMidiEngineFrame();
            src_stall_known_end_ = known_engine_end_;
            ++stalls;
            if (stalls >= 4) {
                ++src_watchdog_trips_;
                return static_cast<std::size_t>(std::max(dest, 0));
            }
        }
        processEventsAt(engine_frame_position_);
    }
    return static_cast<std::size_t>(dest);
}

bool MgstcAudioProcessor::renderEngineFramesToInterleaved(
    std::span<float> interleaved,
    int start_frame,
    int frame_count) noexcept {
    if (frame_count <= 0) {
        return true;
    }
    int remaining = frame_count;
    int dest = start_frame;
    while (remaining > 0) {
        const int chunk = std::min(remaining, kScratchFrames);
        const auto out = static_cast<std::size_t>(dest) * 2;
        const auto floats = static_cast<std::size_t>(chunk) * 2;
        if (out + floats > interleaved.size()) {
            return false;
        }
        mgstc::engine::RenderResult result;
        {
            NsAccum clock(src_render_ns_);
            ++render_audio_calls_;
            result = engine_.renderAudio(interleaved.subspan(out, floats));
        }
        reconcileSequenceFaults();
        const int produced = static_cast<int>(
            std::min(result.frames, static_cast<std::size_t>(chunk)));
        if (produced > 0) {
            engine_frame_position_ += static_cast<std::uint64_t>(produced);
        }
        if (!result.ok() || produced < chunk) {
            return false;
        }
        dest += produced;
        remaining -= produced;
    }
    return true;
}

void MgstcAudioProcessor::applyMidiMessage(
    const juce::MidiMessage& message) noexcept {
    if (message.isNoteOn(false)) {
        if (message.getVelocity() == 0) {
            noteOff(static_cast<std::uint8_t>(message.getNoteNumber()), message.getChannel());
        } else {
            noteOn(static_cast<std::uint8_t>(message.getNoteNumber()), message.getChannel());
        }
        return;
    }
    if (message.isNoteOff()) {
        noteOff(static_cast<std::uint8_t>(message.getNoteNumber()), message.getChannel());
        return;
    }
    if (message.isAllSoundOff()) {
        allSoundOff();
        return;
    }
    if (message.isAllNotesOff()) {
        allNotesOff();
    }
}

bool MgstcAudioProcessor::programPending() const noexcept {
    return plan_audition_[applied_plan_] || applied_program_index_ != current_program_.load()
        || applied_program_index_ != static_cast<std::uint8_t>(program_request_.load());
}

void MgstcAudioProcessor::noteOn(std::uint8_t midi_note, int channel) noexcept {
    if (midi_note >= held_notes_.size() || channel < 1 || channel > 16) return;
    daw_busy_.store(true, std::memory_order_release);
    pcm_preview_.stop();
    if (programPending()) {
        if (waiting_count_ == waiting_notes_.size()) {
            program_note_drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        waiting_notes_[waiting_count_++] = {engine_frame_position_, host_restore_epoch_.load(),
            static_cast<std::uint8_t>(program_request_.load()), midi_note, static_cast<std::uint8_t>(channel)};
        return;
    }
    startHostNote(midi_note, channel);
}

void MgstcAudioProcessor::serviceWaitingNotes() noexcept {
    if (!waiting_count_) return;
    const auto selected = static_cast<std::uint8_t>(program_request_.load());
    const auto restore = host_restore_epoch_.load();
    const bool pending = programPending();
    std::size_t keep = 0;
    for (std::size_t i = 0; i < waiting_count_; ++i) {
        const auto note = waiting_notes_[i];
        if (note.restore != restore || note.program != selected) continue;
        // The engine timeline follows rendered output, including offline bounces.
        const auto elapsed = engine_frame_position_ - note.frame;
        if (elapsed > 480)
            program_note_drops_.fetch_add(1, std::memory_order_relaxed);
        else if (pending)
            waiting_notes_[keep++] = note;
        else
            startHostNote(note.note, note.channel);
    }
    waiting_count_ = keep;
}

void MgstcAudioProcessor::startHostNote(std::uint8_t midi_note, int channel) noexcept {
    if (midi_note >= held_notes_.size() || channel < 1 || channel > 16) return;
    held_notes_[midi_note] |= static_cast<std::uint16_t>(1U << (channel - 1));
    const auto assignment = voices_.noteOn(midi_note);
    if (assignment.stolen_note) {
        stopVoice(assignment.channel, false);
    }
    startVoice(assignment.channel, midi_note);
}

void MgstcAudioProcessor::noteOff(std::uint8_t midi_note, int channel) noexcept {
    if (midi_note >= held_notes_.size() || channel < 1 || channel > 16) return;
    const auto end = waiting_notes_.begin() + waiting_count_;
    waiting_count_ = static_cast<std::size_t>(std::remove_if(waiting_notes_.begin(), end,
        [=](const WaitingNote& n) { return n.note == midi_note && n.channel == channel; })
        - waiting_notes_.begin());
    const auto bit = static_cast<std::uint16_t>(1U << (channel - 1));
    auto& retired = retired_notes_[midi_note * 16 + channel - 1];
    if (retired) {
        --retired;
        return;
    }
    held_notes_[midi_note] &= ~bit;
    const auto voice = voices_.noteOff(midi_note);
    if (!voice) {
        return;
    }
    stopVoice(*voice, false, true);
}

void MgstcAudioProcessor::stopTrack(
    std::uint8_t track, bool hard, bool allow_short_note) noexcept {
    if (!validPhysicalTrack(track)) {
        return;
    }
    switch (track_state_[track]) {
    case TrackLayerState::Inactive:
        break;
    case TrackLayerState::Pending:
        scheduler_.cancelTrack(track);
        track_state_[track] = TrackLayerState::Inactive;
        break;
    case TrackLayerState::Active:
        if (hard) {
            opll_silence_due_[track] = 0;
            static_cast<void>(engine_.realtimeSilenceTrack(track));
        } else {
            const auto on_frame = immediate_on_frames_[track];
            const bool preserve_pending_on = allow_short_note
                && on_frame != kNoImmediateOnFrame && on_frame < engine_frame_position_;
            bool release_pending = false;
            if (engine_.realtimeNoteOff(track, preserve_pending_on, &release_pending)
                && release_pending) {
                armOpllKeyoffSilence(track);
            }
        }
        immediate_on_frames_[track] = kNoImmediateOnFrame;
        track_state_[track] = TrackLayerState::Inactive;
        break;
    }
}

void MgstcAudioProcessor::stopVoice(
    std::uint8_t voice, bool hard, bool allow_short_note) noexcept {
    for (const auto& binding : activePlan().audible_layers) {
        stopTrack(activePlan().physicalTrack(binding, voice), hard, allow_short_note);
    }
    scheduler_.cancelVoice(voice);
}

void MgstcAudioProcessor::startVoice(
    std::uint8_t voice,
    std::uint8_t midi_note) noexcept {
    std::array<std::int8_t, mgstc::engine::RuntimeSession::kTrackCount> scope_tracks{};
    scope_tracks.fill(-1);
    std::uint32_t scope_mask{};
    std::uint32_t voice_tracks{};
    const auto faulted = engine_.realtimeSequenceFaultMask();
    for (const auto& binding : activePlan().audible_layers) {
        const auto track = activePlan().physicalTrack(binding, voice);
        if (!validPhysicalTrack(track)) continue;
        voice_tracks |= 1U << track;
        if (binding.layer_index < scope_tracks.size()
            && (faulted & (std::uint32_t{1} << track)) == 0
            && mgstc::engine::transposedMidiNote(midi_note, binding.relative_semitones)) {
            scope_tracks[binding.layer_index] = static_cast<std::int8_t>(track);
            scope_mask |= 1U << track;
        }
    }
    // A freed DAW voice may still have a saved short note. A new assignment
    // supersedes it even when a layer is delayed or transposes out of range.
    cancelPendingShortNotes(voice_tracks);
    // Preserve the previous capture on a fault-only retrigger.
    if (scope_mask != 0 || faulted == 0) {
        engine_.realtimeSetScopeSelection(scope_mask,
            (std::uint64_t{1} << 63U) | ++daw_scope_selection_serial_, scope_tracks, midi_note);
    }
    for (const auto& binding : activePlan().audible_layers) {
        const auto note = mgstc::engine::transposedMidiNote(
            midi_note, binding.relative_semitones);
        if (!note) {
            continue;
        }
        const auto track = activePlan().physicalTrack(binding, voice);
        if (!validPhysicalTrack(track)) {
            continue;
        }
        const auto delay_frames =
            delayMillisecondsToEngineFrames(binding.start_delay_ms);
        if (delay_frames == 0) {
            startLayer(track, *note, true);
            continue;
        }
        auto due = engine_frame_position_;
        constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
        if (delay_frames > kMax - due) {
            due = kMax;
        } else {
            due += delay_frames;
        }
        scheduler_.schedule(track, due, voice, *note);
        track_state_[track] = TrackLayerState::Pending;
    }
}

void MgstcAudioProcessor::fireDueLayers(std::uint64_t frame) noexcept {
    std::array<PendingLayerEvent, LayerDelayScheduler::kPhysicalTrackCount>
        due{};
    const auto count = scheduler_.takeDueAt(frame, due);
    const auto n = std::min(count, due.size());
    for (std::size_t index = 0; index < n; ++index) {
        const auto& event = due[index];
        if (!validPhysicalTrack(event.physical_track)) {
            continue;
        }
        if (track_state_[event.physical_track] != TrackLayerState::Pending) {
            continue;
        }
        startLayer(event.physical_track, event.midi_note, false);
    }
}

void MgstcAudioProcessor::startLayer(
    std::uint8_t track, std::uint8_t midi_note, bool immediate) noexcept {
    if (!engine_.realtimeNoteOn(track, midi_note, immediate)) {
        // takeDueAt already removed the event. A rejected retrigger can
        // also leave a previously accepted active note on the track.
        if (track_state_[track] == TrackLayerState::Pending) {
            track_state_[track] = TrackLayerState::Inactive;
        }
        return;
    }
    opll_silence_due_[track] = 0;
    immediate_on_frames_[track] = immediate ? engine_frame_position_ : kNoImmediateOnFrame;
    track_state_[track] = TrackLayerState::Active;
    recordNoteOn(track, midi_note);
}

void MgstcAudioProcessor::reconcileSequenceFaults() noexcept {
    // Read the program just rendered by the single audio consumer.
    // Publication resets layer state before the next program starts.
    const auto faulted = engine_.realtimeSequenceFaultMask();
    if (faulted == 0) return;
    for (std::uint8_t track = 0; track < track_state_.size(); ++track) {
        if ((faulted & (std::uint32_t{1} << track)) == 0) continue;
        opll_silence_due_[track] = 0;
        immediate_on_frames_[track] = kNoImmediateOnFrame;
        if (track_state_[track] == TrackLayerState::Active) {
            track_state_[track] = TrackLayerState::Inactive;
        }
    }
}

void MgstcAudioProcessor::recordNoteOn(
    std::uint8_t physical_track,
    std::uint8_t midi_note) noexcept {
    if (note_on_log_size_ >= note_on_log_.size()) {
        return;
    }
    note_on_log_[note_on_log_size_++] = {
        .frame = engine_frame_position_,
        .physical_track = physical_track,
        .midi_note = midi_note,
    };
}

void MgstcAudioProcessor::cancelPendingShortNotes(std::uint32_t track_mask) noexcept {
    const auto canceled = engine_.realtimeCancelPendingShortNotes(track_mask);
    for (std::uint8_t track = 8; track < opll_silence_due_.size(); ++track) {
        if ((canceled & (1U << track)) != 0) {
            opll_silence_due_[track] = 0;
        }
    }
}

void MgstcAudioProcessor::allNotesOff() noexcept {
    cancelPendingShortNotes(UINT32_MAX);
    waiting_count_ = 0;
    held_notes_.fill(0);
    retired_notes_.fill(0);
    std::array<std::uint8_t, kMaxVoices> voices{};
    const auto count = std::min(voices_.allNotesOff(voices), voices.size());
    for (std::size_t index = 0; index < count; ++index) {
        stopVoice(voices[index], false);
    }
    scheduler_.reset();
    for (auto& state : track_state_) {
        if (state == TrackLayerState::Pending) {
            state = TrackLayerState::Inactive;
        }
    }
}

void MgstcAudioProcessor::allSoundOff() noexcept {
    resetPlaybackState(true);
}

void MgstcAudioProcessor::renderTo(
    juce::AudioBuffer<float>& buffer,
    int start_frame,
    int frame_count) noexcept {
    if (frame_count <= 0) {
        return;
    }
    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getNumChannels() > 1
        ? buffer.getWritePointer(1)
        : nullptr;
    int remaining = frame_count;
    int dest = start_frame;
    while (remaining > 0) {
        const int chunk = std::min(remaining, kScratchFrames);
        mgstc::engine::RenderResult result;
        {
            NsAccum clock(src_render_ns_);
            ++render_audio_calls_;
            result = engine_.renderAudio(
                std::span<float>(
                    scratch_.data(),
                    static_cast<std::size_t>(chunk) * 2));
        }
        reconcileSequenceFaults();
        const int produced = static_cast<int>(
            std::min(result.frames, static_cast<std::size_t>(chunk)));
        {
            NsAccum copy(copy_ns_);
            for (int frame = 0; frame < produced; ++frame) {
                left[dest + frame] =
                    scratch_[static_cast<std::size_t>(frame) * 2];
                if (right != nullptr) {
                    right[dest + frame] =
                        scratch_[static_cast<std::size_t>(frame) * 2 + 1];
                }
            }
        }
        if (produced > 0) {
            engine_frame_position_ += static_cast<std::uint64_t>(produced);
        }
        if (!result.ok() || produced < chunk) {
            return;
        }
        dest += produced;
        remaining -= produced;
    }
}

void MgstcAudioProcessor::silenceFrom(
    juce::AudioBuffer<float>& buffer,
    int start_frame) noexcept {
    const int count = buffer.getNumSamples() - start_frame;
    if (count <= 0) {
        return;
    }
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
        buffer.clear(channel, start_frame, count);
    }
}

void MgstcAudioProcessor::applyMasterVolume(
    juce::AudioBuffer<float>& buffer,
    int num_samples) noexcept {
    if (num_samples <= 0 || buffer.getNumChannels() <= 0) {
        return;
    }
    const auto setting = master_target_.load(std::memory_order_acquire);
    if ((setting >> 7U) <= consumed_plan_epoch_)
        applied_master_percent_ = static_cast<int>(setting & 127U);
    const float target = static_cast<float>(applied_master_percent_) / 100.0F;
    float gain = master_volume_gain_;
    if (std::abs(gain - target) <= 1.0e-7F) {
        master_volume_gain_ = target;
        if (target >= 1.0F) {
            return;
        }
        if (target <= 0.0F) {
            buffer.clear();
            return;
        }
        buffer.applyGain(0, num_samples, target);
        return;
    }
    const float rate = host_rate_hz_ != 0
        ? static_cast<float>(host_rate_hz_)
        : static_cast<float>(kEngineSampleRate);
    const float coeff = 1.0F - std::exp(-1.0F / (0.008F * rate));
    const int channels = buffer.getNumChannels();
    for (int frame = 0; frame < num_samples; ++frame) {
        gain += (target - gain) * coeff;
        for (int channel = 0; channel < channels; ++channel) {
            buffer.getWritePointer(channel)[frame] *= gain;
        }
    }
    master_volume_gain_ = gain;
}

bool MgstcAudioProcessor::hasEditor() const {
    return true;
}

const juce::String MgstcAudioProcessor::getName() const {
    if constexpr (kVst3DiagMode == kVst3DiagOff) {
        return "MGS Tone Craft";
    } else {
        return juce::String("MGS Tone Craft [")
            + vst3DiagnosticModeName()
            + "]";
    }
}

bool MgstcAudioProcessor::acceptsMidi() const {
    return true;
}

bool MgstcAudioProcessor::producesMidi() const {
    return false;
}

bool MgstcAudioProcessor::isMidiEffect() const {
    return false;
}

double MgstcAudioProcessor::getTailLengthSeconds() const {
    return 0.0;
}

int MgstcAudioProcessor::getNumPrograms() {
    return static_cast<int>(mgstc::engine::kProgramBankSlots);
}

int MgstcAudioProcessor::getCurrentProgram() {
    return current_program_.load(std::memory_order_acquire);
}

void MgstcAudioProcessor::setCurrentProgram(int index) noexcept {
    if (static_cast<unsigned>(index) >= mgstc::engine::kProgramBankSlots) {
        program_failure_count_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    // A competing write after our snapshot already supersedes this request.
    auto old = program_request_.load(std::memory_order_acquire);
    const auto next = ((old + 256) & ~std::uint64_t{255}) | static_cast<unsigned>(index);
    program_request_.compare_exchange_strong(old, next, std::memory_order_acq_rel);
}

void MgstcAudioProcessor::serviceProgramRequestLocked() noexcept {
    const auto request = program_request_.load(std::memory_order_acquire);
    if (request == handled_program_request_ && !program_retries_) return;
    const auto retries = request == handled_program_request_ ? program_retries_ : 0U;
    handled_program_request_ = request;
    program_retries_ = 0;
    program_busy_ = false;
    retry_after_progress_ = consumer_progress_.load(std::memory_order_acquire);
    if (static_cast<std::uint8_t>(request) == getCurrentProgram()) return;
    try {
        const auto mode = host_prepared_.load() ? CommitMode::Live : CommitMode::Offline;
        if (commitPluginStateLocked({}, mode, true, nullptr, false, {}, true, request)) return;
        if (program_busy_ && retries < 3) {
            program_retries_ = retries + 1;
            return;
        }
    } catch (...) {
        // Preparation failures must not escape the worker.
    }
    program_failure_count_.fetch_add(1, std::memory_order_relaxed);
    auto failed = request;
    program_request_.compare_exchange_strong(failed,
        ((request + 256) & ~std::uint64_t{255}) | static_cast<unsigned>(getCurrentProgram()));
}

const juce::String MgstcAudioProcessor::getProgramName(int index) {
    if (onAudioThread() || index < 0 || index >= getNumPrograms()) return {};
    auto label = juce::String("P") + juce::String(index + 1).paddedLeft('0', 3);
    std::lock_guard lock(state_mu_);
    const auto& entry = bank_state_->bank.entries[index];
    if (entry && !entry->display_name.empty())
        label += " " + juce::String::fromUTF8(entry->display_name.c_str());
    return label;
}

void MgstcAudioProcessor::changeProgramName(int index, const juce::String& name) try {
    if (onAudioThread() || index < 0 || index >= getNumPrograms()) return;
    std::lock_guard producer(state_commit_mu_);
    auto candidate = copyPluginBankState();
    auto& entry = candidate->bank.entries[index];
    if (!entry) return;
    entry->display_name = name.toStdString();
    if (!verifySavedPluginState(*candidate, serializePluginState(*candidate))) return;
    std::lock_guard lock(state_mu_);
    bank_state_->bank.entries[index]->display_name.swap(entry->display_name);
} catch (const std::bad_alloc&) {
    program_failure_count_.fetch_add(1, std::memory_order_relaxed);
}

bool MgstcAudioProcessor::applyProgramBankOperation(
    mgstc::engine::BankOperation operation, std::size_t source, std::size_t destination,
    std::optional<mgstc::engine::BankProgram> replacement) try {
    if (onAudioThread()) return false;
    std::unique_lock producer(state_commit_mu_);
    auto candidate = copyPluginBankState();
    auto& bank = candidate->bank;
    if (destination >= bank.entries.size() || source >= bank.entries.size()) return false;
    auto change = applyBankOperation(bank, operation, source, destination, std::move(replacement));
    if (!change.changed) return false;
    const auto bytes = serializePluginState(*candidate);
    if (!verifySavedPluginState(*candidate, bytes)) return false;
    // Compare complete entries, including IDs, automation slots and provenance.
    const auto unchanged = [&](std::size_t index) {
        PluginBankStateDocument before, after;
        before.bank.entries[0] = bank_state_->bank.entries[index];
        after.bank.entries[0] = bank.entries[index];
        const auto original = serializePluginState(before);
        const auto updated = serializePluginState(after);
        if (original.empty() || updated.empty()) throw std::bad_alloc{};
        return original == updated;
    };
    if (change.playing_changed && unchanged(bank.playing)) change.playing_changed = false;
    if (change.editing_changed && unchanged(bank.editing)) change.editing_changed = false;
    auto editing = projectPluginBankState(*candidate);
    const auto mode = host_prepared_.load() ? CommitMode::Live : CommitMode::Offline;
    if (!commitPluginStateLocked(std::move(editing), mode, true, nullptr, false,
            std::move(candidate), false, {}, change)) return false;
    producer.unlock();
    if (change.editing_changed) notifyEditorStateRestored();
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

namespace {

bool replaceEditedSound(
    mgstc::engine::BankProgram& program, mgstc::engine::CompositeTimbre sound) {
    using namespace mgstc::engine;
    std::vector<LayerId> ids(sound.layers.size());
    if (sound.editor_layer_ids) {
        if (sound.editor_layer_ids->size() > ids.size()) return false;
        std::copy(sound.editor_layer_ids->begin(), sound.editor_layer_ids->end(), ids.begin());
    } else {
        // Non-editor callers can update the existing positional snapshot.
        std::copy_n(program.layer_ids.begin(), std::min(ids.size(), program.layer_ids.size()),
            ids.begin());
    }
    auto unique = ids;
    std::sort(unique.begin(), unique.end());
    const auto first = std::upper_bound(unique.begin(), unique.end(), LayerId{});
    if (first != unique.end() && (unique.back() > program.layer_id_high_water
            || std::adjacent_find(first, unique.end()) != unique.end())) return false;

    for (auto& mapping : program.automation) {
        if (mapping.kind != AutomationSlotKind::Virgin)
            mapping.kind = std::binary_search(first, unique.end(), mapping.layer)
                ? AutomationSlotKind::Live : AutomationSlotKind::Tombstone;
    }
    for (auto& id : ids) {
        if (id != 0) continue;
        if (program.layer_id_high_water == std::numeric_limits<LayerId>::max()) return false;
        id = ++program.layer_id_high_water;
        const auto slot = std::find_if(program.automation.begin(), program.automation.end(),
            [](const AutomationSlot& mapping) { return mapping.kind == AutomationSlotKind::Virgin; });
        if (slot != program.automation.end()) *slot = {AutomationSlotKind::Live, id};
    }
    sound.editor_layer_ids.reset();
    sound.editor_empty_program = false;
    program.sound = std::move(sound);
    program.layer_ids = std::move(ids);
    return true;
}

} // namespace

void MgstcAudioProcessor::getStateInformation(juce::MemoryBlock& destData) try {
    if (onAudioThread()) return;
    const auto state = copyPluginBankState();
    const auto bytes = serializePluginState(*state);
    if (!verifySavedPluginState(*state, bytes)) {
        destData.reset();
        publishStateNotice(StateNoticeKind::SaveFailed);
        return;
    }
    destData.replaceAll(bytes.data(), bytes.size());
} catch (const std::bad_alloc&) {
    destData.reset();
    publishStateNotice(StateNoticeKind::SaveFailed);
}

void MgstcAudioProcessor::setStateInformation(const void* data, int sizeInBytes) try {
    if (onAudioThread()) {
        state_audio_reject_count_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (sizeInBytes == 0 || (sizeInBytes > 0 && data == nullptr)) {
        publishStateNotice(StateNoticeKind::MissingData);
        return;
    }
    auto parsed = parsePluginBankState(data, sizeInBytes > 0 ? static_cast<std::size_t>(sizeInBytes) : 0);
    if (parsed.status != PluginStateStatus::Ok) {
        publishStateNotice(StateNoticeKind::Rejected, {}, parsed.status);
        return;
    }
    auto& document = parsed.document;
    const auto refs = inspectBankSnapshotReferences(document);
    if (refs.wrong_source) {
        publishStateNotice(StateNoticeKind::Rejected);
        return;
    }
    for (std::size_t address = 0; address < document.bank.entries.size(); ++address) {
        if (!refs.missing.test(address)) continue;
        auto& entry = document.bank.entries[address];
        // Preserve rejection of independent errors that coincide with a missing reference.
        if (mgstc::engine::mgsCompositeAuthoringIssue(entry->sound)
            && !mgstc::engine::mgsCompositeHasOnlyRepairableAuthoringIssues(entry->sound)) {
            publishStateNotice(StateNoticeKind::Rejected);
            return;
        }
        entry.reset();
        if (address == document.bank.editing) {
            document.selected_layer_hint = 0;
            document.editor_tab_hint = 0;
        }
    }
    BankAddresses completed;
    for (std::size_t address = 0; address < document.bank.entries.size(); ++address) {
        auto& entry = document.bank.entries[address];
        if (entry && mgstc::engine::completeMissingOpllBase(entry->sound))
            completed.set(address);
    }
    auto bank = std::make_unique<PluginBankStateDocument>(std::move(document));
    auto editing = projectPluginBankState(*bank);
    const auto mode = host_prepared_.load(std::memory_order_acquire)
        ? CommitMode::Live : CommitMode::Offline;
    if (!commitPluginState(std::move(editing), mode, true, nullptr, {}, true, std::move(bank))) {
        publishStateNotice(StateNoticeKind::Rejected, {}, PluginStateStatus::Ok);
        return;
    }
    if (refs.missing.any()) publishStateNotice(StateNoticeKind::Partial, refs.missing);
    if (completed.any()) {
        restored_sound_changed_.store(true, std::memory_order_release);
        publishStateNotice(StateNoticeKind::OpllBaseCompleted, completed);
    }
    notifyEditorStateRestored();
} catch (const std::bad_alloc&) {
    publishStateNotice(StateNoticeKind::Rejected);
}

std::unique_ptr<PluginBankStateDocument> MgstcAudioProcessor::copyPluginBankState() const {
    if (onAudioThread()) return {};
    std::lock_guard<std::mutex> lock(state_mu_);
    auto copy = std::make_unique<PluginBankStateDocument>(*bank_state_);
    copy->master_volume_percent = static_cast<std::uint32_t>(editorMasterVolumePercent());
    return copy;
}

PluginStateDocument MgstcAudioProcessor::copyPluginState() const {
    if (onAudioThread()) return {};
    std::lock_guard<std::mutex> lock(state_mu_);
    auto copy = projectPluginBankState(*bank_state_);
    copy.master_volume_percent = static_cast<std::uint32_t>(editorMasterVolumePercent());
    return copy;
}

std::pair<bool, std::vector<std::uint64_t>> MgstcAudioProcessor::copyEditingIdentity() const {
    if (onAudioThread()) return {};
    std::lock_guard<std::mutex> lock(state_mu_);
    const auto& bank = bank_state_->bank;
    const auto& entry = bank.entries[bank.editing];
    return {!entry, entry ? entry->layer_ids : std::vector<std::uint64_t>{}};
}

bool MgstcAudioProcessor::replacePluginState(PluginStateDocument document) {
    if (onAudioThread()) {
        state_audio_reject_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    const auto mode = host_prepared_.load(std::memory_order_acquire)
        ? CommitMode::Live
        : CommitMode::Offline;
    const bool completed = mgstc::engine::completeMissingOpllBase(document.sound);
    if (!commitPluginState(std::move(document), mode, true, nullptr, {}, true)) return false;
    if (completed) {
        BankAddresses addresses;
        addresses.set(0);
        restored_sound_changed_.store(true, std::memory_order_release);
        publishStateNotice(StateNoticeKind::OpllBaseCompleted, addresses);
    }
    notifyEditorStateRestored();
    return true;
}

std::optional<MgstcAudioProcessor::StateNotice> MgstcAudioProcessor::pendingStateNotice() const {
    std::lock_guard lock(state_notice_mu_);
    std::optional<StateNotice> next;
    for (const auto& notice : state_notices_) {
        if (notice.count && (!next || notice.generation < next->generation)) next = notice;
    }
    return next;
}

void MgstcAudioProcessor::acknowledgeStateNotice(StateNoticeKind kind, std::uint64_t generation) {
    std::lock_guard lock(state_notice_mu_);
    auto& notice = state_notices_[static_cast<std::size_t>(kind)];
    if (notice.generation == generation) notice = {};
}

void MgstcAudioProcessor::publishStateNotice(StateNoticeKind kind, BankAddresses missing,
                                             PluginStateStatus restore_status) {
    {
        std::lock_guard lock(state_notice_mu_);
        auto& notice = state_notices_[static_cast<std::size_t>(kind)];
        notice.kind = kind;
        notice.generation = ++state_notice_generation_;
        ++notice.count;
        notice.missing |= missing;
        notice.restore_status = restore_status;
    }
    if (juce::MessageManager::getInstanceWithoutCreating()) triggerAsyncUpdate();
}

void MgstcAudioProcessor::notifyEditorStateRestored() {
    auto* messages = juce::MessageManager::getInstanceWithoutCreating();
    if (!messages) return;
    if (messages->isThisTheMessageThread()) {
        cancelPendingUpdate();
        handleAsyncUpdate();
    } else {
        triggerAsyncUpdate();
    }
}

void MgstcAudioProcessor::handleAsyncUpdate() {
    if (restored_sound_changed_.exchange(false, std::memory_order_acq_rel))
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails{}.withNonParameterStateChanged(true));
    if (editor_state_restored_) editor_state_restored_();
}

bool MgstcAudioProcessor::onAudioThread() const noexcept {
    const auto key = audio_thread_token_.load(std::memory_order_relaxed);
    return key != 0 && key == currentThreadToken();
}

void MgstcAudioProcessor::poseAsAudioThreadForTest() noexcept {
    audio_thread_token_.store(currentThreadToken(), std::memory_order_relaxed);
}

void MgstcAudioProcessor::clearAudioThreadForTest() noexcept {
    audio_thread_token_.store(0, std::memory_order_relaxed);
}

std::uint8_t MgstcAudioProcessor::pickPlanSlot() const noexcept {
    const auto state = plan_publication_.load(std::memory_order_acquire);
    for (std::uint8_t i = 0; i < plan_slots_.size(); ++i) {
        if (i != (state & 3U) && i != committed_plan_ && (state & (4U << i)) == 0) return i;
    }
    return 0xff;
}

std::uint8_t MgstcAudioProcessor::queuePlaybackPlan(
    mgstc::engine::ProgramEdit& edit, mgstc::engine::CompositePlaybackPlan plan,
    std::uint64_t silence_epoch, int master_percent, bool mute_for_repair, bool temporary) {
    const auto index = pickPlanSlot();
    if (index == 0xff) return index;
    const auto epoch = publication_epoch_ + 1;
    plan_slots_[index] = std::move(plan);
    plan_silence_epochs_[index] = silence_epoch;
    plan_epochs_[index] = epoch;
    plan_program_indices_[index] = getCurrentProgram();
    plan_switch_epochs_[index] = switch_epoch_;
    plan_audition_[index] = temporary;
    plan_return_[index] = committed_plan_;
    plan_master_percent_[index] = master_percent;
    plan_authoring_mutes_[index] = mute_for_repair;
    if (!engine_.submitProgram(edit, {}, epoch, temporary)) return 0xff;
    if (!temporary) committed_plan_ = index;
    publication_epoch_ = epoch;
    return index;
}

void MgstcAudioProcessor::publishPlaybackPlan(std::uint8_t index) noexcept {
    auto state = plan_publication_.load(std::memory_order_acquire);
    while (!plan_publication_.compare_exchange_weak(
        state, static_cast<std::uint8_t>((state & ~0x83U) | index),
        std::memory_order_acq_rel, std::memory_order_acquire)) {}
}

const mgstc::engine::CompositePlaybackPlan&
MgstcAudioProcessor::activePlan() const noexcept {
    return plan_slots_[applied_plan_];
}

void MgstcAudioProcessor::applyCommittedPlaybackPlan() noexcept {
    auto state = plan_publication_.load(std::memory_order_acquire);
    if (state & 0x80U) return; // Producer is accepting a queued preview.
    auto index = static_cast<std::uint8_t>(state & 3U);
    if (index == applied_plan_) {
        engine_.servicePendingControlCommands();
        consumer_progress_.fetch_add(1, std::memory_order_release);
        serviceOpllKeyoffSilence();
        return;
    }
    // Pin the new slot without releasing the one currently in use. The
    // engine's realtime gate may be busy during an output routing change.
    const auto pin = static_cast<std::uint8_t>(4U << index);
    if (!plan_publication_.compare_exchange_strong(
            state, static_cast<std::uint8_t>(state | pin),
            std::memory_order_acq_rel, std::memory_order_acquire)) return;
    const auto committed = plan_audition_[index] ? plan_return_[index] : index;
    if (!engine_.servicePublishedProgram(plan_epochs_[index], plan_epochs_[committed])) {
        plan_publication_.fetch_and(static_cast<std::uint8_t>(~pin), std::memory_order_release);
        return;
    }
    // A producer can finish publishing after the final editor-side check.
    // The engine also rejects the preview at consumption in that case.
    // Returning to a parked sound must not roll back the master-volume clock.
    consumed_plan_epoch_ = plan_epochs_[index];
    if (plan_audition_[index] && engine_.dawPriority()) {
        const auto preview = index;
        index = plan_return_[preview];
        auto epoch = plan_epochs_[preview];
        editor_runtime_program_temporary_.compare_exchange_strong(epoch, 0);
        plan_publication_.fetch_or(static_cast<std::uint8_t>(4U << index));
        auto published = plan_publication_.load();
        if ((published & 3U) == preview)
            plan_publication_.compare_exchange_strong(published,
                static_cast<std::uint8_t>((published & ~3U) | index));
        plan_publication_.fetch_and(static_cast<std::uint8_t>(~pin));
        if (index == applied_plan_ || plan_audition_[applied_plan_]) return;
    }
    const auto silence_epoch = plan_silence_epochs_[index];
    if (silence_epoch != applied_silence_epoch_) {
        src_.reset();
        if (use_src_ && sample_rate_ok_) src_.primeWithSilence();
        applied_silence_epoch_ = silence_epoch;
    }
    // Match releases in key-down order across program boundaries.
    const auto waiting = waiting_count_;
    auto retired = retired_notes_;
    if (plan_switch_epochs_[index] != plan_switch_epochs_[applied_plan_]) {
        for (std::size_t i = 0; i < held_notes_.size(); ++i) {
            if (!held_notes_[i]) continue;
            for (unsigned channel = 0; channel < 16; ++channel) {
                auto& count = retired[i * 16 + channel];
                if ((held_notes_[i] & (1U << channel)) && count < UINT8_MAX) ++count;
            }
        }
    }
    resetPlaybackState(true);
    retired_notes_ = retired;
    waiting_count_ = waiting;
    applied_program_index_ = plan_program_indices_[index];
    consumer_progress_.fetch_add(1, std::memory_order_release);
    auto old_pin = static_cast<std::uint8_t>(4U << applied_plan_);
    if (plan_audition_[applied_plan_])
        old_pin |= static_cast<std::uint8_t>(4U << plan_return_[applied_plan_]);
    if (plan_audition_[index]) {
        const auto parked = static_cast<std::uint8_t>(4U << plan_return_[index]);
        plan_publication_.fetch_or(parked, std::memory_order_acq_rel);
        old_pin &= ~parked;
    }
    applied_plan_ = index;
    applied_master_percent_ = plan_master_percent_[index];
    applied_authoring_mute_ = plan_authoring_mutes_[index];
    const auto capacity = activePlan().voice_capacity;
    voices_.setActiveChannelCount(capacity == 0 ? 1 : capacity);
    plan_publication_.fetch_and(static_cast<std::uint8_t>(~old_pin), std::memory_order_release);
    serviceOpllKeyoffSilence();
}

bool MgstcAudioProcessor::commitPluginState(
    PluginStateDocument document,
    CommitMode mode,
    bool polyphonic,
    std::uint8_t* voice_capacity,
    std::optional<std::uint64_t> expected_restore_revision,
    bool host_restore,
    std::unique_ptr<PluginBankStateDocument> restored_bank, bool restore_playback_only) {
    if (onAudioThread()) {
        state_audio_reject_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    std::lock_guard<std::mutex> producer_lock(state_commit_mu_);
    if (expected_restore_revision && *expected_restore_revision != editorStateRestoreRevision())
        return false;
    if (mode != CommitMode::Initial)
        mode = host_prepared_.load() ? CommitMode::Live : CommitMode::Offline;
    return commitPluginStateLocked(std::move(document), mode, polyphonic, voice_capacity,
        host_restore, std::move(restored_bank), restore_playback_only);
}

bool MgstcAudioProcessor::commitPluginStateLocked(
    PluginStateDocument document, CommitMode mode, bool polyphonic, std::uint8_t* voice_capacity,
    bool host_restore, std::unique_ptr<PluginBankStateDocument> restored_bank,
    bool restore_playback_only, std::optional<std::uint64_t> request,
    std::optional<mgstc::engine::BankOperationResult> operation) {
    if (restore_playback_only && !request && !editor_runtime_program_temporary_) return true;
    static_cast<void>(mgstc::engine::enforceOpllRegisterAutoExclusivity(
        document.sound));
    document.sound.playback_tempo = std::clamp(
        document.sound.playback_tempo,
        mgstc::engine::kMgscTempoMin,
        mgstc::engine::kMgscTempoMax);
    if (!validatePluginSoundSnapshot(document.sound)
        || document.master_volume_percent > 100) {
        return false;
    }

    const auto authoring_issue = mgstc::engine::mgsCompositeAuthoringIssue(document.sound);
    const bool retain_conflicted_authoring = host_restore || operation.has_value()
        || authoring_conflict_blocked_.load(std::memory_order_acquire);
    const bool preserve_conflicted_state = retain_conflicted_authoring && authoring_issue
        && mgstc::engine::mgsCompositeHasOnlyRepairableAuthoringIssues(document.sound);
    if (authoring_issue && !preserve_conflicted_state) return false;
    if (!restored_bank && (host_restore || mode == CommitMode::Initial)) {
        restored_bank = std::make_unique<PluginBankStateDocument>(migratePluginStateDocument(document));
    }
    auto& bank = restored_bank ? restored_bank->bank : bank_state_->bank;
    mgstc::engine::BankEntry replacement;
    std::optional<mgstc::engine::BankProgram> empty_reservation;
    if (!restored_bank && !restore_playback_only) {
        const auto& current = bank.entries[bank.editing];
        const bool blank_draft = document.sound.editor_empty_program
            && document.sound.layers.empty() && document.sound.embedded_timbres.empty()
            && document.sound.name.empty() && document.sound.memo.empty()
            && document.sound.tags.empty() && !document.sound.favorite
            && document.sound.playback_tempo == mgstc::engine::kMgscDefaultTempo;
        if (blank_draft && !current) return true;
        if (blank_draft) {
            empty_reservation = *current;
            if (!replaceEditedSound(*empty_reservation, document.sound)) return false;
        } else if (current || empty_editor_reservation_) {
            replacement = current ? *current : *empty_editor_reservation_;
            if (!replaceEditedSound(*replacement, document.sound)) return false;
        } else {
            replacement = mgstc::engine::BankProgram::fromSound(document.sound, document.library_id);
        }
    }
    if (restored_bank) {
        for (const auto& entry : bank.entries) {
            if (entry && mgstc::engine::mgsCompositeAuthoringIssue(entry->sound)
                && !mgstc::engine::mgsCompositeHasOnlyRepairableAuthoringIssues(entry->sound)) return false;
        }
    }
    auto warning = preserve_conflicted_state
        ? "作者データに未解決の出力制約があります。修正するまでこの音色の発音・保存・MGSC出力を停止します。 "
            + *authoring_issue
        : std::string{};
    if (!restored_bank && !restore_playback_only && bank.editing != bank.playing) {
        if (voice_capacity)
            *voice_capacity = mgstc::engine::compositeVoiceCapacity(
                mgstc::engine::audibleLayerCounts(document.sound));
        std::lock_guard<std::mutex> lock(state_mu_);
        bank.entries[bank.editing] = std::move(replacement);
        empty_editor_reservation_ = std::move(empty_reservation);
        authoring_conflict_warning_ = std::move(warning);
        authoring_conflict_blocked_.store(preserve_conflicted_state, std::memory_order_release);
        return true;
    }

    if (operation && !operation->playing_changed) {
        std::lock_guard lock(state_mu_);
        bank_state_ = std::move(restored_bank);
        if (operation->editing_changed) {
            empty_editor_reservation_.reset();
            authoring_conflict_warning_ = std::move(warning);
            authoring_conflict_blocked_.store(preserve_conflicted_state, std::memory_order_release);
            state_restore_revision_.fetch_add(1, std::memory_order_release);
        }
        return true;
    }
    const auto selected = request ? static_cast<std::uint8_t>(*request) : bank.playing;
    const auto& playing = bank.entries[selected];
    const bool use_bank_playing = restored_bank || restore_playback_only;
    const bool silent_playing_conflict = use_bank_playing
        ? playing && mgstc::engine::mgsCompositeHasOnlyRepairableAuthoringIssues(playing->sound)
        : preserve_conflicted_state;
    std::string playback_warning;
    if (silent_playing_conflict && selected != bank.editing && playing) {
        if (const auto issue = mgstc::engine::mgsCompositeAuthoringIssue(playing->sound)) {
            playback_warning = "演奏番地 " + std::to_string(selected + 1)
                + " の発音を停止しています。 " + *issue;
        }
    }
    const mgstc::engine::CompositeTimbre silent_program;
    const auto& playback_sound = use_bank_playing
        ? (playing && !silent_playing_conflict ? playing->sound : silent_program)
        : (silent_playing_conflict ? silent_program : document.sound);

    const auto silence = next_silence_epoch_ + (silent_playing_conflict ? 1 : 0);
    const auto next_volume = restored_bank
        ? static_cast<int>(restored_bank->master_volume_percent) : editorMasterVolumePercent();

    // Apply may follow candidate selection without an intervening callback.
    // Claim only the identical, not-yet-pinned publication. Its queued load
    // will then consume the existing compiled program as a committed slot.
    std::uint8_t slot = 0xff;
    if (engine_.freeProgramSlotCount() == 0 && !use_bank_playing
        && !silent_playing_conflict && editor_runtime_program_temporary_
        && preview_sound_ && preview_polyphonic_ == polyphonic && *preview_sound_ == playback_sound) {
        auto state = plan_publication_.load();
        const auto pending = static_cast<std::uint8_t>(state & 3U);
        if ((state & (4U << pending)) == 0 && plan_audition_[pending]
            && plan_publication_.compare_exchange_strong(state, static_cast<std::uint8_t>(state | 0x80U))) {
            slot = pending;
            plan_audition_[slot] = false;
            committed_plan_ = slot;
            if (voice_capacity) *voice_capacity = plan_slots_[slot].voice_capacity;
        }
    }
    if (slot == 0xff) {
        auto edit = engine_.beginProgramEdit();
        if (!edit.valid()) {
            program_busy_ = true;
            return false;
        }

        mgstc::engine::CompositePlaybackPlan plan;
        state_compile_count_.fetch_add(1, std::memory_order_relaxed);
        bool compiled = false;
        try {
            compiled = mgstc::engine::compileCompositeProgram(
                *edit.engine, playback_sound, {.polyphonic = polyphonic}, &plan);
        } catch (...) {
            static_cast<void>(engine_.discardProgramEdit(edit));
            throw;
        }
        if (voice_capacity != nullptr) {
            *voice_capacity = plan.voice_capacity;
        }
        if (!compiled) {
            static_cast<void>(engine_.discardProgramEdit(edit));
            return false;
        }

        if (request && static_cast<std::uint8_t>(program_request_.load()) != selected) {
            static_cast<void>(engine_.discardProgramEdit(edit));
            return true;
        }
        slot = queuePlaybackPlan(
            edit, std::move(plan), silence, next_volume, silent_playing_conflict);
        if (slot == 0xff) {
            program_busy_ = true;
            static_cast<void>(engine_.discardProgramEdit(edit));
            return false;
        }
    }

    pcm_preview_.stop();
    plan_program_indices_[slot] = selected;
    if (request || operation) plan_switch_epochs_[slot] = ++switch_epoch_;
    next_silence_epoch_ = silence;
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        bank.playing = selected;
        if (restored_bank) {
            bank_state_ = std::move(restored_bank);
            if (host_restore || mode == CommitMode::Initial || (operation && operation->editing_changed))
                empty_editor_reservation_.reset();
        } else if (!restore_playback_only) {
            bank.entries[bank.editing] = std::move(replacement);
            empty_editor_reservation_ = std::move(empty_reservation);
        }
        playback_authoring_warning_ = std::move(playback_warning);
        if (!restore_playback_only) {
            authoring_conflict_warning_ = std::move(warning);
            authoring_conflict_blocked_.store(preserve_conflicted_state, std::memory_order_release);
        }
        if (next_volume != editorMasterVolumePercent()) ++editor_master_volume_revision_;
        master_target_.store((publication_epoch_ << 7U) | next_volume, std::memory_order_release);
        if (host_restore || (operation && operation->editing_changed))
            state_restore_revision_.fetch_add(1, std::memory_order_release);
        if (host_restore) {
            host_restore_epoch_.fetch_add(1, std::memory_order_release);
            auto old = program_request_.load();
            do {
                handled_program_request_ = ((old + 256) & ~std::uint64_t{255}) | selected;
            } while (!program_request_.compare_exchange_strong(old, handled_program_request_));
            program_retries_ = 0;
        }
    }
    publishPlaybackPlan(slot);
    program_ready_.store(true, std::memory_order_release);
    editor_runtime_program_temporary_ = false;
    current_program_.store(selected, std::memory_order_release);
    if (mode != CommitMode::Live) {
        applyCommittedPlaybackPlan();
        master_volume_gain_ = static_cast<float>(next_volume) / 100.0F;
        voices_.setPolyphonic(true);
    }
    return true;
}

bool MgstcAudioProcessor::replaceEditorComposite(
    mgstc::engine::CompositeTimbre sound,
    bool polyphonic,
    std::uint8_t& voice_capacity,
    std::optional<std::uint64_t> expected_restore_revision) {
    voice_capacity = 1;
    if (onAudioThread()) {
        state_audio_reject_count_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    auto document = copyPluginState();
    document.sound = std::move(sound);
    const auto mode = host_prepared_.load(std::memory_order_acquire)
        ? CommitMode::Live
        : CommitMode::Offline;
    return commitPluginState(
        std::move(document), mode, polyphonic, &voice_capacity, expected_restore_revision);
}

std::string MgstcAudioProcessor::editorAuditionBlockReason() const {
    if (isNonRealtime()) return "オフライン書き出し中は試聴できません。";
    if (daw_busy_.load(std::memory_order_acquire))
        return "このトラックでDAWの音が鳴っているか、発音予約があるため試聴できません。";
    return {};
}

bool MgstcAudioProcessor::rejectAudition() {
    if (isNonRealtime()) publishStateNotice(StateNoticeKind::AuditionOffline);
    else if (daw_busy_.load(std::memory_order_acquire)) publishStateNotice(StateNoticeKind::AuditionBusy);
    else return false;
    return true;
}

bool MgstcAudioProcessor::previewEditorComposite(
    mgstc::engine::CompositeTimbre sound,
    bool polyphonic,
    std::uint8_t& voice_capacity,
    std::optional<std::uint64_t> expected_restore_revision,
    bool reserve_restore_slot, bool* deferred) {
    if (deferred) *deferred = false;
    voice_capacity = 1;
    if (onAudioThread()
        || !validatePluginSoundSnapshot(sound)) {
        return false;
    }
    std::lock_guard<std::mutex> producer_lock(state_commit_mu_);
    if (authoring_conflict_blocked_.load(std::memory_order_acquire)) return false;
    if (expected_restore_revision && *expected_restore_revision != editorStateRestoreRevision())
        return false;
    if (rejectAudition()) return false;
    // The first preview parks the committed slot. Replacing a preview
    // can use the remaining slot without evicting that parked program.
    const auto publication = plan_publication_.load(std::memory_order_acquire);
    const bool parked = editor_runtime_program_temporary_
        && (publication & (4U << (publication & 3U))) != 0;
    if (reserve_restore_slot && engine_.freeProgramSlotCount() < (parked ? 1U : 2U)) {
        if (deferred) *deferred = true;
        return false;
    }
    static_cast<void>(
        mgstc::engine::enforceOpllRegisterAutoExclusivity(sound));
    auto edit = engine_.beginProgramEdit();
    if (!edit.valid()) {
        engine_.discardStuckProgramEdits();
        edit = engine_.beginProgramEdit();
    }
    if (!edit.valid()) return false;
    mgstc::engine::CompositePlaybackPlan plan;
    state_compile_count_.fetch_add(1, std::memory_order_relaxed);
    if (!mgstc::engine::compileCompositeProgram(
            *edit.engine, sound, {.polyphonic = polyphonic}, &plan)) {
        static_cast<void>(engine_.discardProgramEdit(edit));
        return false;
    }
    voice_capacity = plan.voice_capacity;
    if (rejectAudition()) {
        static_cast<void>(engine_.discardProgramEdit(edit));
        return false;
    }
    const auto slot = queuePlaybackPlan(edit, std::move(plan), next_silence_epoch_, editorMasterVolumePercent(), false, true);
    if (slot == 0xff) {
        static_cast<void>(engine_.discardProgramEdit(edit));
        return false;
    }
    preview_sound_ = std::move(sound);
    preview_polyphonic_ = polyphonic;
    editor_runtime_program_temporary_ = plan_epochs_[slot];
    publishPlaybackPlan(slot);
    program_ready_.store(true, std::memory_order_release);
    if (!host_prepared_.load(std::memory_order_acquire)) {
        applyCommittedPlaybackPlan();
        voices_.setPolyphonic(polyphonic);
    }
    return true;
}

bool MgstcAudioProcessor::editorSubmitEngine(
    const mgstc::engine::EngineCommand& command,
    std::optional<std::uint64_t> expected_restore_revision) {
    if (onAudioThread()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    if (authoring_conflict_blocked_.load(std::memory_order_acquire)
        && (command.type == mgstc::engine::EngineCommandType::NoteOn
            || command.type == mgstc::engine::EngineCommandType::LoadProgram)) return false;
    if (expected_restore_revision
        && *expected_restore_revision != editorStateRestoreRevision()) {
        return false;
    }
    const bool attack = command.type == mgstc::engine::EngineCommandType::NoteOn;
    if (attack ? rejectAudition() : daw_busy_.load()) return false;
    auto audition = command;
    audition.editor_audition = true;
    if (!engine_.submit(audition)) {
        return false;
    }
    if (!host_prepared_.load(std::memory_order_acquire)) {
        std::array<float, 64> drain{};
        applyCommittedPlaybackPlan();
        engine_.drainPendingCommands(drain, 32, true);
    }
    return true;
}

bool MgstcAudioProcessor::editorNoteOn(
    std::uint8_t track,
    std::uint8_t note,
    std::optional<std::uint64_t> expected_restore_revision) {
    const bool ok = editorSubmitEngine(
        mgstc::engine::EngineCommand::noteOn(track, note), expected_restore_revision);
    if (ok) editorCancelOpllKeyoffSilence(track, expected_restore_revision);
    return ok;
}

bool MgstcAudioProcessor::editorNoteOff(std::uint8_t track,
    std::optional<std::uint64_t> expected_restore_revision) {
    const bool ok = editorSubmitEngine(
        mgstc::engine::EngineCommand::noteOff(track), expected_restore_revision);
    if (ok) editorArmOpllKeyoffSilence(track, expected_restore_revision);
    return ok;
}

void MgstcAudioProcessor::editorSilenceTrack(std::uint8_t track,
    std::optional<std::uint64_t> expected_restore_revision) {
    editorCancelOpllKeyoffSilence(track, expected_restore_revision);
    static_cast<void>(editorSubmitEngine(
        mgstc::engine::EngineCommand::silenceTrack(track), expected_restore_revision));
}

void MgstcAudioProcessor::editorFlushPending() {
    if (onAudioThread()
        || host_prepared_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    if (host_prepared_.load(std::memory_order_acquire)) return;
    applyCommittedPlaybackPlan();
    std::array<float, 256> drain{};
    engine_.drainPendingCommands(drain, 250, true);
}

bool MgstcAudioProcessor::editorPlayPcmPreview(
    std::shared_ptr<const mgstc::engine::SourcePcm> pcm,
    std::size_t begin, std::size_t end, float gain) {
    if (onAudioThread() || !host_prepared_.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    if (authoring_conflict_blocked_.load(std::memory_order_acquire)) return false;
    if (rejectAudition()) return false;
    return pcm_preview_.play(std::move(pcm), begin, end, gain);
}

void MgstcAudioProcessor::editorStopPcmPreview() noexcept {
    pcm_preview_.stop();
}

std::shared_ptr<mgstc::app::OpllConversionReservation>
MgstcAudioProcessor::editorReserveOpllConversion() {
    std::lock_guard lock(background_tasks_mu_);
    if (background_tasks_shutdown_ || !opll_conversion_.expired()) return {};
    auto reservation = std::make_shared<mgstc::app::OpllConversionReservation>();
    opll_conversion_ = reservation;
    return reservation;
}

bool MgstcAudioProcessor::editorOpllConversionReserved() const {
    std::lock_guard lock(background_tasks_mu_);
    return !opll_conversion_.expired();
}

bool MgstcAudioProcessor::editorRegisterBackgroundTask(
    std::shared_ptr<mgstc::app::EditorBackgroundTask> task) {
    if (!task || onAudioThread()) return false;
    std::lock_guard<std::mutex> lock(background_tasks_mu_);
    if (background_tasks_shutdown_) return false;
    std::erase_if(background_tasks_, [](const auto& previous) {
        return previous->completed();
    });
    // One modal conversion per editor. The extra slots allow reopen while a
    // cancelled old operation reaches its next bounded cancellation point.
    if (background_tasks_.size() >= 4) return false;
    background_tasks_.push_back(std::move(task));
    return true;
}

void MgstcAudioProcessor::editorSetMasterVolumePercent(int percent) {
    if (onAudioThread()) {
        return;
    }
    std::lock_guard<std::mutex> producer_lock(state_commit_mu_);
    std::lock_guard<std::mutex> state_lock(state_mu_);
    master_target_.store((publication_epoch_ << 7U)
        | std::clamp(percent, 0, 100), std::memory_order_release);
    ++editor_master_volume_revision_;
}

int MgstcAudioProcessor::editorMasterVolumePercent() const noexcept {
    return static_cast<int>(master_target_.load(std::memory_order_acquire) & 127U);
}

std::uint64_t MgstcAudioProcessor::editorMasterVolumeRevision()
    const noexcept {
    return editor_master_volume_revision_.load(std::memory_order_relaxed);
}

void MgstcAudioProcessor::editorPublishSharedScc(
    const mgstc::engine::SccWaveform& waveform) {
    if (onAudioThread()) {
        return;
    }
    editor_shared_scc_ = waveform;
    ++editor_shared_scc_revision_;
}

void MgstcAudioProcessor::editorPublishSharedOpll(
    const mgstc::engine::OpllPatchParameters& patch) {
    if (onAudioThread()) {
        return;
    }
    editor_shared_opll_ = patch;
    ++editor_shared_opll_revision_;
}

bool MgstcAudioProcessor::editorAuditionShared(
    const mgstc::engine::SccWaveform& waveform,
    const mgstc::engine::OpllPatchParameters& patch,
    bool retrigger,
    std::uint8_t track,
    std::uint8_t note,
    bool commit_scc,
    bool commit_opll) {
    if (onAudioThread()) {
        return false;
    }
    if (commit_scc) {
        editorPublishSharedScc(waveform);
    }
    if (commit_opll) {
        editorPublishSharedOpll(patch);
    }
    static_cast<void>(retrigger);
    static_cast<void>(track);
    static_cast<void>(note);
    // Plugin DAW MIDI always plays Processor-owned CompositeTimbre.
    // Shared SCC/OPLL programs are Standalone workbench audition only.
    return false;
}

bool MgstcAudioProcessor::editorRestoreCommittedProgram() {
    if (!editor_runtime_program_temporary_ || onAudioThread()) {
        return !editor_runtime_program_temporary_;
    }
    if (host_prepared_.load(std::memory_order_acquire)) {
        // The audio consumer can resume the parked program without compiling
        // a third plan. A later preview or author edit supersedes this epoch.
        preview_stop_epoch_.store(editor_runtime_program_temporary_.load());
        return true;
    }
    const auto revision = editorStateRestoreRevision();
    const auto mode = host_prepared_.load(std::memory_order_acquire)
        ? CommitMode::Live
        : CommitMode::Offline;
    return commitPluginState({}, mode, true, nullptr, revision, false, {}, true);
}

const mgstc::engine::SccWaveform&
MgstcAudioProcessor::editorSharedScc() const noexcept {
    return editor_shared_scc_;
}

std::uint64_t MgstcAudioProcessor::editorSharedSccRevision() const noexcept {
    return editor_shared_scc_revision_;
}

const mgstc::engine::OpllPatchParameters&
MgstcAudioProcessor::editorSharedOpll() const noexcept {
    return editor_shared_opll_;
}

std::uint64_t MgstcAudioProcessor::editorSharedOpllRevision() const noexcept {
    return editor_shared_opll_revision_;
}

bool MgstcAudioProcessor::editorSharedProgramActive() const noexcept {
    return editor_shared_program_active_;
}

bool MgstcAudioProcessor::editorProgramReady() const noexcept {
    return program_ready_.load(std::memory_order_acquire)
        && !authoring_conflict_blocked_.load(std::memory_order_acquire);
}

void MgstcAudioProcessor::editorRetainCompositeScope() noexcept {
    if (composite_scope_clients_.fetch_add(1, std::memory_order_relaxed)
        == 0) {
        engine_.setOpllScopeEnabled(true);
    }
}

void MgstcAudioProcessor::editorReleaseCompositeScope() noexcept {
    const auto previous = composite_scope_clients_.fetch_sub(
        1, std::memory_order_relaxed);
    if (previous == 1) {
        engine_.setOpllScopeEnabled(false);
        mgstc::engine::OpllScopeFrame dump{};
        while (engine_.pollOpllScope(dump)) {
        }
        scope_frames_.clear();
    }
}

bool MgstcAudioProcessor::editorSetScopeSelection(std::uint32_t mask,
    std::uint64_t context,
    std::optional<std::uint64_t> expected_restore_revision) {
    mgstc::engine::EngineCommand command{
        .type = mgstc::engine::EngineCommandType::SetScopeSelection};
    command.generation = context;
    command.scope_track_mask = mask;
    return editorSubmitEngine(command, expected_restore_revision);
}

bool MgstcAudioProcessor::editorPollCompositeScope(
    mgstc::engine::OpllScopeFrame& frame) noexcept {
    return editorPollCompositeScope(frame, scope_legacy_cursor_);
}

bool MgstcAudioProcessor::editorPollCompositeScope(
    mgstc::engine::OpllScopeFrame& frame, std::uint64_t& cursor) noexcept {
    return scope_frames_.poll(frame, cursor,
        [this](auto& captured) { return engine_.pollOpllScope(captured); });
}

bool MgstcAudioProcessor::editorPollLatestOpllScope(
    mgstc::engine::OpllScopeFrame& frame, std::uint64_t& cursor) noexcept {
    return scope_frames_.pollLatest(frame, cursor,
        [this](auto& captured) { return engine_.pollOpllScope(captured); });
}

void MgstcAudioProcessor::editorPopulateOutputSnapshot(
    mgstc::app::EditorSnapshot& snapshot) const {
    refreshHardwareSnapshot();
    std::unique_lock lock(hardware_ui_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        snapshot.output_switch_pending = true;
        snapshot.output_status = "Output: state update pending";
        return;
    }
    snapshot.hardware_output = hardware_snapshot_.kind
        == mgstc::engine::SoundOutputKind::MAmidiMemo;
    snapshot.desired_hardware_output = hardware_snapshot_.desired_kind
        == mgstc::engine::SoundOutputKind::MAmidiMemo;
    snapshot.hardware_owned = hardware_snapshot_.owned;
    snapshot.hardware_connected = hardware_snapshot_.connected;
    snapshot.output_switch_pending = hardware_control_.pending() || engine_.outputSwitchPending();
    if (hardware_last_result_) {
        const auto& result = *hardware_last_result_;
        snapshot.output_operation_failed = !result.host_accepted
            || !result.connection_succeeded || !result.storage_error.empty();
        snapshot.output_silence_unconfirmed = result.host_accepted
            && result.request.kind == mgstc::app::HardwareControlRequest::Kind::Mode
            && !result.request.hardware && !result.close_acknowledged;
    }
    snapshot.output_status = hardware_snapshot_.status;
    if (hardware_snapshot_stale_) snapshot.output_status += " (previous state; update pending)";
    if (hardware_control_.pending()) snapshot.output_status += " / processing";
    if (!hardware_notice_.empty()) snapshot.output_status += " / " + hardware_notice_;
    const auto& settings = hardware_snapshot_.settings;
    snapshot.hardware_settings = {settings.host, settings.port, settings.unit_no,
        settings.scc_plus, settings.waveform_monitor};
    snapshot.opll_keyoff_silence_seconds = opll_keyoff_silence_seconds_.load(std::memory_order_relaxed);
    std::unique_lock state_lock(state_mu_, std::try_to_lock);
    if (state_lock.owns_lock() && !playback_authoring_warning_.empty())
        snapshot.output_status += " / " + playback_authoring_warning_;
    if (authoring_conflict_blocked_.load(std::memory_order_acquire)) {
        snapshot.output_status += " / ";
        snapshot.output_status += state_lock.owns_lock() && !authoring_conflict_warning_.empty()
            ? authoring_conflict_warning_ : "作者データに未解決の出力制約があります。";
    }
}

void MgstcAudioProcessor::editorArmOpllKeyoffSilence(std::uint8_t track,
    std::optional<std::uint64_t> expected_restore_revision) noexcept {
    if (onAudioThread()) return;
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    const auto revision = editorStateRestoreRevision();
    if (expected_restore_revision && *expected_restore_revision != revision) return;
    if (track >= 8 && track < opll_silence_requests_.size())
        opll_silence_requests_[track].store((revision << 2) | 1, std::memory_order_release);
}

void MgstcAudioProcessor::editorCancelOpllKeyoffSilence(std::uint8_t track,
    std::optional<std::uint64_t> expected_restore_revision) noexcept {
    if (onAudioThread()) return;
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    const auto revision = editorStateRestoreRevision();
    if (expected_restore_revision && *expected_restore_revision != revision) return;
    if (track < opll_silence_requests_.size())
        opll_silence_requests_[track].store((revision << 2) | 2, std::memory_order_release);
}

void MgstcAudioProcessor::editorClearOpllKeyoffSilence(
    std::optional<std::uint64_t> expected_restore_revision) noexcept {
    if (onAudioThread()) {
        if (expected_restore_revision) return;
        // Block-boundary resets clear directly: no queued cancel may erase a
        // deadline armed by subsequent host MIDI in this same block.
        opll_silence_due_.fill(0);
        for (auto& request : opll_silence_requests_)
            request.store(0, std::memory_order_release);
        return;
    }
    std::lock_guard<std::mutex> lock(state_commit_mu_);
    const auto revision = editorStateRestoreRevision();
    if (expected_restore_revision && *expected_restore_revision != revision) return;
    for (auto& pending : opll_silence_requests_)
        pending.store((revision << 2) | 2, std::memory_order_release);
}

void MgstcAudioProcessor::armOpllKeyoffSilence(std::uint8_t track,
    std::optional<std::uint64_t> restore_revision) noexcept {
    if (track < 8 || track >= opll_silence_due_.size()) return;
    const auto seconds = opll_keyoff_silence_seconds_.load(std::memory_order_relaxed);
    opll_silence_revision_[track] = restore_revision.value_or(editorStateRestoreRevision());
    opll_silence_due_[track] = seconds <= 0 ? 0
        : engine_frame_position_ + static_cast<std::uint64_t>(seconds) * 48'000;
}

void MgstcAudioProcessor::serviceOpllKeyoffSilence() noexcept {
    // Reuse the existing force-silence operation, after the same configurable
    // delay as Standalone. This is a UI/runtime safety timer, not an MGSDRV
    // envelope or key-off semantic. Work is bounded to the nine OPLL tracks.
    for (std::uint8_t track = 8; track < opll_silence_due_.size(); ++track) {
        const auto request = opll_silence_requests_[track].exchange(0,
            std::memory_order_acq_rel);
        const auto revision = editorStateRestoreRevision();
        if (request != 0 && (request >> 2) == (revision & (UINT64_MAX >> 2))) {
            if ((request & 3) == 1) armOpllKeyoffSilence(track, revision);
            else if ((request & 3) == 2) opll_silence_due_[track] = 0;
        }
        // Also discard an already armed deadline if restoration raced with
        // its registration. A restored held voice cannot inherit old timers.
        if (opll_silence_revision_[track] != editorStateRestoreRevision())
            opll_silence_due_[track] = 0;
        if (opll_keyoff_silence_seconds_.load(std::memory_order_relaxed) <= 0)
            opll_silence_due_[track] = 0;
        if (opll_silence_due_[track] != 0
            && engine_frame_position_ >= opll_silence_due_[track]) {
            opll_silence_due_[track] = 0;
            static_cast<void>(engine_.realtimeSilenceTrack(track));
        }
    }
}

mgstc::app::HardwareRequestReceipt MgstcAudioProcessor::editorApplyHardwareSettings(
    mgstc::app::HardwareOutputSettings settings, int keyoff_seconds) {
    if (onAudioThread()) return {mgstc::app::HardwareRequestStatus::RejectedBusy, 0};
    mgstc::app::HardwareControlRequest request;
    request.kind = mgstc::app::HardwareControlRequest::Kind::Settings;
    request.settings = {
        settings.host.empty() ? "localhost" : std::move(settings.host),
        settings.port == 0 ? std::uint16_t{30000} : settings.port,
        settings.unit_no, settings.scc_plus, settings.waveform_monitor};
    request.silence_seconds = std::clamp(keyoff_seconds, 0, 9999);
    return noteHardwareReceipt(hardware_control_.request(std::move(request), [this](auto& result) {
        if (!result.host_accepted) return;
        opll_keyoff_silence_seconds_.store(result.request.silence_seconds, std::memory_order_relaxed);
        if (!saveHardwarePreferences(result.request.settings, result.request.silence_seconds))
            result.storage_error = "Settings applied; preferences could not be saved";
    }));
}

mgstc::app::HardwareRequestReceipt MgstcAudioProcessor::editorRequestHardwareMode(bool hardware) {
    if (onAudioThread()) return {mgstc::app::HardwareRequestStatus::RejectedBusy, 0};
    mgstc::app::HardwareControlRequest request;
    request.kind = mgstc::app::HardwareControlRequest::Kind::Mode;
    request.hardware = hardware;
    return noteHardwareReceipt(hardware_control_.request(std::move(request)));
}

mgstc::app::HardwareRequestReceipt MgstcAudioProcessor::editorReconnectHardware() {
    if (onAudioThread()) return {mgstc::app::HardwareRequestStatus::RejectedBusy, 0};
    mgstc::app::HardwareControlRequest request;
    request.kind = mgstc::app::HardwareControlRequest::Kind::Reconnect;
    return noteHardwareReceipt(hardware_control_.request(std::move(request)));
}

mgstc::app::HardwareRequestReceipt MgstcAudioProcessor::noteHardwareReceipt(
    mgstc::app::HardwareRequestReceipt receipt) const {
    if (receipt.accepted()) return receipt;
    std::unique_lock lock(hardware_ui_mutex_, std::try_to_lock);
    if (lock.owns_lock()) {
        switch (receipt.status) {
        case mgstc::app::HardwareRequestStatus::RejectedClosing:
            hardware_notice_ = "Output request rejected: processor is closing";
            break;
        case mgstc::app::HardwareRequestStatus::StartFailed:
            hardware_notice_ = "Output request failed: worker could not start";
            break;
        default:
            hardware_notice_ = "Output request rejected: another operation is processing";
            break;
        }
    }
    return receipt;
}

void MgstcAudioProcessor::refreshHardwareSnapshot() const {
    std::unique_lock lock(hardware_ui_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    if (auto result = hardware_control_.collect()) {
        hardware_notice_.clear();
        if (!result->host_accepted || !result->connection_succeeded)
            hardware_notice_ = result->error.empty() ? "Output operation failed" : result->error;
        if (result->host_accepted && !result->connection_succeeded
            && result->request.kind == mgstc::app::HardwareControlRequest::Kind::Settings)
            hardware_notice_ = "Settings applied; connection failed: "
                + (result->error.empty() ? std::string("RPC connection failed") : result->error);
        if (result->host_accepted
            && result->request.kind == mgstc::app::HardwareControlRequest::Kind::Mode
            && !result->request.hardware && !result->close_acknowledged)
            hardware_notice_ = "Warning: hardware silence was not acknowledged";
        if (!result->storage_error.empty()) {
            if (!hardware_notice_.empty()) hardware_notice_ += "; ";
            hardware_notice_ += result->storage_error;
        }
        hardware_last_result_ = std::move(*result);
    }
    const auto read = engine_.trySoundOutputSnapshot(hardware_snapshot_);
    hardware_snapshot_stale_ = read != mgstc::engine::OutputSnapshotResult::Ready;
}

std::string MgstcAudioProcessor::editorHardwareStatus() const {
    mgstc::app::EditorSnapshot snapshot;
    editorPopulateOutputSnapshot(snapshot);
    return snapshot.output_status;
}

void MgstcAudioProcessor::loadHardwarePreferences() {
#if JUCE_WINDOWS
    const auto file = mgstcApplicationDataDirectory().getChildFile("settings-v1.ini");
    if (!file.existsAsFile()) return;
    const auto path = file.getFullPathName();
    wchar_t host[256]{};
    GetPrivateProfileStringW(L"SoundOutput", L"Host", L"localhost", host,
        static_cast<DWORD>(std::size(host)), path.toWideCharPointer());
    const auto value = [&](const wchar_t* key, int fallback) {
        return static_cast<int>(GetPrivateProfileIntW(L"SoundOutput", key,
            fallback, path.toWideCharPointer()));
    };
    mgstc::engine::MAmidiOutputSettings settings;
    settings.host = juce::String(host).toStdString();
    settings.port = static_cast<std::uint16_t>(std::clamp(value(L"Port", 30000), 1, 65535));
    settings.unit_no = static_cast<std::uint8_t>(std::clamp(value(L"UnitNo", 0), 0, 255));
    settings.scc_plus = value(L"SccPlus", 0) != 0;
    settings.waveform_monitor = value(L"WaveformMonitor", 0) != 0;
    opll_keyoff_silence_seconds_ = std::clamp(
        value(L"OpllKeyOffForceSilenceSeconds", 20), 0, 9999);
    // Deliberately do not read Kind: construction and state restore cannot
    // acquire hardware. Connection preferences are machine settings only.
    // This owner-local copy is valid before any competing lease can make a
    // later try snapshot Busy. Never fall back to reading mutable Host settings.
    hardware_snapshot_.settings = settings;
    engine_.setMAmidiSettings(std::move(settings));
#endif
}

bool MgstcAudioProcessor::saveHardwarePreferences(
    const mgstc::engine::MAmidiOutputSettings& settings, int keyoff_seconds) {
#if JUCE_WINDOWS
    const auto file = mgstcApplicationDataDirectory().getChildFile("settings-v1.ini");
    if (file.getParentDirectory().createDirectory().failed()) return false;
    const auto path = file.getFullPathName();
    bool saved = true;
    const auto write = [&](const wchar_t* key, const juce::String& value) {
        saved = WritePrivateProfileStringW(L"SoundOutput", key,
            value.toWideCharPointer(), path.toWideCharPointer()) != FALSE && saved;
    };
    write(L"Host", juce::String(settings.host));
    write(L"Port", juce::String(static_cast<int>(settings.port)));
    write(L"UnitNo", juce::String(static_cast<int>(settings.unit_no)));
    write(L"SccPlus", settings.scc_plus ? "1" : "0");
    write(L"WaveformMonitor", settings.waveform_monitor ? "1" : "0");
    write(L"OpllKeyOffForceSilenceSeconds", juce::String(
        keyoff_seconds));
    // Do not write Kind or replace the INI: preserve Standalone startup route
    // and all unrelated device preferences.
    // Request the existing profile-cache flush. Its zero return and last-error
    // value do not distinguish successful flushing; key-write success below
    // must not be presented as a durable-flush guarantee.
    static_cast<void>(WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.toWideCharPointer()));
    return saved;
#else
    static_cast<void>(settings);
    static_cast<void>(keyoff_seconds);
    return true;
#endif
}

void MgstcAudioProcessor::editorNoteBlockedBackendCall() noexcept {
    ++editor_blocked_backend_calls_;
}

std::uint64_t MgstcAudioProcessor::editorBlockedBackendCalls() const noexcept {
    return editor_blocked_backend_calls_;
}

}  // namespace mgstc::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new mgstc::plugin::MgstcAudioProcessor();
}
