// SPDX-License-Identifier: AGPL-3.0-only

#include "mgstc/engine/composite_wav_renderer.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"
#include "mgstc/engine/scc_morph.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace mgstc::engine;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::vector<float> directRender(const CompositeTimbre& source,
                               std::size_t on_frame,
                               std::size_t off_frame,
                               std::size_t frame_count) {
    EngineCore engine;
    CompositePlaybackPlan plan;
    require(compileCompositeProgram(engine, source, {}, &plan), "direct compile");
    engine.session().gateUntilNoteOn();
    std::vector<float> pcm(frame_count * 2);
    for (std::size_t frame = 0; frame < frame_count; ) {
        for (const auto& binding : plan.audible_layers) {
            const auto note = layerMidiNote(source.layers[binding.layer_index], 60);
            require(note.has_value(), "direct layer note");
            if (frame == on_frame) {
                require(engine.session().queueNoteOn(
                            plan.physicalTrack(binding, 0), *note), "direct key-on");
            }
            if (frame == off_frame) {
                require(engine.session().queueKeyOff(
                            plan.physicalTrack(binding, 0)), "direct key-off");
            }
        }
        auto count = std::min<std::size_t>(137, frame_count - frame);
        if (frame < on_frame) {
            count = std::min(count, on_frame - frame);
        }
        if (frame < off_frame) {
            count = std::min(count, off_frame - frame);
        }
        const auto rendered = engine.render(
            std::span<float>(pcm.data() + frame * 2, count * 2));
        require(rendered.ok() && rendered.frames == count, "direct render");
        frame += count;
    }
    return pcm;
}

void testRealEngineTimingAndExactEnd() {
    const auto source = defaultCompositeTimbre();
    const auto authored = source;
    const auto result = renderCompositeWav(
        source, {.key_off_frame = 901, .frame_count = 2'403});
    require(result.ok(), "ordinary composite renders");
    require(result.requested_key_off_frame == 901
                && result.effective_key_off_frame == 1'600,
            "key-off preserves requested position and next tick");
    require(result.mono_pcm.size() == 2'403 && result.stereo_pcm.size() == 4'806,
            "selected end is exact including partial tick");
    require(result.stereo_pcm == directRender(source, 0, 1'600, 2'403),
            "offline PCM equals ordinary runtime across arbitrary chunk sizes");
    require(source == authored, "authoring state remains immutable");
    double peak = 0.0;
    for (std::size_t frame = 0; frame < result.mono_pcm.size(); ++frame) {
        require(result.mono_pcm[frame] == result.stereo_pcm[frame * 2]
                    && result.mono_pcm[frame] == result.stereo_pcm[frame * 2 + 1],
                "mono is stereo average");
        peak = std::max(peak, static_cast<double>(std::abs(result.mono_pcm[frame])));
    }
    require(peak > 0.001, "composite has audible PCM");
}

void testShiftedLayerLifetime() {
    auto source = defaultCompositeTimbre();
    source.layers.resize(1);
    // At tempo120 r%1 is 500 engine samples; queued keys therefore begin
    // at800 and release at ceil((500+901)/800)*800 =1600.
    source.layers[0].start_delay_form = StartDelayForm::AbsoluteTicks;
    source.layers[0].start_delay_value = 1;
    const auto result = renderCompositeWav(
        source, {.key_off_frame = 901, .frame_count = 2'403});
    require(result.ok(), "delayed layer renders");
    require(result.stereo_pcm == directRender(source, 800, 1'600, 2'403),
            "layer delay shifts both keys while retaining runtime tick order");
    require(std::all_of(result.mono_pcm.begin(), result.mono_pcm.begin() + 800,
                       [](float value) { return value == 0.0F; }),
            "gated layer has no writes before delayed key-on");
}

void testMorphUsesOrdinaryCompilerWithoutChangingSource() {
    auto source = defaultCompositeTimbre();
    source.layers.erase(source.layers.begin() + 2);
    source.layers.erase(source.layers.begin());
    auto& layer = source.layers.front();
    seedDefaultLayerTimbre(source, layer);
    require(layer.base_timbre.has_value(), "default SCC has snapshot");
    auto destination = *layer.base_timbre;
    destination.library_id = allocateCompositeOwnedTimbreId(source);
    for (std::size_t index = 0; index < destination.scc_waveform.size(); ++index) {
        destination.scc_waveform[index] = static_cast<std::uint8_t>(
            static_cast<std::int8_t>(static_cast<int>(index) * 7 - 112));
    }
    source.embedded_timbres.push_back(destination);
    layer.envelope_timeline.length_counts = 8;
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Timbre,
         .count = 0,
         .target_library_id = layer.base_timbre->library_id},
        {.kind = EnvelopeEventKind::Timbre,
         .count = 4,
         .target_library_id = destination.library_id,
         .scc_morph = {.enabled = true, .intermediate_count = 2, .curve = 1.0}},
    };
    const auto authored = source;
    const auto rendered = renderCompositeWav(
        source, {.key_off_frame = 5'600, .frame_count = 6'401});
    if (!rendered.ok()) {
        const auto diagnostic = formatMgsComposite(source);
        std::fprintf(stderr, "morph render error=%u\n", static_cast<unsigned>(rendered.error));
        for (const auto& issue : diagnostic.issues) std::fprintf(stderr, "%s\n", issue.c_str());
    }
    require(rendered.ok(), "morph candidate renders");
    require(rendered.stereo_pcm == directRender(source, 0, 5'600, 6'401),
            "offline uses identical finalized morph commands as normal engine");
    require(source == authored, "morph renderer does not materialize authoring source");
    for (const auto allocation : {SccOutputAllocationMode::Contiguous,
                                 SccOutputAllocationMode::LegacyBank}) {
        for (const bool dormant_side : {false, true}) {
            auto candidate = source;
            candidate.layers.front().scc_output_allocation = allocation;
            candidate.layers.front().timbre_automation.front().after_loop_start = dormant_side;
            const auto unchanged = candidate;
            const auto compiled = compileSccMorph(candidate);
            require(compiled.valid, "leading source morph materializes in both allocations");
            const auto& generated = compiled.timbre.layers.front();
            require(generated.base_timbre->library_id
                        == generated.timbre_automation.front().target_library_id,
                    "generated key-on base and its authored leading tone remain identical");
            require(formatMgsComposite(candidate).valid(), "leading source morph exports");
            require(candidate == unchanged, "leading base alignment preserves every authored field");

            candidate.layers.front().timbre_automation.push_back(
                candidate.layers.front().timbre_automation.front());
            require(!formatMgsComposite(candidate).valid(), "manual same-zone duplicates remain invalid");
        }
    }
}

void testCompletedOpllBaseMatchesExplicitPiano() {
    auto source = defaultCompositeTimbre();
    source.layers.erase(source.layers.begin(), source.layers.begin() + 2);
    auto& layer = source.layers.front();
    layer.base_timbre.reset();
    layer.base_opll_rom.reset();
    layer.volume = 15;
    // An authored change at count 4 must not become the key-on tone.
    layer.envelope_timeline.length_counts = 8;
    layer.timbre_automation = {{
        .kind = EnvelopeEventKind::Timbre,
        .value = 5,
        .count = 4,
        .timbre_pick = TimbrePick::OpllRom,
    }};
    auto explicit_piano = source;
    explicit_piano.layers.front().base_opll_rom = 2;
    require(completeMissingOpllBase(source), "missing OPLL base completed");
    require(source == explicit_piano, "completion changes only the base to @2");
    require(!completeMissingOpllBase(source), "already completed base is unchanged");

    const auto exported = formatMgsComposite(source);
    require(exported.valid(), "completed OPLL tone exports");
    require(exported.source.find("@2") != std::string::npos, "MGSC includes @2");
    require(exported.source.find("@v") == std::string::npos, "ROM base emits no @v");
    const CompositeWavRenderOptions options{
        .key_off_frame = 6'400, .frame_count = 7'201};
    const auto actual = renderCompositeWav(source, options);
    const auto expected = renderCompositeWav(explicit_piano, options);
    require(actual.ok() && expected.ok(), "Piano programs render");
    require(actual.stereo_pcm == expected.stereo_pcm, "completed base and events match explicit Piano");
    require(std::any_of(actual.mono_pcm.begin(), actual.mono_pcm.begin() + 3'200,
                        [](float value) { return std::abs(value) > 0.001F; }),
            "Piano is audible before the authored tone change");
}

void testCompletedOpllBaseAndOriginalShareChip() {
    auto source = defaultCompositeTimbre();
    source.layers.erase(source.layers.begin(), source.layers.begin() + 2);
    auto& missing = source.layers.front();
    missing.base_timbre.reset();
    missing.base_opll_rom.reset();
    auto original = missing;
    original.name = "Original";
    original.channel = 1;
    original.envelope_number = 3;
    SavedTimbreReference snapshot;
    snapshot.library_id = allocateCompositeOwnedTimbreId(source);
    snapshot.source = TimbreSource::Opll;
    snapshot.opll_registers = {0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
    snapshot.number_mode = TimbreNumberMode::Manual;
    snapshot.manual_number = 15;
    original.base_timbre = snapshot;
    source.layers.push_back(original);
    const auto numbers_before = resolveTimbreNumbers(source);
    require(numbers_before.valid(), "original manual assignment valid");
    require(completeMissingOpllBase(source), "mixed missing base completed");
    require(source.layers[1] == original, "specified original retained");
    const auto numbers = resolveTimbreNumbers(source);
    require(numbers.valid() && numbers.assignments == numbers_before.assignments,
            "Piano consumes no original-number assignment");

    EngineCore engine;
    CompositePlaybackPlan plan;
    require(compileCompositeProgram(engine, source, {}, &plan), "mixed OPLL compile");
    engine.session().gateUntilNoteOn();
    require(plan.audible_layers.size() == 2, "both OPLL layers audible");
    const auto piano_track = plan.physicalTrack(0, 0);
    const auto original_track = plan.physicalTrack(1, 0);
    require(engine.session().queueNoteOn(piano_track, 60), "Piano key-on");
    require(engine.session().queueNoteOn(original_track, 67), "original key-on");
    require(engine.session().processTick().ok(), "mixed OPLL tick succeeds");
    bool piano_selected = false;
    bool original_selected = false;
    bool original_register_written = false;
    for (const auto& write : engine.session().writes()) {
        if (write.chip != ChipId::Opll) continue;
        if (write.track == piano_track && write.address == 0x30 + piano_track - 8
            && (write.value >> 4) == 3) piano_selected = true;
        if (write.track == original_track && write.address == 0x30 + original_track - 8
            && (write.value >> 4) == 0) original_selected = true;
        if (write.reason == WriteReason::Patch && write.address < 8) {
            require(write.track == original_track, "Piano writes no original shared registers");
            original_register_written = true;
        }
    }
    require(piano_selected && original_selected && original_register_written,
            "Piano and original select their own instruments");
    auto automatic = source;
    automatic.layers[1].base_timbre->number_mode = TimbreNumberMode::Automatic;
    automatic.layers[1].base_timbre->manual_number.reset();
    const auto before_auto = resolveTimbreNumbers(automatic);
    require(!completeMissingOpllBase(automatic), "specified automatic original is retained");
    require(resolveTimbreNumbers(automatic).assignments == before_auto.assignments,
            "automatic original numbering is retained");
    auto rom = source.layers.front();
    rom.base_opll_rom = 0;
    require(!completeMissingOpllBase(rom) && rom.base_opll_rom == 0,
            "explicit @0 remains Violin");
}

void testOpllCompletionWithAllOriginalNumbersOccupied() {
    auto source = defaultCompositeTimbre();
    source.layers.erase(source.layers.begin(), source.layers.begin() + 2);
    auto& layer = source.layers.front();
    layer.base_timbre.reset();
    layer.base_opll_rom.reset();
    layer.envelope_timeline.length_counts = 20;
    for (std::uint8_t number = 15; number <= 31; ++number) {
        SavedTimbreReference original;
        original.library_id = allocateCompositeOwnedTimbreId(source);
        original.source = TimbreSource::Opll;
        original.number_mode = TimbreNumberMode::Manual;
        original.manual_number = number;
        original.opll_registers = {0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
        source.embedded_timbres.push_back(original);
        layer.timbre_automation.push_back({
            .kind = EnvelopeEventKind::Timbre,
            .value = number,
            .count = static_cast<std::uint32_t>(number - 14),
            .target_library_id = original.library_id,
            .timbre_pick = TimbrePick::Library,
        });
    }
    const auto numbers = resolveTimbreNumbers(source);
    require(numbers.valid() && numbers.assignments.size() == 17,
            "all original-number slots occupied");
    require(completeMissingOpllBase(source), "ROM completion works with all slots occupied");
    require(layerBasePatchNumber(layer) == 2, "key-on is explicit @2");
    const auto completed_numbers = resolveTimbreNumbers(source);
    require(completed_numbers.valid() && completed_numbers.assignments == numbers.assignments,
            "every occupied original-number slot is retained");
}

void testRt18cMissingSccWaveRoundTrip() {
    constexpr auto source =
        "; #opll_mode 0\n; #tempo 120\n; MGSTC-COMPOSITE name=52543863\n\n"
        "@r01 = { 1,0, 0,64,32,128,8,16 }\n\n4 v15 @r1\n";
    static_assert(CompositeWavRenderOptions::kSampleRate == 48'000);
    const auto measure = [](const ParsedMgsComposite& parsed, const char* stage) {
        require(parsed.valid() && !parsed.completed_missing_opll_base
                    && parsed.timbre.layers.size() == 1, "RT18c parses one unchanged layer");
        const auto& layer = parsed.timbre.layers.front();
        require(layer.source == TimbreSource::Scc && !layer.base_timbre
                    && layer.volume_envelope.kind == EnvelopeKind::Rate,
                "RT18c SCC rate envelope has no base waveform");
        const auto pcm = renderCompositeWav(parsed.timbre,
            {.midi_note = 60, .key_off_frame = 48'000, .frame_count = 96'000});
        require(pcm.ok() && pcm.mono_pcm.size() == 96'000, "RT18c full mono render");
        double peak = 0.0;
        for (const float sample : pcm.mono_pcm) {
            require(std::isfinite(sample), "RT18c finite PCM");
            peak = std::max(peak, std::abs(double(sample)));
        }
        std::fprintf(stderr, "RT18c %s 48000 Hz 96000 frames mono peak %.10g\n", stage, peak);
        return peak;
    };
    const auto parsed = parseMgsComposite(source);
    const auto original = measure(parsed, "original");
    const auto output = formatMgsComposite(parsed.timbre);
    require(output.valid(), "RT18c exports");
    const auto reloaded = measure(parseMgsComposite(output.source), "roundtrip");
    require(original == 0.0 && reloaded == 0.0, "RT18c silent before and after roundtrip");
}

void testFreshStateAndFailures() {
    auto source = defaultCompositeTimbre();
    source.layers.back().base_opll_rom = 2;
    const CompositeWavRenderOptions options{
        .key_off_frame = 1'600, .frame_count = 3'201};
    const auto first = renderCompositeWav(source, options);
    auto other_source = source;
    other_source.layers.back().relative_semitones = 7;
    other_source.layers[1].relative_semitones = -5;
    const auto other = renderCompositeWav(other_source, options);
    const auto repeated = renderCompositeWav(source, options);
    require(first.ok() && other.ok() && repeated.ok(), "candidate renders succeed");
    require(first.stereo_pcm == repeated.stereo_pcm,
            "intervening candidate leaves no FM or SCC phase state");
    require(first.stereo_pcm != other.stereo_pcm,
            "intervening candidate actually changes sound");

    std::atomic_bool cancel{true};
    auto cancelled_options = options;
    cancelled_options.cancel = &cancel;
    const auto cancelled = renderCompositeWav(source, cancelled_options);
    require(cancelled.error == CompositeWavRenderError::Cancelled
                && cancelled.mono_pcm.empty() && cancelled.stereo_pcm.empty(),
            "cancelled work publishes no partial PCM");

    auto invalid = options;
    invalid.frame_count = CompositeWavRenderOptions::kMaximumFrameCount + 1;
    require(renderCompositeWav(source, invalid).error
                == CompositeWavRenderError::InvalidOptions,
            "render duration allocation is bounded");
    invalid = options;
    invalid.key_off_frame = 0;
    require(!renderCompositeWav(source, invalid).ok(), "zero gate rejected");
    invalid.key_off_frame = invalid.frame_count + 1;
    require(!renderCompositeWav(source, invalid).ok(), "key-off beyond end rejected");
    invalid = options;
    invalid.midi_note = 23;
    require(renderCompositeWav(source, invalid).error == CompositeWavRenderError::InvalidNote,
            "unsupported pitch rejected");
    invalid = options;
    invalid.gains.master = std::numeric_limits<float>::quiet_NaN();
    require(renderCompositeWav(source, invalid).error
                == CompositeWavRenderError::InvalidOptions,
            "nonfinite mixer gain rejected");
    const auto empty = renderCompositeWav(CompositeTimbre{}, options);
    require(empty.error == CompositeWavRenderError::ProgramCompile
                && empty.stereo_pcm.empty(), "empty program cannot pass as silence");
}
}  // namespace

int main() {
    try {
        testRealEngineTimingAndExactEnd();
        testShiftedLayerLifetime();
        testMorphUsesOrdinaryCompilerWithoutChangingSource();
        testFreshStateAndFailures();
        testCompletedOpllBaseMatchesExplicitPiano();
        testCompletedOpllBaseAndOriginalShareChip();
        testOpllCompletionWithAllOriginalNumbersOccupied();
        testRt18cMissingSccWaveRoundTrip();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
