// SPDX-License-Identifier: AGPL-3.0-only

#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/engine_command.hpp"
#include "mgstc/engine/realtime_engine_host.hpp"
#include "realtime_engine_host_test_access.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <memory>
#include <thread>
#include <vector>

namespace {

using mgstc::engine::test::HeldHostAccess;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void loadDefaultProgram(
    mgstc::engine::RealtimeEngineHost& host,
    mgstc::engine::CompositePlaybackPlan& plan) {
    using namespace mgstc::engine;
    auto edit = host.beginProgramEdit();
    require(edit.valid(), "beginProgramEdit failed");
    require(
        compileCompositeProgram(
            *edit.engine,
            defaultCompositeTimbre(),
            {.polyphonic = true},
            &plan),
        "compileCompositeProgram failed");
    require(host.submitProgram(edit), "submitProgram failed");
    std::array<float, 2> drain{};
    host.drainPendingCommands(drain);
}

double peakOf(const std::array<float, 1600>& pcm) {
    double peak = 0.0;
    for (const auto sample : pcm) {
        peak = std::max(peak, static_cast<double>(std::fabs(sample)));
    }
    return peak;
}

void testProgramCommandWaitsForMatchingPublication() {
    using namespace mgstc::engine;
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    require(edit.valid(), "reserve paired program");
    require(host.submitProgram(edit, {}, 2), "queue paired program");
    require(host.submit(EngineCommand::stop()), "queue command after paired program");

    host.servicePendingControlCommands();
    require(host.pendingCommandCount() == 2, "unpublished program and its successor stay queued");
    require(host.servicePublishedProgram(1), "service earlier publication");
    require(host.pendingCommandCount() == 2, "earlier publication must not activate newer engine");
    require(host.servicePublishedProgram(2), "service matching publication");
    require(host.pendingCommandCount() == 0, "matching publication releases queued commands");

    auto promoted = host.beginProgramEdit();
    const auto accepted_slot = promoted.slot;
    auto preview = host.beginProgramEdit();
    require(host.submitProgram(promoted, {}, 3, true)
            && host.submitProgram(preview, {}, 4, true), "two queued previews");
    require(host.servicePublishedProgram(4, 3) && host.resumeCommittedProgram(),
        "return from second preview to first promoted program");
    auto free_a = host.beginProgramEdit();
    auto free_b = host.beginProgramEdit();
    require(free_a.valid() && free_b.valid() && free_a.slot != accepted_slot && free_b.slot != accepted_slot,
        "the promoted program remains active after the later preview releases its slot");
}

void testRateReleaseHostLifetime() {
    using namespace mgstc::engine;
    auto host = std::make_unique<RealtimeEngineHost>();
    auto edit = host->beginProgramEdit();
    require(edit.valid() && edit.engine->session().setRateEnvelope(0, {255, 0, 0, 255, 0, 64}),
        "prepare software release");
    require(host->submitProgram(edit), "submit software release");
    host->servicePendingControlCommands();
    host->setOpllScopeEnabled(true);
    auto frame = std::make_unique<OpllScopeFrame>();
    std::array<float, 1600> pcm{};
    auto tick = [&] {
        require(host->renderAudio(pcm).ok(), "render rate envelope tick");
        require(host->pollLatestOpllScope(*frame), "capture note generation");
    };
    std::uint64_t generation = 0;
    auto release = [&] {
        require(host->realtimeNoteOn(0, 60), "rate note on");
        tick();
        tick();
        require(frame->track_note_generation[0] > generation && peakOf(pcm) > 0.001,
            "new rate note must have a fresh generation and audible PCM");
        generation = frame->track_note_generation[0];
        require(host->realtimeNoteOff(0), "rate note off");
        tick();
        require(host->hasRealtimeWork(), "unfinished release must remain busy");
    };
    release();
    tick();
    tick();
    tick();
    require(!host->hasRealtimeWork(), "natural rate release must finish");
    release();
    require(host->realtimeSilenceTrack(0) && host->hasRealtimeWork(), "mute still pending");
    tick();
    require(!host->hasRealtimeWork(), "force mute must clear release work");
    release();
    host->realtimeStop();
    require(!host->hasRealtimeWork(), "stop and hard reset must clear release work");
    release();
    CompositePlaybackPlan plan;
    loadDefaultProgram(*host, plan);
    require(!host->hasRealtimeWork(), "program switch must not inherit release work");
}

void testSequenceFaultRejectsNotesWithoutDisturbingOtherTracks() {
    using namespace mgstc::engine;
    constexpr std::uint8_t faulty_track = 0;
    constexpr std::uint8_t healthy_track = 1;
    constexpr auto faulty_mask = 1U << faulty_track;
    constexpr auto healthy_mask = 1U << healthy_track;
    constexpr std::uint64_t scope_context = 17;
    constexpr int repeated_requests = 3;

    for (const bool queued : {false, true}) {
        auto host = std::make_unique<RealtimeEngineHost>();
        auto reference = std::make_unique<RealtimeEngineHost>();
        auto load = [](RealtimeEngineHost& target, bool faulty) {
            auto edit = target.beginProgramEdit();
            require(edit.valid(), "reserve sequence fault test program");
            auto& session = edit.engine->session();
            require(session.setSequenceEnvelope(faulty_track,
                        faulty ? std::vector<std::uint8_t>{0x0F, 0x40, 0x60}
                               : std::vector<std::uint8_t>{0x40, 0x0F, 0x60})
                    && session.setSequenceEnvelope(healthy_track, {0x40, 0x0F, 0x60}),
                "configure a one-tick audible fault and a valid sustain loop");
            require(target.submitProgram(edit), "queue sequence fault test program");
            target.servicePendingControlCommands();
            target.setOpllScopeEnabled(true);
        };
        load(*host, true);
        load(*reference, false);
        require(host->setScopeSelection(faulty_mask | healthy_mask, scope_context)
                && reference->setScopeSelection(healthy_mask, scope_context),
            "select tracks before starting notes");
        host->servicePendingControlCommands();
        reference->servicePendingControlCommands();

        std::array<float, 1600> pcm{};
        std::array<float, 1600> reference_pcm{};
        auto scope = std::make_unique<OpllScopeFrame>();
        auto reference_scope = std::make_unique<OpllScopeFrame>();
        auto render_pair = [&] {
            const auto result = host->renderAudio(pcm);
            const auto reference_result = reference->renderAudio(reference_pcm);
            require(result.ok() && reference_result.ok()
                    && result.frames == 800 && reference_result.frames == 800
                    && result.tick_result.tick == reference_result.tick_result.tick,
                "isolated sequence fault must preserve the healthy track's audio clock");
            require(host->pollLatestOpllScope(*scope)
                    && reference->pollLatestOpllScope(*reference_scope),
                "the other track must keep producing scope frames");
            require(scope->physical_samples[healthy_track] == reference_scope->physical_samples[healthy_track],
                "isolated sequence fault changed the healthy track's waveform");
            require(std::ranges::any_of(scope->physical_samples[healthy_track],
                        [](float sample) { return std::abs(sample) > 0.001F; }),
                "healthy track comparison must contain audible PCM");
            return result.tick_result.tick;
        };
        require(host->realtimeNoteOn(healthy_track, 67) && reference->realtimeNoteOn(healthy_track, 67),
            "start the healthy sustain loop on both hosts");
        if (queued) {
            require(host->submit(EngineCommand::noteOn(faulty_track, 60)), "queue the first faulting note");
            host->servicePendingControlCommands();
        } else {
            require(host->realtimeNoteOn(faulty_track, 60), "accept the first note before the sequence faults");
        }
        render_pair();
        const double attack_peak = peakOf(pcm);
        require(!host->realtimeSequenceFaulted(faulty_track)
                && scope->captured_track_mask == (faulty_mask | healthy_mask)
                && scope->track_note_generation[faulty_track] != 0
                && std::ranges::any_of(scope->physical_samples[faulty_track],
                    [](float sample) { return std::abs(sample) > 0.001F; }),
            "the faulting track must have audible PCM and capture before it reaches the empty loop");
        const auto healthy_generation = scope->track_note_generation[healthy_track];
        const auto program_generation = scope->program_generation;

        const auto fault_tick = render_pair();
        require(host->realtimeSequenceFaulted(faulty_track)
                && !host->realtimeSequenceFaulted(healthy_track) && host->hasRealtimeWork(),
            "sequence fault must latch only the failed track and preserve healthy work");
        const auto require_healthy_scope = [&] {
            require(scope->captured_track_mask == healthy_mask
                    && scope->track_note_generation[faulty_track] == 0
                    && scope->track_note_generation[healthy_track] == healthy_generation
                    && scope->guide_track == healthy_track && scope->guide_note == 67 && scope->note_active,
                "failed track retained scope or guide state, or changed the healthy generation");
            require(std::ranges::all_of(scope->physical_samples[faulty_track],
                        [](float sample) { return sample == 0.0F; }),
                "failed track must have no captured PCM");
        };
        require_healthy_scope();
        for (int repeat = 0; repeat < repeated_requests; ++repeat) {
            if (queued) {
                require(host->submit(EngineCommand::noteOn(faulty_track, 72))
                        && host->submit(EngineCommand::noteOff(faulty_track))
                        && host->submit(EngineCommand::silenceTrack(faulty_track)),
                    "enqueue requests for a faulted track");
                host->servicePendingControlCommands();
                require(host->pendingCommandCount() == 0, "faulted commands did not drain");
            } else {
                require(!host->realtimeNoteOn(faulty_track, 72), "direct NoteOn retried a latched sequence");
                require(host->realtimeNoteOff(faulty_track) && host->realtimeSilenceTrack(faulty_track),
                    "faulted NoteOff and SilenceTrack must be idempotent");
            }
            render_pair();
            require_healthy_scope();
        }

        EngineNotice notice{};
        int fault_notices = 0;
        int rejected_notices = 0;
        while (host->pollNotice(notice)) {
            if (notice.type == EngineNoticeType::ProgramActivated) continue;
            require(notice.track == faulty_track && notice.generation == program_generation
                    && notice.sequence_error == SequenceError::InstructionBudgetExceeded,
                "fault diagnostic lost track, program generation, or sequence error");
            if (notice.type == EngineNoticeType::TrackSequenceFault) {
                ++fault_notices;
            } else if (notice.type == EngineNoticeType::CommandRejected && notice.command == EngineCommandType::NoteOn) {
                ++rejected_notices;
            } else {
                require(false, "unexpected notice during isolated sequence fault");
            }
        }
        require(fault_notices == 1 && rejected_notices == repeated_requests,
            "expected one sequence fault and exactly one diagnostic for each rejected note");

        require(host->realtimeNoteOff(healthy_track) && reference->realtimeNoteOff(healthy_track),
            "stop the healthy notes");
        for (int tick = 0; tick < 24; ++tick) {
            require(host->renderAudio(pcm).ok() && reference->renderAudio(reference_pcm).ok(),
                "render after all tracks stop");
        }
        require(!host->hasRealtimeWork() && host->realtimeSequenceFaulted(faulty_track),
            "the fault must not prolong the healthy note's key-off");
        // The 3.4 Hz DC blocker also has a tail on the unfaulted reference.
        // Drain scope like the UI so that the next Program can publish frames.
        for (int tick = 0; tick < 16; ++tick) {
            require(host->renderAudio(pcm).ok() && reference->renderAudio(reference_pcm).ok(),
                "render the filter tail");
            static_cast<void>(host->pollLatestOpllScope(*scope));
        }
        const double idle_peak = peakOf(pcm);
        std::printf("fault_idle peak=%.10f reference=%.10f busy=%d fault=%d\n",
            idle_peak, peakOf(reference_pcm), host->hasRealtimeWork(), host->realtimeSequenceFaulted(faulty_track));
        require(idle_peak < 0.00001 && peakOf(reference_pcm) < 0.00001 && !host->hasRealtimeWork()
                && host->realtimeSequenceFaulted(faulty_track),
            "faulted requests must leave no audio or pending work after the healthy note stops");

        require(host->submit(EngineCommand::hardReset()), "queue explicit reset");
        host->servicePendingControlCommands();
        require(!host->realtimeSequenceFaulted(faulty_track)
                && host->realtimeNoteOn(faulty_track, 60),
            "hard reset must allow a fresh note for this program");
        require(host->renderAudio(pcm).ok() && peakOf(pcm) > 0.001
                && host->renderAudio(pcm).ok() && host->realtimeSequenceFaulted(faulty_track)
                && !host->hasRealtimeWork(),
            "the reset program must fault again only when its sequence reaches the empty loop");

        load(*host, false);
        require(host->setScopeSelection(faulty_mask, scope_context + 1), "select the recovered track");
        host->servicePendingControlCommands();
        require(host->realtimeNoteOn(faulty_track, 60)
                && host->renderAudio(pcm).ok() && host->pollLatestOpllScope(*scope),
            "reloaded program must produce PCM and a new scope frame");
        const double recovery_peak = peakOf(pcm);
        require(recovery_peak > 0.001 && scope->program_generation != program_generation
                && scope->captured_track_mask == faulty_mask && scope->note_active
                && scope->track_note_generation[faulty_track] > healthy_generation
                && !host->realtimeSequenceFaulted(faulty_track),
            "a healthy replacement program did not start a fresh note");
        require(host->pollNotice(notice) && notice.type == EngineNoticeType::TrackSequenceFault
                && notice.generation != scope->program_generation,
            "late diagnostics must be attributable to the earlier program lifetime");
        std::printf("sequence_fault_host path=%s tick=%llu attack=%f idle=%f recovered=%f "
                    "faults=%d rejected=%d preserved_scope=0x%x program=%llu recovered_program=%llu\n",
            queued ? "SPSC" : "direct", static_cast<unsigned long long>(fault_tick),
            attack_peak, idle_peak, recovery_peak, fault_notices, rejected_notices, healthy_mask,
            static_cast<unsigned long long>(program_generation),
            static_cast<unsigned long long>(scope->program_generation));
    }
}

void testRealtimeNoteOnRendersWithoutSpscNoteCommands() {
    using namespace mgstc::engine;
    RealtimeEngineHost host;
    CompositePlaybackPlan plan;
    loadDefaultProgram(host, plan);
    require(!plan.audible_layers.empty(), "default plan has no layers");
    require(
        host.realtimeNoteOn(plan.physicalTrack(plan.audible_layers.front(), 0), 60),
        "realtimeNoteOn failed");
    std::array<float, 1600> pcm{};
    double peak = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        const auto result = host.renderAudio(pcm);
        require(result.ok(), "renderAudio failed");
        peak = std::max(peak, peakOf(pcm));
    }
    require(peak > 0.001, "realtime note rendered silence");
}

void testRealtimeNoteOnDoesNotAffectPriorSamples() {
    using namespace mgstc::engine;
    RealtimeEngineHost host;
    CompositePlaybackPlan plan;
    loadDefaultProgram(host, plan);
    std::array<float, 256> prefix{};
    const auto before = host.renderAudio(prefix);
    require(before.ok(), "prefix render failed");
    double prefix_peak = 0.0;
    for (const auto sample : prefix) {
        prefix_peak = std::max(
            prefix_peak, static_cast<double>(std::fabs(sample)));
    }
    require(prefix_peak < 0.001, "gated program should be silent before note");
    require(
        host.realtimeNoteOn(plan.physicalTrack(plan.audible_layers.front(), 0), 60),
        "realtimeNoteOn failed");
    std::array<float, 1600> pcm{};
    double later_peak = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        const auto result = host.renderAudio(pcm);
        require(result.ok(), "post-note render failed");
        later_peak = std::max(later_peak, peakOf(pcm));
    }
    require(later_peak > 0.001, "note after prefix rendered silence");
}

void testTwoHostsDoNotShareNoteState() {
    using namespace mgstc::engine;
    RealtimeEngineHost a;
    RealtimeEngineHost b;
    CompositePlaybackPlan plan_a;
    CompositePlaybackPlan plan_b;
    loadDefaultProgram(a, plan_a);
    loadDefaultProgram(b, plan_b);
    require(
        a.realtimeNoteOn(plan_a.physicalTrack(plan_a.audible_layers.front(), 0), 60),
        "host A noteOn failed");
    std::array<float, 1600> pcm{};
    double peak_a = 0.0;
    double peak_b = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        require(a.renderAudio(pcm).ok(), "host A render");
        peak_a = std::max(peak_a, peakOf(pcm));
        require(b.renderAudio(pcm).ok(), "host B render");
        peak_b = std::max(peak_b, peakOf(pcm));
    }
    require(peak_a > 0.001, "host A should sound");
    require(peak_b < 0.001, "host B should stay silent");
}

void testCallerDrainDefersDuringOutputTransition() {
    using namespace mgstc::engine;
    RealtimeEngineHost host;
    CompositePlaybackPlan plan;
    loadDefaultProgram(host, plan);
    const auto track = plan.physicalTrack(plan.audible_layers.front(), 0);
    require(host.submit(EngineCommand::noteOn(track, 60)), "note command was not queued");
    std::mutex mutex;
    std::condition_variable wake;
    bool entered = false, release = false;
    std::thread control([&] {
        RealtimeEngineHostTestAccess::duringOutputTransition(host, [&] {
            std::unique_lock lock(mutex);
            entered = true;
            wake.notify_one();
            wake.wait_for(lock, std::chrono::seconds(5), [&] { return release; });
        });
    });
    bool started;
    {
        std::unique_lock lock(mutex);
        started = wake.wait_for(lock, std::chrono::seconds(5), [&] { return entered; });
    }
    const auto begin = std::chrono::steady_clock::now();
    std::array<float, 2> drain{};
    if (started) host.drainPendingCommands(drain, 250, true);
    const auto duration = std::chrono::steady_clock::now() - begin;
    const auto retained = host.pendingCommandCount();
    {
        std::lock_guard lock(mutex);
        release = true;
    }
    wake.notify_one();
    control.join();
    require(started, "Output transition did not start");
    require(duration < std::chrono::seconds(1), "Caller drain waited for output connection");
    require(retained == 1, "Closed gate consumed or discarded the queued note");
    host.drainPendingCommands(drain, 250, true);
    require(host.pendingCommandCount() == 0, "Reopened gate did not drain the note");
    std::array<float, 1600> pcm{};
    double peak = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        require(host.renderAudio(pcm).ok(), "render after deferred drain failed");
        peak = std::max(peak, peakOf(pcm));
    }
    require(peak > 0.001, "Deferred note did not sound after connection completed");
}

void testControlTimeoutPreservesAdmittedAudioAndState() {
    using namespace mgstc::engine;
    auto host = std::make_unique<RealtimeEngineHost>();
    CompositePlaybackPlan plan;
    loadDefaultProgram(*host, plan);
    require(host->submit(EngineCommand::noteOn(0, 60)), "prepare retained note");
    const auto revision = host->outputRoutingRevision();
    const auto original_settings = host->mamidiSettings();
    const auto original_scope = host->opllScopeEnabled();
    auto changed = original_settings;
    changed.host = "127.0.0.2";
    changed.waveform_monitor = !changed.waveform_monitor;
    {
        HeldHostAccess audio(*host, HeldHostAccess::Kind::Audio);
        const auto start = std::chrono::steady_clock::now();
        require(!host->setSoundOutputKind(SoundOutputKind::MAmidiMemo), "unresponsive audio must reject switching");
        const auto elapsed = std::chrono::steady_clock::now() - start;
        require(elapsed >= std::chrono::milliseconds(400) && elapsed < std::chrono::seconds(2),
            "audio exclusion did not use its bounded wait");
        require(!host->setMAmidiSettings(changed), "unresponsive audio must reject settings");
        require(RealtimeEngineHostTestAccess::accessState(*host) == 1,
            "timeout erased an admitted audio reader or left the gate closed");
        require(!host->outputSwitchPending(), "timeout left its pending flag set");
        require(host->soundOutputKind() == SoundOutputKind::Emulator
            && host->desiredSoundOutputKind() == SoundOutputKind::Emulator
            && !host->ownsHardwareOutput(), "timeout changed output selection or ownership");
        require(host->mamidiSettings().host == original_settings.host
            && host->mamidiSettings().waveform_monitor == original_settings.waveform_monitor
            && host->opllScopeEnabled() == original_scope, "timeout changed protected settings");
        require(host->outputRoutingRevision() == revision && host->pendingCommandCount() == 1,
            "timeout performed routing or consumed queued work");
        require(host->soundOutputLastError().find("timed out") != std::string::npos,
            "timeout was not reported");
    }
    require(RealtimeEngineHostTestAccess::accessState(*host) == 0, "audio reader count did not recover");
    require(host->setMAmidiSettings(changed), "settings retry failed after audio returned");
    host->setOpllScopeEnabled(!original_scope);
    require(host->opllScopeEnabled() != original_scope, "scope request was not retained");
    require(host->setSoundOutputKind(SoundOutputKind::Emulator), "output retry failed after audio returned");
    require(host->soundOutputLastError().empty(), "successful retry did not clear timeout status");
}

void testControlMutexTimeoutDoesNotReopenAnotherTransition() {
    using namespace mgstc::engine;
    auto host = std::make_unique<RealtimeEngineHost>();
    const auto original = host->mamidiSettings();
    auto changed = original;
    changed.port = 39130;
    {
        HeldHostAccess control(*host, HeldHostAccess::Kind::Control);
        const auto start = std::chrono::steady_clock::now();
        require(!host->setMAmidiSettings(changed), "busy control mutex accepted settings");
        require(std::chrono::steady_clock::now() - start < std::chrono::seconds(2),
            "control mutex wait was not bounded");
        require(host->outputSwitchPending()
            && RealtimeEngineHostTestAccess::accessState(*host) == 0x80000000U,
            "failed contender reopened another control transition");
        require(host->mamidiSettings().port == original.port, "busy control changed settings");
    }
    require(!host->outputSwitchPending() && RealtimeEngineHostTestAccess::accessState(*host) == 0,
        "original control transition did not release its gate");
    require(host->setMAmidiSettings(changed), "control retry failed after mutex release");
}

void testDestructionStillDrainsAdmittedAudio() {
    using namespace mgstc::engine;
    auto host = std::make_unique<RealtimeEngineHost>();
    HeldHostAccess audio(*host, HeldHostAccess::Kind::Audio);
    std::atomic<bool> started{false}, finished{false};
    std::thread destroy([owned = std::move(host), &started, &finished]() mutable {
        started.store(true, std::memory_order_release);
        owned.reset();
        finished.store(true, std::memory_order_release);
    });
    while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(650));
    const bool waited = !finished.load(std::memory_order_acquire);
    audio.release();
    destroy.join();
    require(waited, "destruction incorrectly applied the interactive timeout");
    require(finished.load(std::memory_order_acquire), "destruction did not finish after audio returned");
}

void testScopeRequestsRemainNonblockingAndRejectPreviousCaptureLifetime() {
    using namespace mgstc::engine;
    auto host = std::make_unique<RealtimeEngineHost>();
    auto reference = std::make_unique<RealtimeEngineHost>();
    CompositePlaybackPlan plan, reference_plan;
    loadDefaultProgram(*host, plan);
    loadDefaultProgram(*reference, reference_plan);
    reference->setOpllScopeEnabled(false);
    require(host->realtimeNoteOn(plan.physicalTrack(plan.audible_layers.front(), 0), 60), "scope note failed");
    require(reference->realtimeNoteOn(reference_plan.physicalTrack(reference_plan.audible_layers.front(), 0), 60),
        "reference note failed");
    host->setSpectrogramCaptureEnabled(true);
    host->setOpllScopeEnabled(false);
    host->setOpllScopeEnabled(true);
    std::array<float, 800> pcm{}, reference_pcm{};
    bool heard_note = false;
    const auto render_pair = [&] {
        require(host->renderAudio(pcm).ok() && reference->renderAudio(reference_pcm).ok(), "scope test render failed");
        require(pcm == reference_pcm, "scope request changed audible PCM");
        heard_note = heard_note || std::any_of(reference_pcm.begin(), reference_pcm.end(),
            [](float sample) { return std::abs(sample) > 0.0001F; });
    };
    render_pair(); // 400 samples from the new capture lifetime.
    auto frame = std::make_unique<OpllScopeFrame>();
    require(!host->pollOpllScope(*frame), "partial scope window was published");
    {
        HeldHostAccess audio(*host, HeldHostAccess::Kind::Audio);
        const auto start = std::chrono::steady_clock::now();
        host->setOpllScopeEnabled(false);
        host->setOpllScopeEnabled(true);
        require(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100),
            "scope request waited for the admitted audio callback");
        require(host->opllScopeEnabled(), "scope request was lost while audio was admitted");
        require(RealtimeEngineHostTestAccess::accessState(*host) == 1, "scope request modified the audio gate");
    }
    render_pair();
    require(!host->pollOpllScope(*frame) && !host->pollSpectrogramScope(*frame),
        "close/reopen combined samples from two capture lifetimes");
    render_pair();
    require(host->pollOpllScope(*frame), "new scope lifetime never published a frame");
    auto previous = std::make_unique<OpllScopeFrame>(*frame);
    require(host->pollSpectrogramScope(*frame), "spectrogram capture lost its scope source");
    require(frame->capture_generation == previous->capture_generation, "scope consumers received inconsistent lifetimes");
    host->setOpllScopeEnabled(false);
    host->setOpllScopeEnabled(true);
    // Simulate an older callback completing its bounded publication after the
    // UI's close/reopen. Every consumer must discard that older generation.
    require(RealtimeEngineHostTestAccess::publishScopeFrame(*host, *previous), "inject late scope frame");
    require(!host->pollOpllScope(*frame), "scope poll accepted a late old frame");
    require(RealtimeEngineHostTestAccess::publishScopeFrame(*host, *previous), "inject late latest frame");
    require(!host->pollLatestOpllScope(*frame), "latest scope poll accepted a late old frame");
    require(RealtimeEngineHostTestAccess::publishScopeFrame(*host, *previous, true), "inject late spectrogram frame");
    require(!host->pollSpectrogramScope(*frame), "spectrogram poll accepted a late old frame");
    render_pair();
    render_pair();
    require(host->pollOpllScope(*frame) && frame->capture_generation != previous->capture_generation,
        "scope capture did not resume with the new lifetime");
    require(frame->sample_end == previous->sample_end + OpllScopeFrame::kSampleCount,
        "scope lifecycle changed the engine sample clock");
    require(host->pollSpectrogramScope(*frame), "new generation permanently suppressed spectrogram capture");
    require(heard_note, "scope PCM equivalence compared only silent buffers");
}

}  // namespace

int main() {
    try {
        testProgramCommandWaitsForMatchingPublication();
        testRateReleaseHostLifetime();
        testSequenceFaultRejectsNotesWithoutDisturbingOtherTracks();
        testRealtimeNoteOnRendersWithoutSpscNoteCommands();
        testRealtimeNoteOnDoesNotAffectPriorSamples();
        testTwoHostsDoNotShareNoteState();
        testCallerDrainDefersDuringOutputTransition();
        testControlTimeoutPreservesAdmittedAudioAndState();
        testControlMutexTimeoutDoesNotReopenAnotherTransition();
        testDestructionStillDrainsAdmittedAudio();
        testScopeRequestsRemainNonblockingAndRejectPreviousCaptureLifetime();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
