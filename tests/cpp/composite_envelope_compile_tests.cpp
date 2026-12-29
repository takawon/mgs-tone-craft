// SPDX-License-Identifier: AGPL-3.0-only

#include "mgstc/engine/composite_envelope_compile.hpp"
#include "mgstc/engine/composite_modulation.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/engine_command.hpp"
#include "mgstc/engine/engine_core.hpp"
#include "mgstc/engine/realtime_engine_host.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/tone_import.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using mgstc::engine::compileCompositeEnvelopeLane;
using mgstc::engine::compileCompositeEnvelopes;
using mgstc::engine::CompositeEnvelopeLane;

namespace {

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

using namespace mgstc::engine;

CompositeLayer readSequence(const std::string& commands) {
    const auto parsed = parseMgsComposite(
        "@e01 = { 1,0," + commands + " }\n1 v15 @e1\n");
    require(parsed.valid() && !parsed.timbre.layers.empty(), "sequence import failed");
    return parsed.timbre.layers.front();
}

void requireNoEmptyLoop(const std::vector<std::uint8_t>& bytecode);

struct TickTrace {
    std::vector<int> levels;
    std::vector<std::vector<int>> events;
    bool operator==(const TickTrace&) const = default;
};

TickTrace traceSequence(const CompositeLayer& layer, int ticks) {
    const auto formatted = formatMgsCompositeEnvelope(layer, 1);
    const auto audition = compileCompositeEnvelopes(layer, {});
    require(formatted.valid() && !formatted.bytecode.empty()
        && formatted.bytecode == audition.volume
        && formatted.playback_counts == audition.playback_counts,
        "export and audition disagree");
    SequenceEnvelopeRuntime runtime(audition.volume);
    runtime.resetForKeyOn();
    EventBuffer buffer(32);
    TickTrace trace;
    std::printf("%s :", formatted.body.c_str());
    for (int i = 0; i < ticks; ++i) {
        buffer.clear();
        require(runtime.processTick(buffer) == SequenceError::None, "sequence tick failed");
        trace.levels.push_back(runtime.volume());
        trace.events.emplace_back();
        std::printf(" %d[", runtime.volume());
        for (std::size_t j = 0; j < buffer.size(); ++j) {
            const auto& e = buffer.events()[j];
            if (e.kind == MeaningEventKind::Volume || e.kind == MeaningEventKind::FrequencyDelta) {
                // Reserve 100 + delta for the small pitch changes in these fixtures.
                const int value = e.arg0 + (e.kind == MeaningEventKind::Volume ? 0 : 100);
                trace.events.back().push_back(value);
                std::printf("%d,", value);
            }
        }
        std::printf("]");
    }
    std::puts("");
    return trace;
}

TickTrace verifyRoundTrip(const std::string& body, int ticks) {
    std::printf("%s -> ", body.c_str());
    const auto layer = readSequence(body);
    const auto original = traceSequence(layer, ticks);
    const auto parsed = parseMgsComposite(
        formatMgsCompositeEnvelope(layer, 1).definition + "\n1 v15 @e1\n");
    require(parsed.valid() && parsed.timbre.layers.size() == 1, "export reimport failed");
    require(traceSequence(parsed.timbre.layers.front(), ticks) == original,
        "round trip changed tick events");
    return original;
}

void checkRamp(const TickTrace& trace, int start, int length, int from, int to, int next) {
    int value = from;
    int remainder = 0;
    for (int i = 0; i < length; ++i) {
        require(trace.levels.at(start + i) == value, "wrong intermediate ramp level");
        remainder += std::abs(to - from);
        value += (to >= from ? 1 : -1) * (remainder / length);
        remainder %= length;
    }
    require(value == to && trace.events.at(start + length) == std::vector<int>{to, next},
        "wrong ramp endpoint event order");
}

void testRampEndpoints() {
    struct Example {
        const char* body;
        int start, length, from, to;
    };
    for (const Example& example : std::array{
        Example{"f=32.0:8", 0, 32, 0, 15},
        Example{"0.f=32.0:8", 1, 32, 0, 15},
        Example{"8:8.f=24.0:8", 8, 24, 8, 15},
        Example{"0.f=16.8=16.0:8", 17, 16, 15, 8},
        Example{"f:8.8=16.0:8", 8, 16, 15, 8}}) {
        const auto [body, start, length, from, to] = example;
        const int end = start + length;
        const auto trace = verifyRoundTrip(body, end + 9);
        if (start == 17) {
            checkRamp(trace, 1, 16, 0, 15, 15);
        } else {
            for (int i = 0; i < start; ++i)
                require(trace.levels[i] == from, "lost pre-ramp hold");
        }
        checkRamp(trace, start, length, from, to, 0);
        for (int i = end; i <= end + 8; ++i)
            require(trace.levels[i] == 0, "lost post-ramp hold");
    }
    const auto boundary = verifyRoundTrip("f:2.0=4.8:2.0", 10);
    checkRamp(boundary, 2, 4, 15, 0, 8);
    require(boundary.levels[7] == 8 && boundary.events[8] == std::vector<int>{0},
        "boundary hold changed");
    checkRamp(verifyRoundTrip("0.f=32.f:8", 42), 1, 32, 0, 15, 15);
    checkRamp(verifyRoundTrip("0.f=32", 35), 1, 32, 0, 15, 15);
    const auto chained = verifyRoundTrip("0.8=4.3:2.f=4.0:8", 16);
    checkRamp(chained, 1, 4, 0, 8, 3);
    checkRamp(chained, 7, 4, 3, 15, 0);
}

void testLoopRampEndpoints() {
    for (const std::string body : {"f:8.[.8=16.]", "f:8.[.f:4.8=12.]"}) {
        const auto control = verifyRoundTrip(body, 58);
        const auto actual = verifyRoundTrip(body + ".0", 58);
        require(actual == control, "post-loop volume leaked into loop");
        auto layer = readSequence(body + ".0");
        layer.volume_envelope.events.back().after_loop_start = true;
        require(traceSequence(layer, 58) == control, "loop end included inner hold");
        const bool restart = body.find("f:4") != std::string::npos;
        for (int pass = 0; pass < 3; ++pass) {
            checkRamp(actual, 8 + 16 * pass + (restart ? 4 : 0), restart ? 12 : 16,
                restart || pass == 0 ? 15 : 8, 8, restart ? 15 : 8);
        }
    }
    auto precise = readSequence("f:8.[.8=16.].0");
    precise.volume_envelope.events[1].precise = true;
    precise.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 23, .after_loop_start = true}};
    const auto repeated = traceSequence(precise, 58);
    precise.volume_envelope.events.pop_back();
    require(repeated == traceSequence(precise, 58), "unreachable letter changed precise loop");
    for (int tick : {23, 39, 55}) {
        require(repeated.events[tick] == std::vector<int>{101, 9}
            && repeated.levels[tick + 1] == 15, "precise loop period changed");
    }

    auto reset = readSequence("0.8=4.[.f=4.0.]");
    auto& points = reset.volume_envelope.events;
    points.insert(points.begin() + 2, EnvelopeEvent{
        .kind = EnvelopeEventKind::Volume, .value = 8, .count = 5, .after_loop_start = true});
    const auto passes = traceSequence(reset, 18);
    require(passes.events[5] == std::vector<int>{8, 8}
        && passes.events[11] == std::vector<int>{8}, "loop lost matching reset");
    checkRamp(passes, 6, 4, 8, 15, 0);
    checkRamp(passes, 12, 4, 8, 15, 0);

    const auto single = readSequence("[.f.]");
    requireNoEmptyLoop(formatMgsCompositeEnvelope(single, 1).bytecode);
    require(traceSequence(single, 3).levels == std::vector<int>{15, 15, 15},
        "one-step loop lost wait");
    auto loop = readSequence("0.8=4.[.3:2.5.]");
    loop.volume_envelope.events[2].after_loop_start = true;
    loop.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 5},
        {.kind = EnvelopeEventKind::Pitch, .value = 2, .count = 5, .after_loop_start = true}};
    const auto trace = traceSequence(loop, 12);
    require(trace.events[5] == std::vector<int>{8, 101, 102, 3}
        && trace.events[8] == std::vector<int>{102, 3}
        && trace.events[11] == trace.events[8], "loop anchor order or period changed");
}

void testEditedRampEndpoints() {
    auto layer = readSequence("0.8=4.3");
    layer.volume = 0;
    auto& events = layer.volume_envelope.events;
    auto& target = events[1];
    target.secondary = 1;
    target.count = events[2].count = layer.envelope_timeline.length_counts = 4;
    target.precise = true;
    checkRamp(traceSequence(layer, 7), 0, 4, 0, 8, 3);
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 2}};
    const auto expanded = traceSequence(layer, 7);
    require(expanded.levels == std::vector<int>{0, 2, 4, 6, 8, 3, 3}
        && expanded.events[2] == std::vector<int>{101, 4}
        && formatMgsCompositeEnvelope(layer, 1).playback_counts
            == std::vector<std::uint32_t>{0, 1, 2, 3, 4},
        "precise ramp expansion changed target wait or display counts");
    target.secondary = 0;
    const auto edited = traceSequence(layer, 8);
    require(edited.levels == std::vector<int>{0, 0, 2, 4, 6, 8, 3, 3}
        && edited.events[2] == std::vector<int>{101, 2},
        "authored origin displaced an intermediate ramp sample");
    target.secondary = 1;
    target.precise = false;
    const auto split = traceSequence(layer, 6);
    require(split.events[2] == std::vector<int>{4, 101, 4}, "split order changed");
    checkRamp(split, 2, 2, 4, 8, 3);
    layer.pitch_envelope.events.front().count = 3;
    require(traceSequence(layer, 5).events[3] == std::vector<int>{6, 101, 8},
        "single-count final segment changed");
    layer.pitch_envelope.events.clear();
    target.count = events[2].count = layer.envelope_timeline.length_counts = 1;
    for (int secondary : {1, 0}) {
        target.secondary = secondary;
        const auto formatted = formatMgsCompositeEnvelope(layer, 1);
        require(formatted.body.find('=') == std::string::npos
            && formatted.playback_counts == std::vector<std::uint32_t>{0, 1}
            && traceSequence(layer, 3).levels == (secondary
                ? std::vector<int>{8, 3, 3} : std::vector<int>{0, 8, 3}),
            "one-count ramp timing changed");
    }
    target.count = events[2].count = layer.envelope_timeline.length_counts = 4;
    checkRamp(traceSequence(layer, 7), 1, 4, 0, 8, 3);
    // Editing a junction between consecutive imported ramps introduces
    // an actual one-tick letter before the second ramp starts.
    auto junction = readSequence("0.8=4.f=4.0");
    auto& points = junction.volume_envelope.events;
    points.insert(points.begin() + 2, EnvelopeEvent{EnvelopeEventKind::Volume, 3, 0, 5});
    const auto joined = traceSequence(junction, 12);
    checkRamp(joined, 1, 4, 0, 8, 3);
    checkRamp(joined, 6, 4, 3, 15, 0);
    points[2].value = 8;
    const auto equal = traceSequence(junction, 12);
    points.erase(points.begin() + 2);
    require(equal == traceSequence(junction, 12), "redundant point delayed next ramp");

    events[2].value = 8;
    checkRamp(traceSequence(layer, 7), 1, 4, 0, 8, 8);
    events[2].value = 3;
    const auto automatic = target;
    const auto normal = events[2];
    const auto compareLast = [&](std::vector<EnvelopeEvent> group) {
        events.resize(1);
        events.insert(events.end(), group.begin(), group.end());
        const auto actual = traceSequence(layer, 8);
        events.resize(1);
        events.push_back(group.back());
        require(actual == traceSequence(layer, 8), "ambiguous volume group changed");
    };
    auto other = automatic;
    other.value = 6;
    compareLast({normal, automatic});
    compareLast({normal, EnvelopeEvent{EnvelopeEventKind::Volume, 5, 0, 4}});
    compareLast({automatic, other});
    compareLast({automatic, normal, other});
    compareLast({normal, automatic, normal});
}

void testRampBudgetAndModulation() {
    for (const int prefix : {248, 249}) {
        std::string body;
        for (int i = 0; i < prefix; ++i) body += i % 2 ? "2." : "1.";
        auto layer = readSequence(body + "8=4.3");
        const auto end = static_cast<std::uint32_t>(prefix + 4);
        layer.pitch_envelope.events = {
            {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = end}};
        const auto original = layer.volume_envelope.events;
        const auto formatted = formatMgsCompositeEnvelope(layer, 1);
        require(formatted.valid() && layer.volume_envelope.events == original
            && layer.envelope_timeline.length_counts == end + 1,
            "budget changed author data");
        const auto trace = traceSequence(layer, end + 2);
        if (prefix == 248) {
            require(!formatted.output_cutoff_count && formatted.compiled_bytes == 253
                && trace.events[end] == std::vector<int>{8, 101, 3},
                "complete endpoint group did not fit");
        } else {
            require(formatted.output_cutoff_count == 249U && formatted.compiled_bytes == 249
                && formatted.playback_counts.size() == 249 && formatted.playback_counts.back() == 248
                && trace.levels[end] == 1 && trace.events[end] == std::vector<int>{1},
                "cut split ramp and endpoint group");
        }
    }
    auto layer = readSequence("8:8.f=24.0:8");
    layer.volume_modulation = {.enabled = true, .mode = ModulationMode::Oscillate,
        .delay = 1, .depth = 1, .speed = 2, .roughness = 1};
    const auto base = sampleCompositeVolumeLane(layer, 40);
    const auto trace = traceSequence(layer, 40);
    for (std::uint32_t i = 0; i < 40; ++i) {
        const int level = i < 8 ? 8 : i < 32 ? 8 + (i - 8) * 7 / 24 : 0;
        require(base[i] == level && trace.levels[i] == modulationEffectiveValueAtCount(
            layer.volume_modulation, i, level, 0, 15), "modulation lost ramp base");
    }
}

void requireNoEmptyLoop(const std::vector<std::uint8_t>& bytecode) {
    for (std::size_t i = 0; i + 1 < bytecode.size(); ++i) {
        require(
            !(bytecode[i] == 0x40 && bytecode[i + 1] == 0x60),
            "compiled a zero-wait [] loop");
    }
}

void testLoopEndPitchBeforeCloseBracket() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {
        .length_counts = 4,
        .loop_start_count = 2,
        .loop_end_count = 3,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 15, 0, 1},
        {EnvelopeEventKind::Volume, 15, 0, 2},
    };
    layer.pitch_envelope.events = {
        {
            .kind = EnvelopeEventKind::Pitch,
            .value = -1,
            .count = 2,
            .after_loop_start = true,
        },
        {
            .kind = EnvelopeEventKind::Pitch,
            .value = 1,
            .count = 3,
            .after_loop_start = true,
        },
    };
    const TimbreNumberResolution numbers{};
    const auto bytecode = compileCompositeEnvelopeLane(
        layer, CompositeEnvelopeLane::Volume, numbers);
    require(!bytecode.empty(), "empty looptest-style bytecode");
    bool saw_minus_one = false;
    bool saw_plus_one_before_loop_end = false;
    for (std::size_t i = 0; i + 1 < bytecode.size(); ++i) {
        if (bytecode[i] == 0x12 && bytecode[i + 1] == 0xFF) {
            saw_minus_one = true;
        }
        if (bytecode[i] == 0x12
            && bytecode[i + 1] == 0x01
            && i + 2 < bytecode.size()
            && bytecode[i + 2] == 0x60) {
            saw_plus_one_before_loop_end = true;
        }
    }
    require(saw_minus_one, "missing loop pitch -1");
    require(
        saw_plus_one_before_loop_end,
        "missing loop_end pitch +1 before 0x60");

    SequenceEnvelopeRuntime runtime(bytecode);
    runtime.resetForKeyOn(15);
    EventBuffer buffer(16);
    std::int32_t pitch_sum = 0;
    std::optional<std::int32_t> pitch_after_warmup;
    constexpr int warmup_ticks = 12;
    constexpr int total_ticks = 40;
    for (int tick = 0; tick < total_ticks; ++tick) {
        buffer.clear();
        require(
            runtime.processTick(buffer) == SequenceError::None,
            "looptest loop pitch budget fault");
        for (std::size_t index = 0; index < buffer.size(); ++index) {
            if (buffer.events()[index].kind
                == MeaningEventKind::FrequencyDelta) {
                pitch_sum += buffer.events()[index].arg0;
            }
        }
        if (tick + 1 == warmup_ticks) {
            pitch_after_warmup = pitch_sum;
        }
    }
    require(pitch_after_warmup.has_value(), "warmup pitch sample missing");
    require(
        pitch_sum == *pitch_after_warmup,
        "looptest loop pitch should not drift after warmup");
}

void testOneStepVolumeLoopCompilesWithWait() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {
        .length_counts = 1,
        .loop_start_count = 0,
        .loop_end_count = 1,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 15, 0, 1},
    };
    const TimbreNumberResolution numbers{};
    const auto bytecode = compileCompositeEnvelopeLane(
        layer, CompositeEnvelopeLane::Volume, numbers);
    require(!bytecode.empty(), "empty bytecode");
    requireNoEmptyLoop(bytecode);
    SequenceEnvelopeRuntime runtime(bytecode);
    runtime.resetForKeyOn();
    EventBuffer buffer(16);
    for (int tick = 0; tick < 16; ++tick) {
        buffer.clear();
        require(
            runtime.processTick(buffer) == SequenceError::None,
            "1-step [f] loop hit the instruction budget");
        require(runtime.volume() == 15, "1-step [f] lost volume 15");
    }
}

}  // namespace

void testImportedSccBaseBelowFifteenAssignsAndRenders() {
    using namespace mgstc::engine;
    CompositeTimbre timbre;
    timbre.format_version = CompositeTimbre::kFormatVersion;
    CompositeLayer layer;
    layer.source = TimbreSource::Scc;
    layer.enabled = true;
    layer.volume = 15;
    SavedTimbreReference base;
    base.library_id = 0x4D47535400020001ULL;
    base.source = TimbreSource::Scc;
    base.number_mode = TimbreNumberMode::Manual;
    base.manual_number = static_cast<std::uint8_t>(5);
    for (auto& sample : base.scc_waveform) {
        sample = 0x40;
    }
    layer.base_timbre = base;
    EnvelopeEvent event{};
    event.kind = EnvelopeEventKind::Timbre;
    event.value = 16;
    event.timbre_pick = TimbrePick::Library;
    event.target_library_id = 0x4D47535400020002ULL;
    layer.timbre_automation.push_back(event);
    SavedTimbreReference wave16 = base;
    wave16.library_id = 0x4D47535400020002ULL;
    wave16.manual_number = 16;
    timbre.layers.push_back(layer);
    timbre.embedded_timbres = {*layer.base_timbre, wave16};

    const auto numbers = resolveTimbreNumbers(timbre);
    require(numbers.valid(), "explicit native SCC numbers must resolve without warnings");
    const auto assigned_base =
        assignedNumberForLibraryId(numbers, base.library_id);
    require(
        assigned_base.has_value(),
        "imported SCC @s5 base was not assigned a mapper slot");
    require(
        *assigned_base == 5,
        "imported SCC @s5 base must preserve its explicit native slot");
    require(
        layerBasePatchNumber(layer, &numbers) == assigned_base,
        "key-on patch must use the resolved explicit @s5 slot");
    require(assignedNumberForLibraryId(numbers, wave16.library_id) == 16,
            "event-only SCC @s16 must preserve its declared slot");
    auto automatic = timbre;
    automatic.layers[0].base_timbre->number_mode = TimbreNumberMode::Automatic;
    const auto automatic_numbers = resolveTimbreNumbers(automatic);
    require(automatic_numbers.valid()
                && assignedNumberForLibraryId(automatic_numbers, base.library_id) == 15,
            "automatic SCC allocation still begins at 15");

    const auto envelopes = compileCompositeEnvelopes(layer, numbers);
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    require(edit.valid(), "beginProgramEdit failed for @s5 base");
    const bool configured =
        edit.engine->session().mapper().defineSccPatch(
            *assigned_base, base.scc_waveform)
            == MapError::None
        && edit.engine->session().setCompositeSequenceEnvelopes(
            3,
            envelopes.volume,
            envelopes.pitch,
            envelopes.timbre)
        && edit.engine->session().setTrackPatch(
            3, layerBasePatchNumber(layer, &numbers))
        && edit.engine->session().setTrackVolume(3, 15);
    require(configured, "configure failed for @s5 base");
    require(host.submitProgram(edit), "submitProgram failed for @s5 base");
    std::array<float, 256> drain{};
    host.drainPendingCommands(drain);
    require(
        host.submit(EngineCommand::noteOn(3, 60)),
        "noteOn failed for @s5 base");
    host.drainPendingCommands(drain);
    std::array<float, 800> pcm{};
    for (int frame = 0; frame < 60; ++frame) {
        const auto render_result = host.render(pcm);
        require(
            render_result.ok(),
            "render PatchNotFound after imported @s5 base");
    }
}

void testTrackMappingMatchesLegacyLayout() {
    using namespace mgstc::engine;
    auto timbre = defaultCompositeTimbre();
    const auto plan = buildCompositePlaybackPlan(timbre);
    require(plan.voice_capacity == 3, "PSG+SCC+OPLL capacity should be 3");
    require(plan.audible_counts[0] == 1, "one audible PSG layer");
    require(plan.audible_counts[1] == 1, "one audible SCC layer");
    require(plan.audible_counts[2] == 1, "one audible OPLL layer");
    require(plan.audible_layers.size() == 3, "three audible layers");
    require(
        plan.physicalTrack(plan.audible_layers[0], 0) == 0,
        "PSG voice0 -> track 0");
    require(
        plan.physicalTrack(plan.audible_layers[1], 0) == 3,
        "SCC voice0 -> track 3");
    require(
        plan.physicalTrack(plan.audible_layers[2], 0) == 8,
        "OPLL voice0 -> track 8");
    require(
        plan.physicalTrack(plan.audible_layers[0], 1) == 1,
        "PSG voice1 -> track 1");
    require(
        plan.physicalTrack(plan.audible_layers[1], 2) == 5,
        "SCC voice2 -> track 5");
    require(
        plan.physicalTrack(plan.audible_layers[2], 2) == 10,
        "OPLL voice2 -> track 10");
    require(
        authoringTrackForLayer(timbre.layers[0]) == 0,
        "PSG authoring track");
    require(
        authoringTrackForLayer(timbre.layers[1]) == 3,
        "SCC authoring track");
    require(
        authoringTrackForLayer(timbre.layers[2]) == 8,
        "OPLL authoring track");

    CompositeTimbre two_scc;
    two_scc.layers = {
        defaultCompositeTimbre().layers[1],
        defaultCompositeTimbre().layers[1],
    };
    two_scc.layers[0].channel = 0;
    two_scc.layers[1].channel = 1;
    const auto scc_plan = buildCompositePlaybackPlan(two_scc);
    require(scc_plan.voice_capacity == 2, "two SCC layers -> capacity 2");
    require(
        scc_plan.physicalTrack(scc_plan.audible_layers[0], 0) == 3,
        "SCC layer0 voice0 -> 3");
    require(
        scc_plan.physicalTrack(scc_plan.audible_layers[1], 0) == 4,
        "SCC layer1 voice0 -> 4");
    require(
        scc_plan.physicalTrack(scc_plan.audible_layers[0], 1) == 5,
        "SCC layer0 voice1 -> 5");
    require(
        scc_plan.physicalTrack(scc_plan.audible_layers[1], 1) == 6,
        "SCC layer1 voice1 -> 6");
    require(
        physicalTrackForVoice(two_scc, 1, 1, scc_plan.audible_counts) == 6,
        "legacy physicalTrackForVoice mismatch");
}

void testVoiceCapacityMatchesLegacyFormula() {
    using namespace mgstc::engine;
    require(compositeVoiceCapacity({0, 0, 0}) == 1, "empty capacity");
    require(compositeVoiceCapacity({1, 0, 0}) == 3, "one PSG -> 3");
    require(compositeVoiceCapacity({0, 1, 0}) == 5, "one SCC -> 5");
    require(compositeVoiceCapacity({0, 0, 1}) == 9, "one OPLL -> 9");
    require(compositeVoiceCapacity({1, 1, 1}) == 3, "one of each -> 3");
    require(compositeVoiceCapacity({2, 0, 0}) == 1, "two PSG -> 1");
    require(compositeVoiceCapacity({3, 0, 0}) == 1, "three PSG -> 1");
    require(compositeVoiceCapacity({0, 2, 0}) == 2, "two SCC -> 2");
    require(compositeVoiceCapacity({0, 3, 0}) == 1, "three SCC -> 1");
    require(compositeVoiceCapacity({1, 0, 5}) == 1, "PSG+5 OPLL -> 1");

    auto timbre = defaultCompositeTimbre();
    timbre.layers[0].muted = true;
    const auto counts = audibleLayerCounts(timbre);
    require(counts[0] == 0, "muted PSG is not audible");
    require(compositeVoiceCapacity(counts) == 5, "muted PSG leaves SCC cap 5");
}

void testRateEnvelopeDefinitionFromCopiesRuntimeFields() {
    using namespace mgstc::engine;
    RateEnvelope rate{};
    rate.tone_mode = 2;
    rate.noise = 7;
    rate.attack_level = 10;
    rate.attack_rate = 20;
    rate.decay_rate = 30;
    rate.sustain_level = 40;
    rate.sustain_rate = 50;
    rate.release_rate = 60;
    const auto definition = rateEnvelopeDefinitionFrom(rate);
    require(definition.attack_level == 10, "AL");
    require(definition.attack_rate == 20, "AR");
    require(definition.decay_rate == 30, "DR");
    require(definition.sustain_level == 40, "SL");
    require(definition.sustain_rate == 50, "SR");
    require(definition.release_rate == 60, "RR");
}

void testCompileCompositeProgramConfiguresMappedTracks() {
    using namespace mgstc::engine;
    auto timbre = defaultCompositeTimbre();
    timbre.layers[0].volume = 12;
    timbre.layers[0].detune = 3;
    timbre.layers[1].volume = 11;
    timbre.layers[2].volume = 10;
    timbre.layers[2].relative_semitones = 12;
    timbre.layers[2].start_delay_form = StartDelayForm::AbsoluteTicks;
    timbre.layers[2].start_delay_value = 6;

    EngineCore engine;
    CompositePlaybackPlan plan;
    require(
        compileCompositeProgram(
            engine,
            timbre,
            {.polyphonic = false},
            &plan),
        "compileCompositeProgram failed");
    require(plan.voice_capacity == 3, "default capacity");
    require(
        plan.audible_layers[2].start_delay_ms == 62.5,
        "r%6 should be 62.5ms at tempo 120");
    require(
        plan.audible_layers[2].relative_semitones == 12,
        "relative semitone dropped");

    require(engine.session().queueNoteOn(0, 60), "PSG noteOn");
    require(engine.session().queueNoteOn(3, 60), "SCC noteOn");
    require(engine.session().queueNoteOn(8, 72), "OPLL noteOn");
    const auto tick = engine.session().processTick();
    require(tick.ok(), "first tick after compile");
    require(!engine.session().writes().empty(), "compiled program wrote nothing");

    std::array<float, 800> pcm{};
    double peak = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        const auto render_result = engine.render(pcm);
        require(render_result.ok(), "render after compileCompositeProgram");
        for (const auto sample : pcm) {
            peak = std::max(peak, static_cast<double>(std::fabs(sample)));
        }
    }
    require(peak > 0.001, "compiled default composite rendered silence");
}

void testCompileCompositeProgramRateEnvelopeRenders() {
    using namespace mgstc::engine;
    CompositeTimbre timbre;
    CompositeLayer layer;
    layer.source = TimbreSource::Psg;
    layer.enabled = true;
    layer.volume = 15;
    layer.volume_envelope.kind = EnvelopeKind::Rate;
    seedDefaultRateEnvelope(layer.volume_envelope.rate, TimbreSource::Psg);
    timbre.layers.push_back(layer);

    EngineCore engine;
    CompositePlaybackPlan plan;
    require(
        compileCompositeProgram(engine, timbre, {}, &plan),
        "rate program compile failed");
    require(plan.voice_capacity == 3, "single PSG rate capacity");
    require(plan.physicalTrack(0, 0) == 0, "rate PSG track 0");
    require(engine.session().queueNoteOn(0, 60), "rate noteOn");
    require(engine.session().processTick().ok(), "rate first tick");

    std::array<float, 800> pcm{};
    double peak = 0.0;
    for (int frame = 0; frame < 60; ++frame) {
        const auto render_result = engine.render(pcm);
        require(render_result.ok(), "rate render fault");
        for (const auto sample : pcm) {
            peak = std::max(peak, static_cast<double>(std::fabs(sample)));
        }
    }
    require(peak > 0.001, "compiled rate envelope rendered silence");
}

int main() {
    try {
        testRampEndpoints();
        testLoopRampEndpoints();
        testEditedRampEndpoints();
        testRampBudgetAndModulation();
        testLoopEndPitchBeforeCloseBracket();
        testOneStepVolumeLoopCompilesWithWait();
        testImportedSccBaseBelowFifteenAssignsAndRenders();
        testTrackMappingMatchesLegacyLayout();
        testVoiceCapacityMatchesLegacyFormula();
        testRateEnvelopeDefinitionFromCopiesRuntimeFields();
        testCompileCompositeProgramConfiguresMappedTracks();
        testCompileCompositeProgramRateEnvelopeRenders();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
