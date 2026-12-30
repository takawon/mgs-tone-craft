// SPDX-License-Identifier: AGPL-3.0-only

using ProgramMetricClock = std::chrono::steady_clock;

double programMetricUs(ProgramMetricClock::duration duration) {
    return std::chrono::duration<double, std::micro>(duration).count();
}

void printProgramMetric(const char* name, std::vector<double> values) {
    if (values.empty()) {
        std::printf("V3P-04 %s samples=0\n", name);
        return;
    }
    std::sort(values.begin(), values.end());
    const auto count = values.size();
    const auto median = (values[(count - 1) / 2] + values[count / 2]) / 2.0;
    const auto p95 = values[(95 * count + 99) / 100 - 1];
    std::printf("V3P-04 %s samples=%zu median_us=%.2f p95_us=%.2f max_us=%.2f\n",
        name, count, median, p95, values.back());
}

// The debug CRT hook observes instrumented C/C++ heap calls on the thread
// making the request or rendering the block. It does not cover Win32 heaps.
class ProgramMetricHeapProbe {
public:
    ProgramMetricHeapProbe() {
#if defined(_MSC_VER) && defined(_DEBUG)
        previous_.store(_CrtSetAllocHook(&inspect), std::memory_order_release);
#endif
    }

    ~ProgramMetricHeapProbe() {
#if defined(_MSC_VER) && defined(_DEBUG)
        _CrtSetAllocHook(previous_.load(std::memory_order_acquire));
#endif
    }

    template <class Operation>
    void measure(const Operation& operation) {
#if defined(_MSC_VER) && defined(_DEBUG)
        struct Reset {
            ~Reset() { current_ = nullptr; }
        } reset;
        current_ = this;
#endif
        operation();
    }

    void report() const {
#if defined(_MSC_VER) && defined(_DEBUG)
        std::printf("V3P-04 debug_crt alloc=%zu realloc=%zu free=%zu\n",
            allocation_count_, reallocation_count_, free_count_);
        require(allocation_count_ == 0 && reallocation_count_ == 0 && free_count_ == 0,
            "PC request and VST3 render must perform no debug CRT heap operations");
#else
        std::printf("V3P-04 debug_crt unavailable in this build\n");
#endif
    }

private:
#if defined(_MSC_VER) && defined(_DEBUG)
    static int __cdecl inspect(int kind, void* data, std::size_t size,
        int block_type, long request, const unsigned char* filename, int line) {
        if (auto* probe = current_; probe != nullptr && _BLOCK_TYPE(block_type) != _CRT_BLOCK) {
            probe->allocation_count_ += kind == _HOOK_ALLOC;
            probe->reallocation_count_ += kind == _HOOK_REALLOC;
            probe->free_count_ += kind == _HOOK_FREE;
        }
        const auto previous = previous_.load(std::memory_order_acquire);
        return previous == nullptr ? 1 : previous(kind, data, size, block_type, request, filename, line);
    }

    static inline thread_local ProgramMetricHeapProbe* current_{};
    static inline std::atomic<_CRT_ALLOC_HOOK> previous_{};
    std::size_t allocation_count_{};
    std::size_t reallocation_count_{};
    std::size_t free_count_{};
#endif
};

void loadProgramMetricBank(MgstcAudioProcessor& processor) {
    using namespace mgstc::engine;
    auto state = std::make_unique<mgstc::plugin::PluginBankStateDocument>();
    state->bank.entries[0] = BankProgram::fromSound(psgOnlyTimbre());
    state->bank.entries[1] = BankProgram::fromSound(defaultCompositeTimbre());
    const auto bytes = mgstc::plugin::serializePluginState(*state);
    processor.setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
}

// This is a direct processor harness. Wrapper queue and DAW timing need their
// own evidence. The polling timestamps are observation times, not worker hooks.
void measureProgramCallbacks(ProgramMetricHeapProbe& heap, int rate, int block, int latency) {
    auto processor = std::make_unique<MgstcAudioProcessor>();
    loadProgramMetricBank(*processor);
    processor->prepareToPlay(rate, block);
    juce::AudioBuffer<float> buffer(2, block);
    juce::MidiBuffer midi;
    midi.ensureSize(1024);
    processor->processBlock(buffer, midi);
    const auto initial_latency_calls = Access::latencyCalls(*processor);
    const auto initial_failures = Access::programFailureCount(*processor);
    const double deadline_us = 1'000'000.0 * block / rate;
    std::size_t deadline_misses = 0;
    std::size_t observed_intermediate = 0;
    std::size_t prepared_and_applied_together = 0;
    std::size_t callbacks = 0;
    double max_callback_us = 0.0;
    std::vector<double> request_times;
    std::vector<double> callback_times;
    std::vector<double> apply_callback_times;
    std::vector<double> prepare_times;
    std::vector<double> prepare_to_apply_times;
    std::vector<double> request_to_apply_times;

    for (int round = 0; round < 20; ++round) {
        const int target = (round % 2 == 0) ? 1 : 0;
        const auto request_before = Access::programRequest(*processor);
        const auto requested = ProgramMetricClock::now();
        // The nominal callback timing below excludes the preallocated MIDI
        // construction and latency sampling performed by this test harness.
        heap.measure([&] {
            for (int intermediate = 2; intermediate < 8; ++intermediate)
                processor->setCurrentProgram(intermediate);
            processor->setCurrentProgram(target);
        });
        request_times.push_back(programMetricUs(ProgramMetricClock::now() - requested));
        const auto request_after = Access::programRequest(*processor);
        require(request_before != request_after && (request_after & 0xffu) == static_cast<unsigned>(target),
            "the final request in a dense PC burst is retained");

        auto prepared = ProgramMetricClock::time_point{};
        const auto timeout = requested + std::chrono::seconds(3);
        for (;;) {
            const auto engine_before = Access::frame(*processor);
            const auto host_before = Access::hostFrame(*processor);
            const int applied_before = Access::appliedProgramIndex(*processor);
            if (prepared == ProgramMetricClock::time_point{} && processor->getCurrentProgram() == target)
                prepared = ProgramMetricClock::now();
            for (int note = 0; note < 8; ++note) {
                midi.addEvent(juce::MidiMessage::noteOff(1, 60 + note), note);
                midi.addEvent(juce::MidiMessage::noteOn(1, 60 + note, static_cast<juce::uint8>(100)), block / 2 + note);
            }
            const auto start = ProgramMetricClock::now();
            heap.measure([&] { processor->processBlock(buffer, midi); });
            const auto finish = ProgramMetricClock::now();
            const auto elapsed = programMetricUs(finish - start);
            const int applied = Access::appliedProgramIndex(*processor);
            ++callbacks;
            deadline_misses += elapsed > deadline_us;
            max_callback_us = std::max(max_callback_us, elapsed);
            callback_times.push_back(elapsed);
            if (applied != applied_before) {
                apply_callback_times.push_back(elapsed);
                observed_intermediate += applied >= 2 && applied < 8;
                std::printf("V3P-04 transition rate=%d block=%d from=%d to=%d engine_frame=%llu phase800=%llu\n",
                    rate, block, applied_before, applied, static_cast<unsigned long long>(engine_before),
                    static_cast<unsigned long long>(engine_before % 800));
            }
            require(Access::hostFrame(*processor) == host_before + static_cast<std::uint64_t>(block)
                    && Access::frame(*processor) > engine_before,
                "dense PCs must preserve the running host and engine clocks");
            require(Access::knownEngineEnd(*processor) == hostFrameToEngineFrame(Access::hostFrame(*processor), rate)
                    && Access::frame(*processor) <= Access::knownEngineEnd(*processor)
                    && Access::srcWatchdogTrips(*processor) == 0,
                "dense PCs must preserve the SRC boundary and progress");
            require(bufferAllFinite(buffer), "dense PC and Note callbacks produce finite PCM");
            if (applied == target) {
                if (prepared == ProgramMetricClock::time_point{}) {
                    // Preparation and application were first observed in the same callback.
                    require(processor->getCurrentProgram() == target, "applied program has reached control commit");
                    prepared = finish;
                    ++prepared_and_applied_together;
                } else {
                    prepare_to_apply_times.push_back(programMetricUs(finish - prepared));
                }
                prepare_times.push_back(programMetricUs(prepared - requested));
                request_to_apply_times.push_back(programMetricUs(finish - requested));
                break;
            }
            require(finish < timeout, "the last PC in a burst must eventually apply");
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
    }

    const auto failures = Access::programFailureCount(*processor) - initial_failures;
    std::printf("V3P-04 rate=%d block=%d deadline_us=%.2f max_budget_pct=%.2f callbacks=%zu misses=%zu "
        "requests=140 intermediate_not_observed=%zu observed_apply_changes=%zu "
        "commit_and_apply_same_observation=%zu diagnostics=%llu\n",
        rate, block, deadline_us, 100.0 * max_callback_us / deadline_us, callbacks, deadline_misses,
        120 - observed_intermediate, apply_callback_times.size(), prepared_and_applied_together,
        static_cast<unsigned long long>(failures));
    printProgramMetric("seven-request burst", std::move(request_times));
    printProgramMetric("callback", std::move(callback_times));
    printProgramMetric("callback applying a different slot", std::move(apply_callback_times));
    printProgramMetric("request to observed control commit", std::move(prepare_times));
    printProgramMetric("observed control commit to applied callback completion", std::move(prepare_to_apply_times));
    printProgramMetric("request to applied callback completion", std::move(request_to_apply_times));
    require(processor->getLatencySamples() == latency && Access::latencyCalls(*processor) == initial_latency_calls,
        "PC switching preserves prepared host latency without notifications");
}

class ProgramMetricProducerBarrier {
public:
    explicit ProgramMetricProducerBarrier(MgstcAudioProcessor& processor)
        : worker_([&, this](std::stop_token stop) {
            std::lock_guard lock(Access::programCommitMutex(processor));
            const auto deadline = ProgramMetricClock::now() + std::chrono::seconds(2);
            acquired_.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                if (ProgramMetricClock::now() >= deadline) {
                    timed_out_.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(250));
            }
        }) {
        const auto deadline = ProgramMetricClock::now() + std::chrono::seconds(3);
        while (!acquired_.load(std::memory_order_acquire)) {
            require(ProgramMetricClock::now() < deadline, "PC producer fixture obtains the mutex");
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
    }

    void requireHeld() const {
        require(!timed_out_.load(std::memory_order_acquire),
            "PC request and Note callbacks progress while the control producer is blocked");
    }

private:
    std::atomic<bool> acquired_{};
    std::atomic<bool> timed_out_{};
    std::jthread worker_;
};

struct ProgramMetricHost {
    struct PlayHead final : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    } play_head;
    std::unique_ptr<MgstcAudioProcessor> owner = std::make_unique<MgstcAudioProcessor>();
    MgstcAudioProcessor& processor = *owner;
    juce::AudioBuffer<float> buffer{2, 256};
    juce::MidiBuffer midi;

    void prepare(bool offline = false) {
        midi.ensureSize(4096);
        processor.setNonRealtime(offline);
        processor.prepareToPlay(48'000.0, 256);
        render();
    }

    double render(int frames = 256) {
        buffer.setSize(2, frames, false, false, true);
        play_head.position.setTimeInSamples(static_cast<juce::int64>(Access::hostFrame(processor)));
        processor.processBlock(buffer, midi);
        return channelPeak(buffer, 0, frames);
    }

    void noteOn(int note = 60, int offset = 0, int channel = 1) {
        midi.addEvent(juce::MidiMessage::noteOn(channel, note, static_cast<juce::uint8>(100)), offset);
    }

    void noteOff(int note = 60, int offset = 0) {
        midi.addEvent(juce::MidiMessage::noteOff(1, note), offset);
    }
};

void testProgramPendingNoteAtOutputDeadline(bool offline, int waited_frames, bool release) {
    ProgramMetricHost host;
    auto& processor = host.processor;
    loadProgramMetricBank(processor);
    host.prepare(offline);
    const auto drops = Access::programNoteDrops(processor);
    constexpr int note_offset = 23;
    const bool expired = waited_frames > 480;
    {
        ProgramMetricProducerBarrier barrier(processor);
        processor.setCurrentProgram(1);
        host.noteOn(60, note_offset);
        require(host.render() == 0.0 && Access::noteOnCount(processor) == 0,
            "NoteOn in the same callback as a pending PC does not start an old-program note");
        require(Access::appliedProgramIndex(processor) == 0
                && Access::programNoteDrops(processor) == drops,
            "a pending NoteOn within its output-time budget is retained");
        if (release)
            host.noteOff(60, 7);
        require(host.render(waited_frames + note_offset - 256) == 0.0
                && Access::noteOnCount(processor) == 0,
            "pending NoteOn stays silent across callbacks");
        barrier.requireHeld();
    }
    // Wait for control commit without advancing output frames.
    waitForCurrentProgram(processor, 1);
    double peak = host.render();
    require(Access::appliedProgramIndex(processor) == 1, "the prepared PC applies in the next callback");
    bool sounded = Access::noteOnCount(processor) != 0;
    for (int tail = 0; tail < 5; ++tail) {
        peak = std::max(peak, host.render());
        sounded = sounded || Access::noteOnCount(processor) != 0;
    }
    if (expired || release) {
        require(!sounded && peak == 0.0 && Access::scheduler(processor).pendingCount() == 0,
            "expired or released pending Notes do not start on the new program");
    } else {
        require(sounded && peak > 0.001, "a held Note starts on the new program within the 10 ms output budget");
    }
    const auto drop_delta = Access::programNoteDrops(processor) - drops;
    require(drop_delta == static_cast<std::uint64_t>(expired && !release),
        "a Note exceeding its output-time budget produces exactly one diagnostic");
    std::printf("V3P-04 pending_note offline=%d waited_frames=%d released=%d notes_started=%d drops=%llu peak=%.6f\n",
        static_cast<int>(offline), waited_frames, static_cast<int>(release), static_cast<int>(sounded),
        static_cast<unsigned long long>(drop_delta), peak);
}

void testProgramPendingNoteCapacity() {
    ProgramMetricHost host;
    auto& processor = host.processor;
    loadProgramMetricBank(processor);
    host.prepare();
    const auto drops = Access::programNoteDrops(processor);
    {
        ProgramMetricProducerBarrier barrier(processor);
        processor.setCurrentProgram(1);
        for (int note = 0; note < 128; ++note)
            host.noteOn(note);
        require(host.render(128) == 0.0 && Access::noteOnCount(processor) == 0
                && Access::programNoteDrops(processor) == drops,
            "all 128 pending NoteOn entries fit without starting the old program");
        host.noteOn(60, 0, 2);
        require(host.render(128) == 0.0 && Access::noteOnCount(processor) == 0
                && Access::programNoteDrops(processor) == drops + 1,
            "the 129th pending NoteOn is diagnosed and remains silent");
        host.midi.addEvent(juce::MidiMessage::allSoundOff(1), 0);
        host.midi.addEvent(juce::MidiMessage::allSoundOff(2), 0);
        host.render(64);
        barrier.requireHeld();
    }
    waitForCurrentProgram(processor, 1);
    require(host.render() == 0.0 && Access::noteOnCount(processor) == 0
            && Access::scheduler(processor).pendingCount() == 0
            && Access::appliedProgramIndex(processor) == 1,
        "All Sound Off clears pending notes even before the new program is applied");
    std::printf("V3P-04 pending_note_capacity accepted=128 overflow_drops=1\n");
}

std::shared_ptr<const mgstc::engine::SourcePcm> createProgramMetricPcm() {
    auto pcm = std::make_shared<mgstc::engine::SourcePcm>();
    pcm->sample_rate = 48'000;
    pcm->channels = 2;
    pcm->mono_samples.assign(4096, 0.25f);
    pcm->interleaved_samples.assign(8192, 0.25f);
    return pcm;
}

void testProgramAuditionWithoutDawNotes() {
    const auto pcm = createProgramMetricPcm();
    for (int transport : {-1, 0, 1}) {
        ProgramMetricHost host;
        auto& processor = host.processor;
        loadProgramMetricBank(processor);
        if (transport != -1) {
            host.play_head.position.setIsPlaying(transport == 1);
            processor.setPlayHead(&host.play_head);
        }
        host.prepare();
        const auto before = stateBytes(processor);
        std::uint8_t capacity{};
        require(processor.editorAuditionBlockReason().empty()
                && processor.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity),
            "idle DAW permits temporary audition with unknown, stopped, or playing transport");
        host.render();
        require(Access::plan(processor).audible_layers.size() > 1 && sameBlock(before, stateBytes(processor)),
            "the temporary preview applies without changing authored state");
        require(processor.editorRestoreCommittedProgram(), "stop temporary audition");
        host.render();
        require(processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
                && host.render() > 0.2,
            "idle DAW also permits audible PCM audition");
        processor.editorStopPcmPreview();
        host.render();
    }
}

void testProgramAuditionDawPriority() {
    using mgstc::engine::TimbreSource;
    const auto pcm = createProgramMetricPcm();
    ProgramMetricHost host;
    auto& processor = host.processor;
    loadProgramMetricBank(processor);
    host.prepare();

    std::uint8_t capacity{};
    require(processor.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity),
        "temporary preview starts before DAW input resumes");
    host.render();
    require(Access::plan(processor).audible_layers.size() > 1,
        "temporary preview differs from committed PSG plan");
    host.noteOn();
    host.render();
    require(Access::noteOnCount(processor) == 1
            && layerOf(Access::plan(processor), TimbreSource::Scc) == nullptr
            && layerOf(Access::plan(processor), TimbreSource::Opll) == nullptr,
        "resumed DAW NoteOn ends the temporary audition and uses the committed PSG plan");
    require(!processor.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity)
            && !processor.editorAuditionBlockReason().empty(),
        "an active DAW note refuses temporary preview with a reason");
    require(!processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
            && !processor.editorAuditionBlockReason().empty(),
        "an active DAW note refuses PCM preview with a reason");

    processor.editorSetMasterVolumePercent(0);
    // Allow the existing 8 ms exponential smoothing to reach the 1e-7 snap threshold.
    for (int i = 0; i < 26; ++i) host.render();
    require(host.render() == 0.0, "master mute works after returning from a preview");
    processor.editorSetMasterVolumePercent(100);
    require(host.render() > 0.001, "master gain returns on the committed program without a new publication");

    ProgramMetricHost reservation_host;
    auto& reserved = reservation_host.processor;
    auto document = mgstc::plugin::PluginStateDocument{};
    document.sound = psgOnlyTimbre();
    auto& layer = document.sound.layers.front();
    layer.start_delay_form = mgstc::engine::StartDelayForm::NoteLength;
    layer.start_delay_value = 5;
    require(reserved.replacePluginState(std::move(document)), "prepare a delayed-only Program");
    reservation_host.prepare();
    reservation_host.noteOn();
    require(reservation_host.render() == 0.0 && Access::noteOnCount(reserved) == 0
            && Access::scheduler(reserved).pendingCount() == 1,
        "DAW NoteOn has only a delayed reservation");
    require(!reserved.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity)
            && !reserved.editorAuditionBlockReason().empty()
            && !reserved.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f),
        "a DAW reservation alone refuses audition with a reason");

    ProgramMetricHost pcm_host;
    auto& pcm_processor = pcm_host.processor;
    loadProgramMetricBank(pcm_processor);
    pcm_host.prepare();
    pcm_processor.setCurrentProgram(2);
    waitForCurrentProgram(pcm_processor, 2);
    pcm_host.render();
    require(pcm_processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
            && pcm_host.render() > 0.2, "PCM preview was audible on an empty committed Program");
    pcm_host.noteOn();
    require(pcm_host.render() == 0.0, "DAW MIDI resumption stops PCM preview in the same callback");
}

void testProgramAuditionOfflineExclusion() {
    using mgstc::engine::TimbreSource;
    ProgramMetricHost host;
    auto& processor = host.processor;
    const auto pcm = createProgramMetricPcm();
    loadProgramMetricBank(processor);
    host.prepare();
    std::uint8_t capacity{};
    require(processor.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity),
        "temporary preview can be armed in realtime");
    host.render();
    const auto& plan = Access::plan(processor);
    const auto* scc = layerOf(plan, TimbreSource::Scc);
    require(scc != nullptr && processor.editorNoteOn(plan.physicalTrack(*scc, 0), 60),
        "temporary synth audition starts on a layer absent from the committed Program");
    double synth_peak = 0.0;
    for (int block = 0; block < 8; ++block)
        synth_peak = std::max(synth_peak, host.render());
    require(synth_peak > 0.001, "synth audition is audible immediately before offline rendering");
    processor.setNonRealtime(true);
    require(host.render() == 0.0 && Access::plan(processor).audible_layers.size() == 1,
        "offline rendering excludes synth audition and restores the committed plan");
    require(!processor.previewEditorComposite(mgstc::engine::defaultCompositeTimbre(), true, capacity)
            && !processor.editorAuditionBlockReason().empty(),
        "new synth audition requests during offline rendering are refused with a reason");

    ProgramMetricHost pcm_host;
    auto& pcm_processor = pcm_host.processor;
    loadProgramMetricBank(pcm_processor);
    pcm_host.prepare();
    require(pcm_processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
            && pcm_host.render() > 0.2, "PCM preview is audible immediately before offline rendering");
    pcm_processor.setNonRealtime(true);
    require(pcm_host.render() == 0.0, "offline rendering does not contain the active PCM audition");
    require(!pcm_processor.editorPlayPcmPreview(pcm, 0, pcm->mono_samples.size(), 1.0f)
            && !pcm_processor.editorAuditionBlockReason().empty(),
        "new PCM audition requests during offline rendering are refused with a reason");
}

void testTwoRetiredPrograms() {
    ProgramMetricHost host;
    auto& processor = host.processor;
    auto state = processor.copyPluginBankState();
    for (int i : {1, 2}) state->bank.entries[i] = mgstc::engine::BankProgram::fromSound(sccOnlyTimbre());
    const auto bytes = mgstc::plugin::serializePluginState(*state);
    processor.setStateInformation(bytes.data(), static_cast<int>(bytes.size()));
    host.prepare();
    for (int i : {0, 1, 2}) {
        processor.setCurrentProgram(i);
        waitForCurrentProgram(processor, i);
        host.noteOn();
        host.render();
    }
    for (int i = 0; i < 2; ++i) {
        host.noteOff(60, 0);
        host.render();
        require(Access::scheduler(processor).pendingCount() == 1, "both old key releases must be retired");
    }
    host.noteOff(60, 0);
    host.render();
    require(Access::scheduler(processor).pendingCount() == 0, "current release reaches the current reservation");
}

void testVst3ProgramMetrics() {
    testTwoRetiredPrograms();
    ProgramMetricHeapProbe heap;
    measureProgramCallbacks(heap, 48'000, 256, 0);
    measureProgramCallbacks(heap, 44'100, 128, 7);
    measureProgramCallbacks(heap, 88'200, 512, 15);
    measureProgramCallbacks(heap, 96'000, 256, 16);
    heap.report();
    for (bool offline : {false, true}) {
        testProgramPendingNoteAtOutputDeadline(offline, 479, false);
        testProgramPendingNoteAtOutputDeadline(offline, 480, false);
        testProgramPendingNoteAtOutputDeadline(offline, 481, false);
        testProgramPendingNoteAtOutputDeadline(offline, 479, true);
    }
    testProgramPendingNoteCapacity();
    testProgramAuditionWithoutDawNotes();
    testProgramAuditionDawPriority();
    testProgramAuditionOfflineExclusion();
}
