#include <cstdint>
#include <array>
#include <algorithm>
#include <atomic>
#ifndef _WIN32
#include <barrier>
#endif
#include <bit>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "mgstc/engine/envelope_rate.hpp"
#include "mgstc/engine/envelope_sequence.hpp"
#include "mgstc/engine/chip_volume_curve.hpp"
#include "mgstc/engine/chip_rack.hpp"
#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/composite_modulation.hpp"
#include "mgstc/engine/composite_loop_edit.hpp"
#include "mgstc/engine/composite_step_edit.hpp"
#include "mgstc/engine/composite_envelope_compile.hpp"
#include "mgstc/engine/composite_program_compiler.hpp"
#include "mgstc/engine/software_lfo.hpp"
#include "mgstc/engine/pitch_sweep.hpp"
#include "mgstc/engine/composite_timbre_library.hpp"
#include "mgstc/engine/mgs_composite_io.hpp"
#include "mgstc/engine/emulator_sound_output.hpp"
#include "mgstc/engine/engine_core.hpp"
#include "mgstc/engine/mamidi_memo_sound_output.hpp"
#include "mgstc/engine/mamidi_register_map.hpp"
#include "mgstc/engine/mamidi_rpc_client.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"
#include "mgstc/engine/mgs_timbre_io.hpp"
#include "mgstc/engine/note_pitch.hpp"
#include "mgstc/engine/opll_envelope_trace.hpp"
#include "mgstc/engine/opll_patch.hpp"
#include "mgstc/engine/opll_register_auto.hpp"
#include "mgstc/engine/pc_keyboard.hpp"
#include "mgstc/engine/register_mapper.hpp"
#include "mgstc/engine/realtime_engine_host.hpp"
#include "realtime_engine_host_test_access.hpp"
#include "../../src/app/juce/hardware_output_control.hpp"
#include "mgstc/engine/runtime_session.hpp"
#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/scc_morph.hpp"
#include "mgstc/engine/timbre_library.hpp"
#include "mgstc/engine/timbre_tags.hpp"
#include "mgstc/engine/tone_library_store.hpp"
#include "mgstc/engine/furnace_exchange.hpp"
#include "mgstc/engine/mgstc_tone_set.hpp"
#include "mgstc/engine/spsc_queue.hpp"
#include "mgstc/engine/shared_state.hpp"
#include "mgstc/engine/tick_clock.hpp"
#include "mgstc/engine/volume.hpp"
#include "mgstc/engine/voice_allocator.hpp"
#include "mgstc/engine/wave_import.hpp"
#include "mgstc/engine/gzip_inflate.hpp"
#include "mgstc/engine/tone_import.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "mgstc/audio/wasapi_audio_sink.hpp"
#endif

#include "rpc/server.h"
#include <sqlite3.h>

namespace {

using mgstc::engine::EventBuffer;
using mgstc::engine::EmulatorSoundOutput;
using mgstc::engine::EngineCore;
using mgstc::engine::ChipId;
using mgstc::engine::ChipRack;
using mgstc::engine::MAmidiMemoSoundOutput;
using mgstc::engine::MAmidiChipAccess;
using mgstc::engine::MAmidiConnectionState;
using mgstc::engine::MAmidiDeviceId;
using mgstc::engine::MAmidiRpcClient;
using mgstc::engine::MapError;
using mgstc::engine::fillOpllSilenceWrites;
using mgstc::engine::fillPsgSilenceWrites;
using mgstc::engine::fillSccSilenceWrites;
using mgstc::engine::kMAmidiOpllSilenceWriteCount;
using mgstc::engine::kMAmidiPsgSilenceWriteCount;
using mgstc::engine::kMAmidiSccSilenceWriteCount;
using mgstc::engine::mapRegisterWriteToMAmidi;
using mgstc::engine::MAmidiMapOptions;
using mgstc::engine::MeaningEvent;
using mgstc::engine::MeaningEventKind;
using mgstc::engine::MixerGains;
using mgstc::engine::EngineCommand;
using mgstc::engine::EngineNotice;
using mgstc::engine::EngineNoticeType;
using mgstc::engine::RealtimeEngineHost;
using mgstc::engine::NineVoiceRhythmState;
using mgstc::engine::NotePitch;
using mgstc::engine::OpllScopeFrame;
using mgstc::engine::OpllEnvelopeTrace;
using mgstc::engine::PsgHardwareEnvelopeState;
using mgstc::engine::PsgTrackEnvelopeMode;
using mgstc::engine::ProgramAudition;
using mgstc::engine::ProgramEdit;
using mgstc::engine::RateEnvelopeDefinition;
using mgstc::engine::RateEnvelopeRuntime;
using mgstc::engine::RatePhase;
using mgstc::engine::RegisterMapper;
using mgstc::engine::RegisterWrite;
using mgstc::engine::RegisterWriteBuffer;
using mgstc::engine::RuntimeSession;
using mgstc::engine::SccHarmonic;
using mgstc::engine::SccApplyRange;
using mgstc::engine::SccMergeOptions;
using mgstc::engine::SccWavePreset;
using mgstc::engine::SccWaveform;
using mgstc::engine::SpscQueue;
using mgstc::engine::RenderError;
using mgstc::engine::SequenceEnvelopeRuntime;
using mgstc::engine::SequenceError;
using mgstc::engine::TickClock;
using mgstc::engine::TrackRuntime;
using mgstc::engine::WriteReason;
using mgstc::engine::notePitch;
using mgstc::engine::decodeOpllPatch;
using mgstc::engine::defaultOpllPatch;
using mgstc::engine::encodeOpllPatch;
using mgstc::engine::averageSccWaveform;
using mgstc::engine::applySccWaveformRange;
using mgstc::engine::generateSccPreset;
using mgstc::engine::formatMgsOpllDefinition;
using mgstc::engine::formatMgsSccDefinition;
using mgstc::engine::generateSccRandomPreset;
using mgstc::engine::invertSccWaveform;
using mgstc::engine::makeSccRandomPresetRecipe;
using mgstc::engine::mergeSccWaveforms;
using mgstc::engine::mirrorSccWaveform;
using mgstc::engine::normalizeSccWaveform;
using mgstc::engine::parseMgsOpllDefinition;
using mgstc::engine::parseMgsSccDefinition;
using mgstc::engine::rotateSccWaveform;
using mgstc::engine::scaleSccWaveformVertically;
using mgstc::engine::shiftSccWaveformVertically;
using mgstc::engine::traceOpllEnvelope;
using mgstc::engine::ym2413RomPatch;
using mgstc::engine::analyzeWaveCycle;
using mgstc::engine::approximateSccWaveformCandidatesWithOpll;
using mgstc::engine::approximateSccWaveformWithOpllResult;
using mgstc::engine::approximateWaveCycleWithOpll;
using mgstc::engine::approximateWaveCycleWithOpllResult;
using mgstc::engine::approximateWavePcmCandidatesWithOpll;
using mgstc::engine::approximateWavePcmWithOpll;
using mgstc::engine::approximateWavePcmWithOpllResult;
using mgstc::engine::parseWavePcm;
using mgstc::engine::waveCycleToScc;
#ifdef _WIN32
using mgstc::audio::WasapiAudioSink;
#endif

static_assert(
    sizeof(RealtimeEngineHost) < 128 * 1024,
    "RealtimeEngineHost must remain safe to create on the UI stack");

template <typename Actual, typename Expected>
void requireEqual(
    const Actual& actual,
    const Expected& expected,
    const char* expression,
    const char* file,
    int line) {
    if (!(actual == expected)) {
        std::ostringstream message;
        message << file << ':' << line << ": " << expression;
        throw std::runtime_error(message.str());
    }
}

#define REQUIRE_EQ(actual, ...) \
    requireEqual( \
        (actual), \
        (__VA_ARGS__), \
        #actual " == " #__VA_ARGS__, \
        __FILE__, \
        __LINE__)

std::vector<MeaningEvent> tick(
    SequenceEnvelopeRuntime& runtime,
    EventBuffer& buffer) {
    buffer.clear();
    REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
    return {buffer.events().begin(), buffer.events().end()};
}

std::uint32_t littleU32(
    const std::vector<std::uint8_t>& data,
    std::size_t offset) {
    return static_cast<std::uint32_t>(data.at(offset))
        | (static_cast<std::uint32_t>(data.at(offset + 1)) << 8)
        | (static_cast<std::uint32_t>(data.at(offset + 2)) << 16)
        | (static_cast<std::uint32_t>(data.at(offset + 3)) << 24);
}

std::vector<std::pair<int, int>> ayWritesInFrame(
    const std::filesystem::path& path,
    std::uint32_t wanted_frame) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("cannot open VGM fixture");
    }
    std::vector<std::uint8_t> data;
    char byte{};
    while (stream.get(byte)) {
        data.push_back(static_cast<std::uint8_t>(
            static_cast<unsigned char>(byte)));
    }
    if (data.size() < 0x40
        || std::string_view(
            reinterpret_cast<const char*>(data.data()),
            4) != "Vgm ") {
        throw std::runtime_error("invalid VGM fixture");
    }
    const auto version = littleU32(data, 0x08);
    const auto relative = littleU32(data, 0x34);
    std::size_t position = version < 0x150
        ? 0x40
        : static_cast<std::size_t>(0x34 + relative);
    std::uint32_t sample = 0;
    std::vector<std::pair<int, int>> writes;

    const auto skipOperands = [](std::uint8_t opcode) -> std::size_t {
        if (opcode == 0x4F || opcode == 0x50
            || opcode == 0x30 || opcode == 0x31) {
            return 1;
        }
        if ((opcode >= 0x40 && opcode <= 0x5F)
            || (opcode >= 0xA0 && opcode <= 0xBF)) {
            return 2;
        }
        if (opcode >= 0xC0 && opcode <= 0xDF) {
            return 3;
        }
        if (opcode >= 0xE0) {
            return 4;
        }
        throw std::runtime_error("unsupported VGM opcode");
    };

    while (position < data.size()) {
        const auto opcode = data[position++];
        if (opcode == 0x66) {
            break;
        }
        if (opcode == 0x61) {
            sample += static_cast<std::uint32_t>(
                data.at(position)
                | (static_cast<std::uint16_t>(data.at(position + 1)) << 8));
            position += 2;
        } else if (opcode == 0x62) {
            sample += 735;
        } else if (opcode == 0x63) {
            sample += 882;
        } else if (opcode >= 0x70 && opcode <= 0x7F) {
            sample += static_cast<std::uint32_t>((opcode & 0x0F) + 1);
        } else if (opcode >= 0x80 && opcode <= 0x8F) {
            sample += static_cast<std::uint32_t>(opcode & 0x0F);
        } else if (opcode == 0xA0) {
            if (sample / 735 == wanted_frame) {
                writes.emplace_back(
                    data.at(position),
                    data.at(position + 1));
            }
            position += 2;
        } else {
            position += skipOperands(opcode);
        }
    }
    return writes;
}

void testTickClockSplitsVariableCallbacks() {
    TickClock clock;
    REQUIRE_EQ(clock.currentTick(), 0ULL);
    REQUIRE_EQ(clock.tickDue(), true);
    REQUIRE_EQ(clock.beginTick(), true);
    REQUIRE_EQ(clock.consumeFrames(127), 127U);
    REQUIRE_EQ(clock.framesUntilNextTick(), 673U);
    REQUIRE_EQ(clock.consumeFrames(1'000), 673U);
    REQUIRE_EQ(clock.currentTick(), 1ULL);
    REQUIRE_EQ(clock.tickDue(), true);
    REQUIRE_EQ(clock.beginTick(), true);
    REQUIRE_EQ(clock.consumeFrames(800), 800U);
    REQUIRE_EQ(clock.currentTick(), 2ULL);
}

void testAdjacentVolumesAreOneTickApart() {
    SequenceEnvelopeRuntime runtime({0x0F, 0x0E});
    EventBuffer buffer(16);
    REQUIRE_EQ(
        tick(runtime, buffer),
        std::vector<MeaningEvent>({
            {0, MeaningEventKind::Volume, 15, 0},
        }));
    REQUIRE_EQ(
        tick(runtime, buffer),
        std::vector<MeaningEvent>({
            {1, MeaningEventKind::Volume, 14, 0},
        }));
    REQUIRE_EQ(
        tick(runtime, buffer),
        std::vector<MeaningEvent>({
            {2, MeaningEventKind::Volume, 14, 0},
        }));
}

void testFourCountHoldsCompat() {
    SequenceEnvelopeRuntime runtime({
        0xEF, 0x04,
        0xED, 0x04,
        0xE8, 0x04,
        0xE4, 0x04,
        0x00,
    });
    EventBuffer buffer(16);
    std::vector<std::pair<std::uint64_t, std::int32_t>> volumes;
    for (int index = 0; index < 17; ++index) {
        for (const auto& event : tick(runtime, buffer)) {
            if (event.kind == MeaningEventKind::Volume) {
                volumes.emplace_back(event.tick, event.arg0);
            }
        }
    }
    REQUIRE_EQ(
        volumes,
        std::vector<std::pair<std::uint64_t, std::int32_t>>({
            {0, 15}, {4, 13}, {8, 8}, {12, 4}, {16, 0},
        }));
}

void testPatchAndRegisterWriteAreZeroTime() {
    SequenceEnvelopeRuntime runtime({
        0x10, 0x03,
        0x11, 0x02, 0x15,
        0x0F,
    });
    EventBuffer buffer(16);
    REQUIRE_EQ(
        tick(runtime, buffer),
        std::vector<MeaningEvent>({
            {0, MeaningEventKind::Patch, 3, 0},
            {0, MeaningEventKind::RegisterWrite, 2, 0x15},
            {0, MeaningEventKind::Volume, 15, 0},
        }));
}

void testRampUsesIntegerRemainderDistribution() {
    SequenceEnvelopeRuntime runtime({0x00, 0x2F, 0x04});
    EventBuffer buffer(16);
    std::vector<std::vector<MeaningEvent>> actual;
    for (int index = 0; index < 6; ++index) {
        actual.push_back(tick(runtime, buffer));
    }
    REQUIRE_EQ(
        actual,
        std::vector<std::vector<MeaningEvent>>({
            {{0, MeaningEventKind::Volume, 0, 0}},
            {{1, MeaningEventKind::Volume, 0, 0}},
            {{2, MeaningEventKind::Volume, 3, 0}},
            {{3, MeaningEventKind::Volume, 7, 0}},
            {{4, MeaningEventKind::Volume, 11, 0}},
            {
                {5, MeaningEventKind::Volume, 15, 0},
                {5, MeaningEventKind::Volume, 15, 0},
            },
        }));
}

void testAutomaticVolumeOpcode() {
    SequenceEnvelopeRuntime runtime({0x00, 0x2F, 0x04});
    EventBuffer buffer(16);
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {0, MeaningEventKind::Volume, 0, 0},
    }));
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {1, MeaningEventKind::Volume, 0, 0},
    }));
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {2, MeaningEventKind::Volume, 3, 0},
    }));
}

void testFToZeroOver100MatchesObservedDriverTicks() {
    SequenceEnvelopeRuntime runtime({0x0F, 0x20, 100});
    EventBuffer buffer(16);
    std::vector<std::int32_t> actual;
    for (int index = 0; index < 102; ++index) {
        const auto events = tick(runtime, buffer);
        REQUIRE_EQ(events.empty(), false);
        actual.push_back(events.back().arg0);
    }

    std::vector<std::int32_t> expected;
    const std::array<std::pair<int, int>, 16> runs{{
        {15, 8}, {14, 7}, {13, 6}, {12, 7},
        {11, 7}, {10, 6}, {9, 7}, {8, 7},
        {7, 6}, {6, 7}, {5, 7}, {4, 6},
        {3, 7}, {2, 7}, {1, 6}, {0, 1},
    }};
    for (const auto [volume, count] : runs) {
        expected.insert(expected.end(), count, volume);
    }
    REQUIRE_EQ(actual, expected);
}

void testCount255RampReachesTargetWithoutWrap() {
    SequenceEnvelopeRuntime runtime({0x0C, 0x20, 0xFF});
    EventBuffer buffer(16);
    std::vector<std::int32_t> final_volumes;
    final_volumes.reserve(257);
    for (int index = 0; index < 257; ++index) {
        const auto events = tick(runtime, buffer);
        REQUIRE_EQ(events.empty(), false);
        for (const auto& event : events) {
            REQUIRE_EQ(event.kind, MeaningEventKind::Volume);
        }
        final_volumes.push_back(events.back().arg0);
    }
    REQUIRE_EQ(runtime.volume(), 0);
    REQUIRE_EQ(final_volumes[0], 12);
    REQUIRE_EQ(final_volumes[1], 12);
    for (int step = 1; step <= 255; ++step) {
        REQUIRE_EQ(final_volumes[static_cast<std::size_t>(step + 1)], 12 - (step * 12) / 255);
    }
}

void testZeroCountRampConsumesItsExecutionTick() {
    SequenceEnvelopeRuntime runtime({0x0C, 0x20, 0x00, 0x00});
    EventBuffer buffer(16);
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {0, MeaningEventKind::Volume, 12, 0},
    }));
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {1, MeaningEventKind::Volume, 12, 0},
    }));
    REQUIRE_EQ(tick(runtime, buffer), std::vector<MeaningEvent>({
        {2, MeaningEventKind::Volume, 0, 0},
    }));
}

void testObservedDuration50And5RampTicks() {
    const auto expand = [](std::initializer_list<std::pair<int, int>> runs) {
        std::vector<std::int32_t> values;
        for (const auto [volume, count] : runs) {
            values.insert(values.end(), count, volume);
        }
        return values;
    };
    const std::vector<std::pair<
        std::vector<std::uint8_t>,
        std::vector<std::int32_t>>> cases{
        {
            {0x0F, 0x20, 50},
            expand({
                {15, 5}, {14, 3}, {13, 3}, {12, 4},
                {11, 3}, {10, 3}, {9, 4}, {8, 3},
                {7, 3}, {6, 4}, {5, 3}, {4, 3},
                {3, 4}, {2, 3}, {1, 3}, {0, 1},
            }),
        },
        {
            {0x0C, 0x20, 50},
            expand({
                {12, 6}, {11, 4}, {10, 4}, {9, 4},
                {8, 4}, {7, 4}, {6, 5}, {5, 4},
                {4, 4}, {3, 4}, {2, 4}, {1, 4}, {0, 1},
            }),
        },
        {{0x0F, 0x20, 5}, {15, 15, 12, 9, 6, 3, 0}},
        {{0x0C, 0x20, 5}, {12, 12, 10, 8, 5, 3, 0}},
    };

    for (const auto& [bytecode, expected] : cases) {
        SequenceEnvelopeRuntime runtime(bytecode);
        EventBuffer buffer(16);
        std::vector<std::int32_t> actual;
        for (std::size_t index = 0; index < expected.size(); ++index) {
            const auto events = tick(runtime, buffer);
            REQUIRE_EQ(events.empty(), false);
            actual.push_back(events.back().arg0);
        }
        REQUIRE_EQ(actual, expected);
    }
}

void testRampStepWidthsFollowIntegerRemainderPattern() {
    const auto expand = [](std::initializer_list<std::pair<int, int>> runs) {
        std::vector<std::int32_t> values;
        for (const auto [volume, count] : runs) {
            values.insert(values.end(), count, volume);
        }
        return values;
    };
    const auto collect = [](SequenceEnvelopeRuntime runtime, int ticks) {
        EventBuffer buffer(16);
        std::vector<std::int32_t> actual;
        actual.reserve(static_cast<std::size_t>(ticks));
        for (int index = 0; index < ticks; ++index) {
            const auto events = tick(runtime, buffer);
            REQUIRE_EQ(events.empty(), false);
            actual.push_back(events.back().arg0);
        }
        return actual;
    };
    const auto runWidths = [](const std::vector<std::int32_t>& values) {
        std::vector<int> runs;
        std::size_t begin = 0;
        for (std::size_t index = 1; index <= values.size(); ++index) {
            if (index < values.size() && values[index] == values[begin]) {
                continue;
            }
            runs.push_back(static_cast<int>(index - begin));
            begin = index;
        }
        return runs;
    };

    const auto rising = collect(SequenceEnvelopeRuntime({0x00, 0x2F, 50}), 52);
    const auto falling = collect(SequenceEnvelopeRuntime({0x0F, 0x20, 50}), 52);
    REQUIRE_EQ(
        rising,
        expand({
            {0, 5}, {1, 3}, {2, 3}, {3, 4},
            {4, 3}, {5, 3}, {6, 4}, {7, 3},
            {8, 3}, {9, 4}, {10, 3}, {11, 3},
            {12, 4}, {13, 3}, {14, 3}, {15, 1},
        }));
    for (std::size_t index = 0; index < rising.size(); ++index) {
        REQUIRE_EQ(rising[index] + falling[index], 15);
    }

    REQUIRE_EQ(
        collect(SequenceEnvelopeRuntime({0x03, 0x2F, 5}), 7),
        (std::vector<std::int32_t>{3, 3, 5, 7, 10, 12, 15}));
    REQUIRE_EQ(
        collect(SequenceEnvelopeRuntime({0x00, 0x2C, 5}), 7),
        (std::vector<std::int32_t>{0, 0, 2, 4, 7, 9, 12}));

    // Verify representative counts (including 239, raw 240, 241, 242, 254, 255)
    // and differences (0, 1, 12, 15) in rising, falling, and flat ramps.
    const int counts[] = {1, 5, 50, 100, 239, 240, 241, 242, 254, 255};
    const std::pair<std::uint8_t, std::uint8_t> endpoints[] = {
        {0, 0}, {12, 12}, {15, 15},
        {0, 1}, {1, 0},
        {0, 12}, {12, 0},
        {0, 15}, {15, 0},
        {3, 15}, {15, 3},
    };
    for (const int count : counts) {
        for (const auto [start, target] : endpoints) {
            const auto values = collect(
                SequenceEnvelopeRuntime({
                    start,
                    static_cast<std::uint8_t>(0x20 | target),
                    static_cast<std::uint8_t>(count),
                }),
                count + 2);
            const int diff = std::abs(static_cast<int>(target) - static_cast<int>(start));
            const int direction = target >= start ? 1 : -1;
            REQUIRE_EQ(values[0], static_cast<std::int32_t>(start));
            REQUIRE_EQ(values[1], static_cast<std::int32_t>(start));
            REQUIRE_EQ(values.back(), static_cast<std::int32_t>(target));
            for (int step = 1; step <= count; ++step) {
                const int expected =
                    static_cast<int>(start) + direction * ((step * diff) / count);
                const auto v = values[static_cast<std::size_t>(step + 1)];
                REQUIRE_EQ(v, expected);
                REQUIRE_EQ(v >= 0 && v <= 15, true);
            }
            if (diff > 0 && diff < count) {
                std::vector<std::int32_t> updates(
                    values.begin() + 2,
                    values.begin() + 2 + count);
                const auto runs = runWidths(updates);
                const int low = count / diff;
                const int high = (count + diff - 1) / diff;
                for (std::size_t idx = 1; idx + 1 < runs.size(); ++idx) {
                    REQUIRE_EQ(runs[idx] == low || runs[idx] == high, true);
                }
            }
        }
    }

    // D=15, C=254 must reach 0 without the old 34-tick wrap stall.
    const auto f254 = collect(SequenceEnvelopeRuntime({0x0F, 0x20, 254}), 256);
    REQUIRE_EQ(f254.back(), 0);
    const auto f254_runs = runWidths(f254);
    for (const int width : f254_runs) {
        REQUIRE_EQ(width != 34, true);
    }
    for (std::size_t idx = 1; idx + 1 < f254_runs.size(); ++idx) {
        REQUIRE_EQ(f254_runs[idx] == 16 || f254_runs[idx] == 17, true);
    }

    // Shared sampleAutomaticRampVolumes path (used by effective bar and detail-ON
    // expansion) must agree with SequenceEnvelopeRuntime for long counts.
    const auto sampled_c254 = mgstc::engine::sampleAutomaticRampVolumes(12, 0, 254, true);
    REQUIRE_EQ(sampled_c254.size(), static_cast<std::size_t>(254));
    const auto runtime_c254 = collect(SequenceEnvelopeRuntime({0x0C, 0x20, 254}), 256);
    REQUIRE_EQ(runtime_c254.back(), 0);
    for (std::size_t i = 0; i < sampled_c254.size(); ++i) {
        REQUIRE_EQ(static_cast<std::int32_t>(sampled_c254[i]), runtime_c254[i]);
    }
}

void testFrequencyDeltasAreSignedAndCumulativeEvents() {
    SequenceEnvelopeRuntime runtime({
        0x12, 0x03,
        0x12, 0xFF,
        0x0F,
    });
    EventBuffer buffer(16);
    REQUIRE_EQ(
        tick(runtime, buffer),
        std::vector<MeaningEvent>({
            {0, MeaningEventKind::FrequencyDelta, 3, 0},
            {0, MeaningEventKind::FrequencyDelta, -1, 0},
            {0, MeaningEventKind::Volume, 15, 0},
        }));
}

void testNoWaitLoopHitsInstructionBudget() {
    SequenceEnvelopeRuntime runtime({0x40, 0x60});
    EventBuffer buffer(16);
    REQUIRE_EQ(
        runtime.processTick(buffer, 32),
        SequenceError::InstructionBudgetExceeded);
}

void testOneCountVolumeLoopHoldsWithoutBudgetFault() {
    SequenceEnvelopeRuntime runtime({0x40, 0x0F, 0x60});
    EventBuffer buffer(16);
    for (int tick = 0; tick < 8; ++tick) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
        REQUIRE_EQ(runtime.volume(), static_cast<std::uint8_t>(15));
    }
}

void testEmptyEnvelopeLoopMutesTrackVolume() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x40, 0x60}), true);
    REQUIRE_EQ(session.setPsgToneNoise(0, 1, 0), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    std::optional<int> last_volume;
    for (const auto& write : session.writes()) {
        if (write.chip == ChipId::Psg && write.address == 8) {
            last_volume = write.value;
        }
    }
    REQUIRE_EQ(last_volume, std::optional<int>{0});
}

void testRuntimeSequenceFaultLatchesOnlyFailedTrack() {
    struct Case {
        std::uint8_t track;
        ChipId chip;
        std::uint8_t volume_port;
        std::uint8_t volume_address;
        std::uint8_t mute_volume;
    };
    for (const auto& test : std::array{
             Case{0, ChipId::Psg, 0, 0x08, 0},
             Case{3, ChipId::Scc, 2, 0x00, 0},
             Case{8, ChipId::Opll, 0, 0x30, 0x0F}}) {
        const auto faulty = test.track;
        const auto healthy = static_cast<std::uint8_t>(faulty + 1);
        RuntimeSession session(16, 64);
        RuntimeSession reference(16, 64);
        for (auto* runtime : {&session, &reference}) {
            runtime->gateUntilNoteOn();
            REQUIRE_EQ(runtime->setSequenceEnvelope(healthy, {0x40, 0x0F, 0x60}), true);
            REQUIRE_EQ(runtime->queueNoteOn(healthy, 67), true);
        }
        REQUIRE_EQ(session.setSequenceEnvelope(faulty, {0x0F, 0x40, 0x60}), true);

        auto writes_for = [](const RuntimeSession& runtime, std::uint8_t track) {
            std::vector<RegisterWrite> selected;
            for (auto write : runtime.writes()) {
                if (write.track == track) {
                    write.sequence = 0;  // Retain per-track order and tick.
                    selected.push_back(write);
                }
            }
            return selected;
        };
        auto step = [&] {
            const auto result = session.processTick();
            const auto baseline = reference.processTick();
            REQUIRE_EQ(result.ok(), true);
            REQUIRE_EQ(baseline.ok(), true);
            REQUIRE_EQ(result.tick, baseline.tick);
            REQUIRE_EQ(writes_for(session, healthy), writes_for(reference, healthy));
            REQUIRE_EQ(session.sequenceFaulted(healthy), false);
            return result.tick;
        };
        step();
        const auto healthy_generation = session.noteStartGeneration(healthy);
        REQUIRE_EQ(healthy_generation, 1U);
        REQUIRE_EQ(session.queueNoteOn(faulty, 60), true);
        step();
        REQUIRE_EQ(session.sequenceFaultMask(), 0U);
        REQUIRE_EQ(session.playbackPosition(faulty).active, true);
        REQUIRE_EQ(session.noteStartGeneration(faulty), 1U);
        const auto before_fault = writes_for(session, faulty);
        REQUIRE_EQ(std::ranges::any_of(before_fault, [&](const RegisterWrite& write) {
            return write.reason == WriteReason::Volume && write.address == test.volume_address
                && (write.value & 0x0F) == (test.chip == ChipId::Opll ? 0 : 15);
        }), true);

        const auto fault_tick = step();
        REQUIRE_EQ(session.sequenceFaultMask(), 1U << faulty);
        REQUIRE_EQ(session.playbackPosition(faulty).active, false);
        REQUIRE_EQ(session.hasRealtimeWork(), true);
        const auto muted = writes_for(session, faulty);
        REQUIRE_EQ(muted.size(), test.chip == ChipId::Psg ? 1U : 2U);
        const auto& volume = muted.back();
        REQUIRE_EQ(volume.tick, fault_tick);
        REQUIRE_EQ(volume.chip, test.chip);
        REQUIRE_EQ(volume.port, test.volume_port);
        REQUIRE_EQ(volume.address, test.volume_address);
        REQUIRE_EQ(volume.reason, WriteReason::Volume);
        REQUIRE_EQ(volume.value & 0x0F, test.mute_volume);
        int key_off_value = -1;
        if (test.chip != ChipId::Psg) {
            const auto& key_off = muted.front();
            REQUIRE_EQ(key_off.tick, fault_tick);
            REQUIRE_EQ(key_off.reason, WriteReason::KeyOff);
            REQUIRE_EQ(key_off.chip, test.chip);
            if (test.chip == ChipId::Scc) {
                REQUIRE_EQ(key_off.port, 3);
                REQUIRE_EQ(key_off.address, 0);
                REQUIRE_EQ(key_off.value, 0x02);  // The other channel stays keyed on.
            } else {
                const auto key_on = std::ranges::find_if(before_fault, [](const RegisterWrite& write) {
                    return write.reason == WriteReason::KeyOn;
                });
                REQUIRE_EQ(key_on != before_fault.end(), true);
                REQUIRE_EQ(key_off.port, 0);
                REQUIRE_EQ(key_off.address, 0x20);
                REQUIRE_EQ(key_off.value, key_on->value & ~0x10);  // Keep pitch, clear key.
            }
            key_off_value = key_off.value;
        }

        // Cleanup requests must neither unlock the latch nor leave new work.
        for (int repeat = 0; repeat < 3; ++repeat) {
            REQUIRE_EQ(session.queueKeyOff(faulty), true);
            REQUIRE_EQ(session.queueNoteOn(faulty, 72), false);
            REQUIRE_EQ(session.forceMuteTrack(faulty), true);
            REQUIRE_EQ(session.queueKeyOn(faulty), false);
            step();
            REQUIRE_EQ(writes_for(session, faulty).empty(), true);
            REQUIRE_EQ(session.sequenceFaulted(faulty), true);
            REQUIRE_EQ(session.noteStartGeneration(faulty), 1U);
            REQUIRE_EQ(session.noteStartGeneration(healthy), healthy_generation);
        }
        REQUIRE_EQ(session.forceMuteTrack(healthy), true);
        REQUIRE_EQ(reference.forceMuteTrack(healthy), true);
        step();
        REQUIRE_EQ(session.hasRealtimeWork(), false);
        REQUIRE_EQ(writes_for(session, faulty).empty(), true);

        session.resetForKeyOn();
        REQUIRE_EQ(session.sequenceFaultMask(), 0U);
        REQUIRE_EQ(session.hasRealtimeWork(), false);
        REQUIRE_EQ(session.queueKeyOn(faulty), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.noteStartGeneration(faulty), 2U);
        REQUIRE_EQ(session.sequenceFaulted(faulty), false);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.sequenceFaulted(faulty), true);
        REQUIRE_EQ(session.hasRealtimeWork(), false);
        std::cout << "sequence_fault_runtime track=" << static_cast<int>(faulty)
                  << " tick=" << fault_tick << " volume_port=" << static_cast<int>(volume.port)
                  << " volume_address=" << static_cast<int>(volume.address)
                  << " volume_value=" << static_cast<int>(volume.value)
                  << " key_off_value=" << key_off_value << " preserved_generation="
                  << healthy_generation << " reset_generation=" << session.noteStartGeneration(faulty) << '\n';
    }
}

void testRuntimeSequenceFaultRetriesMuteAfterBufferOverflow() {
    constexpr std::uint8_t track = 0;
    auto setup = [](RuntimeSession& session) {
        session.gateUntilNoteOn();
        REQUIRE_EQ(session.setSequenceEnvelope(track, {0x40, 0x60}), true);
        REQUIRE_EQ(session.queueNoteOn(track, 60), true);
    };
    RuntimeSession probe(16, 32);
    setup(probe);
    REQUIRE_EQ(probe.processTick().ok(), true);
    REQUIRE_EQ(probe.sequenceFaulted(track), true);
    REQUIRE_EQ(probe.writes().size() > 1, true);
    const auto expected_mute = probe.writes().back();
    REQUIRE_EQ(expected_mute.reason, WriteReason::Volume);
    REQUIRE_EQ(expected_mute.address, 8);
    REQUIRE_EQ(expected_mute.value, 0);
    const auto capacity = probe.writes().size() - 1;

    RuntimeSession limited(16, capacity);
    setup(limited);
    const auto failure = limited.processTick();
    REQUIRE_EQ(failure.ok(), false);
    REQUIRE_EQ(failure.track, track);
    REQUIRE_EQ(failure.sequence_error, SequenceError::InstructionBudgetExceeded);
    REQUIRE_EQ(failure.map_error, MapError::BufferOverflow);
    REQUIRE_EQ(limited.sequenceFaulted(track), true);
    REQUIRE_EQ(limited.hasRealtimeWork(), true);
    REQUIRE_EQ(limited.writes().size(), capacity);
    REQUIRE_EQ(std::ranges::equal(limited.writes(), probe.writes().first(capacity)), true);
    REQUIRE_EQ(limited.queueNoteOn(track, 72), false);
    REQUIRE_EQ(limited.queueKeyOff(track), true);
    REQUIRE_EQ(limited.forceMuteTrack(track), true);

    const auto retry = limited.processTick();
    REQUIRE_EQ(retry.ok(), true);
    REQUIRE_EQ(retry.tick, failure.tick);
    REQUIRE_EQ(limited.writes().size(), 1U);
    auto retried_mute = limited.writes().front();
    retried_mute.sequence = expected_mute.sequence;
    REQUIRE_EQ(retried_mute, expected_mute);
    REQUIRE_EQ(limited.hasRealtimeWork(), false);
    REQUIRE_EQ(limited.queueKeyOn(track), false);
    REQUIRE_EQ(limited.processTick().ok(), true);
    REQUIRE_EQ(limited.writes().empty(), true);
    REQUIRE_EQ(limited.noteStartGeneration(track), 1U);
    std::cout << "sequence_fault_mute_retry capacity=" << capacity << " tick=" << retry.tick
              << " address=" << static_cast<int>(retried_mute.address)
              << " value=" << static_cast<int>(retried_mute.value) << '\n';
}

void testRuntimeSequenceFaultMutesAfterSharedRegisterWrites() {
    for (const auto track : {std::uint8_t{0}, std::uint8_t{8}}) {
        const bool psg = track == 0;
        const auto chip = psg ? ChipId::Psg : ChipId::Opll;
        const auto writer = static_cast<std::uint8_t>(track + 1);
        const auto volume_address = static_cast<std::uint8_t>(psg ? 8 : 0x30);
        for (const bool delayed : {false, true}) {
            for (const auto value : {std::uint8_t{15}, std::uint8_t{16}}) {
                if (!psg && value != 16) continue;
                RuntimeSession session(16, 64);
                session.gateUntilNoteOn();
                REQUIRE_EQ(session.setSequenceEnvelope(track, {0x40, 0x60}), true);
                const auto author = psg
                    ? std::vector<std::uint8_t>{0x11, 8, value}
                    : std::vector<std::uint8_t>{0x11, 0x20, 0x10, 0x11, 0x30, 0x20};
                auto envelope = author;
                envelope.insert(envelope.end(), {0x40, 0x0F, 0x60});
                REQUIRE_EQ(session.setSequenceEnvelope(writer, std::move(envelope)), true);
                REQUIRE_EQ(session.queueNoteOn(track, 60), true);
                if (delayed) {
                    REQUIRE_EQ(session.processTick().ok(), true);
                    REQUIRE_EQ(session.sequenceFaulted(track), true);
                    REQUIRE_EQ(session.hasRealtimeWork(), false);
                }
                REQUIRE_EQ(session.queueNoteOn(writer, 67), true);
                const auto result = session.processTick();
                REQUIRE_EQ(result.ok(), true);
                REQUIRE_EQ(session.sequenceFaultMask(), 1U << track);
                REQUIRE_EQ(session.hasRealtimeWork(), true);

                const auto writes = session.writes();
                std::vector<std::uint8_t> authored;
                for (const auto& write : writes) {
                    if (write.reason == WriteReason::EnvelopeY && write.track == writer) {
                        REQUIRE_EQ(write.chip, chip);
                        REQUIRE_EQ(write.port, 0);
                        authored.insert(authored.end(), {0x11, write.address, write.value});
                    }
                }
                REQUIRE_EQ(authored, author);
                const auto last_value = [&](std::uint8_t address) -> int {
                    for (auto it = writes.rbegin(); it != writes.rend(); ++it) {
                        if (it->chip == chip && it->port == 0 && it->address == address) {
                            return it->value;
                        }
                    }
                    return -1;
                };
                const auto mute = writes.back();
                REQUIRE_EQ(mute.track, track);
                REQUIRE_EQ(mute.reason, WriteReason::Volume);
                REQUIRE_EQ(mute.address, volume_address);
                REQUIRE_EQ(last_value(volume_address), psg ? 0 : 0x2F);
                const auto sibling_volume = last_value(static_cast<std::uint8_t>(volume_address + 1));
                REQUIRE_EQ(sibling_volume >= 0, true);
                REQUIRE_EQ(sibling_volume & 0x0F, psg ? 15 : 0);
                if (!psg) {
                    REQUIRE_EQ(last_value(0x20), 0);
                    const auto sibling_key = last_value(0x21);
                    REQUIRE_EQ(sibling_key >= 0, true);
                    REQUIRE_EQ(sibling_key & 0x10, 0x10);
                }

                REQUIRE_EQ(session.processTick().ok(), true);
                REQUIRE_EQ(std::ranges::none_of(session.writes(), [&](const RegisterWrite& write) {
                    return write.track == track;
                }), true);
                REQUIRE_EQ(session.queueKeyOff(writer), true);
                REQUIRE_EQ(session.processTick().ok(), true);
                REQUIRE_EQ(session.hasRealtimeWork(), false);
                std::cout << "sequence_fault_shared_register track=" << static_cast<int>(track)
                          << " delayed=" << delayed << " tick=" << result.tick
                          << " final_target_volume=" << static_cast<int>(mute.value) << '\n';
            }
        }
    }
}

void testEngineCoreRetriesSequenceFaultMuteAfterChipWriteError() {
    using namespace mgstc::engine;
    struct RejectOnceBackend final : SoundOutputBackend {
        std::vector<std::vector<RegisterWrite>> batches;
        std::array<std::uint32_t, 4> note_masks{};
        std::size_t ticks{};
        std::uint8_t volume{};
        bool reject_next{};

        bool open() override { return true; }
        void close() override {}
        bool isOpen() const override { return true; }
        bool writeRegister(const RegisterWrite& write) override {
            if (write.chip == ChipId::Psg && write.port == 0 && write.address == 8)
                volume = write.value;
            return true;
        }
        bool writeRegisters(std::span<const RegisterWrite> writes) override {
            if (writes.empty()) return true;
            batches.emplace_back(writes.begin(), writes.end());
            if (std::exchange(reject_next, false)) return false;
            for (const auto& write : writes) writeRegister(write);
            return true;
        }
        void beginTick(std::uint32_t new_notes) noexcept override {
            if (ticks < note_masks.size()) note_masks[ticks] = new_notes;
            ++ticks;
        }
        void reset() override {}
        void allNotesOff() override {}
        SoundOutputKind kind() const override { return SoundOutputKind::MAmidiMemo; }
    } backend;
    EngineCore core;
    core.setOutputBackend(&backend);
    auto& session = core.session();
    session.gateUntilNoteOn();
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F, 0x40, 0x60}), true);
    REQUIRE_EQ(core.queueNoteOn(0, 60), true);
    std::array<float, 1600> pcm{};
    REQUIRE_EQ(core.render(pcm).ok(), true);
    REQUIRE_EQ(backend.batches.size(), 1U);
    REQUIRE_EQ(backend.volume, 15);
    const auto generation = session.noteStartGeneration(0);

    backend.reject_next = true;
    const auto failed = core.render(pcm);
    REQUIRE_EQ(failed.error, RenderError::ChipWrite);
    REQUIRE_EQ(backend.batches.size(), 2U);
    REQUIRE_EQ(backend.batches[1].size(), 1U);
    REQUIRE_EQ(backend.batches[1][0].reason, WriteReason::Volume);
    REQUIRE_EQ(backend.batches[1][0].address, 8);
    REQUIRE_EQ(backend.batches[1][0].value, 0);
    REQUIRE_EQ(backend.volume, 15);
    REQUIRE_EQ(session.sequenceFaulted(0), true);
    REQUIRE_EQ(session.hasRealtimeWork(), true);
    REQUIRE_EQ(core.queueNoteOn(0, 72), false);

    const auto recovered = core.render(pcm);
    REQUIRE_EQ(recovered.ok(), true);
    REQUIRE_EQ(recovered.frames, 800U);
    REQUIRE_EQ(backend.batches.size(), 3U);
    REQUIRE_EQ(backend.batches[2].size(), 1U);
    auto retry_write = backend.batches[2][0];
    retry_write.tick = backend.batches[1][0].tick;
    REQUIRE_EQ(retry_write, backend.batches[1][0]);
    REQUIRE_EQ(backend.volume, 0);
    REQUIRE_EQ(session.hasRealtimeWork(), false);
    REQUIRE_EQ(session.noteStartGeneration(0), generation);
    REQUIRE_EQ(backend.ticks, 3U);
    REQUIRE_EQ(backend.note_masks, (std::array<std::uint32_t, 4>{1, 0, 0, 0}));
    REQUIRE_EQ(core.render(pcm).ok(), true);
    REQUIRE_EQ(backend.batches.size(), 3U);
    REQUIRE_EQ(session.hasRealtimeWork(), false);
    std::cout << "sequence_fault_chip_write failed_tick=" << failed.tick_result.tick
              << " retry_tick=" << recovered.tick_result.tick << " mute_writes=1 final_r8=0\n";
}

void configureShortNoteTestTrack(RuntimeSession& session, std::uint8_t track) {
    REQUIRE_EQ(session.setSequenceEnvelope(track, {0x40, 0x0F, 0x60}), true);
    if (track == 3) {
        std::array<std::uint8_t, 32> wave{};
        for (std::size_t i = 0; i < wave.size(); ++i) {
            wave[i] = i < 16 ? 100 : 156;
        }
        REQUIRE_EQ(session.mapper().defineSccPatch(15, wave), MapError::None);
        REQUIRE_EQ(session.setTrackPatch(track, 15), true);
    } else if (track == 8) {
        REQUIRE_EQ(session.setTrackPatch(track, 1), true);
    }
}

void testDirectShortNoteTickBoundaries() {
    struct Timing {
        std::uint32_t on;
        std::uint32_t off;
        std::uint32_t key_on;  // zero for cancelled notes
        std::uint32_t key_off;
    };
    constexpr std::array timings{
        Timing{100, 200, 800, 1600},
        Timing{100, 100, 0, 0},
        Timing{799, 799, 0, 0},
        Timing{798, 799, 800, 1600},
        Timing{799, 800, 800, 1600},
        Timing{800, 801, 800, 1600},
        Timing{100, 900, 800, 1600},
        Timing{100, 2500, 800, 3200},
    };
    constexpr auto tick_frames = TickClock::kFramesPerTick;
    for (const auto track : {std::uint8_t{0}, std::uint8_t{3}, std::uint8_t{8}}) {
        const auto chip = track == 0 ? ChipId::Psg : track == 3 ? ChipId::Scc : ChipId::Opll;
        for (const auto& timing : timings) {
            auto core = std::make_unique<EngineCore>();
            auto& session = core->session();
            session.gateUntilNoteOn();
            configureShortNoteTestTrack(session, track);
            core->setOpllScopeEnabled(true);
            core->setScopeSelection(1U << track, 1);
            auto scope = std::make_unique<OpllScopeFrame>();
            std::array<float, tick_frames * 2> pcm{};
            std::uint32_t key_on_frame = 0;
            std::uint32_t key_off_frame = 0;
            float held_peak = 0;
            for (std::uint32_t frame = 0; frame < 5 * tick_frames;) {
                if (frame == timing.on) {
                    REQUIRE_EQ(core->queueNoteOn(track, 60, {}, true), true);
                }
                if (frame == timing.off) {
                    REQUIRE_EQ(session.queueKeyOff(track, timing.off > timing.on), true);
                    if (timing.key_on >= frame && timing.key_on != 0) {
                        REQUIRE_EQ(session.hasRealtimeWork(), true);
                        REQUIRE_EQ(session.noteStartGeneration(track), 0U);
                    }
                }
                const auto next_tick = (frame / tick_frames + 1) * tick_frames;
                auto next = next_tick;
                if (timing.on > frame) next = std::min(next, timing.on);
                if (timing.off > frame) next = std::min(next, timing.off);
                const auto rendered = core->render(std::span(pcm).first((next - frame) * 2));
                REQUIRE_EQ(rendered.ok(), true);
                REQUIRE_EQ(rendered.frames, next - frame);
                if (frame % tick_frames == 0) {
                    REQUIRE_EQ(rendered.tick_result.tick, frame / tick_frames);
                    for (const auto& write : session.writes()) {
                        if (write.track != track || write.chip != chip) continue;
                        REQUIRE_EQ(write.tick, frame / tick_frames);
                        const bool on = track == 0
                            ? write.reason == WriteReason::Volume && write.address == 8 && write.value == 15
                            : write.reason == WriteReason::KeyOn
                                && (track == 3 ? write.port == 3 && (write.value & 1) != 0
                                               : write.address == 0x20 && (write.value & 0x10) != 0);
                        const bool off = track == 0
                            ? write.reason == WriteReason::Volume && write.address == 8 && write.value == 0
                            : track == 3
                                ? write.reason == WriteReason::Volume && write.port == 2
                                    && write.address == 0 && write.value == 0
                                : write.reason == WriteReason::KeyOff && write.address == 0x20
                                    && (write.value & 0x10) == 0;
                        if (on) {
                            REQUIRE_EQ(timing.key_on != 0 && frame >= timing.key_on && frame < timing.key_off, true);
                            if (key_on_frame == 0) key_on_frame = frame;
                        }
                        if (off && key_on_frame != 0) {
                            REQUIRE_EQ(frame, timing.key_off);
                            key_off_frame = frame;
                        }
                    }
                    if (timing.key_off != 0 && frame >= timing.key_off) {
                        REQUIRE_EQ(session.hasRealtimeWork(), false);
                    }
                }
                if (next == next_tick) {
                    REQUIRE_EQ(core->takeOpllScopeFrame(*scope), true);
                    REQUIRE_EQ(scope->captured_track_mask, 1U << track);
                    REQUIRE_EQ(scope->sample_end, next_tick);
                    float peak = 0;
                    for (float sample : scope->physical_samples[track]) {
                        peak = std::max(peak, std::abs(sample));
                    }
                    if (timing.key_on == 0 || next_tick <= timing.key_on) {
                        REQUIRE_EQ(peak < 0.00001F, true);
                    } else if (next_tick <= timing.key_off) {
                        REQUIRE_EQ(peak > 0.001F, true);
                        held_peak = std::max(held_peak, peak);
                    }
                }
                frame = next;
            }
            REQUIRE_EQ(key_on_frame, timing.key_on);
            REQUIRE_EQ(key_off_frame, timing.key_off);
            const auto generation = session.noteStartGeneration(track);
            REQUIRE_EQ(generation, timing.key_on == 0 ? 0U : 1U);
            REQUIRE_EQ(session.hasRealtimeWork(), false);
            std::cout << "short_note_tick track=" << +track
                      << " input_on=" << timing.on << " input_off=" << timing.off
                      << " key_on_frame=" << key_on_frame << " key_off_frame=" << key_off_frame
                      << " physical_pcm_peak=" << held_peak << " generation=" << generation << '\n';
        }
    }
}

void testDirectShortNoteCancellationAndRetrigger() {
    enum class AfterOff { Cancel, Mute, Reset, Retrigger, Fault };
    for (const auto action :
         {AfterOff::Cancel, AfterOff::Mute, AfterOff::Reset, AfterOff::Retrigger, AfterOff::Fault}) {
        auto core = std::make_unique<EngineCore>();
        auto& session = core->session();
        session.gateUntilNoteOn();
        REQUIRE_EQ(session.setSequenceEnvelope(0, action == AfterOff::Fault
                    ? std::vector<std::uint8_t>{0x40, 0x60}
                    : std::vector<std::uint8_t>{0x40, 0x0F, 0x60}), true);
        std::array<float, TickClock::kFramesPerTick * 2> pcm{};
        REQUIRE_EQ(core->render(std::span(pcm).first(200)).ok(), true);
        REQUIRE_EQ(core->queueNoteOn(0, 60, {}, true), true);
        REQUIRE_EQ(core->render(std::span(pcm).first(200)).ok(), true);
        REQUIRE_EQ(session.queueKeyOff(0, true), true);
        REQUIRE_EQ(session.hasRealtimeWork(), true);
        switch (action) {
        case AfterOff::Cancel:
            static_cast<void>(session.cancelPendingShortNotes(1U));
            break;
        case AfterOff::Mute:
            REQUIRE_EQ(session.forceMuteTrack(0), true);
            break;
        case AfterOff::Reset:
            core->hardReset();
            break;
        case AfterOff::Retrigger:
            REQUIRE_EQ(core->queueNoteOn(0, 67, {}, true), true);
            break;
        case AfterOff::Fault:
            break;
        }
        REQUIRE_EQ(core->render(std::span(pcm).first(1200)).ok(), true);
        for (int tick = 0; tick < 2; ++tick) {
            REQUIRE_EQ(core->render(pcm).ok(), true);
        }
        const auto peak = std::ranges::any_of(pcm, [](float sample) {
            return std::abs(sample) > 0.001F;
        });
        REQUIRE_EQ(peak, action == AfterOff::Retrigger);
        const auto expected_onsets =
            action == AfterOff::Retrigger || action == AfterOff::Fault ? 1U : 0U;
        REQUIRE_EQ(session.noteStartGeneration(0), expected_onsets);
        REQUIRE_EQ(session.hasRealtimeWork(), action == AfterOff::Retrigger);
        REQUIRE_EQ(session.sequenceFaulted(0), action == AfterOff::Fault);
        if (action == AfterOff::Retrigger) {
            REQUIRE_EQ(session.queueKeyOff(0), true);
            REQUIRE_EQ(core->render(pcm).ok(), true);
            REQUIRE_EQ(session.hasRealtimeWork(), false);
        }
    }
}

void testDirectRateShortNoteRequiresPositiveLength() {
    struct Input {
        bool direct;
        bool positive_length;
    };
    for (const auto input : {Input{true, false}, Input{true, true}}) {
        auto core = std::make_unique<EngineCore>();
        auto& session = core->session();
        session.gateUntilNoteOn();
        REQUIRE_EQ(session.setRateEnvelope(0, {255, 0, 0, 255, 0, 255}), true);
        std::array<float, TickClock::kFramesPerTick * 2> pcm{};
        REQUIRE_EQ(core->render(std::span(pcm).first(200)).ok(), true);
        REQUIRE_EQ(core->queueNoteOn(0, 60, {}, input.direct), true);
        if (input.positive_length) {
            REQUIRE_EQ(core->render(std::span(pcm).first(200)).ok(), true);
        }
        REQUIRE_EQ(session.queueKeyOff(0, input.positive_length), true);
        const auto remaining_frames = TickClock::kFramesPerTick - (input.positive_length ? 200 : 100);
        REQUIRE_EQ(core->render(std::span(pcm).first(remaining_frames * 2)).ok(), true);
        REQUIRE_EQ(session.noteStartGeneration(0), 0U);
        REQUIRE_EQ(core->render(pcm).ok(), true);
        const bool audible = std::ranges::any_of(pcm, [](float sample) {
            return std::abs(sample) > 0.001F;
        });
        const bool rescued = input.direct && input.positive_length;
        REQUIRE_EQ(audible, rescued);
        REQUIRE_EQ(session.noteStartGeneration(0), rescued ? 1U : 0U);
        if (!rescued) REQUIRE_EQ(session.hasRealtimeWork(), false);
    }
}

void testOneCountSustainLoopFormatsHoldInsideBrackets() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {
        .length_counts = 2,
        .loop_start_count = 1,
        .loop_end_count = 2,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 15, 0, 2},
    };
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body.find("[]") == std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("[.f.]") != std::string::npos, true);
}

void testCompositeSequenceLanesLoopIndependently() {
    TrackRuntime runtime;
    REQUIRE_EQ(
        runtime.setCompositeSequenceEnvelopes(
            {0x40, 0x01, 0xE1, 0x01, 0x02, 0x60},
            {0x40, 0x12, 0x01, 0xE0, 0x02, 0x60},
            {0x40, 0x10, 0x02, 0xE0, 0x03, 0x60}),
        true);
    runtime.resetForKeyOn();
    EventBuffer events(32);

    REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
    REQUIRE_EQ(events.size(), static_cast<std::size_t>(3));
    REQUIRE_EQ(events.events()[0].kind, MeaningEventKind::Patch);
    REQUIRE_EQ(events.events()[0].arg0, 2);
    REQUIRE_EQ(events.events()[1].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(events.events()[1].arg0, 1);
    REQUIRE_EQ(events.events()[2].kind, MeaningEventKind::Volume);
    REQUIRE_EQ(events.events()[2].arg0, 1);

    events.clear();
    REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
    REQUIRE_EQ(events.size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(events.events()[0].kind, MeaningEventKind::Volume);
    REQUIRE_EQ(events.events()[0].arg0, 1);

    events.clear();
    REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
    REQUIRE_EQ(events.size(), static_cast<std::size_t>(2));
    REQUIRE_EQ(events.events()[0].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(events.events()[1].kind, MeaningEventKind::Volume);
    REQUIRE_EQ(events.events()[1].arg0, 2);

    events.clear();
    REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
    REQUIRE_EQ(events.size(), static_cast<std::size_t>(2));
    REQUIRE_EQ(events.events()[0].kind, MeaningEventKind::Patch);
    REQUIRE_EQ(events.events()[1].kind, MeaningEventKind::Volume);
    REQUIRE_EQ(events.events()[1].arg0, 1);
}

void testRateEnvelopeNativePhases() {
    RateEnvelopeRuntime runtime({
        .attack_level = 100,
        .attack_rate = 100,
        .decay_rate = 30,
        .sustain_level = 180,
        .sustain_rate = 20,
        .release_rate = 40,
    });
    REQUIRE_EQ(runtime.level(), static_cast<std::uint8_t>(100));
    REQUIRE_EQ(runtime.processTick().arg0, 200);
    REQUIRE_EQ(runtime.processTick().arg0, 255);
    REQUIRE_EQ(runtime.phase(), RatePhase::Decay);
    REQUIRE_EQ(runtime.processTick().arg0, 225);
    REQUIRE_EQ(runtime.processTick().arg0, 195);
    REQUIRE_EQ(runtime.processTick().arg0, 180);
    REQUIRE_EQ(runtime.phase(), RatePhase::Sustain);
    REQUIRE_EQ(runtime.processTick().arg0, 160);
    runtime.keyOff();
    const auto released = runtime.processTick();
    REQUIRE_EQ(released.arg0, 120);
    REQUIRE_EQ(released.arg1, 7);
    REQUIRE_EQ(runtime.phase(), RatePhase::Release);
}

void testRateEnvelopeTestRateQuantizedKeyOff() {
    RateEnvelopeRuntime runtime({
        .attack_level = 0,
        .attack_rate = 64,
        .decay_rate = 32,
        .sustain_level = 128,
        .sustain_rate = 8,
        .release_rate = 16,
    });
    const std::array<int, 8> on_volumes{4, 8, 12, 15, 13, 11, 9, 8};
    for (const auto volume : on_volumes) {
        REQUIRE_EQ(runtime.processTick().arg1, volume);
    }
    runtime.keyOff(true);
    const std::array<int, 8> release_volumes{7, 6, 5, 4, 3, 2, 1, 0};
    for (const auto volume : release_volumes) {
        REQUIRE_EQ(runtime.processTick().arg1, volume);
    }
}

void testTraceRateEnvelopePreviewKeyOff() {
    // Keep sustain above 0 at the 1s preview key-off (SR=8 would hit 0 first).
    const RateEnvelopeDefinition definition{
        .attack_level = 0,
        .attack_rate = 64,
        .decay_rate = 32,
        .sustain_level = 200,
        .sustain_rate = 1,
        .release_rate = 40,
    };
    const auto with_release =
        mgstc::engine::traceRateEnvelope(definition, 15, true);
    const auto hardware_key_off =
        mgstc::engine::traceRateEnvelope(definition, 15, false);
    REQUIRE_EQ(with_release.valid, true);
    REQUIRE_EQ(hardware_key_off.valid, true);
    REQUIRE_EQ(
        mgstc::engine::RateEnvelopeTrace::kKeyOffSeconds * 2.0F,
        mgstc::engine::RateEnvelopeTrace::kDurationSeconds);
    const auto last = static_cast<float>(
        mgstc::engine::RateEnvelopeTrace::kPointCount - 1);
    auto index_at = [last](float seconds) {
        return static_cast<std::size_t>(std::lround(
            (seconds / mgstc::engine::RateEnvelopeTrace::kDurationSeconds)
            * last));
    };
    const auto before = index_at(0.9F);
    const auto after = index_at(1.5F);
    REQUIRE_EQ(with_release.level[before] > 0.0F, true);
    REQUIRE_EQ(
        with_release.level[after] < hardware_key_off.level[after],
        true);
}

void testRateEnvelopeHandleDragUpdatesCoupledParams() {
    using namespace mgstc::engine;
    RateEnvelopeDefinition definition{
        .attack_level = 0,
        .attack_rate = 64,
        .decay_rate = 32,
        .sustain_level = 128,
        .sustain_rate = 0,
        .release_rate = 16,
    };
    const auto layout = rateEnvelopeHandleLayout(definition, true);
    REQUIRE_EQ(layout.handles[0].level, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(layout.handles[1].available, true);
    REQUIRE_EQ(layout.handles[1].level, static_cast<std::uint8_t>(255));
    REQUIRE_EQ(layout.handles[2].level, static_cast<std::uint8_t>(128));
    REQUIRE_EQ(layout.handles[3].level, static_cast<std::uint8_t>(128));
    REQUIRE_EQ(layout.handles[4].available, true);

    const auto raised_start = applyRateEnvelopeHandleDrag(
        definition,
        RateEnvelopeHandleKind::AttackStart,
        0.0F,
        80,
        true);
    REQUIRE_EQ(raised_start.attack_level, static_cast<std::uint8_t>(80));
    REQUIRE_EQ(raised_start.attack_rate, definition.attack_rate);

    const auto slower_attack = applyRateEnvelopeHandleDrag(
        definition,
        RateEnvelopeHandleKind::AttackPeak,
        0.2F,
        255,
        true);
    REQUIRE_EQ(slower_attack.attack_rate < definition.attack_rate, true);
    REQUIRE_EQ(slower_attack.attack_level, definition.attack_level);

    const auto decay = applyRateEnvelopeHandleDrag(
        definition,
        RateEnvelopeHandleKind::DecayEnd,
        0.25F,
        180,
        true);
    REQUIRE_EQ(decay.sustain_level, static_cast<std::uint8_t>(180));
    REQUIRE_EQ(decay.decay_rate > 0, true);

    const auto sustain_drop = applyRateEnvelopeHandleDrag(
        definition,
        RateEnvelopeHandleKind::KeyOff,
        1.0F,
        40,
        true);
    REQUIRE_EQ(sustain_drop.sustain_rate > 0, true);
    REQUIRE_EQ(sustain_drop.sustain_level, definition.sustain_level);

    const auto slower_release = applyRateEnvelopeHandleDrag(
        definition,
        RateEnvelopeHandleKind::ReleaseEnd,
        1.8F,
        0,
        true);
    REQUIRE_EQ(slower_release.release_rate < definition.release_rate, true);
    REQUIRE_EQ(slower_release.release_rate > 0, true);

    const auto opll_layout = rateEnvelopeHandleLayout(definition, false);
    REQUIRE_EQ(opll_layout.handles[4].available, false);
}

void testSeedDefaultLayerTimbreOpllViolinAndSccTriangle() {
    using namespace mgstc::engine;
    CompositeLayer opll;
    opll.source = TimbreSource::Opll;
    seedDefaultLayerTimbre(opll);
    REQUIRE_EQ(opll.base_opll_rom.has_value(), true);
    REQUIRE_EQ(*opll.base_opll_rom, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(opll.base_timbre.has_value(), false);

    CompositeLayer scc;
    scc.source = TimbreSource::Scc;
    seedDefaultLayerTimbre(scc);
    REQUIRE_EQ(scc.base_timbre.has_value(), true);
    REQUIRE_EQ(scc.base_timbre->library_id, kSccTrianglePresetLibraryId);
    REQUIRE_EQ(scc.base_timbre->name, std::string("Triangle"));
    const auto expected = generateSccPreset(
        SccWavePreset::Triangle, SccHarmonic::One);
    for (std::size_t index = 0; index < expected.size(); ++index) {
        REQUIRE_EQ(
            scc.base_timbre->scc_waveform[index],
            static_cast<std::uint8_t>(expected[index]));
    }

    CompositeLayer psg;
    psg.source = TimbreSource::Psg;
    seedDefaultLayerTimbre(psg);
    REQUIRE_EQ(psg.base_timbre.has_value(), false);
}

void testRateEnvelopeMgscModeNoiseRoundTrip() {
    using namespace mgstc::engine;
    auto original = defaultCompositeTimbre();
    auto& psg = original.layers[0];
    psg.volume_envelope.kind = EnvelopeKind::Rate;
    psg.name = "envelope name";
    seedDefaultRateEnvelope(psg.volume_envelope.rate, TimbreSource::Psg);
    psg.volume_envelope.rate.tone_mode = 3;
    psg.volume_envelope.rate.noise = 17;
    original.layers.resize(1);
    auto scc = defaultCompositeTimbre().layers[1];
    scc.volume_envelope.kind = EnvelopeKind::Rate;
    scc.name = "SCC Ch.1";
    scc.base_timbre = SavedTimbreReference{
        .name = "SCC snapshot",
        .source = TimbreSource::Scc,
    };
    seedDefaultRateEnvelope(scc.volume_envelope.rate, TimbreSource::Scc);
    scc.volume_envelope.rate.tone_mode = 2;
    scc.volume_envelope.rate.noise = 9;
    const auto psg_def = formatMgsRateDefinition(psg, 0);
    REQUIRE_EQ(psg_def.find("@r0 = { 3, 17, ") != std::string::npos, true);
    REQUIRE_EQ(psg_def.find(" } ; envelope name") != std::string::npos, true);
    const auto scc_def = formatMgsRateDefinition(scc, 1);
    REQUIRE_EQ(scc_def.find("@r1 = { 0, 0, ") != std::string::npos, true);
    REQUIRE_EQ(scc_def.find(" } ; SCC Ch.1") != std::string::npos, true);
    const auto formatted = formatMgsComposite(original);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.source.find("@r0") != std::string::npos, true);
    const auto parsed = parseMgsComposite(formatted.source);
    REQUIRE_EQ(parsed.valid(), true);
    REQUIRE_EQ(parsed.timbre.layers.size(), 1U);
    REQUIRE_EQ(
        parsed.timbre.layers[0].volume_envelope.kind, EnvelopeKind::Rate);
    REQUIRE_EQ(parsed.timbre.layers[0].volume_envelope.rate.tone_mode, 3);
    REQUIRE_EQ(parsed.timbre.layers[0].volume_envelope.rate.noise, 17);
}

void testCompositeRateEnvelopeFormat18RoundTrip() {
    using namespace mgstc::engine;
    auto composite = defaultCompositeTimbre();
    composite.layers[0].volume_envelope.kind = EnvelopeKind::Rate;
    seedDefaultRateEnvelope(
        composite.layers[0].volume_envelope.rate, TimbreSource::Psg);
    composite.layers[0].volume_envelope.rate.tone_mode = 2;
    composite.layers[0].volume_envelope.rate.noise = 11;
    CompositeTimbreLibrary library;
    const auto id = library.add(composite, 1);
    std::string error;
    auto loaded = CompositeTimbreLibrary::deserialize(
        library.serialize(), &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    const auto* found = loaded->find(id);
    REQUIRE_EQ(found != nullptr, true);
    REQUIRE_EQ(found->timbre.format_version, CompositeTimbre::kFormatVersion);
    REQUIRE_EQ(
        found->timbre.layers[0].volume_envelope.kind, EnvelopeKind::Rate);
    REQUIRE_EQ(found->timbre.layers[0].volume_envelope.rate.tone_mode, 2);
    REQUIRE_EQ(found->timbre.layers[0].volume_envelope.rate.noise, 11);
}

void testOpllKeyOffDoesNotStartSoftwareRelease() {
    RateEnvelopeRuntime runtime({
        .attack_level = 255,
        .attack_rate = 0,
        .decay_rate = 0,
        .sustain_level = 255,
        .sustain_rate = 10,
        .release_rate = 20,
    });
    REQUIRE_EQ(runtime.processTick().arg0, 255);
    REQUIRE_EQ(runtime.processTick().arg0, 255);
    REQUIRE_EQ(runtime.phase(), RatePhase::Sustain);
    runtime.keyOff(false);
    REQUIRE_EQ(runtime.processTick().arg0, 245);
    REQUIRE_EQ(runtime.phase(), RatePhase::Sustain);
}

void testVolumeCombination() {
    using mgstc::engine::sequenceOutputVolume;
    REQUIRE_EQ(sequenceOutputVolume(15, 15), 15);
    REQUIRE_EQ(sequenceOutputVolume(12, 10), 7);
    REQUIRE_EQ(sequenceOutputVolume(4, 8), 0);
    REQUIRE_EQ(sequenceOutputVolume(15, 13), 13);
    REQUIRE_EQ(sequenceOutputVolume(12, 13), 10);
    REQUIRE_EQ(sequenceOutputVolume(15, 3), 3);
    REQUIRE_EQ(sequenceOutputVolume(12, 3), 0);
    REQUIRE_EQ(sequenceOutputVolume(15, 12, 2, 1), 9);
}

void testChipVolumeLaneAmplitude() {
    using mgstc::engine::TimbreSource;
    using mgstc::engine::chipVolumeAmplitude;
    using mgstc::engine::chipVolumeFromAmplitude;

    REQUIRE_EQ(chipVolumeAmplitude(TimbreSource::Opll, 15) > 0.99F, true);
    const auto opll_15 = chipVolumeAmplitude(TimbreSource::Opll, 15);
    const auto opll_14 = chipVolumeAmplitude(TimbreSource::Opll, 14);
    REQUIRE_EQ(opll_15 - opll_14 > 0.20F, true);
    REQUIRE_EQ(
        chipVolumeAmplitude(TimbreSource::Scc, 14)
            == chipVolumeAmplitude(TimbreSource::Scc, 15) * (14.0F / 15.0F),
        true);
    REQUIRE_EQ(
        chipVolumeFromAmplitude(
            TimbreSource::Opll,
            chipVolumeAmplitude(TimbreSource::Opll, 11)),
        11);
    REQUIRE_EQ(
        chipVolumeFromAmplitude(
            TimbreSource::Psg,
            chipVolumeAmplitude(TimbreSource::Psg, 8)),
        8);
    REQUIRE_EQ(chipVolumeFromAmplitude(TimbreSource::Scc, 0.0F), 0);
    REQUIRE_EQ(chipVolumeFromAmplitude(TimbreSource::Scc, 1.0F), 15);

    const int lane_h = mgstc::engine::chipVolumeLaneMinPixels();
    REQUIRE_EQ(lane_h >= 15, true);
    for (const auto source : {
             TimbreSource::Psg, TimbreSource::Scc, TimbreSource::Opll}) {
        const float step = mgstc::engine::chipVolumeMinAmplitudeStep(source);
        REQUIRE_EQ(step * static_cast<float>(lane_h) >= 0.999F, true);
    }

    constexpr int kEditVolumeLaneH = 265;
    constexpr int kEditVolumeLaneH75 = 199; // round(265 * 0.75)
    for (const int height : {kEditVolumeLaneH, kEditVolumeLaneH75}) {
        for (const auto source : {
                 TimbreSource::Psg, TimbreSource::Scc, TimbreSource::Opll}) {
            const auto table =
                mgstc::engine::chipVolumeDisplayPixelsTable(source, height);
            REQUIRE_EQ(table[15] <= height, true);
            REQUIRE_EQ(table[0] >= 0, true);
            for (int volume = 1; volume <= 15; ++volume) {
                REQUIRE_EQ(
                    table[static_cast<std::size_t>(volume)]
                        > table[static_cast<std::size_t>(volume - 1)],
                    true);
            }
            bool seen[16]{};
            for (int row = 0; row < height; ++row) {
                const float centre = static_cast<float>(row) + 0.5F;
                const int value = mgstc::engine::chipVolumeFromDisplayPixels(
                    source, centre, height);
                REQUIRE_EQ(value >= 0 && value <= 15, true);
                seen[static_cast<std::size_t>(value)] = true;
            }
            for (int volume = 0; volume <= 15; ++volume) {
                REQUIRE_EQ(seen[static_cast<std::size_t>(volume)], true);
                REQUIRE_EQ(
                    mgstc::engine::chipVolumeFromDisplayPixels(
                        source,
                        mgstc::engine::chipVolumeDisplayPixelsFromBottom(
                            source, volume, height),
                        height),
                    volume);
            }
            const int quiet_gap = table[1] - table[0];
            const int loud_gap = table[15] - table[14];
            REQUIRE_EQ(quiet_gap >= 1, true);
            REQUIRE_EQ(loud_gap >= quiet_gap, true);
        }
    }
}

void testChipSpecificVolumeMapping() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(16);

    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            0,
            {0, MeaningEventKind::Volume, 12, 0},
            7,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            3,
            {0, MeaningEventKind::Volume, 11, 0},
            7,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            8,
            {0, MeaningEventKind::Volume, 10, 0},
            7,
            output),
        MapError::None);

    REQUIRE_EQ(
        std::vector<RegisterWrite>(
            output.writes().begin(),
            output.writes().end()),
        std::vector<RegisterWrite>({
            {7, 0, ChipId::Psg, 0, 8, 12, 0, WriteReason::Volume},
            {7, 1, ChipId::Scc, 2, 0, 11, 3, WriteReason::Volume},
            {7, 2, ChipId::Opll, 0, 0x30, 5, 8, WriteReason::Volume},
        }));
}

void testMgsdrvNoteTables() {
    constexpr std::array<std::uint16_t, 12> psg_scc_octave_one{
        0x0D5D, 0x0C9C, 0x0BE7, 0x0B3C,
        0x0A9B, 0x0A02, 0x0973, 0x08EB,
        0x086B, 0x07F2, 0x0780, 0x0714,
    };
    constexpr std::array<std::uint16_t, 12> opll_f_numbers{
        0x0AC, 0x0B6, 0x0C2, 0x0CD,
        0x0D9, 0x0E6, 0x0F4, 0x102,
        0x111, 0x122, 0x133, 0x145,
    };
    NotePitch pitch{};
    for (std::uint8_t octave = 0; octave < 8; ++octave) {
        for (std::uint8_t semitone = 0; semitone < 12; ++semitone) {
            const auto note = static_cast<std::uint8_t>(
                24 + octave * 12 + semitone);
            REQUIRE_EQ(notePitch(note, pitch), true);
            REQUIRE_EQ(
                pitch.psg_scc_period,
                static_cast<std::uint16_t>(
                    psg_scc_octave_one[semitone] >> octave));
            REQUIRE_EQ(
                pitch.opll.f_number,
                opll_f_numbers[semitone]);
            REQUIRE_EQ(pitch.opll.block, octave);
        }
    }

    REQUIRE_EQ(notePitch(23, pitch), false);
    REQUIRE_EQ(notePitch(120, pitch), false);
}

void testSccAdapterPlaysLabeledC4Near261Hz() {
    // MGSDRV period for MIDI 60 must yield ~C4 when the SCC core runs at
    // the MSX master clock (not master/2).
    NotePitch pitch{};
    REQUIRE_EQ(notePitch(60, pitch), true);
    mgstc::engine::SccAdapter scc;
    REQUIRE_EQ(scc.valid(), true);
    scc.reset();
    for (std::uint8_t index = 0; index < 32; ++index) {
        const auto sample = static_cast<std::uint8_t>(std::lround(
            127.0
            * std::sin(
                2.0 * std::numbers::pi * static_cast<double>(index)
                / 32.0)));
        REQUIRE_EQ(scc.write(0, index, sample), true);
    }
    REQUIRE_EQ(
        scc.write(1, 0, static_cast<std::uint8_t>(pitch.psg_scc_period & 0xFF)),
        true);
    REQUIRE_EQ(
        scc.write(
            1,
            1,
            static_cast<std::uint8_t>((pitch.psg_scc_period >> 8) & 0x0F)),
        true);
    REQUIRE_EQ(scc.write(2, 0, 15), true);
    REQUIRE_EQ(scc.write(3, 0, 1), true);
    for (int index = 0; index < 2000; ++index) {
        static_cast<void>(scc.renderSample());
    }
    std::vector<float> samples;
    samples.reserve(8000);
    for (int index = 0; index < 8000; ++index) {
        samples.push_back(scc.renderSample());
    }
    int first = -1;
    int period = 0;
    for (int index = 1; index < static_cast<int>(samples.size()); ++index) {
        if (samples[static_cast<std::size_t>(index - 1)] <= 0.0F
            && samples[static_cast<std::size_t>(index)] > 0.0F) {
            if (first < 0) {
                first = index;
            } else {
                period = index - first;
                break;
            }
        }
    }
    REQUIRE_EQ(period > 0, true);
    const float hz = 48000.0F / static_cast<float>(period);
    REQUIRE_EQ(hz > 250.0F, true);
    REQUIRE_EQ(hz < 275.0F, true);
}

void testRuntimePsgNoteOnOrderMatchesObservedBoundary() {
    RuntimeSession session(32, 32);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0xA3, 0x87, 0x12, 0x03, 0x0F}), true);
    REQUIRE_EQ(session.setPsgToneNoise(0, 2, 5), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);

    const auto writes = session.writes();
    REQUIRE_EQ(writes.size(), static_cast<std::size_t>(9));
    const std::vector<std::pair<int, int>> actual{
        {writes[0].address, writes[0].value},
        {writes[1].address, writes[1].value},
        {writes[2].address, writes[2].value},
        {writes[3].address, writes[3].value},
        {writes[4].address, writes[4].value},
        {writes[5].address, writes[5].value},
        {writes[6].address, writes[6].value},
        {writes[7].address, writes[7].value},
        {writes[8].address, writes[8].value},
    };
    REQUIRE_EQ(
        actual,
        std::vector<std::pair<int, int>>({
            {7, 0xB1},
            {6, 5},
            {0, 0xAB},
            {1, 0x01},
            {7, 0xB0},
            {6, 7},
            {0, 0xA8},
            {1, 0x01},
            {8, 15},
        }));
}

void testRuntimeTrackMicroDetuneMatchesObservedVgm() {
    const auto pitch_registers = [](
        std::uint8_t track,
        std::uint8_t midi_note,
        std::int32_t micro) {
        RuntimeSession session(32, 64);
        REQUIRE_EQ(session.setTrackDetune(track, 0, micro), true);
        REQUIRE_EQ(session.queueNoteOn(track, midi_note), true);
        REQUIRE_EQ(session.processTick().ok(), true);

        int low = -1;
        int high = -1;
        for (const auto& write : session.writes()) {
            if (write.track != track) {
                continue;
            }
            const bool frequency_write =
                write.reason == WriteReason::Frequency;
            const bool opll_key_pitch =
                write.chip == ChipId::Opll
                && write.address == 0x20
                && write.reason == WriteReason::KeyOn;
            if (!frequency_write && !opll_key_pitch) {
                continue;
            }
            if ((write.chip == ChipId::Opll && write.address == 0x10)
                || (write.chip != ChipId::Opll
                    && (write.address % 2) == 0)) {
                low = write.value;
            } else {
                high = write.value;
            }
        }
        REQUIRE_EQ(low >= 0, true);
        REQUIRE_EQ(high >= 0, true);
        return low | (high << 8);
    };

    constexpr std::array<std::int32_t, 8> psg_scc_values{
        30, -30, 110, -110, 10'000, -10'000, 1'000, -1'000};
    constexpr std::array<int, 8> psg_scc_expected{
        0x01AF, 0x01A7, 0x01B9, 0x019D,
        0x068D, 0x1CC9, 0x0228, 0x012E};
    for (const auto track : {std::uint8_t{0}, std::uint8_t{3}}) {
        for (std::size_t i = 0; i < psg_scc_values.size(); ++i) {
            REQUIRE_EQ(
                pitch_registers(track, 60, psg_scc_values[i]),
                psg_scc_expected[i]);
        }
    }

    // blank(2).vgm: o4c on PSG/SCC. `@\-5`/`@\-60`/`@\-100` are the values
    // the former 1/8 rounding got wrong even at C4.
    constexpr std::array<std::int32_t, 28> psg_scc_blank_values{
        0, 1, 2, 5, 10, 30, 60, 90, 100, 150, 175, 200, 222, 255,
        0, -1, -2, -5, -10, -30, -60, -90, -100, -150, -175, -200, -222,
        -255};
    constexpr std::array<int, 28> psg_scc_blank_expected{
        0x01AB, 0x01AB, 0x01AB, 0x01AC, 0x01AC, 0x01AF, 0x01B3,
        0x01B6, 0x01B8, 0x01BE, 0x01C1, 0x01C4, 0x01C7, 0x01CB,
        0x01AB, 0x01AB, 0x01AB, 0x01AB, 0x01AA, 0x01A7, 0x01A4,
        0x01A0, 0x019F, 0x0198, 0x0195, 0x0192, 0x018F, 0x018B};
    for (const auto track : {std::uint8_t{0}, std::uint8_t{3}}) {
        for (std::size_t i = 0; i < psg_scc_blank_values.size(); ++i) {
            REQUIRE_EQ(
                pitch_registers(track, 60, psg_scc_blank_values[i]),
                psg_scc_blank_expected[i]);
        }
    }

    // Same `@\30` is not a constant period offset across octaves.
    REQUIRE_EQ(pitch_registers(0, 48, 30), 0x035E);
    REQUIRE_EQ(pitch_registers(0, 72, 30), 0x00D7);

    constexpr std::array<std::int32_t, 8> opll_values{
        10, 40, 70, 90, 130, 160, 200, 255};
    constexpr std::array<int, 8> opll_expected{
        0x16AC, 0x16AD, 0x16AE, 0x16AF,
        0x16B1, 0x16B2, 0x16B3, 0x16B6};
    for (std::size_t i = 0; i < opll_values.size(); ++i) {
        REQUIRE_EQ(
            pitch_registers(8, 60, opll_values[i]),
            opll_expected[i]);
    }

    constexpr std::array<std::int32_t, 14> opll_blank_values{
        0, 1, 2, 5, 10, 30, 60, 90, 100, 150, 175, 200, 222, 255};
    constexpr std::array<int, 14> opll_blank_expected{
        0x16AC, 0x16AC, 0x16AC, 0x16AC, 0x16AC, 0x16AD, 0x16AE,
        0x16AF, 0x16AF, 0x16B1, 0x16B2, 0x16B3, 0x16B4, 0x16B6};
    for (std::size_t i = 0; i < opll_blank_values.size(); ++i) {
        REQUIRE_EQ(
            pitch_registers(8, 60, opll_blank_values[i]),
            opll_blank_expected[i]);
    }

    // floor(d*(n+1)/256) vs floor(n*d/255) differs at n=25 on C.
    REQUIRE_EQ(pitch_registers(8, 60, 25), 0x16AD);
    // B uses span 17, not the doubled-C step of 19.
    REQUIRE_EQ(pitch_registers(8, 71, 255), 0x1756);
}

#if MGSTC_HAS_PRIVATE_MGSDRV_FIXTURE
void testRuntimeBoundaryWritesMatchVgmFixture() {
    const auto fixture = std::filesystem::path(MGSTC_SOURCE_DIR)
        / "tests"
        / "fixtures"
        / "mgsdrv_selftest"
        / "TEST_BOUNDARY.VGM";
    const auto golden = ayWritesInFrame(fixture, 1);

    RuntimeSession session(32, 32);
    REQUIRE_EQ(
        session.setSequenceEnvelope(
            0,
            {0xA3, 0x87, 0x12, 0x03, 0xEF, 0x02,
             0x20, 0x04, 0xE8, 0x02, 0x00}),
        true);
    REQUIRE_EQ(session.setPsgToneNoise(0, 2, 5), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);

    std::vector<std::pair<int, int>> actual;
    for (const auto& write : session.writes()) {
        if (write.chip == ChipId::Psg) {
            actual.emplace_back(write.address, write.value);
        }
    }
    REQUIRE_EQ(actual, golden);
}
#endif

void testRuntimeSccKeyMaskPreservesOtherChannels() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(session.queueNoteOn(3, 60), true);
    REQUIRE_EQ(session.queueNoteOn(4, 64), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes()[2].port, static_cast<std::uint8_t>(3));
    REQUIRE_EQ(session.writes()[2].value, static_cast<std::uint8_t>(0x01));
    REQUIRE_EQ(session.writes()[5].port, static_cast<std::uint8_t>(3));
    REQUIRE_EQ(session.writes()[5].value, static_cast<std::uint8_t>(0x03));

    REQUIRE_EQ(session.queueKeyOff(3), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    // MGSDRV `k` decays software volume; SCC key bits stay on so the other
    // channel keeps sounding.
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].chip, ChipId::Scc);
    REQUIRE_EQ(session.writes()[0].port, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(session.writes()[0].reason, WriteReason::Volume);
}

void testRuntimeSccRateEnvelopeKeepsGateDuringRelease() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(
        session.setRateEnvelope(
            3,
            {
                .attack_level = 255,
                .attack_rate = 0,
                .decay_rate = 0,
                .sustain_level = 255,
                .sustain_rate = 0,
                .release_rate = 64,
            }),
        true);
    REQUIRE_EQ(session.queueNoteOn(3, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.processTick().ok(), true);

    REQUIRE_EQ(session.queueKeyOff(3), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].chip, ChipId::Scc);
    REQUIRE_EQ(session.writes()[0].port, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(session.writes()[0].reason, WriteReason::Volume);
    REQUIRE_EQ(session.writes()[0].value > 0, true);
}

// Check the physical register, including zero writes that a silence-only test misses.
void requireRuntimeRateVolume(
    const RuntimeSession& session, std::uint8_t track, std::uint8_t expected) {
    const bool psg = track < 3;
    int matches = 0;
    for (const auto& write : session.writes()) {
        if (write.track != track || write.reason != WriteReason::Volume) {
            continue;
        }
        REQUIRE_EQ(write.chip, psg ? ChipId::Psg : ChipId::Scc);
        REQUIRE_EQ(write.port, psg ? 0 : 2);
        REQUIRE_EQ(write.address, psg ? 8 + track : track - 3);
        REQUIRE_EQ(write.value, expected);
        ++matches;
    }
    REQUIRE_EQ(matches, 1);
}

void testRuntimeRateReleaseQuiescesGatedTracks() {
    constexpr RateEnvelopeDefinition envelope{
        .attack_level = 255, .sustain_level = 255, .release_rate = 64,
    };
    for (const auto track : {std::uint8_t{0}, std::uint8_t{3}}) {
        RuntimeSession gated(16, 32);
        RuntimeSession reference(16, 32);
        gated.gateUntilNoteOn();
        for (auto* session : {&gated, &reference}) {
            REQUIRE_EQ(session->setRateEnvelope(track, envelope, 15), true);
            if (track == 0) {
                REQUIRE_EQ(session->setTrackSoftwareLfo(track,
                    {.enabled = true, .delay = 0, .depth = 20, .speed = 0, .roughness = 8}), true);
            } else {
                REQUIRE_EQ(session->setTrackPitchSweep(track, {.enabled = true, .value = 140}), true);
            }
        }

        const auto tick_both = [&] {
            REQUIRE_EQ(gated.processTick().ok(), true);
            REQUIRE_EQ(reference.processTick().ok(), true);
            REQUIRE_EQ(std::ranges::equal(gated.writes(), reference.writes()), true);
        };
        for (std::uint64_t generation = 1; generation <= 2; ++generation) {
            REQUIRE_EQ(gated.hasRealtimeWork(), false);
            for (auto* session : {&gated, &reference}) {
                REQUIRE_EQ(session->queueNoteOn(track, 60), true);
            }
            tick_both();
            REQUIRE_EQ(gated.noteStartGeneration(track), generation);
            tick_both();
            requireRuntimeRateVolume(gated, track, 15);

            for (auto* session : {&gated, &reference}) {
                REQUIRE_EQ(session->queueKeyOff(track), true);
            }
            for (const auto volume : {11, 7, 3, 0}) {
                REQUIRE_EQ(gated.hasRealtimeWork(), true);
                tick_both();
                requireRuntimeRateVolume(gated, track, static_cast<std::uint8_t>(volume));
                REQUIRE_EQ(gated.hasRealtimeWork(), volume != 0);
            }
            for (int idle_tick = 0; idle_tick < 3; ++idle_tick) {
                REQUIRE_EQ(gated.processTick().ok(), true);
                REQUIRE_EQ(gated.writes().empty(), true);
                REQUIRE_EQ(gated.hasRealtimeWork(), false);
                REQUIRE_EQ(reference.processTick().ok(), true);
                requireRuntimeRateVolume(reference, track, 0);
            }
        }
    }
}

void testRuntimeRateReleaseSharedPsgWrites() {
    for (const auto target : {std::uint8_t{0}, std::uint8_t{1}}) {
        const auto writer = static_cast<std::uint8_t>(1 - target);
        RuntimeSession session(16, 32);
        session.gateUntilNoteOn();
        REQUIRE_EQ(session.setRateEnvelope(target, {255, 0, 0, 255, 0, 255}, 15), true);
        const auto address = static_cast<std::uint8_t>(8 + target);
        const auto value = static_cast<std::uint8_t>(target == 0 ? 16 : 15);
        REQUIRE_EQ(session.setSequenceEnvelope(writer, {0x11, address, value, 0x0F}), true);
        REQUIRE_EQ(session.queueNoteOn(target, 60), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.queueKeyOff(target), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        requireRuntimeRateVolume(session, target, 0);
        REQUIRE_EQ(session.hasRealtimeWork(), false);

        REQUIRE_EQ(session.queueNoteOn(writer, 64), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(std::ranges::any_of(session.writes(), [&](const RegisterWrite& write) {
            return write.reason == WriteReason::EnvelopeY && write.address == address
                && write.value == value && write.track == writer;
        }), true);
        if (writer < target) {
            requireRuntimeRateVolume(session, target, 0);
        } else {
            REQUIRE_EQ(std::ranges::none_of(session.writes(), [&](const RegisterWrite& write) {
                return write.track == target;
            }), true);
        }
        REQUIRE_EQ(session.queueKeyOff(writer), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        if (writer > target) requireRuntimeRateVolume(session, target, 0);
        REQUIRE_EQ(session.hasRealtimeWork(), false);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.writes().empty(), true);
    }
}

void testRuntimeRateReleaseRetriesDiscardedTick() {
    RuntimeSession session(16, 32);
    session.gateUntilNoteOn();
    REQUIRE_EQ(session.setRateEnvelope(0, {255, 0, 0, 255, 0, 255}, 15), true);
    REQUIRE_EQ(session.setSequenceEnvelope(1, {0x11, 16, 15, 0x0F}), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.queueKeyOff(0), true);
    REQUIRE_EQ(session.queueNoteOn(1, 60), true);
    const auto failed = session.processTick();
    REQUIRE_EQ(failed.track, 1);
    REQUIRE_EQ(failed.map_error, MapError::InvalidRegister);
    requireRuntimeRateVolume(session, 0, 0);
    REQUIRE_EQ(session.forceMuteTrack(1), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    requireRuntimeRateVolume(session, 0, 0);
    REQUIRE_EQ(session.hasRealtimeWork(), false);
}

void testRuntimeRateReleaseWaitsForPhaseAndInternalZero() {
    constexpr std::uint8_t track = 0;
    RuntimeSession session(16, 32);
    session.gateUntilNoteOn();
    const auto check_tick = [&](std::uint8_t volume, bool busy) {
        REQUIRE_EQ(session.processTick().ok(), true);
        requireRuntimeRateVolume(session, track, volume);
        REQUIRE_EQ(session.hasRealtimeWork(), busy);
    };

    // An early key-off is pending until the first tick entered in Sustain.
    REQUIRE_EQ(session.setRateEnvelope(track, {
        .attack_rate = 128, .decay_rate = 64, .sustain_level = 64, .release_rate = 64,
    }), true);
    REQUIRE_EQ(session.queueNoteOn(track, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.queueKeyOff(track), true);
    for (const auto volume : {15, 11, 7, 4}) {
        check_tick(static_cast<std::uint8_t>(volume), true);
    }
    check_tick(0, false);

    // Both levels quantize to zero. RR=0 only completes at actual level zero.
    for (const auto sustain : {std::uint8_t{7}, std::uint8_t{0}}) {
        session.resetForKeyOn();
        REQUIRE_EQ(session.setRateEnvelope(track, {
            .attack_level = 255, .decay_rate = 255, .sustain_level = sustain,
        }), true);
        REQUIRE_EQ(session.queueNoteOn(track, 60), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        check_tick(0, true);
        check_tick(0, true);
        REQUIRE_EQ(session.queueKeyOff(track), true);
        check_tick(0, sustain > 0);
        if (sustain > 0) {
            check_tick(0, true);
            REQUIRE_EQ(session.forceMuteTrack(track), true);
            REQUIRE_EQ(session.hasRealtimeWork(), true);
            check_tick(0, false);
        }
        session.resetForKeyOn();
        REQUIRE_EQ(session.hasRealtimeWork(), false);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.writes().empty(), true);
    }
}

void testRuntimeRateReleasePreservesOtherSccChannels() {
    RuntimeSession session(16, 32);
    session.gateUntilNoteOn();
    constexpr RateEnvelopeDefinition envelope{
        .attack_level = 255, .sustain_level = 255, .release_rate = 64,
    };
    constexpr std::uint8_t releasing = 3;
    constexpr std::uint8_t held = 4;
    for (const auto track : {releasing, held}) {
        REQUIRE_EQ(session.setRateEnvelope(track, envelope), true);
        REQUIRE_EQ(session.queueNoteOn(track, 60), true);
    }
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.queueKeyOff(releasing), true);
    for (const auto volume : {11, 7, 3, 0}) {
        REQUIRE_EQ(session.processTick().ok(), true);
        requireRuntimeRateVolume(session, releasing, static_cast<std::uint8_t>(volume));
        requireRuntimeRateVolume(session, held, 15);
        REQUIRE_EQ(session.hasRealtimeWork(), true);
        REQUIRE_EQ(std::ranges::none_of(session.writes(), [](const RegisterWrite& write) {
            return write.chip == ChipId::Scc && write.port == 3;
        }), true);
    }

    // Starting a third voice exposes the retained two gate bits in the shared mask.
    REQUIRE_EQ(session.queueNoteOn(5, 64), true);
    REQUIRE_EQ(session.hasRealtimeWork(), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(std::ranges::none_of(session.writes(), [](const RegisterWrite& write) {
        return write.track == releasing;
    }), true);
    requireRuntimeRateVolume(session, held, 15);
    REQUIRE_EQ(std::ranges::any_of(session.writes(), [](const RegisterWrite& write) {
        return write.chip == ChipId::Scc && write.port == 3 && write.value == 0x07;
    }), true);

    REQUIRE_EQ(session.forceMuteTrack(held), true);
    REQUIRE_EQ(session.forceMuteTrack(5), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.hasRealtimeWork(), false);
}

void testRuntimeRateReleaseKeepsPsgHardwareEnvelopeBusy() {
    RuntimeSession session(16, 32);
    session.gateUntilNoteOn();
    REQUIRE_EQ(session.setRateEnvelope(0, {
        .attack_level = 255, .sustain_level = 255, .release_rate = 64,
    }), true);
    REQUIRE_EQ(session.selectPsgHardwareEnvelope(0, 10), true);
    REQUIRE_EQ(session.queuePsgHardwareEnvelopePeriod(0, 0x1234), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(std::ranges::any_of(session.writes(), [](const RegisterWrite& write) {
        return write.chip == ChipId::Psg && write.address == 8 && write.value == 0x10;
    }), true);
    REQUIRE_EQ(session.processTick().ok(), true);

    REQUIRE_EQ(session.queueKeyOff(0), true);
    for (int tick = 0; tick < 6; ++tick) {
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(session.hasRealtimeWork(), true);
        REQUIRE_EQ(session.writes().empty(), true);
    }
}

void testRuntimePsgSequenceKeyOffStaysSilent() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(
        session.setSequenceEnvelope(0, {0x40, 0xEF, 0x01, 0x60}),
        true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);

    REQUIRE_EQ(session.queueKeyOff(0), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(8));
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(session.writes()[0].reason, WriteReason::Volume);

    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().empty(), true);
}

void testAuditionGateSuppressesEnvelopeUntilNoteOn() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(
        session.setSequenceEnvelope(0, {0x40, 0xEF, 0x01, 0x60}),
        true);
    session.gateUntilNoteOn();

    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().empty(), true);

    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().empty(), false);
    REQUIRE_EQ(session.writes().back().address, static_cast<std::uint8_t>(8));
    REQUIRE_EQ(session.writes().back().value, static_cast<std::uint8_t>(15));
}

void testRuntimeOpllKeyOnAndOffRegisters() {
    RuntimeSession session(16, 16);
    REQUIRE_EQ(session.queueNoteOn(8, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(2));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(0x20));
    // Editor C4 is MGSDRV o4: Fnum 0xAC, Block 3.
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(0x16));
    REQUIRE_EQ(session.writes()[0].reason, WriteReason::KeyOn);
    REQUIRE_EQ(session.writes()[1].address, static_cast<std::uint8_t>(0x10));
    REQUIRE_EQ(session.writes()[1].value, static_cast<std::uint8_t>(0xAC));

    REQUIRE_EQ(session.queueKeyOff(8), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(0x20));
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(0x06));
    REQUIRE_EQ(session.writes()[0].reason, WriteReason::KeyOff);
}

void testCompositeAutomaticRampAuditionMatchesOpllMmlPitchTicks() {
    using namespace mgstc::engine;
    auto composite = defaultCompositeTimbre();
    const auto opll = composite.layers[2];
    composite.layers = {opll};
    auto& layer = composite.layers.front();
    layer.source = TimbreSource::Opll;
    layer.channel = 0;
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 21};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 15, 0, 5},
        {EnvelopeEventKind::Volume, 14, 0, 6},
        {EnvelopeEventKind::Volume, 13, 0, 7},
        {.kind = EnvelopeEventKind::Volume, .value = 11,
         .count = 14, .automatic = true},
        {.kind = EnvelopeEventKind::Volume, .value = 11,
         .count = 17, .automatic = true},
        {.kind = EnvelopeEventKind::Volume, .value = 11,
         .count = 20, .automatic = true},
    };
    layer.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, -45, 0, 5},
        {EnvelopeEventKind::Pitch, 53, 0, 8},
        {EnvelopeEventKind::Pitch, -29, 0, 14},
        {EnvelopeEventKind::Pitch, -29, 0, 17},
        {EnvelopeEventKind::Pitch, 96, 0, 18},
        {EnvelopeEventKind::Pitch, 29, 0, 20},
    };
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body,
        std::string(",,f:5.\\-45.f.e.d.\\53.b=6.\\-29.b=3.\\-29.b.\\96.b=2.\\29.b"));

    EngineCore engine;
    REQUIRE_EQ(compileCompositeProgram(engine, composite, {}), true);
    REQUIRE_EQ(engine.session().queueNoteOn(8, 60), true);
    std::vector<int> pitch_ticks;
    for (int tick = 0; tick < 21; ++tick) {
        REQUIRE_EQ(engine.session().processTick().ok(), true);
        for (const auto& write : engine.session().writes()) {
            if (write.chip == ChipId::Opll && write.address == 0x10
                && tick != 0) {
                pitch_ticks.push_back(tick);
            }
        }
    }
    REQUIRE_EQ(pitch_ticks, (std::vector<int>{5, 8, 14, 17, 18, 20}));

    layer.envelope_timeline.length_counts = 241;
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {.kind = EnvelopeEventKind::Volume, .value = 8,
         .count = 240, .automatic = true},
    };
    layer.pitch_envelope.events.clear();
    EngineCore invalid_engine;
    REQUIRE_EQ(compileCompositeProgram(invalid_engine, composite, {}), false);
}

void testRuntimeOpllKeyOffKeepsFrequencyDetune() {
    RuntimeSession session(16, 32);
    REQUIRE_EQ(session.setTrackDetune(8, 40, 0), true);
    REQUIRE_EQ(session.queueNoteOn(8, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    std::optional<std::uint8_t> key_on_low;
    for (const auto& write : session.writes()) {
        if (write.chip == ChipId::Opll && write.address == 0x10) {
            key_on_low = write.value;
        }
    }
    REQUIRE_EQ(key_on_low.has_value(), true);
    REQUIRE_EQ(key_on_low != static_cast<std::uint8_t>(0xAC), true);

    REQUIRE_EQ(session.queueKeyOff(8), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    bool wrote_low_on_key_off = false;
    for (const auto& write : session.writes()) {
        if (write.chip == ChipId::Opll && write.address == 0x10) {
            wrote_low_on_key_off = true;
        }
    }
    REQUIRE_EQ(wrote_low_on_key_off, false);

    REQUIRE_EQ(session.queueNoteOn(8, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    std::optional<std::uint8_t> next_key_on_low;
    for (const auto& write : session.writes()) {
        if (write.chip == ChipId::Opll && write.address == 0x10) {
            next_key_on_low = write.value;
        }
    }
    REQUIRE_EQ(next_key_on_low.has_value(), true);
    REQUIRE_EQ(next_key_on_low, *key_on_low);
}

void testChipRackRendersAllThreeChips() {
    ChipRack rack;
    REQUIRE_EQ(rack.valid(), true);

    std::vector<RegisterWrite> setup{
        {0, 0, ChipId::Psg, 0, 0, 0xAB, 0, WriteReason::Frequency},
        {0, 1, ChipId::Psg, 0, 1, 0x01, 0, WriteReason::Frequency},
        {0, 2, ChipId::Psg, 0, 7, 0xBE, 0, WriteReason::Patch},
        {0, 3, ChipId::Psg, 0, 8, 0x0F, 0, WriteReason::Volume},
    };
    std::uint32_t sequence = 4;
    for (std::uint8_t index = 0; index < 32; ++index) {
        setup.push_back({
            0,
            sequence++,
            ChipId::Scc,
            0,
            index,
            static_cast<std::uint8_t>(index < 16 ? 0x7F : 0x80),
            3,
            WriteReason::Patch,
        });
    }
    setup.push_back(
        {0, sequence++, ChipId::Scc, 1, 0, 0xAB, 3, WriteReason::Frequency});
    setup.push_back(
        {0, sequence++, ChipId::Scc, 1, 1, 0x01, 3, WriteReason::Frequency});
    setup.push_back(
        {0, sequence++, ChipId::Scc, 2, 0, 0x0F, 3, WriteReason::Volume});
    setup.push_back(
        {0, sequence++, ChipId::Scc, 3, 0, 0x01, 3, WriteReason::KeyOn});
    setup.push_back(
        {0, sequence++, ChipId::Opll, 0, 0x30, 0x10, 8, WriteReason::Patch});
    setup.push_back(
        {0, sequence++, ChipId::Opll, 0, 0x20, 0x16, 8, WriteReason::KeyOn});
    setup.push_back(
        {0, sequence++, ChipId::Opll, 0, 0x10, 0xAC, 8, WriteReason::Frequency});

    REQUIRE_EQ(rack.apply(setup), true);
    float psg_peak = 0.0F;
    float scc_peak = 0.0F;
    float opll_peak = 0.0F;
    for (int sample = 0; sample < 8'192; ++sample) {
        const auto rendered = rack.renderSample();
        psg_peak = std::max(psg_peak, std::abs(rendered.psg));
        scc_peak = std::max(scc_peak, std::abs(rendered.scc));
        opll_peak = std::max(opll_peak, std::abs(rendered.opll));
    }
    REQUIRE_EQ(psg_peak > 0.001F, true);
    REQUIRE_EQ(scc_peak > 0.001F, true);
    REQUIRE_EQ(opll_peak > 0.001F, true);
}

void testEmulatorSoundOutputMirrorsChipRack() {
    EmulatorSoundOutput output;
    REQUIRE_EQ(output.valid(), true);
    REQUIRE_EQ(output.isOpen(), true);
    REQUIRE_EQ(
        output.kind(),
        mgstc::engine::SoundOutputKind::Emulator);

    const RegisterWrite tone_low{
        0,
        0,
        ChipId::Psg,
        0,
        0,
        0xAB,
        0,
        WriteReason::Frequency,
    };
    const RegisterWrite tone_high{
        0,
        1,
        ChipId::Psg,
        0,
        1,
        0x01,
        0,
        WriteReason::Frequency,
    };
    const RegisterWrite mixer{
        0,
        2,
        ChipId::Psg,
        0,
        7,
        0xBE,
        0,
        WriteReason::Patch,
    };
    const RegisterWrite volume{
        0,
        3,
        ChipId::Psg,
        0,
        8,
        0x0F,
        0,
        WriteReason::Volume,
    };
    REQUIRE_EQ(output.writeRegister(tone_low), true);
    REQUIRE_EQ(output.writeRegister(tone_high), true);
    REQUIRE_EQ(output.writeRegister(mixer), true);
    REQUIRE_EQ(output.writeRegister(volume), true);

    float peak = 0.0F;
    for (int sample = 0; sample < 4'096; ++sample) {
        peak = std::max(peak, std::abs(output.renderSample().psg));
    }
    REQUIRE_EQ(peak > 0.001F, true);

    output.allNotesOff();
    peak = 0.0F;
    for (int sample = 0; sample < 4'096; ++sample) {
        peak = std::max(peak, std::abs(output.renderSample().psg));
    }
    REQUIRE_EQ(peak < 0.001F, true);
}

void testMAmidiChipRegisterMap() {
    const auto volume = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        0,
        ChipId::Psg,
        0,
        8,
        0x0F,
        0,
        WriteReason::Volume,
    });
    REQUIRE_EQ(volume.has_value(), true);
    REQUIRE_EQ(volume->device_id, static_cast<std::uint8_t>(MAmidiDeviceId::Psg));
    REQUIRE_EQ(volume->address, 8U);
    REQUIRE_EQ(volume->data, 0x0FU);

    const auto mixer = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        1,
        ChipId::Psg,
        0,
        7,
        0xBE,
        0,
        WriteReason::Patch,
    });
    REQUIRE_EQ(mixer.has_value(), true);
    REQUIRE_EQ(mixer->data, 0x3EU);

    REQUIRE_EQ(
        mapRegisterWriteToMAmidi(RegisterWrite{
            0,
            2,
            ChipId::Psg,
            0,
            14,
            0,
            0,
            WriteReason::Patch,
        }).has_value(),
        false);

    const auto opll_key = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        3,
        ChipId::Opll,
        0,
        0x20,
        0x16,
        8,
        WriteReason::KeyOn,
    });
    REQUIRE_EQ(opll_key.has_value(), true);
    REQUIRE_EQ(opll_key->device_id, static_cast<std::uint8_t>(MAmidiDeviceId::Opll));
    REQUIRE_EQ(opll_key->address, 0x20U);
    REQUIRE_EQ(opll_key->data, 0x16U);

    REQUIRE_EQ(
        mapRegisterWriteToMAmidi(RegisterWrite{
            0,
            4,
            ChipId::Opll,
            0,
            0x39,
            0,
            0,
            WriteReason::Patch,
        }).has_value(),
        false);

    // MGSTC ports → MAmidi absolute SCC addresses (not emu2212 0xC0/D0/E1).
    const auto scc_wave = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        5,
        ChipId::Scc,
        0,
        0x10,
        0x40,
        3,
        WriteReason::Patch,
    });
    REQUIRE_EQ(scc_wave.has_value(), true);
    REQUIRE_EQ(scc_wave->device_id, static_cast<std::uint8_t>(7));
    REQUIRE_EQ(scc_wave->address, 0x10U);
    REQUIRE_EQ(scc_wave->data, 0x40U);

    const auto scc_freq = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        6,
        ChipId::Scc,
        1,
        0,
        0xAB,
        3,
        WriteReason::Frequency,
    });
    REQUIRE_EQ(scc_freq.has_value(), true);
    REQUIRE_EQ(scc_freq->address, 0x80U);

    const auto scc_vol = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        7,
        ChipId::Scc,
        2,
        0,
        0x0F,
        3,
        WriteReason::Volume,
    });
    REQUIRE_EQ(scc_vol.has_value(), true);
    REQUIRE_EQ(scc_vol->address, 0x8AU);

    const auto scc_key = mapRegisterWriteToMAmidi(RegisterWrite{
        0,
        8,
        ChipId::Scc,
        3,
        0,
        0x01,
        3,
        WriteReason::KeyOn,
    });
    REQUIRE_EQ(scc_key.has_value(), true);
    REQUIRE_EQ(scc_key->address, 0x8FU);

    const auto scc_plus = mapRegisterWriteToMAmidi(
        RegisterWrite{
            0,
            9,
            ChipId::Scc,
            2,
            1,
            0x0C,
            4,
            WriteReason::Volume,
        },
        MAmidiMapOptions{.unit_no = 0, .scc_plus = true});
    REQUIRE_EQ(scc_plus.has_value(), true);
    REQUIRE_EQ(scc_plus->address, 0x18BU);

    REQUIRE_EQ(
        mapRegisterWriteToMAmidi(RegisterWrite{
            0,
            10,
            ChipId::Scc,
            1,
            10,
            0,
            0,
            WriteReason::Frequency,
        }).has_value(),
        false);

    MAmidiChipAccess psg_silence[kMAmidiPsgSilenceWriteCount]{};
    fillPsgSilenceWrites(psg_silence, 2);
    REQUIRE_EQ(psg_silence[0].device_id, static_cast<std::uint8_t>(11));
    REQUIRE_EQ(psg_silence[0].unit_no, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(psg_silence[0].address, 7U);
    REQUIRE_EQ(psg_silence[0].data, 0x3FU);

    MAmidiChipAccess opll_silence[kMAmidiOpllSilenceWriteCount]{};
    fillOpllSilenceWrites(opll_silence, 1);
    REQUIRE_EQ(opll_silence[0].device_id, static_cast<std::uint8_t>(9));
    REQUIRE_EQ(opll_silence[0].address, 0x20U);
    REQUIRE_EQ(
        opll_silence[kMAmidiOpllSilenceWriteCount - 1].address,
        0x0EU);

    MAmidiChipAccess scc_silence[kMAmidiSccSilenceWriteCount]{};
    fillSccSilenceWrites(scc_silence, 0, false);
    REQUIRE_EQ(scc_silence[0].device_id, static_cast<std::uint8_t>(7));
    REQUIRE_EQ(scc_silence[0].address, 0x8AU);
    REQUIRE_EQ(scc_silence[4].address, 0x8EU);
    REQUIRE_EQ(scc_silence[5].address, 0x8FU);
}

void testMAmidiMemoSoundOutputOpenFailsWithoutServer() {
    MAmidiMemoSoundOutput output;
    REQUIRE_EQ(
        output.kind(),
        mgstc::engine::SoundOutputKind::MAmidiMemo);
    REQUIRE_EQ(output.host(), std::string{"localhost"});
    REQUIRE_EQ(output.port(), static_cast<std::uint16_t>(30000));
    // Avoid the default chip_server port — it may be occupied locally.
    output.setEndpoint("127.0.0.1", 39999);
    REQUIRE_EQ(output.open(), false);
    REQUIRE_EQ(output.isOpen(), false);
    REQUIRE_EQ(
        output.connectionState(),
        MAmidiConnectionState::Disconnected);
    REQUIRE_EQ(output.lastError().empty(), false);
    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            0,
            ChipId::Psg,
            0,
            8,
            0x0F,
            0,
            WriteReason::Volume,
        }),
        false);
}

void testMAmidiRpcClientConnectsToMockChipServer() {
    constexpr std::uint16_t kPort = 39111;
    std::mutex mutex;
    std::vector<MAmidiChipAccess> received;
    std::condition_variable cv;

    rpc::server server(kPort);
    server.bind(
        MAmidiRpcClient::kMethodName,
        [&](unsigned char device_id,
            unsigned char unit_no,
            unsigned int address,
            unsigned int data) {
            std::lock_guard lock(mutex);
            received.push_back(MAmidiChipAccess{
                static_cast<std::uint8_t>(device_id),
                static_cast<std::uint8_t>(unit_no),
                address,
                data,
            });
            cv.notify_all();
        });
    server.async_run(1);

    MAmidiMemoSoundOutput output;
    output.setEndpoint("127.0.0.1", kPort);
    REQUIRE_EQ(output.open(), true);
    REQUIRE_EQ(output.isOpen(), true);
    REQUIRE_EQ(
        output.connectionState(),
        MAmidiConnectionState::Connected);
    REQUIRE_EQ(
        output.statusText().find("connected") != std::string::npos,
        true);

    // Probe uses (0,0,0,0); wait for it, then send mapped PSG writes.
    {
        std::unique_lock lock(mutex);
        REQUIRE_EQ(
            cv.wait_for(lock, std::chrono::seconds(2), [&] {
                return !received.empty();
            }),
            true);
    }

    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            0,
            ChipId::Psg,
            0,
            8,
            0x0F,
            0,
            WriteReason::Volume,
        }),
        true);
    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            1,
            ChipId::Psg,
            0,
            7,
            0xBE,
            0,
            WriteReason::Patch,
        }),
        true);
    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            2,
            ChipId::Opll,
            0,
            0x20,
            0x16,
            8,
            WriteReason::KeyOn,
        }),
        true);
    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            3,
            ChipId::Scc,
            2,
            0,
            0x0F,
            0,
            WriteReason::Volume,
        }),
        true);
    REQUIRE_EQ(
        output.writeRegister(RegisterWrite{
            0,
            4,
            ChipId::Scc,
            3,
            0,
            0x01,
            0,
            WriteReason::KeyOn,
        }),
        true);
    REQUIRE_EQ(output.waitForIdle(2000), true);

    {
        std::unique_lock lock(mutex);
        REQUIRE_EQ(
            cv.wait_for(lock, std::chrono::seconds(2), [&] {
                return received.size() >= 6;
            }),
            true);
        // Skip probe at [0]; PSG volume, masked mixer, OPLL, SCC vol/key.
        REQUIRE_EQ(received.size(), static_cast<std::size_t>(6));
        REQUIRE_EQ(received[1].device_id, static_cast<std::uint8_t>(11));
        REQUIRE_EQ(received[1].address, 8U);
        REQUIRE_EQ(received[1].data, 0x0FU);
        REQUIRE_EQ(received[2].device_id, static_cast<std::uint8_t>(11));
        REQUIRE_EQ(received[2].address, 7U);
        REQUIRE_EQ(received[2].data, 0x3EU);
        REQUIRE_EQ(received[3].device_id, static_cast<std::uint8_t>(9));
        REQUIRE_EQ(received[3].address, 0x20U);
        REQUIRE_EQ(received[3].data, 0x16U);
        REQUIRE_EQ(received[4].device_id, static_cast<std::uint8_t>(7));
        REQUIRE_EQ(received[4].address, 0x8AU);
        REQUIRE_EQ(received[4].data, 0x0FU);
        REQUIRE_EQ(received[5].device_id, static_cast<std::uint8_t>(7));
        REQUIRE_EQ(received[5].address, 0x8FU);
        REQUIRE_EQ(received[5].data, 0x01U);
    }

    const auto before_silence = [&] {
        std::lock_guard lock(mutex);
        return received.size();
    }();
    const auto silence_count =
        kMAmidiPsgSilenceWriteCount
        + kMAmidiOpllSilenceWriteCount
        + kMAmidiSccSilenceWriteCount;
    output.allNotesOff();
    REQUIRE_EQ(output.waitForIdle(2000), true);
    {
        std::unique_lock lock(mutex);
        REQUIRE_EQ(
            cv.wait_for(lock, std::chrono::seconds(2), [&] {
                return received.size() >= before_silence + silence_count;
            }),
            true);
        REQUIRE_EQ(received[before_silence].device_id, static_cast<std::uint8_t>(11));
        REQUIRE_EQ(received[before_silence].address, 7U);
        REQUIRE_EQ(received[before_silence].data, 0x3FU);
        REQUIRE_EQ(
            received[before_silence + kMAmidiPsgSilenceWriteCount].device_id,
            static_cast<std::uint8_t>(9));
        const auto scc_silence_at =
            before_silence
            + kMAmidiPsgSilenceWriteCount
            + kMAmidiOpllSilenceWriteCount;
        REQUIRE_EQ(received[scc_silence_at].device_id, static_cast<std::uint8_t>(7));
        REQUIRE_EQ(received[scc_silence_at].address, 0x8AU);
        REQUIRE_EQ(
            received[scc_silence_at + kMAmidiSccSilenceWriteCount - 1].address,
            0x8FU);
    }

    output.close();
    REQUIRE_EQ(output.isOpen(), false);
    server.stop();
}

void testEngineCoreRemoteBackendSilencesLocalMix() {
    constexpr std::uint16_t kPort = 39112;
    rpc::server server(kPort);
    server.bind(
        MAmidiRpcClient::kMethodName,
        [](unsigned char, unsigned char, unsigned int, unsigned int) {
        });
    server.async_run(1);

    MAmidiMemoSoundOutput remote;
    remote.setEndpoint("127.0.0.1", kPort);
    REQUIRE_EQ(remote.open(), true);

    EngineCore engine;
    engine.setOutputBackend(&remote);
    REQUIRE_EQ(engine.waveformMonitor(), false);
    REQUIRE_EQ(
        engine.outputKind(),
        mgstc::engine::SoundOutputKind::MAmidiMemo);
    REQUIRE_EQ(engine.session().setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(engine.session().queueNoteOn(0, 60), true);

    std::vector<float> output(800 * 2);
    const auto result = engine.render(output);
    REQUIRE_EQ(result.ok(), true);
    float peak = 0.0F;
    for (float sample : output) {
        peak = std::max(peak, std::abs(sample));
    }
    REQUIRE_EQ(peak < 0.001F, true);

    OpllScopeFrame scope{};
    REQUIRE_EQ(engine.takeOpllScopeFrame(scope), true);
    float scope_peak = 0.0F;
    for (float sample : scope.mixed_samples) {
        scope_peak = std::max(scope_peak, std::abs(sample));
    }
    REQUIRE_EQ(scope_peak < 0.001F, true);

    remote.close();
    server.stop();
}

void testEngineCoreWaveformMonitorKeepsScopeWithSilentMix() {
    constexpr std::uint16_t kPort = 39113;
    rpc::server server(kPort);
    server.bind(
        MAmidiRpcClient::kMethodName,
        [](unsigned char, unsigned char, unsigned int, unsigned int) {
        });
    server.async_run(1);

    MAmidiMemoSoundOutput remote;
    remote.setEndpoint("127.0.0.1", kPort);
    REQUIRE_EQ(remote.open(), true);

    EngineCore engine;
    engine.setOutputBackend(&remote);
    engine.setWaveformMonitor(true);
    REQUIRE_EQ(engine.session().setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(engine.session().queueNoteOn(0, 60), true);

    std::vector<float> output(800 * 2);
    const auto result = engine.render(output);
    REQUIRE_EQ(result.ok(), true);

    float mix_peak = 0.0F;
    for (float sample : output) {
        mix_peak = std::max(mix_peak, std::abs(sample));
    }
    REQUIRE_EQ(mix_peak < 0.001F, true);

    OpllScopeFrame scope{};
    REQUIRE_EQ(engine.takeOpllScopeFrame(scope), true);
    float scope_peak = 0.0F;
    for (float sample : scope.mixed_samples) {
        scope_peak = std::max(scope_peak, std::abs(sample));
    }
    REQUIRE_EQ(scope_peak > 0.001F, true);

    remote.close();
    server.stop();
}

void testEngineCoreOfflineMirrorsWithoutRemoteWrites() {
    using namespace mgstc::engine;
    struct CountingBackend final : SoundOutputBackend {
        std::size_t writes{};
        bool open() override { return true; }
        void close() override {}
        bool isOpen() const override { return true; }
        bool writeRegister(const RegisterWrite&) override { ++writes; return true; }
        bool writeRegisters(std::span<const RegisterWrite> values) override {
            writes += values.size(); return true;
        }
        void reset() override { ++writes; }
        void allNotesOff() override { ++writes; }
        SoundOutputKind kind() const override { return SoundOutputKind::MAmidiMemo; }
    } backend;
    EngineCore hardware;
    EngineCore reference;
    hardware.setOutputBackend(&backend);
    REQUIRE_EQ(hardware.waveformMonitor(), false);
    for (auto* core : {&hardware, &reference}) {
        REQUIRE_EQ(core->session().setSequenceEnvelope(0, {0x0F}), true);
        REQUIRE_EQ(core->session().queueNoteOn(0, 60), true);
    }
    std::array<float, 1600> remote_pcm{}, reference_pcm{};
    for (int tick = 0; tick < 3; ++tick) {
        REQUIRE_EQ(hardware.render(remote_pcm).ok(), true);
        REQUIRE_EQ(reference.render(reference_pcm).ok(), true);
        REQUIRE_EQ(std::all_of(remote_pcm.begin(), remote_pcm.end(),
            [](float sample) { return sample == 0.0F; }), true);
    }
    REQUIRE_EQ(backend.writes > 0, true);
    const auto before_offline = backend.writes;
    hardware.setOfflineRendering(true);
    for (int tick = 0; tick < 3; ++tick) {
        REQUIRE_EQ(hardware.render(remote_pcm).ok(), true);
        REQUIRE_EQ(reference.render(reference_pcm).ok(), true);
        REQUIRE_EQ(remote_pcm, reference_pcm);
    }
    REQUIRE_EQ(std::any_of(remote_pcm.begin(), remote_pcm.end(),
        [](float sample) { return std::abs(sample) > 0.001F; }), true);
    hardware.hardReset();
    REQUIRE_EQ(backend.writes, before_offline);
    REQUIRE_EQ(hardware.outputKind(), SoundOutputKind::MAmidiMemo);
    hardware.setOfflineRendering(false);
    hardware.hardReset();
    REQUIRE_EQ(backend.writes > before_offline, true);
}

void testMAmidiIdleWaitsForServerAcknowledgement() {
    constexpr std::uint16_t port = 39114;
    std::atomic<bool> entered{false}, release{false};
    rpc::server server(port);
    server.bind(MAmidiRpcClient::kMethodName,
        [&](unsigned char device, unsigned char, unsigned int, unsigned int) {
            if (device == 0) return; // connect probe
            entered.store(true, std::memory_order_release);
            while (!release.load(std::memory_order_acquire))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
    server.async_run(1);
    MAmidiMemoSoundOutput output;
    output.setEndpoint("127.0.0.1", port);
    REQUIRE_EQ(output.open(), true);
    REQUIRE_EQ(output.enqueueChipAccess({11, 0, 8, 15}), true);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!entered.load(std::memory_order_acquire)
        && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool did_enter = entered.load(std::memory_order_acquire);
    const bool prematurely_idle = output.waitForIdle(20);
    release.store(true, std::memory_order_release);
    REQUIRE_EQ(did_enter, true);
    REQUIRE_EQ(prematurely_idle, false);
    REQUIRE_EQ(output.waitForIdle(2000), true);
    output.close();
    REQUIRE_EQ(output.closeAcknowledged(), true);
    server.stop();
}

void testMAmidiStopSurvivesFullQueueAndOfflineCancelsBlockedBatch() {
    for (const bool offline : {false, true}) {
        const std::uint16_t port = offline ? 39117 : 39116;
        std::atomic<bool> entered{false}, release{false};
        std::mutex mutex;
        std::vector<MAmidiChipAccess> received;
        rpc::server server(port);
        server.bind(MAmidiRpcClient::kMethodName,
            [&](unsigned char device, unsigned char unit, unsigned int address, unsigned int data) {
                if (device == 0) return;
                entered.store(true, std::memory_order_release);
                while (!release.load(std::memory_order_acquire))
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                std::lock_guard lock(mutex);
                received.push_back({device, unit, address, data});
            });
        server.async_run(1);
        MAmidiMemoSoundOutput output;
        struct ReleaseOnExit {
            std::atomic<bool>& value;
            ~ReleaseOnExit() { value.store(true, std::memory_order_release); }
        } release_guard{release};
        output.setEndpoint("127.0.0.1", port);
        REQUIRE_EQ(output.open(), true);
        REQUIRE_EQ(output.enqueueChipAccess({11, 0, 8, 15}), true);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!entered.load(std::memory_order_acquire)
            && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        REQUIRE_EQ(entered.load(std::memory_order_acquire), true);
        bool full = false;
        for (int index = 0; index < 20000; ++index) {
            if (!output.enqueueChipAccess({11, 0, 8, 15})) { full = true; break; }
        }
        REQUIRE_EQ(full, true);
        // The worker is waiting for server completion, with a full bounded
        // queue. Neither stop nor offline entry is allowed to wait here.
        if (offline) output.setEmissionEnabled(false);
        else output.reset();
        release.store(true, std::memory_order_release);
        REQUIRE_EQ(output.waitForIdle(3000), true);
        {
            std::lock_guard lock(mutex);
            if (offline) {
                // Only the already posted bounded batch may reach the server.
                REQUIRE_EQ(received.size() <= 128, true);
            } else {
                const auto silence_count = kMAmidiPsgSilenceWriteCount
                    + kMAmidiOpllSilenceWriteCount + kMAmidiSccSilenceWriteCount;
                REQUIRE_EQ(received.size() >= silence_count, true);
                const auto offset = received.size() - silence_count;
                REQUIRE_EQ(received[offset].device_id, static_cast<std::uint8_t>(11));
                REQUIRE_EQ(received.back().device_id, static_cast<std::uint8_t>(7));
                REQUIRE_EQ(received.back().address, 0x8FU);
                REQUIRE_EQ(received.back().data, 0U);
                // Every surviving old volume write precedes terminal silence.
                REQUIRE_EQ(received.size() <= 128 + silence_count, true);
            }
        }
        output.close();
        REQUIRE_EQ(output.closeAcknowledged(), true);
        server.stop();
    }
}

void testMAmidiHostManualHandoffAndOffline() {
    using namespace mgstc::engine;
    constexpr std::uint16_t port = 39115;
    std::mutex mutex;
    std::vector<MAmidiChipAccess> received;
    rpc::server server(port);
    server.bind(MAmidiRpcClient::kMethodName,
        [&](unsigned char device, unsigned char unit, unsigned int address, unsigned int data) {
            std::lock_guard lock(mutex);
            received.push_back({device, unit, address, data});
        });
    server.async_run(1);
    RealtimeEngineHost a, b;
    auto settings = MAmidiOutputSettings{.host = "127.0.0.1", .port = port, .unit_no = 1};
    a.setMAmidiSettings(settings);
    settings.unit_no = 2;
    b.setMAmidiSettings(settings);
    REQUIRE_EQ(a.ownsHardwareOutput(), false);
    REQUIRE_EQ(a.setSoundOutputKind(SoundOutputKind::MAmidiMemo), true);
    REQUIRE_EQ(a.ownsHardwareOutput(), true);
#ifdef _WIN32
    // A second process must refuse acquisition before opening a new RPC client.
    wchar_t executable[MAX_PATH]{};
    REQUIRE_EQ(GetModuleFileNameW(nullptr, executable, MAX_PATH) != 0, true);
    auto command = std::wstring(L"\"") + executable
        + L"\" --mamidi-lease-probe " + std::to_wstring(port);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    REQUIRE_EQ(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child) != FALSE, true);
    const auto wait = WaitForSingleObject(child.hProcess, 10000);
    DWORD exit_code = 1;
    static_cast<void>(GetExitCodeProcess(child.hProcess, &exit_code));
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    REQUIRE_EQ(wait, static_cast<DWORD>(WAIT_OBJECT_0));
    REQUIRE_EQ(exit_code, 0UL);
#endif
    // Handoff must put the old owner's complete terminal silence ahead of B.
    REQUIRE_EQ(b.setSoundOutputKind(SoundOutputKind::MAmidiMemo), true);
    REQUIRE_EQ(a.ownsHardwareOutput(), false);
    REQUIRE_EQ(a.soundOutputKind(), SoundOutputKind::Emulator);
    REQUIRE_EQ(b.ownsHardwareOutput(), true);
    auto edit = b.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(b.submitProgram(edit), true);
    b.setRealtimeOfflineRendering(true);
    // Let the worker retire any real-time initialization already posted.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::size_t before_offline{};
    { std::lock_guard lock(mutex); before_offline = received.size(); }
    b.servicePendingControlCommands();
    REQUIRE_EQ(b.realtimeNoteOn(0, 60), true);
    std::array<float, 1600> pcm{};
    float peak = 0;
    for (int tick = 0; tick < 10; ++tick) {
        REQUIRE_EQ(b.renderAudio(pcm).ok(), true);
        for (float sample : pcm) peak = std::max(peak, std::abs(sample));
    }
    b.realtimeStop();
    REQUIRE_EQ(peak > 0.001F, true);
    REQUIRE_EQ(b.soundOutputKind(), SoundOutputKind::MAmidiMemo);
    REQUIRE_EQ(b.ownsHardwareOutput(), true);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    { std::lock_guard lock(mutex); REQUIRE_EQ(received.size(), before_offline); }
    b.setRealtimeOfflineRendering(false);
    REQUIRE_EQ(b.realtimeNoteOn(0, 60), true);
    REQUIRE_EQ(b.renderAudio(pcm).ok(), true);
    REQUIRE_EQ(std::all_of(pcm.begin(), pcm.end(), [](float s) { return s == 0; }), true);
    REQUIRE_EQ(a.setSoundOutputKind(SoundOutputKind::MAmidiMemo), true);
    REQUIRE_EQ(b.ownsHardwareOutput(), false);
    REQUIRE_EQ(a.setSoundOutputKind(SoundOutputKind::Emulator), true);
    {
        std::lock_guard lock(mutex);
        const auto b_start = std::find_if(received.begin(), received.end(),
            [](const auto& write) { return write.unit_no == 2; });
        REQUIRE_EQ(b_start != received.end(), true);
        REQUIRE_EQ(b_start != received.begin(), true);
        auto previous = b_start;
        do { --previous; } while (previous != received.begin() && previous->device_id == 0);
        const auto& last_a = *previous;
        REQUIRE_EQ(last_a.unit_no, static_cast<std::uint8_t>(1));
        REQUIRE_EQ(last_a.device_id, static_cast<std::uint8_t>(7));
        REQUIRE_EQ(last_a.address, 0x8FU);
        REQUIRE_EQ(last_a.data, 0U);
        std::cout << "MAmidi mock handoff writes=" << received.size()
            << ", offline writes=0, A->B->A acknowledged\n";
    }
    server.stop();
}

void testEngineCoreSplitsAtEightHundredFrameBoundary() {
    EngineCore engine;
    REQUIRE_EQ(engine.valid(), true);
    REQUIRE_EQ(engine.session().setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(engine.session().queueNoteOn(0, 60), true);

    std::vector<float> output(801 * 2);
    const auto result = engine.render(output);
    REQUIRE_EQ(result.ok(), true);
    REQUIRE_EQ(result.frames, static_cast<std::size_t>(801));
    REQUIRE_EQ(engine.session().tick(), static_cast<std::uint64_t>(2));
    REQUIRE_EQ(engine.clock().currentTick(), static_cast<std::uint64_t>(1));
    REQUIRE_EQ(engine.clock().framesUntilNextTick(), 799U);

    float peak = 0.0F;
    for (std::size_t frame = 0; frame < 801; ++frame) {
        REQUIRE_EQ(output[frame * 2], output[frame * 2 + 1]);
        peak = std::max(peak, std::abs(output[frame * 2]));
    }
    REQUIRE_EQ(peak > 0.001F, true);
}

void testEngineCoreValidatesAndClampsOutput() {
    EngineCore engine;
    REQUIRE_EQ(engine.gains().master, 3.0F);
    REQUIRE_EQ(engine.gains().psg, 1.0F);
    REQUIRE_EQ(engine.gains().scc, 1.0F);
    REQUIRE_EQ(engine.gains().opll, 1.0F);
    REQUIRE_EQ(
        engine.setGains({-1.0F, 1.0F, 1.0F, 1.0F}),
        false);
    REQUIRE_EQ(
        engine.setGains(MixerGains{
            .master = 100.0F,
            .psg = 1.0F,
            .scc = 0.0F,
            .opll = 0.0F,
        }),
        true);
    REQUIRE_EQ(engine.session().setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(engine.session().queueNoteOn(0, 60), true);

    std::vector<float> output(4'096 * 2);
    const auto result = engine.render(output);
    REQUIRE_EQ(result.ok(), true);
    REQUIRE_EQ(result.clipped, true);
    REQUIRE_EQ(
        std::all_of(
            output.begin(),
            output.end(),
            [](float sample) {
                return sample >= -1.0F && sample <= 1.0F;
            }),
        true);

    std::array<float, 3> invalid{1.0F, 1.0F, 1.0F};
    const auto invalid_result = engine.render(invalid);
    REQUIRE_EQ(invalid_result.error, RenderError::InvalidBuffer);
    REQUIRE_EQ(invalid, std::array<float, 3>{0.0F, 0.0F, 0.0F});
}

void testEngineCorePublishesOneSixtiethOpllScope() {
    EngineCore engine;
    REQUIRE_EQ(
        engine.session().setSequenceEnvelope(
            8,
            {0x10, 0x00, 0x40, 0xEF, 0x01, 0x60}),
        true);
    REQUIRE_EQ(engine.session().queueNoteOn(8, 60), true);
    std::vector<float> output(800 * 2);
    REQUIRE_EQ(engine.render(output).ok(), true);

    OpllScopeFrame scope{};
    REQUIRE_EQ(engine.takeOpllScopeFrame(scope), true);
    REQUIRE_EQ(scope.sequence, static_cast<std::uint64_t>(1));
    REQUIRE_EQ(
        std::any_of(
            scope.samples.begin(),
            scope.samples.end(),
            [](float sample) {
                return std::abs(sample) > 0.00001F;
            }),
        true);
    REQUIRE_EQ(
        std::any_of(
            scope.mixed_samples.begin(),
            scope.mixed_samples.end(),
            [](float sample) {
                return std::abs(sample) > 0.00001F;
            }),
        true);
    REQUIRE_EQ(engine.takeOpllScopeFrame(scope), false);
}

void testSccPresetGenerationIncludesDocumentedHarmonics() {
    const auto one = generateSccPreset(
        SccWavePreset::Sine,
        SccHarmonic::One);
    const auto one_and_half = generateSccPreset(
        SccWavePreset::Sine,
        SccHarmonic::OneAndHalf);
    const auto two = generateSccPreset(
        SccWavePreset::Sine,
        SccHarmonic::Two);
    const auto three = generateSccPreset(
        SccWavePreset::Sine,
        SccHarmonic::Three);
    const auto four = generateSccPreset(
        SccWavePreset::Sine,
        SccHarmonic::Four);
    const auto pulse_25 = generateSccPreset(
        SccWavePreset::Pulse25,
        SccHarmonic::One);
    const auto pulse_12_5 = generateSccPreset(
        SccWavePreset::Pulse12_5,
        SccHarmonic::One);

    REQUIRE_EQ(one[0], static_cast<std::int8_t>(0));
    REQUIRE_EQ(two[0], static_cast<std::int8_t>(0));
    REQUIRE_EQ(two[8], static_cast<std::int8_t>(0));
    REQUIRE_EQ(one_and_half == one, false);
    REQUIRE_EQ(one_and_half == two, false);
    REQUIRE_EQ(three == two, false);
    REQUIRE_EQ(four == three, false);
    REQUIRE_EQ(pulse_25 == pulse_12_5, false);
    REQUIRE_EQ(static_cast<int>(pulse_25[0]) > 0, true);
    REQUIRE_EQ(static_cast<int>(pulse_12_5[4]) < 0, true);
    REQUIRE_EQ(
        *std::max_element(
            one_and_half.begin(),
            one_and_half.end()),
        static_cast<std::int8_t>(127));

    constexpr std::array presets{
        SccWavePreset::Sine,
        SccWavePreset::Square,
        SccWavePreset::Triangle,
        SccWavePreset::Saw,
        SccWavePreset::Pulse25,
        SccWavePreset::Pulse12_5,
    };
    constexpr std::array harmonics{
        SccHarmonic::One,
        SccHarmonic::OneAndHalf,
        SccHarmonic::Two,
        SccHarmonic::Three,
        SccHarmonic::Four,
    };
    for (const auto preset : presets) {
        for (const auto harmonic : harmonics) {
            const auto waveform = generateSccPreset(preset, harmonic);
            REQUIRE_EQ(
                *std::min_element(waveform.begin(), waveform.end()),
                static_cast<std::int8_t>(-128));
            REQUIRE_EQ(
                *std::max_element(waveform.begin(), waveform.end()),
                static_cast<std::int8_t>(127));
        }
    }
}

void testSccAverageUsesCircularThreeSampleWindow() {
    SccWaveform impulse{};
    impulse[0] = static_cast<std::int8_t>(90);
    const auto averaged = averageSccWaveform(impulse);
    REQUIRE_EQ(averaged[0], static_cast<std::int8_t>(30));
    REQUIRE_EQ(averaged[1], static_cast<std::int8_t>(30));
    REQUIRE_EQ(averaged[31], static_cast<std::int8_t>(30));
    REQUIRE_EQ(averaged[2], static_cast<std::int8_t>(0));
}

void testSccMergeFindsCircularPhaseAndPreservesLevel() {
    const auto current = generateSccPreset(
        SccWavePreset::Triangle,
        SccHarmonic::One);
    const auto rotated = rotateSccWaveform(current, 5);
    const auto result = mergeSccWaveforms(
        current,
        rotated,
        SccMergeOptions{
            .amount = 0.5,
            .auto_phase = true,
            .allow_polarity_inversion = true,
            .preserve_volume = true,
        });
    REQUIRE_EQ(result.circular_shift, static_cast<std::size_t>(5));
    REQUIRE_EQ(result.polarity_inverted, false);
    REQUIRE_EQ(result.waveform, current);
}

void testSccRandomPresetRecipesAreDeterministicAndCoverOptions() {
    const auto first = makeSccRandomPresetRecipe(0x12345678U);
    const auto second = makeSccRandomPresetRecipe(0x12345678U);
    REQUIRE_EQ(first, second);
    REQUIRE_EQ(first.stage_count >= 2, true);
    REQUIRE_EQ(first.stage_count <= 4, true);
    REQUIRE_EQ(
        generateSccRandomPreset(first),
        generateSccRandomPreset(second));

    std::array<bool, 6> saw_preset{};
    std::array<bool, 5> saw_harmonic{};
    std::array<bool, 3> saw_range{};
    std::array<bool, 5> saw_stage_count{};
    std::array<bool, 2> saw_horizontal{};
    std::array<bool, 2> saw_vertical{};
    std::array<bool, 2> saw_auto_phase{};
    std::array<bool, 2> saw_polarity{};
    std::array<bool, 2> saw_preserve_volume{};
    for (std::uint32_t seed = 0; seed < 4096; ++seed) {
        const auto recipe = makeSccRandomPresetRecipe(seed);
        REQUIRE_EQ(recipe.stage_count >= 2, true);
        REQUIRE_EQ(recipe.stage_count <= 4, true);
        saw_stage_count[recipe.stage_count] = true;
        saw_range[static_cast<std::size_t>(recipe.apply_range)] = true;
        std::array<bool, 6> used_in_recipe{};
        for (std::size_t index = 0; index < recipe.stage_count; ++index) {
            const auto& stage = recipe.stages[index];
            const auto preset = static_cast<std::size_t>(stage.preset);
            const auto harmonic = static_cast<std::size_t>(stage.harmonic);
            REQUIRE_EQ(preset < saw_preset.size(), true);
            REQUIRE_EQ(harmonic < saw_harmonic.size(), true);
            REQUIRE_EQ(used_in_recipe[preset], false);
            REQUIRE_EQ(stage.merge.amount >= 0.20, true);
            REQUIRE_EQ(stage.merge.amount <= 0.80, true);
            used_in_recipe[preset] = true;
            saw_preset[preset] = true;
            saw_harmonic[harmonic] = true;
            saw_horizontal[stage.flip_horizontal ? 1U : 0U] = true;
            saw_vertical[stage.flip_vertical ? 1U : 0U] = true;
            saw_auto_phase[stage.merge.auto_phase ? 1U : 0U] = true;
            saw_polarity[
                stage.merge.allow_polarity_inversion ? 1U : 0U] = true;
            saw_preserve_volume[
                stage.merge.preserve_volume ? 1U : 0U] = true;
        }
    }
    REQUIRE_EQ(
        std::all_of(saw_preset.begin(), saw_preset.end(), [](bool value) {
            return value;
        }),
        true);
    REQUIRE_EQ(
        std::all_of(saw_harmonic.begin(), saw_harmonic.end(), [](bool value) {
            return value;
        }),
        true);
    REQUIRE_EQ(saw_stage_count[2] && saw_stage_count[3] && saw_stage_count[4], true);
    REQUIRE_EQ(
        std::all_of(saw_range.begin(), saw_range.end(), [](bool value) {
            return value;
        }),
        true);
    for (const auto& values :
         {saw_horizontal,
          saw_vertical,
          saw_auto_phase,
          saw_polarity,
          saw_preserve_volume}) {
        REQUIRE_EQ(values[0] && values[1], true);
    }

    SccWaveform current{};
    current.fill(static_cast<std::int8_t>(23));
    auto left_recipe = first;
    left_recipe.apply_range = SccApplyRange::LeftHalf;
    const auto left = mgstc::engine::applySccRandomPreset(
        current, left_recipe);
    REQUIRE_EQ(
        std::equal(left.begin() + 16, left.end(), current.begin() + 16),
        true);
    auto right_recipe = first;
    right_recipe.apply_range = SccApplyRange::RightHalf;
    const auto right = mgstc::engine::applySccRandomPreset(
        current, right_recipe);
    REQUIRE_EQ(
        std::equal(right.begin(), right.begin() + 16, current.begin()),
        true);
}

void testSccWaveformUtilityTransforms() {
    SccWaveform waveform{};
    waveform[0] = static_cast<std::int8_t>(-128);
    waveform[1] = static_cast<std::int8_t>(64);
    const auto inverted = invertSccWaveform(waveform);
    REQUIRE_EQ(inverted[0], static_cast<std::int8_t>(127));
    REQUIRE_EQ(inverted[1], static_cast<std::int8_t>(-64));

    const auto mirrored = mirrorSccWaveform(waveform);
    REQUIRE_EQ(mirrored[0], waveform[31]);
    REQUIRE_EQ(mirrored[31], waveform[0]);

    const auto rotated = rotateSccWaveform(waveform, 1);
    REQUIRE_EQ(rotated[1], waveform[0]);
    REQUIRE_EQ(rotated[2], waveform[1]);

    const auto shifted_up = shiftSccWaveformVertically(waveform, 1);
    REQUIRE_EQ(shifted_up[0], static_cast<std::int8_t>(-127));
    REQUIRE_EQ(shifted_up[1], static_cast<std::int8_t>(65));

    auto near_ceiling = waveform;
    near_ceiling[4] = 127;
    const auto ceiling_limited =
        shiftSccWaveformVertically(near_ceiling, 1);
    REQUIRE_EQ(ceiling_limited, near_ceiling);

    const auto floor_limited =
        shiftSccWaveformVertically(waveform, -1);
    REQUIRE_EQ(floor_limited, waveform);

    const auto compressed =
        scaleSccWaveformVertically(waveform, 50);
    REQUIRE_EQ(compressed[0], static_cast<std::int8_t>(-64));
    REQUIRE_EQ(compressed[1], static_cast<std::int8_t>(32));
    const auto expanded =
        scaleSccWaveformVertically(waveform, 200);
    REQUIRE_EQ(expanded[0], static_cast<std::int8_t>(-128));
    REQUIRE_EQ(expanded[1], static_cast<std::int8_t>(127));

    SccWaveform candidate{};
    candidate.fill(42);
    const auto left = applySccWaveformRange(
        waveform,
        candidate,
        SccApplyRange::LeftHalf);
    const auto right = applySccWaveformRange(
        waveform,
        candidate,
        SccApplyRange::RightHalf);
    for (std::size_t index = 0; index < waveform.size(); ++index) {
        REQUIRE_EQ(
            left[index],
            index < 16 ? candidate[index] : waveform[index]);
        REQUIRE_EQ(
            right[index],
            index < 16 ? waveform[index] : candidate[index]);
    }

    const auto normalized = normalizeSccWaveform(waveform);
    REQUIRE_EQ(
        *std::min_element(normalized.begin(), normalized.end()),
        static_cast<std::int8_t>(-128));
    REQUIRE_EQ(
        *std::max_element(normalized.begin(), normalized.end()),
        static_cast<std::int8_t>(127));

    SccWaveform positive_offset{};
    positive_offset.fill(40);
    positive_offset[0] = 10;
    positive_offset[1] = 80;
    const auto offset_normalized =
        normalizeSccWaveform(positive_offset);
    REQUIRE_EQ(
        *std::min_element(
            offset_normalized.begin(), offset_normalized.end()),
        static_cast<std::int8_t>(-128));
    REQUIRE_EQ(
        *std::max_element(
            offset_normalized.begin(), offset_normalized.end()),
        static_cast<std::int8_t>(127));

    SccWaveform constant{};
    constant.fill(42);
    REQUIRE_EQ(normalizeSccWaveform(constant), SccWaveform{});
}

void testRuntimeUsesMgsTrackOrder() {
    RuntimeSession session(16, 16);
    REQUIRE_EQ(session.setSequenceEnvelope(8, {0x0D}), true);
    REQUIRE_EQ(session.setSequenceEnvelope(3, {0x0E}), true);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F}), true);

    const auto result = session.processTick();
    REQUIRE_EQ(result.ok(), true);
    REQUIRE_EQ(
        std::vector<RegisterWrite>(
            session.writes().begin(),
            session.writes().end()),
        std::vector<RegisterWrite>({
            {0, 0, ChipId::Psg, 0, 8, 15, 0, WriteReason::Volume},
            {0, 1, ChipId::Scc, 2, 0, 14, 3, WriteReason::Volume},
            {0, 2, ChipId::Opll, 0, 0x30, 2, 8, WriteReason::Volume},
        }));
}

void testPsgToneNoiseAndFrequencyMapping() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(16);

    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            0,
            {0, MeaningEventKind::RegisterWrite, 0, 0xAB},
            0,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            0,
            {0, MeaningEventKind::RegisterWrite, 1, 0x01},
            0,
            output),
        MapError::None);
    output.clear();
    mapper.beginTick();

    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            0,
            {0, MeaningEventKind::ToneNoiseMode, 3, 0},
            1,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            0,
            {0, MeaningEventKind::FrequencyDelta, 3, 0},
            1,
            output),
        MapError::None);

    REQUIRE_EQ(output.writes()[0].address, static_cast<std::uint8_t>(7));
    REQUIRE_EQ(output.writes()[0].value, static_cast<std::uint8_t>(0xB0));
    REQUIRE_EQ(output.writes()[1].address, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(output.writes()[1].value, static_cast<std::uint8_t>(0xA8));
    REQUIRE_EQ(output.writes()[2].address, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(output.writes()[2].value, static_cast<std::uint8_t>(0x01));
}

void testSccWaveUsesSharedChannelFourFiveRam() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(64);
    std::array<std::uint8_t, 32> wave{};
    for (std::size_t index = 0; index < wave.size(); ++index) {
        wave[index] = static_cast<std::uint8_t>(index * 3);
    }

    REQUIRE_EQ(
        mapper.writeSccWave(6, wave, 3, output),
        MapError::None);
    REQUIRE_EQ(output.size(), static_cast<std::size_t>(32));
    REQUIRE_EQ(output.writes().front().address, static_cast<std::uint8_t>(96));
    REQUIRE_EQ(output.writes().back().address, static_cast<std::uint8_t>(127));
    REQUIRE_EQ(output.writes().back().value, wave.back());

    output.clear();
    mapper.beginTick();
    REQUIRE_EQ(
        mapper.writeSccWave(7, wave, 4, output),
        MapError::None);
    REQUIRE_EQ(output.writes().front().address, static_cast<std::uint8_t>(96));
}

void testOpllOriginalPatchThenYThenVolume() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(16);
    const std::array<std::uint8_t, 8> patch{
        0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26,
    };
    REQUIRE_EQ(
        mapper.defineOpllOriginalPatch(17, patch),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            8,
            {0, MeaningEventKind::Patch, 17, 0},
            5,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            8,
            {0, MeaningEventKind::RegisterWrite, 2, 0x14},
            5,
            output),
        MapError::None);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            8,
            {0, MeaningEventKind::Volume, 12, 0},
            5,
            output),
        MapError::None);

    REQUIRE_EQ(output.size(), static_cast<std::size_t>(11));
    for (std::size_t index = 0; index < patch.size(); ++index) {
        REQUIRE_EQ(output.writes()[index].address, index);
        REQUIRE_EQ(output.writes()[index].value, patch[index]);
    }
    REQUIRE_EQ(output.writes()[8].address, static_cast<std::uint8_t>(0x30));
    REQUIRE_EQ(output.writes()[8].value, static_cast<std::uint8_t>(0x0F));
    REQUIRE_EQ(output.writes()[9].address, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(output.writes()[9].value, static_cast<std::uint8_t>(0x14));
    REQUIRE_EQ(output.writes()[10].address, static_cast<std::uint8_t>(0x30));
    REQUIRE_EQ(output.writes()[10].value, static_cast<std::uint8_t>(0x03));
}

void testSccFrequencyDeltaAndIgnoredY() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(8);
    mapper.setSccPeriod(0, 0x01AB);

    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            3,
            {0, MeaningEventKind::RegisterWrite, 2, 0x55},
            0,
            output),
        MapError::None);
    REQUIRE_EQ(output.size(), static_cast<std::size_t>(0));
    REQUIRE_EQ(
        mapper.mapMeaningEvent(
            3,
            {0, MeaningEventKind::FrequencyDelta, 3, 0},
            0,
            output),
        MapError::None);
    REQUIRE_EQ(output.writes()[0].port, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(output.writes()[0].value, static_cast<std::uint8_t>(0xA8));
    REQUIRE_EQ(output.writes()[1].value, static_cast<std::uint8_t>(0x01));
}

void testOpllFrequencyDeltaKeepsMgsdrvOctaveWindow() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(64);
    REQUIRE_EQ(
        mapper.writeOpllPitch(8, {0x0AC, 4}, true, 0, output, false),
        MapError::None);

    const auto read_pitch = [](const RegisterWriteBuffer& writes) {
        int low = -1;
        int high = -1;
        for (const auto& write : writes.writes()) {
            if (write.chip != ChipId::Opll) {
                continue;
            }
            if (write.address == 0x10) {
                low = write.value;
            }
            if (write.address == 0x20) {
                high = write.value;
            }
        }
        return std::pair<int, int>{
            low | ((high & 1) << 8),
            (high >> 1) & 7};
    };
    REQUIRE_EQ(read_pitch(output), (std::pair<int, int>{0x0AC, 4}));

    constexpr std::array<int, 8> deltas{
        45, -111, 80, -25, -28, 38, -21, -74};
    constexpr std::array<std::pair<int, int>, 8> expected{{
        {0x0D9, 4},
        {0x117, 3},
        {0x0BA, 4},
        {0x14E, 3},
        {0x132, 3},
        {0x158, 3},
        {0x143, 3},
        {0x0F9, 3},
    }};
    for (std::size_t index = 0; index < deltas.size(); ++index) {
        output.clear();
        REQUIRE_EQ(
            mapper.mapMeaningEvent(
                8,
                {0, MeaningEventKind::FrequencyDelta, deltas[index], 0},
                0,
                output),
            MapError::None);
        REQUIRE_EQ(read_pitch(output), expected[index]);
    }
}

void testPsgAndSccFrequencyDeltaWraps16Bit() {
    RegisterMapper psg;
    RegisterWriteBuffer psg_out(8);
    REQUIRE_EQ(
        psg.mapMeaningEvent(
            0, {0, MeaningEventKind::RegisterWrite, 0, 0x11}, 0, psg_out),
        MapError::None);
    REQUIRE_EQ(
        psg.mapMeaningEvent(
            0, {0, MeaningEventKind::RegisterWrite, 1, 0x00}, 0, psg_out),
        MapError::None);
    psg_out.clear();
    REQUIRE_EQ(
        psg.mapMeaningEvent(
            0, {0, MeaningEventKind::FrequencyDelta, 127, 0}, 0, psg_out),
        MapError::None);
    REQUIRE_EQ(psg_out.writes()[0].value, static_cast<std::uint8_t>(0x92));
    REQUIRE_EQ(psg_out.writes()[1].value, static_cast<std::uint8_t>(0xFF));

    RegisterMapper scc;
    RegisterWriteBuffer scc_out(8);
    scc.setSccPeriod(0, 0x0011);
    REQUIRE_EQ(
        scc.mapMeaningEvent(
            3, {0, MeaningEventKind::FrequencyDelta, 127, 0}, 0, scc_out),
        MapError::None);
    REQUIRE_EQ(scc_out.writes()[0].value, static_cast<std::uint8_t>(0x92));
    REQUIRE_EQ(scc_out.writes()[1].value, static_cast<std::uint8_t>(0xFF));
}

void testOpllFrequencyDeltaPackedOverflowsBlock() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(64);
    REQUIRE_EQ(
        mapper.writeOpllPitch(8, {0x0AC, 5}, true, 0, output, false),
        MapError::None);
    constexpr std::array<std::uint8_t, 6> expected_high{
        0x1B, 0x1C, 0x1E, 0x1F, 0x11, 0x12};
    constexpr std::array<std::uint8_t, 6> expected_low{
        0x2B, 0xFD, 0xCF, 0x4E, 0x20, 0xF2};
    for (std::size_t index = 0; index < 6; ++index) {
        output.clear();
        REQUIRE_EQ(
            mapper.mapMeaningEvent(
                8, {0, MeaningEventKind::FrequencyDelta, 127, 0}, 0, output),
            MapError::None);
        int high = -1;
        int low = -1;
        for (const auto& write : output.writes()) {
            if (write.address == 0x20) {
                high = write.value;
            }
            if (write.address == 0x10) {
                low = write.value;
            }
        }
        REQUIRE_EQ(high, static_cast<int>(expected_high[index]));
        REQUIRE_EQ(low, static_cast<int>(expected_low[index]));
    }
}

void testRegisterWriteBufferPreservesDuplicatesAndStopsAtCapacity() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(2);
    const MeaningEvent volume{0, MeaningEventKind::Volume, 9, 0};

    REQUIRE_EQ(mapper.mapMeaningEvent(0, volume, 0, output), MapError::None);
    REQUIRE_EQ(mapper.mapMeaningEvent(0, volume, 0, output), MapError::None);
    REQUIRE_EQ(output.writes()[0].value, output.writes()[1].value);
    REQUIRE_EQ(
        mapper.mapMeaningEvent(0, volume, 0, output),
        MapError::BufferOverflow);
    REQUIRE_EQ(output.size(), static_cast<std::size_t>(2));
}

void testPsgHardwareEnvelopeSharedState() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(16);
    PsgHardwareEnvelopeState shared;
    PsgTrackEnvelopeMode track;

    REQUIRE_EQ(
        shared.setPeriod(0, 0x1234, 2, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.writes()[0].address, static_cast<std::uint8_t>(11));
    REQUIRE_EQ(output.writes()[0].value, static_cast<std::uint8_t>(0x34));
    REQUIRE_EQ(output.writes()[1].address, static_cast<std::uint8_t>(12));
    REQUIRE_EQ(output.writes()[1].value, static_cast<std::uint8_t>(0x12));
    REQUIRE_EQ(
        output.writes()[0].reason,
        WriteReason::HardwareEnvelope);

    REQUIRE_EQ(track.selectHardware(shared, 10), true);
    REQUIRE_EQ(track.hardwareEnabled(), true);
    REQUIRE_EQ(track.trackVolume(), static_cast<std::uint8_t>(15));
    REQUIRE_EQ(
        track.keyOn(0, shared, 0, 0, true, 3, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.writes()[2].address, static_cast<std::uint8_t>(13));
    REQUIRE_EQ(output.writes()[2].value, static_cast<std::uint8_t>(10));
    REQUIRE_EQ(output.writes()[3].address, static_cast<std::uint8_t>(8));
    REQUIRE_EQ(output.writes()[3].value, static_cast<std::uint8_t>(0x10));

    track.setFixedVolume(7);
    REQUIRE_EQ(track.hardwareEnabled(), false);
    const auto before = output.size();
    REQUIRE_EQ(
        track.keyOn(0, shared, 0, 0, true, 4, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.size(), before);
}

void testPsgHardwareShapeRestartSuppression() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(8);
    PsgHardwareEnvelopeState shared;
    PsgTrackEnvelopeMode track;
    REQUIRE_EQ(track.selectHardware(shared, 12), true);

    REQUIRE_EQ(
        track.keyOn(1, shared, 3, 5, true, 0, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(output.writes()[0].address, static_cast<std::uint8_t>(9));
    REQUIRE_EQ(output.writes()[0].value, static_cast<std::uint8_t>(0x10));

    output.clear();
    REQUIRE_EQ(
        track.keyOn(1, shared, 0, 0, false, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.size(), static_cast<std::size_t>(0));
}

void testNineVoiceRhythmSharedRegisters() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(16);
    NineVoiceRhythmState rhythm;

    REQUIRE_EQ(
        rhythm.enterRhythmMode(0, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.writes()[0].address, static_cast<std::uint8_t>(0x0E));
    REQUIRE_EQ(output.writes()[0].value, static_cast<std::uint8_t>(0x20));

    REQUIRE_EQ(
        rhythm.applyLowerVolume(8, 3, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(
        rhythm.applyPatchVolume(8, 4, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(rhythm.volumeRegister(0x37), static_cast<std::uint8_t>(0x53));
    REQUIRE_EQ(output.writes()[2].address, static_cast<std::uint8_t>(0x37));
    REQUIRE_EQ(output.writes()[2].value, static_cast<std::uint8_t>(0x53));

    REQUIRE_EQ(
        rhythm.applyLowerVolume(9, 5, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(
        rhythm.applyPatchVolume(9, 7, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(rhythm.volumeRegister(0x38), static_cast<std::uint8_t>(0x85));

    const auto before = output.size();
    REQUIRE_EQ(
        rhythm.applyPatchVolume(8, 15, 1, mapper, output),
        MapError::InvalidValue);
    REQUIRE_EQ(output.size(), before);

    REQUIRE_EQ(
        rhythm.silencePatchControlledDrum(8, 2, mapper, output),
        MapError::None);
    REQUIRE_EQ(rhythm.volumeRegister(0x37), static_cast<std::uint8_t>(0xF3));
}

void testNineVoiceRhythmRetriggerWritesOffThenOn() {
    RegisterMapper mapper;
    RegisterWriteBuffer output(8);
    NineVoiceRhythmState rhythm;
    REQUIRE_EQ(
        rhythm.enterRhythmMode(0, mapper, output),
        MapError::None);
    REQUIRE_EQ(
        rhythm.trigger(0x01, 14, 1, mapper, output),
        MapError::None);
    REQUIRE_EQ(output.writes()[1].value, static_cast<std::uint8_t>(0x20));
    REQUIRE_EQ(output.writes()[2].value, static_cast<std::uint8_t>(0x21));
    REQUIRE_EQ(rhythm.rhythmRegister(), static_cast<std::uint8_t>(0x21));
}

void testRuntimeAppliesTrackAndCommonAttenuation() {
    RuntimeSession session(16, 16);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(session.setTrackVolume(0, 12), true);
    REQUIRE_EQ(session.setMasterAttenuation(2), true);
    REQUIRE_EQ(session.setTrackAttenuation(0, 1), true);

    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(9));
}

void testRuntimeRetriggerRestartsSequenceOnSameTick() {
    RuntimeSession session(16, 16);
    REQUIRE_EQ(session.setSequenceEnvelope(3, {0x0F, 0x08}), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(15));
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(8));

    REQUIRE_EQ(session.queueKeyOn(3), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes()[3].value, static_cast<std::uint8_t>(15));
}

void testRuntimePsgHardwareEnvelopeOverridesSoftwareVolume() {
    RuntimeSession session(16, 16);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(session.selectPsgHardwareEnvelope(0, 10), true);
    REQUIRE_EQ(session.queuePsgHardwareEnvelopePeriod(0, 0x1234), true);
    REQUIRE_EQ(session.queueKeyOn(0), true);

    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(8));
    REQUIRE_EQ(session.writes()[0].address, static_cast<std::uint8_t>(11));
    REQUIRE_EQ(session.writes()[1].address, static_cast<std::uint8_t>(12));
    REQUIRE_EQ(session.writes()[2].address, static_cast<std::uint8_t>(7));
    REQUIRE_EQ(session.writes()[3].address, static_cast<std::uint8_t>(6));
    REQUIRE_EQ(session.writes()[4].address, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(session.writes()[5].address, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(session.writes()[6].address, static_cast<std::uint8_t>(13));
    REQUIRE_EQ(session.writes()[7].address, static_cast<std::uint8_t>(8));
    REQUIRE_EQ(session.writes()[7].value, static_cast<std::uint8_t>(0x10));

    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(0));
    REQUIRE_EQ(session.setPsgFixedVolume(0, 15), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    REQUIRE_EQ(session.writes().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(session.writes()[0].value, static_cast<std::uint8_t>(15));
}

void testSpscQueuePreservesFifoAcrossWrap() {
    SpscQueue<std::uint32_t, 3> queue;
    REQUIRE_EQ(queue.capacity(), static_cast<std::size_t>(3));
    REQUIRE_EQ(queue.approximateSize(), static_cast<std::size_t>(0));
    REQUIRE_EQ(queue.tryPush(10), true);
    REQUIRE_EQ(queue.tryPush(20), true);
    REQUIRE_EQ(queue.tryPush(30), true);
    REQUIRE_EQ(queue.tryPush(40), false);

    std::uint32_t value{};
    REQUIRE_EQ(queue.tryPop(value), true);
    REQUIRE_EQ(value, static_cast<std::uint32_t>(10));
    REQUIRE_EQ(queue.tryPush(40), true);
    REQUIRE_EQ(queue.approximateSize(), static_cast<std::size_t>(3));
    REQUIRE_EQ(queue.tryPop(value), true);
    REQUIRE_EQ(value, static_cast<std::uint32_t>(20));
    REQUIRE_EQ(queue.tryPop(value), true);
    REQUIRE_EQ(value, static_cast<std::uint32_t>(30));
    REQUIRE_EQ(queue.tryPop(value), true);
    REQUIRE_EQ(value, static_cast<std::uint32_t>(40));
    REQUIRE_EQ(queue.tryPop(value), false);
}

void testSpscQueueTransfersConcurrently() {
    constexpr std::uint32_t kCount = 20'000;
    SpscQueue<std::uint32_t, 64> queue;
    std::thread producer([&queue]() {
        for (std::uint32_t value = 0; value < kCount; ++value) {
            while (!queue.tryPush(value)) {
                std::this_thread::yield();
            }
        }
    });

    bool ordered = true;
    for (std::uint32_t expected = 0; expected < kCount; ++expected) {
        std::uint32_t actual{};
        while (!queue.tryPop(actual)) {
            std::this_thread::yield();
        }
        ordered = ordered && actual == expected;
    }
    producer.join();
    REQUIRE_EQ(ordered, true);
    REQUIRE_EQ(queue.approximateSize(), static_cast<std::size_t>(0));
}

void testRealtimeHostDrainsCommandsAndReportsRejections() {
    RealtimeEngineHost host;
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(17, 60)), true);
    REQUIRE_EQ(
        host.submit(EngineCommand::setMixerGains({
            .master = -1.0F,
            .psg = 1.0F,
            .scc = 1.0F,
            .opll = 1.0F,
        })),
        true);
    REQUIRE_EQ(host.submit(EngineCommand::stop()), true);
    REQUIRE_EQ(host.pendingCommandCount(), static_cast<std::size_t>(3));

    std::array<float, 2> output{};
    const auto result = host.render(output);
    REQUIRE_EQ(result.ok(), true);
    REQUIRE_EQ(host.pendingCommandCount(), static_cast<std::size_t>(0));

    EngineNotice notice{};
    REQUIRE_EQ(host.pollNotice(notice), true);
    REQUIRE_EQ(notice.type, EngineNoticeType::CommandRejected);
    REQUIRE_EQ(
        notice.command,
        mgstc::engine::EngineCommandType::NoteOn);
    REQUIRE_EQ(host.pollNotice(notice), true);
    REQUIRE_EQ(notice.type, EngineNoticeType::CommandRejected);
    REQUIRE_EQ(
        notice.command,
        mgstc::engine::EngineCommandType::SetMixerGains);
    REQUIRE_EQ(host.pollNotice(notice), false);
}

void testRealtimeHostCommandQueueHasFixedCapacity() {
    RealtimeEngineHost host;
    for (std::size_t index = 0;
         index < RealtimeEngineHost::kCommandCapacity;
         ++index) {
        REQUIRE_EQ(host.submit(EngineCommand::stop()), true);
    }
    REQUIRE_EQ(host.submit(EngineCommand::stop()), false);

    std::array<float, 2> output{};
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pendingCommandCount(), static_cast<std::size_t>(0));
    REQUIRE_EQ(host.submit(EngineCommand::stop()), true);
}

void testRealtimeHostDrainsPendingProgramLoads() {
    RealtimeEngineHost host;
    auto first = host.beginProgramEdit();
    auto second = host.beginProgramEdit();
    REQUIRE_EQ(first.valid(), true);
    REQUIRE_EQ(second.valid(), true);
    REQUIRE_EQ(
        first.engine->session().setSequenceEnvelope(3, {0x0F}),
        true);
    REQUIRE_EQ(
        second.engine->session().setSequenceEnvelope(3, {0x0E}),
        true);
    REQUIRE_EQ(host.submitProgram(first), true);
    REQUIRE_EQ(host.submitProgram(second), true);
    REQUIRE_EQ(host.beginProgramEdit().valid(), false);

    std::array<float, 256> output{};
    host.drainPendingCommands(output);
    REQUIRE_EQ(host.waitForPendingProgramActivation(
                   std::chrono::milliseconds(0)),
               true);
    REQUIRE_EQ(host.beginProgramEdit().valid(), true);
    auto spare = host.beginProgramEdit();
    REQUIRE_EQ(spare.valid(), true);
    REQUIRE_EQ(host.discardProgramEdit(spare), true);
}

void testProgramPoolLimitsEditingAndReusesReleasedSlot() {
    RealtimeEngineHost host;
    auto first = host.beginProgramEdit();
    auto second = host.beginProgramEdit();
    auto unavailable = host.beginProgramEdit();
    REQUIRE_EQ(first.valid(), true);
    REQUIRE_EQ(second.valid(), true);
    REQUIRE_EQ(unavailable.valid(), false);

    const auto released_slot = first.slot;
    const auto released_generation = first.generation;
    REQUIRE_EQ(host.discardProgramEdit(first), true);
    REQUIRE_EQ(first.valid(), false);

    auto reused = host.beginProgramEdit();
    REQUIRE_EQ(reused.valid(), true);
    REQUIRE_EQ(reused.slot, released_slot);
    REQUIRE_EQ(reused.generation > released_generation, true);
    REQUIRE_EQ(host.discardProgramEdit(reused), true);
    REQUIRE_EQ(host.discardProgramEdit(second), true);
}

void testProgramSnapshotActivatesAndRetriggersWithoutAudioAllocation() {
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(
        edit.engine->session().setSequenceEnvelope(0, {0x0F}),
        true);
    REQUIRE_EQ(edit.engine->session().setPsgToneNoise(0, 1, 0), true);
    const auto generation = edit.generation;
    REQUIRE_EQ(
        host.submitProgram(
            edit,
            ProgramAudition{
                .retrigger = true,
                .track = 0,
                .midi_note = 60,
            }),
        true);
    REQUIRE_EQ(edit.valid(), false);

    std::vector<float> output(4'096 * 2);
    const auto result = host.render(output);
    REQUIRE_EQ(result.ok(), true);
    REQUIRE_EQ(
        std::any_of(
            output.begin(),
            output.end(),
            [](float sample) {
                return std::abs(sample) > 0.001F;
            }),
        true);

    EngineNotice notice{};
    REQUIRE_EQ(host.pollNotice(notice), true);
    REQUIRE_EQ(notice.type, EngineNoticeType::ProgramActivated);
    REQUIRE_EQ(notice.generation, generation);
    REQUIRE_EQ(host.pollNotice(notice), false);

    // The previously active slot becomes UI-editable only after activation.
    auto next = host.beginProgramEdit();
    REQUIRE_EQ(next.valid(), true);
    REQUIRE_EQ(host.discardProgramEdit(next), true);
}

void testRealtimeHostPublishesOpllScopeToUiQueue() {
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(
        edit.engine->session().setSequenceEnvelope(
            8,
            {0x10, 0x00, 0x40, 0xEF, 0x01, 0x60}),
        true);
    REQUIRE_EQ(
        host.submitProgram(
            edit,
            ProgramAudition{
                .retrigger = true,
                .track = 8,
                .midi_note = 60,
            }),
        true);

    std::vector<float> output(OpllScopeFrame::kSampleCount * 2);
    REQUIRE_EQ(host.render(output).ok(), true);

    OpllScopeFrame scope{};
    REQUIRE_EQ(host.pollOpllScope(scope), true);
    REQUIRE_EQ(scope.sequence, static_cast<std::uint64_t>(1));
    REQUIRE_EQ(
        std::any_of(
            scope.samples.begin(),
            scope.samples.end(),
            [](float sample) {
                return std::abs(sample) > 0.00001F;
            }),
        true);
    REQUIRE_EQ(
        std::any_of(
            scope.mixed_samples.begin(),
            scope.mixed_samples.end(),
            [](float sample) {
                return std::abs(sample) > 0.00001F;
            }),
        true);
    REQUIRE_EQ(host.pollOpllScope(scope), false);
}

void testRealtimeHostPollLatestOpllScopeIsBoundedAndCoalesces() {
    RealtimeEngineHost host;
    std::vector<float> output(OpllScopeFrame::kSampleCount * 2);
    for (std::size_t index = 0;
         index < RealtimeEngineHost::kOpllScopeCapacity + 2;
         ++index) {
        REQUIRE_EQ(host.render(output).ok(), true);
    }

    OpllScopeFrame scope{};
    REQUIRE_EQ(host.pollLatestOpllScope(scope), true);
    REQUIRE_EQ(
        scope.sequence,
        static_cast<std::uint64_t>(
            RealtimeEngineHost::kOpllScopeCapacity));
    REQUIRE_EQ(host.pollOpllScope(scope), false);
    REQUIRE_EQ(host.pollLatestOpllScope(scope), false);
}

void testRealtimeHostSpectrogramCaptureIsOptInAndKeepsLastNote() {
    RealtimeEngineHost host;
    std::vector<float> output(OpllScopeFrame::kSampleCount * 2);
    REQUIRE_EQ(host.render(output).ok(), true);

    OpllScopeFrame scope{};
    REQUIRE_EQ(host.pollSpectrogramScope(scope), false);

    host.setSpectrogramCaptureEnabled(true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 64)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollSpectrogramScope(scope), true);
    REQUIRE_EQ(scope.guide_note, static_cast<std::uint8_t>(64));
    REQUIRE_EQ(scope.guide_track, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(scope.note_active, true);

    REQUIRE_EQ(host.submit(EngineCommand::noteOff(0)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollSpectrogramScope(scope), true);
    REQUIRE_EQ(scope.guide_note, static_cast<std::uint8_t>(64));
    REQUIRE_EQ(scope.guide_track, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(scope.note_active, false);

    REQUIRE_EQ(host.submit(EngineCommand::noteOn(8, 60)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollSpectrogramScope(scope), true);
    REQUIRE_EQ(scope.guide_note, static_cast<std::uint8_t>(60));
    REQUIRE_EQ(scope.guide_track, static_cast<std::uint8_t>(8));
    REQUIRE_EQ(scope.note_active, true);

    host.setSpectrogramCaptureEnabled(false);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollSpectrogramScope(scope), false);
}

void testInvalidAuditionKeepsProgramEditable() {
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(
        host.submitProgram(
            edit,
            ProgramAudition{
                .retrigger = true,
                .track = 0,
                .midi_note = 1,
            }),
        false);
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(host.discardProgramEdit(edit), true);
}

void testOpllPatchSemanticRoundTrip() {
    const std::array<std::uint8_t, 8> registers{
        0xFF, 0xAB, 0xDE, 0xD9, 0x12, 0x34, 0x56, 0x78};
    const auto patch = decodeOpllPatch(registers);

    REQUIRE_EQ(patch.modulator.amplitude_modulation, true);
    REQUIRE_EQ(patch.modulator.pitch_modulation, true);
    REQUIRE_EQ(patch.modulator.sustained_tone, true);
    REQUIRE_EQ(patch.modulator.key_rate_scaling, true);
    REQUIRE_EQ(patch.modulator.multiplier, static_cast<std::uint8_t>(15));
    REQUIRE_EQ(
        patch.modulator.key_scale_level,
        static_cast<std::uint8_t>(3));
    REQUIRE_EQ(patch.modulator.total_level, static_cast<std::uint8_t>(30));
    REQUIRE_EQ(patch.modulator.waveform, true);
    REQUIRE_EQ(patch.modulator.attack_rate, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(patch.modulator.decay_rate, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(patch.modulator.sustain_level, static_cast<std::uint8_t>(5));
    REQUIRE_EQ(patch.modulator.release_rate, static_cast<std::uint8_t>(6));
    REQUIRE_EQ(patch.carrier.waveform, true);
    REQUIRE_EQ(patch.feedback, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(encodeOpllPatch(patch), registers);

    const std::array<std::uint8_t, 8> expected_default{
        0x21, 0x21, 0x00, 0x00, 0xF0, 0xF0, 0x0F, 0x0F};
    REQUIRE_EQ(encodeOpllPatch(defaultOpllPatch()), expected_default);
}

void testYm2413RomPatchesComeFromEmu2413Table() {
    REQUIRE_EQ(ym2413RomPatch(0).has_value(), false);
    REQUIRE_EQ(ym2413RomPatch(16).has_value(), false);

    const auto violin = ym2413RomPatch(1);
    REQUIRE_EQ(violin.has_value(), true);
    REQUIRE_EQ(
        encodeOpllPatch(*violin),
        (std::array<std::uint8_t, 8>{
            0x71, 0x61, 0x1E, 0x17,
            0xD0, 0x78, 0x00, 0x17}));

    const auto electric_guitar = ym2413RomPatch(15);
    REQUIRE_EQ(electric_guitar.has_value(), true);
    REQUIRE_EQ(
        encodeOpllPatch(*electric_guitar),
        (std::array<std::uint8_t, 8>{
            0x41, 0x41, 0x89, 0x03,
            0xF1, 0xE4, 0xC0, 0x13}));
}

void testOpllEnvelopeTraceUsesEmu2413EgAndKeyOff() {
    const auto trace = traceOpllEnvelope(defaultOpllPatch(), 60);
    REQUIRE_EQ(trace.valid, true);
    REQUIRE_EQ(trace.midi_note, static_cast<std::uint8_t>(60));
    REQUIRE_EQ(
        OpllEnvelopeTrace::kKeyOffSeconds * 2.0F,
        OpllEnvelopeTrace::kDurationSeconds);
    const auto key_off_point = static_cast<std::size_t>(
        OpllEnvelopeTrace::kPointCount
        * OpllEnvelopeTrace::kKeyOffSeconds
        / OpllEnvelopeTrace::kDurationSeconds);
    const float before_key_off = *std::max_element(
        trace.carrier.begin(),
        trace.carrier.begin()
            + static_cast<std::ptrdiff_t>(key_off_point));
    REQUIRE_EQ(before_key_off > 0.9F, true);
    REQUIRE_EQ(trace.carrier.back() < 0.001F, true);

    auto no_attack = defaultOpllPatch();
    no_attack.carrier.attack_rate = 0;
    const auto silent_trace = traceOpllEnvelope(no_attack, 60);
    REQUIRE_EQ(silent_trace.valid, true);
    REQUIRE_EQ(
        *std::max_element(
            silent_trace.carrier.begin(),
            silent_trace.carrier.begin()
                + static_cast<std::ptrdiff_t>(key_off_point))
            < 0.001F,
        true);
}

void testMgsOpllDefinitionImportExportRoundTrip() {
    constexpr std::string_view source = R"(
; @v99 = { ignored }
@v17 = {
  10, 2,
  15, 3, 6, 0, 0, 1, 0, 0, 1, 0, 0,
  10,15, 2, 6, 0, 4, 0, 0, 1, 0, 0 ; carrier
}
)";
    const auto imported = parseMgsOpllDefinition(source);
    REQUIRE_EQ(imported.has_value(), true);
    REQUIRE_EQ(imported->number, static_cast<std::uint16_t>(17));
    REQUIRE_EQ(
        encodeOpllPatch(imported->patch),
        (std::array<std::uint8_t, 8>{
            0x21, 0x24, 0x0A, 0x02,
            0xF3, 0xAF, 0x60, 0x26}));

    const auto exported =
        formatMgsOpllDefinition(
            imported->patch, 31, "Test\r\nVoice");
    REQUIRE_EQ(
        exported,
        std::string(
            "@v31 = { ; Test  Voice\r\n"
            "; TL FB\r\n"
            "  10, 2,\r\n"
            "; AR DR SL RR KL MT AM VB EG KR DT\r\n"
            "  15, 3, 6, 0, 0, 1, 0, 0, 1, 0, 0,\r\n"
            "  10,15, 2, 6, 0, 4, 0, 0, 1, 0, 0 }\r\n"));
    const auto reimported = parseMgsOpllDefinition(exported);
    REQUIRE_EQ(reimported.has_value(), true);
    REQUIRE_EQ(reimported->number, static_cast<std::uint16_t>(31));
    REQUIRE_EQ(reimported->patch, imported->patch);

    constexpr std::string_view requested_format =
        "@v15 = { ; VoiceName\r\n"
        "; TL FB\r\n"
        "  24, 7,\r\n"
        "; AR DR SL RR KL MT AM VB EG KR DT\r\n"
        "   7, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0,\r\n"
        "  10, 7, 1, 1, 0, 1, 0, 1, 0, 0, 0 }\r\n";
    const auto requested = parseMgsOpllDefinition(requested_format);
    REQUIRE_EQ(requested.has_value(), true);
    REQUIRE_EQ(
        formatMgsOpllDefinition(
            requested->patch, 15, "VoiceName"),
        std::string(requested_format));
    REQUIRE_EQ(
        formatMgsOpllDefinition(
            requested->patch, 15, {}).starts_with(
                "@v15 = {\r\n"),
        true);
    constexpr std::string_view aligned_columns =
        "@v16 = {\r\n"
        "; TL FB\r\n"
        "   7, 7,\r\n"
        "; AR DR SL RR KL MT AM VB EG KR DT\r\n"
        "  15, 0, 0,15, 0,10, 0, 0, 1, 0, 0,\r\n"
        "   7, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0 }\r\n";
    const auto aligned = parseMgsOpllDefinition(aligned_columns);
    REQUIRE_EQ(aligned.has_value(), true);
    REQUIRE_EQ(
        formatMgsOpllDefinition(aligned->patch, 16, {}),
        std::string(aligned_columns));

    REQUIRE_EQ(
        parseMgsOpllDefinition("@v16={64,0}").has_value(),
        false);
    REQUIRE_EQ(
        parseMgsOpllDefinition(
            "@v32={0,0,0,0,0,0,0,0,0,0,0,0,"
            "0,0,0,0,0,0,0,0,0,0,0,0}").has_value(),
        false);
}

void testMgsSccDefinitionImportExportRoundTrip() {
    SccWaveform waveform{};
    for (std::size_t index = 0; index < waveform.size(); ++index) {
        waveform[index] = static_cast<std::int8_t>(
            static_cast<int>(index) * 8 - 128);
    }
    const auto exported =
        formatMgsSccDefinition(waveform, 7, "Test Voice");
    REQUIRE_EQ(
        exported.starts_with("@s7 = { ; Test Voice\r\n"),
        true);
    const auto imported = parseMgsSccDefinition(
        std::string("; leading comment\r\n") + exported);
    REQUIRE_EQ(imported.has_value(), true);
    REQUIRE_EQ(imported->number, static_cast<std::uint16_t>(7));
    REQUIRE_EQ(imported->waveform, waveform);

    constexpr std::string_view requested_format =
        "@s0 = { ; VoiceName\r\n"
        "  00 18 30 46 5a 6a 75 7d\r\n"
        "  7f 7d 75 6a 5a 46 30 18\r\n"
        "  00 e7 cf b9 a5 95 8a 82\r\n"
        "  80 82 8a 95 a5 b9 cf e7\r\n"
        "}\r\n";
    const auto requested = parseMgsSccDefinition(requested_format);
    REQUIRE_EQ(requested.has_value(), true);
    REQUIRE_EQ(
        formatMgsSccDefinition(
            requested->waveform, 0, "VoiceName"),
        std::string(requested_format));
    REQUIRE_EQ(
        formatMgsSccDefinition(
            requested->waveform, 0, {}).starts_with(
                "@s0 = {\r\n"),
        true);
    const auto compact = parseMgsSccDefinition(
        "@s02={"
        "00010203 04050607 08090a0b 0c0d0e0f "
        "10111213 14151617 18191a1b 1c1d1e1f}");
    REQUIRE_EQ(compact.has_value(), true);
    REQUIRE_EQ(compact->waveform[0], static_cast<std::int8_t>(0));
    REQUIRE_EQ(compact->waveform[31], static_cast<std::int8_t>(31));
    REQUIRE_EQ(
        parseMgsSccDefinition("@s0={00 ff}").has_value(),
        false);
    REQUIRE_EQ(
        parseMgsSccDefinition(
            "@s32={00 00 00 00 00 00 00 00 "
            "00 00 00 00 00 00 00 00 "
            "00 00 00 00 00 00 00 00 "
            "00 00 00 00 00 00 00 00}").has_value(),
        false);
}

void testTimbreLibraryCrudAndVersionedRoundTrip() {
    mgstc::engine::TimbreLibrary library;
    mgstc::engine::TimbreLibraryEntry opll;
    opll.category = mgstc::engine::TimbreCategory::Opll;
    opll.name = "\xE3\x83\xAA\xE3\x83\xBC\xE3\x83\x89";
    opll.tags = {"bright", "favorite"};
    opll.memo = "line 1\nline 2\twith tab";
    opll.favorite = true;
    opll.opll_registers = {
        0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
    const auto opll_id = library.add(opll, 100);
    REQUIRE_EQ(opll_id, static_cast<std::uint64_t>(1));

    mgstc::engine::TimbreLibraryEntry scc;
    scc.category = mgstc::engine::TimbreCategory::Scc;
    scc.name = "SCC Bass";
    for (std::size_t index = 0; index < scc.scc_waveform.size();
         ++index) {
        scc.scc_waveform[index] =
            static_cast<std::uint8_t>(index * 7);
    }
    const auto scc_id = library.add(scc, 101);
    REQUIRE_EQ(scc_id, static_cast<std::uint64_t>(2));
    REQUIRE_EQ(library.entries().size(), static_cast<std::size_t>(2));

    auto replacement = *library.find(opll_id);
    replacement.name = "Updated";
    replacement.category = mgstc::engine::TimbreCategory::Opll;
    REQUIRE_EQ(library.update(opll_id, replacement, 200), true);
    REQUIRE_EQ(library.find(opll_id)->created_unix_seconds, 100);
    REQUIRE_EQ(library.find(opll_id)->updated_unix_seconds, 200);
    REQUIRE_EQ(
        library.find(opll_id)->revision,
        static_cast<std::uint32_t>(2));

    std::string error;
    const auto restored =
        mgstc::engine::TimbreLibrary::deserialize(
            library.serialize(), &error);
    REQUIRE_EQ(restored.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    REQUIRE_EQ(restored->entries().size(), static_cast<std::size_t>(2));
    REQUIRE_EQ(restored->find(opll_id)->name, std::string("Updated"));
    REQUIRE_EQ(restored->find(opll_id)->memo, opll.memo);
    REQUIRE_EQ(restored->find(opll_id)->tags, opll.tags);
    REQUIRE_EQ(
        restored->find(opll_id)->revision,
        static_cast<std::uint32_t>(2));
    auto favorite_only = *library.find(opll_id);
    favorite_only.favorite = false;
    REQUIRE_EQ(library.update(opll_id, favorite_only, 201), true);
    REQUIRE_EQ(library.find(opll_id)->favorite, false);
    REQUIRE_EQ(
        library.find(opll_id)->revision,
        static_cast<std::uint32_t>(2));
    REQUIRE_EQ(
        restored->find(opll_id)->opll_registers,
        opll.opll_registers);
    auto touched = *restored;
    const auto revision_before_touch =
        touched.find(opll_id)->revision;
    REQUIRE_EQ(touched.touch(opll_id, 250), true);
    REQUIRE_EQ(
        touched.find(opll_id)->last_used_unix_seconds,
        static_cast<std::int64_t>(250));
    REQUIRE_EQ(
        touched.find(opll_id)->use_count,
        static_cast<std::uint32_t>(1));
    REQUIRE_EQ(
        touched.find(opll_id)->revision,
        revision_before_touch);
    REQUIRE_EQ(
        restored->find(scc_id)->scc_waveform,
        scc.scc_waveform);

    auto mutable_restored = *restored;
    REQUIRE_EQ(mutable_restored.erase(opll_id), true);
    REQUIRE_EQ(mutable_restored.erase(opll_id), false);
    const auto next_id = mutable_restored.add(opll, 300);
    REQUIRE_EQ(next_id, static_cast<std::uint64_t>(3));

    REQUIRE_EQ(
        mgstc::engine::TimbreLibrary::deserialize(
            "MGSTC_TIMBRE_LIBRARY\t2\r\n", &error).has_value(),
        false);
    REQUIRE_EQ(
        mgstc::engine::TimbreLibrary::deserialize(
            "MGSTC_TIMBRE_LIBRARY\t3\r\nO\tbroken\r\n",
            &error).has_value(),
        false);
}

void testTimbreTagsNormalizeMatchAndCollectUsage() {
    using namespace mgstc::engine;
    const auto presets = presetTimbreTags();
    REQUIRE_EQ(presets.size(), static_cast<std::size_t>(94));
    const std::array<std::string_view, 16> added_tags{
        "\xE6\x98\x8E\xE3\x82\x8B\xE3\x81\x84",
        "\xE6\x9A\x97\xE3\x81\x84",
        "\xE6\x9F\x94\xE3\x82\x89\xE3\x81\x8B\xE3\x81\x84",
        "\xE7\xA1\xAC\xE3\x81\x84",
        "\xE9\x87\x91\xE5\xB1\x9E\xE7\x9A\x84",
        "\xE6\xBE\x84\xE3\x82\x93\xE3\x81\xA0",
        "\xE3\x81\x96\xE3\x82\x89\xE3\x81\xA4\xE3\x81\x84\xE3\x81\x9F",
        "\xE5\xA4\xAA\xE3\x81\x84",
        "\xE7\xB4\xB0\xE3\x81\x84",
        "\xE6\xB8\x9B\xE8\xA1\xB0\xE9\x9F\xB3",
        "\xE6\x8C\x81\xE7\xB6\x9A\xE9\x9F\xB3",
        "\xE6\x8F\xBA\xE3\x82\x89\xE3\x81\x90",
        "\xE3\x82\xAE\xE3\x82\xBF\xE3\x83\xBC",
        "\xE3\x83\x99\xE3\x83\xBC\xE3\x82\xB9",
        "\xE3\x82\xB7\xE3\x83\xB3\xE3\x82\xBB",
        "\xE3\x82\xA8\xE3\x83\xAC\xE3\x82\xAD\xE3\x83\x99\xE3\x83\xBC\xE3\x82\xB9",
    };
    for (std::size_t index = 0; index < added_tags.size(); ++index) {
        const auto tag = added_tags[index];
        REQUIRE_EQ(presets[78 + index], tag);
        REQUIRE_EQ(isPresetTimbreTag(tag), true);
        std::vector<std::string> tags{std::string(tag)};
        REQUIRE_EQ(rewriteTimbreTag(tags, tag, "Custom"), false);
        REQUIRE_EQ(tags, std::vector<std::string>({std::string(tag)}));
    }

    const auto parsed = parseTimbreTags(
        " bright, Bright\xEF\xBC\x8C\xE5\x92\x8C\xE6\xA5\xBD\xE5\x99\xA8\npad ");
    REQUIRE_EQ(
        parsed,
        std::vector<std::string>({
            "bright",
            "\xE5\x92\x8C\xE6\xA5\xBD\xE5\x99\xA8",
            "pad",
        }));
    REQUIRE_EQ(
        serializeTimbreTags(parsed),
        std::string(
            "bright,\xE5\x92\x8C\xE6\xA5\xBD\xE5\x99\xA8,pad"));
    REQUIRE_EQ(
        containsAllTimbreTags(
            parsed, std::array<std::string, 2>{"PAD", "bright"}),
        true);
    REQUIRE_EQ(
        containsAllTimbreTags(
            parsed, std::array<std::string, 1>{"bass"}),
        false);

    const std::vector<std::vector<std::string>> tag_sets{
        {"Lead", "bright"},
        {"lead", "soft"},
        {"bright"},
    };
    const auto usage = collectTimbreTagUsage(tag_sets);
    const auto lead = std::find_if(
        usage.begin(), usage.end(),
        [](const TimbreTagUsage& item) {
            return item.name == "Lead";
        });
    REQUIRE_EQ(lead != usage.end(), true);
    REQUIRE_EQ(lead->count, static_cast<std::size_t>(2));

    std::vector<std::string> managed{
        "Lead", "bright", "soft"};
    REQUIRE_EQ(
        rewriteTimbreTag(managed, "lead", "bright"),
        true);
    REQUIRE_EQ(
        managed,
        std::vector<std::string>({"bright", "soft"}));
    REQUIRE_EQ(
        rewriteTimbreTag(managed, "BRIGHT", "Brightness"),
        true);
    REQUIRE_EQ(
        managed,
        std::vector<std::string>({"Brightness", "soft"}));
    REQUIRE_EQ(
        rewriteTimbreTag(managed, "soft", ""),
        true);
    REQUIRE_EQ(
        managed,
        std::vector<std::string>({"Brightness"}));
    const auto preset = std::string(presetTimbreTags().front());
    std::vector<std::string> preset_tags{preset, "Custom"};
    REQUIRE_EQ(isPresetTimbreTag(preset), true);
    REQUIRE_EQ(
        rewriteTimbreTag(preset_tags, preset, "Other"),
        false);

    TimbreLibrary managed_library;
    TimbreLibraryEntry first;
    first.name = "First";
    first.tags = {"Custom", "bright"};
    const auto first_id = managed_library.add(first, 10);
    auto second = first;
    second.name = "Second";
    const auto second_id = managed_library.add(second, 11);
    const auto first_revision =
        managed_library.find(first_id)->revision;
    const auto second_revision =
        managed_library.find(second_id)->revision;
    REQUIRE_EQ(
        managed_library.rewriteTag("custom", "bright", 20),
        static_cast<std::size_t>(2));
    REQUIRE_EQ(
        managed_library.find(first_id)->tags,
        std::vector<std::string>({"bright"}));
    REQUIRE_EQ(
        managed_library.find(first_id)->revision,
        first_revision);
    REQUIRE_EQ(
        managed_library.find(second_id)->revision,
        second_revision);
    REQUIRE_EQ(
        managed_library.find(second_id)->updated_unix_seconds,
        static_cast<std::int64_t>(20));

    CompositeTimbreLibrary managed_composites;
    auto managed_composite = defaultCompositeTimbre();
    managed_composite.tags = {"Custom", "Other"};
    const auto composite_id =
        managed_composites.add(managed_composite, 30);
    const auto composite_revision =
        managed_composites.find(composite_id)->revision;
    REQUIRE_EQ(
        managed_composites.rewriteTag("custom", "", 40),
        static_cast<std::size_t>(1));
    REQUIRE_EQ(
        managed_composites.find(composite_id)->timbre.tags,
        std::vector<std::string>({"Other"}));
    REQUIRE_EQ(
        managed_composites.find(composite_id)->revision,
        composite_revision);
}

void testTimbreLibrarySelectedExportAndNonDestructiveImport() {
    mgstc::engine::TimbreLibrary source;
    mgstc::engine::TimbreLibraryEntry opll;
    opll.category = mgstc::engine::TimbreCategory::Opll;
    opll.name = "Lead";
    opll.tags = {"bright"};
    opll.opll_registers = {
        0x71, 0x61, 0x1E, 0x17, 0xD0, 0x78, 0x00, 0x17};
    const auto exported_id = source.add(opll, 10);

    mgstc::engine::TimbreLibraryEntry unselected;
    unselected.category = mgstc::engine::TimbreCategory::Scc;
    unselected.name = "Do not export";
    source.add(unselected, 11);

    const auto selected_text = source.serializeEntry(exported_id);
    REQUIRE_EQ(selected_text.has_value(), true);
    const auto selected_file =
        mgstc::engine::TimbreLibrary::deserialize(*selected_text);
    REQUIRE_EQ(selected_file.has_value(), true);
    REQUIRE_EQ(
        selected_file->entries().size(),
        static_cast<std::size_t>(1));
    REQUIRE_EQ(selected_file->entries()[0].name, std::string("Lead"));
    REQUIRE_EQ(
        source.serializeEntry(9999).has_value(),
        false);

    mgstc::engine::TimbreLibrary destination;
    const auto original_id = destination.add(opll, 20);
    auto second = opll;
    second.name = "Lead(1)";
    destination.add(second, 21);
    mgstc::engine::TimbreLibraryEntry same_name_other_category;
    same_name_other_category.category =
        mgstc::engine::TimbreCategory::Scc;
    same_name_other_category.name = "Lead";
    destination.add(same_name_other_category, 22);

    std::string error;
    const auto imported_ids = destination.importSerialized(
        *selected_text, 30, &error);
    REQUIRE_EQ(imported_ids.has_value(), true);
    REQUIRE_EQ(imported_ids->size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(
        destination.find(original_id)->name,
        std::string("Lead"));
    const auto* imported = destination.find((*imported_ids)[0]);
    REQUIRE_EQ(imported != nullptr, true);
    REQUIRE_EQ(imported->name, std::string("Lead(2)"));
    REQUIRE_EQ(imported->created_unix_seconds, 30);
    REQUIRE_EQ(imported->updated_unix_seconds, 30);
    REQUIRE_EQ(imported->tags, std::vector<std::string>{"bright"});
    REQUIRE_EQ(imported->opll_registers, opll.opll_registers);

    const auto size_before_invalid = destination.entries().size();
    REQUIRE_EQ(
        destination.importSerialized("broken", 40, &error).has_value(),
        false);
    REQUIRE_EQ(destination.entries().size(), size_before_invalid);
}

void testMissingOpllAuthoringCopy() {
    using namespace mgstc::engine;
    auto legacy = defaultCompositeTimbre();
    auto& fm = legacy.layers.at(2);
    fm.base_timbre.reset();
    fm.base_opll_rom.reset();
    auto expected = legacy;
    expected.layers[2].base_opll_rom = 2;
    const auto check = [&](const CompositeTimbre& stored) {
        auto edit = stored;
        REQUIRE_EQ(completeMissingOpllBase(edit), true);
        REQUIRE_EQ(edit == expected, true);
        REQUIRE_EQ(completeMissingOpllBase(edit), false);
        REQUIRE_EQ(stored == legacy, true);
        auto saved = CompositeTimbreLibrary::deserializeTimbreFile(
            CompositeTimbreLibrary::serializeTimbreFile(edit, 1));
        REQUIRE_EQ(saved.has_value(), true);
        REQUIRE_EQ(*saved == expected, true);
        REQUIRE_EQ(completeMissingOpllBase(*saved), false);
    };
    const auto portable = CompositeTimbreLibrary::deserializeTimbreFile(
        CompositeTimbreLibrary::serializeTimbreFile(legacy, 0));
    REQUIRE_EQ(portable.has_value(), true);
    check(*portable);
    ToneLibraryDatabase db;
    const auto path = std::filesystem::temp_directory_path()
        / ("mgstc_f3_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sqlite");
    REQUIRE_EQ(db.open(path.string()), true);
    CompositeTimbreLibrary source;
    const auto id = source.add(legacy, 1);
    REQUIRE_EQ(db.replaceComposites(source), true);
    TimbreLibrary singles;
    CompositeTimbreLibrary loaded;
    REQUIRE_EQ(db.load(singles, loaded), true);
    REQUIRE_EQ(loaded.find(id) != nullptr, true);
    check(loaded.find(id)->timbre);
    REQUIRE_EQ(loaded.touch(id, 2), true);
    REQUIRE_EQ(db.replaceComposites(loaded), true);
    CompositeTimbreLibrary reread;
    REQUIRE_EQ(db.load(singles, reread), true);
    REQUIRE_EQ(reread.find(id) != nullptr, true);
    REQUIRE_EQ(reread.find(id)->timbre == legacy, true);
    db.close();
    REQUIRE_EQ(std::filesystem::remove(path), true);
    for (const auto rom : {0, 14, 15, 255}) {
        fm.base_opll_rom = static_cast<std::uint8_t>(rom);
        REQUIRE_EQ(completeMissingOpllBase(fm), false);
        REQUIRE_EQ(*fm.base_opll_rom, static_cast<std::uint8_t>(rom));
    }
    fm.base_timbre.emplace();
    fm.base_timbre->source = TimbreSource::Scc;
    fm.base_opll_rom.reset();
    REQUIRE_EQ(completeMissingOpllBase(fm), false);
    REQUIRE_EQ(fm.base_opll_rom.has_value(), false);
    fm.base_timbre->source = TimbreSource::Opll;
    fm.base_opll_rom = 0;
    REQUIRE_EQ(completeMissingOpllBase(fm), false);
    REQUIRE_EQ(fm.base_timbre.has_value(), true);
    REQUIRE_EQ(*fm.base_opll_rom, std::uint8_t{0});
}

void testToneLibrarySqliteV1RoundTripAndPortableFormat() {
    using namespace mgstc::engine;

    const auto db_path =
        std::filesystem::temp_directory_path()
        / "mgstc_tone_library_v1_test.sqlite";
    std::error_code remove_error;
    std::filesystem::remove(db_path, remove_error);
    const auto utf8_path = db_path.string();

    TimbreLibrary timbres;
    TimbreLibraryEntry opll;
    opll.category = TimbreCategory::Opll;
    opll.name = "SQLite OPLL";
    opll.tags = {"bright", "lead"};
    opll.memo = "opll memo";
    opll.favorite = true;
    opll.opll_registers = {0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
    const auto opll_id = timbres.add(opll, 100);

    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "SQLite SCC";
    scc.tags = {"bass", "lead"};
    scc.memo = "scc memo";
    for (std::size_t index = 0; index < scc.scc_waveform.size(); ++index) {
        scc.scc_waveform[index] = static_cast<std::uint8_t>(index * 7);
    }
    const auto scc_id = timbres.add(scc, 101);
    REQUIRE_EQ(timbres.touch(opll_id, 150), true);

    auto favorite_only = *timbres.find(opll_id);
    favorite_only.favorite = false;
    REQUIRE_EQ(timbres.update(opll_id, favorite_only, 160), true);
    REQUIRE_EQ(timbres.find(opll_id)->revision, static_cast<std::uint32_t>(1));

    CompositeTimbreLibrary composites;
    auto composite = defaultCompositeTimbre();
    composite.name = "SQLite Composite";
    composite.tags = {"layered", "lead"};
    composite.memo = "composite memo";
    composite.favorite = true;
    composite.playback_tempo = 130;
    composite.layers[1].base_timbre =
        makeSavedTimbreReference(*timbres.find(scc_id));
    const auto composite_id = composites.add(composite, 200);

    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(error.empty(), true);
        REQUIRE_EQ(database.userVersion(), ToneLibraryDatabase::kSchemaVersion);
        REQUIRE_EQ(database.replaceAll(timbres, composites, &error), true);
    }

    sqlite3* raw = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8_path.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* version_stmt = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(raw, "PRAGMA user_version;", -1, &version_stmt, nullptr),
        SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(version_stmt), SQLITE_ROW);
    REQUIRE_EQ(
        sqlite3_column_int(version_stmt, 0),
        ToneLibraryDatabase::kSchemaVersion);
    sqlite3_finalize(version_stmt);
    sqlite3_stmt* app_stmt = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(raw, "PRAGMA application_id;", -1, &app_stmt, nullptr),
        SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(app_stmt), SQLITE_ROW);
    REQUIRE_EQ(
        sqlite3_column_int(app_stmt, 0),
        static_cast<int>(ToneLibraryDatabase::kApplicationId));
    sqlite3_finalize(app_stmt);
    sqlite3_stmt* payload_stmt = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(
            raw,
            "SELECT payload_version FROM composite_timbres LIMIT 1;",
            -1,
            &payload_stmt,
            nullptr),
        SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(payload_stmt), SQLITE_ROW);
    REQUIRE_EQ(
        sqlite3_column_int(payload_stmt, 0),
        static_cast<int>(kCompositeSoundPayloadVersion));
    sqlite3_finalize(payload_stmt);
    sqlite3_close(raw);

    TimbreLibrary loaded_timbres;
    CompositeTimbreLibrary loaded_composites;
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(database.load(loaded_timbres, loaded_composites, &error), true);
        REQUIRE_EQ(database.userVersion(), ToneLibraryDatabase::kSchemaVersion);
    }

    REQUIRE_EQ(loaded_timbres.entries().size(), static_cast<std::size_t>(2));
    const auto* loaded_opll = loaded_timbres.find(opll_id);
    const auto* loaded_scc = loaded_timbres.find(scc_id);
    REQUIRE_EQ(loaded_opll != nullptr, true);
    REQUIRE_EQ(loaded_scc != nullptr, true);
    REQUIRE_EQ(loaded_opll->name, std::string("SQLite OPLL"));
    REQUIRE_EQ(loaded_opll->memo, std::string("opll memo"));
    REQUIRE_EQ(loaded_opll->favorite, false);
    REQUIRE_EQ(loaded_opll->use_count, static_cast<std::uint32_t>(1));
    REQUIRE_EQ(loaded_opll->last_used_unix_seconds, static_cast<std::int64_t>(150));
    REQUIRE_EQ(loaded_opll->opll_registers, opll.opll_registers);
    REQUIRE_EQ(loaded_scc->scc_waveform, scc.scc_waveform);
    REQUIRE_EQ(loaded_scc->tags.size(), static_cast<std::size_t>(2));

    REQUIRE_EQ(loaded_timbres.rewriteTag("lead", "solo", 300), static_cast<std::size_t>(2));
    REQUIRE_EQ(loaded_composites.rewriteTag("lead", "solo", 300), static_cast<std::size_t>(1));
    REQUIRE_EQ(loaded_timbres.erase(opll_id), true);

    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(
            database.replaceAll(loaded_timbres, loaded_composites, &error),
            true);
    }

    TimbreLibrary restored_timbres;
    CompositeTimbreLibrary restored_composites;
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(
            database.load(restored_timbres, restored_composites, &error),
            true);
    }
    REQUIRE_EQ(restored_timbres.find(opll_id) == nullptr, true);
    REQUIRE_EQ(restored_timbres.entries().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(restored_timbres.find(scc_id)->tags, std::vector<std::string>({"bass", "solo"}));
    REQUIRE_EQ(restored_composites.entries().size(), static_cast<std::size_t>(1));
    const auto* restored_composite = restored_composites.find(composite_id);
    REQUIRE_EQ(restored_composite != nullptr, true);
    REQUIRE_EQ(restored_composite->timbre.name, std::string("SQLite Composite"));
    REQUIRE_EQ(restored_composite->timbre.memo, std::string("composite memo"));
    REQUIRE_EQ(restored_composite->timbre.favorite, true);
    REQUIRE_EQ(restored_composite->timbre.playback_tempo, 130);
    REQUIRE_EQ(restored_composite->timbre.tags, std::vector<std::string>({"layered", "solo"}));
    REQUIRE_EQ(
        restored_composite->timbre.layers[1].base_timbre.has_value(),
        true);
    REQUIRE_EQ(
        restored_composite->timbre.layers[1].base_timbre->library_id,
        scc_id);

    auto original_sound = composite;
    original_sound.name.clear();
    original_sound.tags.clear();
    original_sound.memo.clear();
    original_sound.favorite = false;
    auto restored_sound = restored_composite->timbre;
    restored_sound.name.clear();
    restored_sound.tags.clear();
    restored_sound.memo.clear();
    restored_sound.favorite = false;
    REQUIRE_EQ(
        serializeCompositeSoundPayload(original_sound),
        serializeCompositeSoundPayload(restored_sound));
    {
        std::string payload_error;
        const auto blob = serializeCompositeSoundPayload(original_sound);
        REQUIRE_EQ(
            deserializeCompositeSoundPayload(
                blob,
                CompositeTimbre::kFormatVersion,
                &payload_error)
                .has_value(),
            false);
        const auto parsed_payload = deserializeCompositeSoundPayload(
            blob,
            kCompositeSoundPayloadVersion,
            &payload_error);
        REQUIRE_EQ(parsed_payload.has_value(), true);
    }

    restored_composites.erase(composite_id);
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(database.replaceComposites(restored_composites, &error), true);
    }
    {
        ToneLibraryDatabase database;
        std::string error;
        CompositeTimbreLibrary emptied;
        TimbreLibrary ignored;
        REQUIRE_EQ(database.open(utf8_path, &error), true);
        REQUIRE_EQ(database.load(ignored, emptied, &error), true);
        REQUIRE_EQ(emptied.entries().empty(), true);
        REQUIRE_EQ(ignored.find(scc_id) != nullptr, true);
    }

    auto exported = timbres.serializeEntry(scc_id);
    REQUIRE_EQ(exported.has_value(), true);
    REQUIRE_EQ(exported->find("MGSTC_TIMBRE_LIBRARY\t4") == 0, true);
    TimbreLibrary importer;
    std::string import_error;
    const auto imported_ids =
        importer.importSerialized(*exported, 500, &import_error);
    REQUIRE_EQ(imported_ids.has_value(), true);
    REQUIRE_EQ(imported_ids->size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(importer.find((*imported_ids)[0])->scc_waveform, scc.scc_waveform);

    const auto composite_file =
        CompositeTimbreLibrary::serializeTimbreFile(composite, 600);
    REQUIRE_EQ(
        composite_file.find("MGSTC_COMPOSITE_TIMBRE_LIBRARY\t3") == 0,
        true);
    std::string file_error;
    const auto parsed_file =
        CompositeTimbreLibrary::deserializeTimbreFile(composite_file, &file_error);
    REQUIRE_EQ(parsed_file.has_value(), true);
    REQUIRE_EQ(parsed_file->name, composite.name);
    REQUIRE_EQ(parsed_file->tags, composite.tags);

    {
        const auto gc_path =
            std::filesystem::temp_directory_path()
            / "mgstc_tone_library_tag_gc.sqlite";
        std::filesystem::remove(gc_path, remove_error);
        const auto gc_utf8 = gc_path.string();
        TimbreLibrary tagged_timbres;
        TimbreLibraryEntry brass_timbre;
        brass_timbre.category = TimbreCategory::Opll;
        brass_timbre.name = "Brass Tone";
        brass_timbre.tags = {"Brass"};
        tagged_timbres.add(brass_timbre, 1);
        CompositeTimbreLibrary tagged_composites;
        auto brass_composite = defaultCompositeTimbre();
        brass_composite.name = "Brass Program";
        brass_composite.tags = {"Brass"};
        tagged_composites.add(brass_composite, 2);
        {
            ToneLibraryDatabase database;
            std::string error;
            REQUIRE_EQ(database.open(gc_utf8, &error), true);
            REQUIRE_EQ(
                database.replaceAll(tagged_timbres, tagged_composites, &error),
                true);
            tagged_timbres = {};
            REQUIRE_EQ(database.replaceTimbres(tagged_timbres, &error), true);
        }
        {
            ToneLibraryDatabase database;
            std::string error;
            TimbreLibrary loaded_t;
            CompositeTimbreLibrary loaded_c;
            REQUIRE_EQ(database.open(gc_utf8, &error), true);
            REQUIRE_EQ(database.load(loaded_t, loaded_c, &error), true);
            REQUIRE_EQ(loaded_t.entries().empty(), true);
            REQUIRE_EQ(loaded_c.entries().size(), static_cast<std::size_t>(1));
            REQUIRE_EQ(
                loaded_c.entries().front().timbre.tags,
                std::vector<std::string>{"Brass"});
        }
        sqlite3* tags_db = nullptr;
        REQUIRE_EQ(sqlite3_open(gc_utf8.c_str(), &tags_db), SQLITE_OK);
        sqlite3_stmt* brass_stmt = nullptr;
        REQUIRE_EQ(
            sqlite3_prepare_v2(
                tags_db,
                "SELECT COUNT(*) FROM tags WHERE name = 'Brass';",
                -1,
                &brass_stmt,
                nullptr),
            SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(brass_stmt), SQLITE_ROW);
        REQUIRE_EQ(sqlite3_column_int(brass_stmt, 0), 1);
        sqlite3_finalize(brass_stmt);
        sqlite3_close(tags_db);
        {
            ToneLibraryDatabase database;
            std::string error;
            REQUIRE_EQ(database.open(gc_utf8, &error), true);
            tagged_composites = {};
            REQUIRE_EQ(
                database.replaceAll(tagged_timbres, tagged_composites, &error),
                true);
        }
        REQUIRE_EQ(sqlite3_open(gc_utf8.c_str(), &tags_db), SQLITE_OK);
        REQUIRE_EQ(
            sqlite3_prepare_v2(
                tags_db,
                "SELECT COUNT(*) FROM tags;",
                -1,
                &brass_stmt,
                nullptr),
            SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(brass_stmt), SQLITE_ROW);
        REQUIRE_EQ(sqlite3_column_int(brass_stmt, 0), 0);
        sqlite3_finalize(brass_stmt);
        sqlite3_close(tags_db);
        std::filesystem::remove(gc_path, remove_error);
    }

    sqlite3* bump = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8_path.c_str(), &bump), SQLITE_OK);
    REQUIRE_EQ(
        sqlite3_exec(bump, "PRAGMA user_version = 99;", nullptr, nullptr, nullptr),
        SQLITE_OK);
    sqlite3_close(bump);
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8_path, &error), false);
        REQUIRE_EQ(error.empty(), false);
    }
    sqlite3* check = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8_path.c_str(), &check), SQLITE_OK);
    sqlite3_stmt* check_stmt = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(check, "PRAGMA user_version;", -1, &check_stmt, nullptr),
        SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(check_stmt), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(check_stmt, 0), 99);
    sqlite3_finalize(check_stmt);
    sqlite3_close(check);

    {
        const auto foreign_path =
            std::filesystem::temp_directory_path()
            / "mgstc_tone_library_foreign.sqlite";
        std::filesystem::remove(foreign_path, remove_error);
        const auto foreign_utf8 = foreign_path.string();
        sqlite3* foreign = nullptr;
        REQUIRE_EQ(sqlite3_open(foreign_utf8.c_str(), &foreign), SQLITE_OK);
        REQUIRE_EQ(
            sqlite3_exec(
                foreign,
                "PRAGMA application_id = 1345474636; PRAGMA user_version = 1;",
                nullptr,
                nullptr,
                nullptr),
            SQLITE_OK);
        sqlite3_close(foreign);
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(foreign_utf8, &error), false);
        REQUIRE_EQ(error.empty(), false);
        std::filesystem::remove(foreign_path, remove_error);
    }

    std::filesystem::remove(db_path, remove_error);
}

// These legacy fixtures contain one layer, no embedded tones, no manual
// allocation start, and empty v24 profile vectors. Validate the exact v25
// addition before removing it; a changed layout must fail here explicitly.
void removeUnsetNoiseAuthoringFromSingleLayerFixture(std::string& payload) {
    REQUIRE_EQ(payload.size() >= std::size_t{11}, true);
    REQUIRE_EQ(payload.substr(payload.size() - 11, 2), std::string(2, '\0'));
    payload.erase(payload.size() - 11, 2); // v26 optional track mixer fields.
    REQUIRE_EQ(payload.size() >= std::size_t{42}, true);
    std::string expected(19, '\0');
    expected[6] = 1; // Noise auto change speed.
    expected[7] = 1; // Noise auto coarseness.
    REQUIRE_EQ(payload.substr(payload.size() - 42, 19), expected);
    payload.erase(payload.size() - 42, 19);
}

void testToneLibraryStartupRecovery() {
    using namespace mgstc::engine;
    const auto db_path = std::filesystem::temp_directory_path()
        / "mgstc_tone_library_recovery_test.sqlite";
    std::error_code remove_error;
    std::filesystem::remove(db_path, remove_error);
    const auto path = db_path.string();
    TimbreLibrary originals;
    TimbreLibraryEntry single;
    single.name = "Readable OPLL";
    single.tags = {"lead"};
    single.opll_registers = {0x21, 0x24, 0x0A, 0x02, 0xF3, 0xAF, 0x60, 0x26};
    for (int i = 0; i < 4; ++i) { originals.add(single, i + 1); }
    CompositeTimbreLibrary original_composites;
    CompositeTimbre composite;
    composite.name = "Readable Composite";
    composite.tags = {"bright"};
    composite.layers.emplace_back();
    for (int i = 0; i < 4; ++i) { original_composites.add(composite, i + 1); }
    std::string error;
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.replaceAll(originals, original_composites, &error), true);
    }
    // Valid legacy v5/v6 rows must not trigger recovery or be lost beside v7.
    auto old_payload = serializeCompositeSoundPayload(composite);
    removeUnsetNoiseAuthoringFromSingleLayerFixture(old_payload);
    const auto previous_v6_payload = old_payload;
    old_payload.erase(old_payload.size() - 21, 12); // Empty v24 profile vectors.
    sqlite3* raw = nullptr;
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* update = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(raw,
        "UPDATE composite_timbres SET payload_version = 5, payload = ? WHERE id = 4;",
        -1, &update, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_blob(update, 1, old_payload.data(),
        static_cast<int>(old_payload.size()), SQLITE_TRANSIENT), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(update), SQLITE_DONE);
    sqlite3_finalize(update);
    REQUIRE_EQ(sqlite3_prepare_v2(raw,
        "UPDATE composite_timbres SET payload_version = 6, payload = ? WHERE id = 3;",
        -1, &update, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_blob(update, 1, previous_v6_payload.data(),
        static_cast<int>(previous_v6_payload.size()), SQLITE_TRANSIENT), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(update), SQLITE_DONE);
    sqlite3_finalize(update);
    sqlite3_close(raw);
    TimbreLibrary recovered;
    CompositeTimbreLibrary recovered_composites;
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.load(recovered, recovered_composites, &error), true);
        REQUIRE_EQ(recovered_composites.find(4)->timbre.layers, composite.layers);
        REQUIRE_EQ(database.loadAvailable(recovered, recovered_composites, &error), true);
        REQUIRE_EQ(recovered.entries().size(), std::size_t{4});
        REQUIRE_EQ(recovered_composites.entries().size(), std::size_t{4});
        REQUIRE_EQ(error.empty(), true);
    }
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    REQUIRE_EQ(sqlite3_exec(raw,
        "UPDATE timbres SET category = 99 WHERE id = 2;"
        "UPDATE timbres SET payload = X'00' WHERE id = 3;"
        "UPDATE composite_timbres SET payload = X'00' WHERE id = 2;"
        "UPDATE composite_timbres SET payload_version = 99 WHERE id = 3;",
        nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        auto strict_singles = originals;
        auto strict_composites = original_composites;
        REQUIRE_EQ(database.load(strict_singles, strict_composites, &error), false);
        REQUIRE_EQ(strict_singles.entries().size(), std::size_t{4});
        REQUIRE_EQ(strict_composites.entries().size(), std::size_t{4});
        REQUIRE_EQ(database.loadAvailable(recovered, recovered_composites, &error), false);
        REQUIRE_EQ(error.empty(), false);
        REQUIRE_EQ(recovered.entries().size(), std::size_t{2});
        REQUIRE_EQ(recovered_composites.entries().size(), std::size_t{2});
        for (const auto id : {1U, 4U}) {
            REQUIRE_EQ(recovered.find(id) != nullptr, true);
            REQUIRE_EQ(recovered.find(id)->opll_registers, single.opll_registers);
            REQUIRE_EQ(recovered.find(id)->tags, single.tags);
            REQUIRE_EQ(recovered_composites.find(id) != nullptr, true);
            REQUIRE_EQ(recovered_composites.find(id)->timbre.layers, composite.layers);
            REQUIRE_EQ(recovered_composites.find(id)->timbre.tags, composite.tags);
        }
        REQUIRE_EQ(recovered.find(2) == nullptr && recovered.find(3) == nullptr, true);
        REQUIRE_EQ(recovered_composites.find(2) == nullptr
            && recovered_composites.find(3) == nullptr, true);
    }
    // Recovery is a read: even failed rows remain in the original database.
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* check = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(raw,
        "SELECT (SELECT COUNT(*) FROM timbres),"
        "(SELECT COUNT(*) FROM composite_timbres),"
        "(SELECT payload_version FROM composite_timbres WHERE id = 3);",
        -1, &check, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(check), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(check, 0), 4);
    REQUIRE_EQ(sqlite3_column_int(check, 1), 4);
    REQUIRE_EQ(sqlite3_column_int(check, 2), 99);
    sqlite3_finalize(check);
    REQUIRE_EQ(sqlite3_exec(raw, "ALTER TABLE timbres RENAME TO damaged_timbres;",
        nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.loadAvailable(recovered, recovered_composites, &error), false);
        REQUIRE_EQ(recovered.entries().empty(), true);
        REQUIRE_EQ(recovered_composites.entries().size(), std::size_t{2});
    }
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    REQUIRE_EQ(sqlite3_exec(raw,
        "ALTER TABLE damaged_timbres RENAME TO timbres; DROP TABLE composite_timbres;"
        "DROP TABLE timbre_tags;", nullptr, nullptr, nullptr), SQLITE_OK);
    sqlite3_close(raw);
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.loadAvailable(recovered, recovered_composites, &error), false);
        REQUIRE_EQ(recovered.entries().size(), std::size_t{2});
        REQUIRE_EQ(recovered_composites.entries().empty(), true);
        REQUIRE_EQ(recovered.find(1)->opll_registers, single.opll_registers);
        REQUIRE_EQ(recovered.find(1)->tags.empty(), true);
    }
    std::filesystem::remove(db_path, remove_error);
    const std::string invalid_file = "This is not a SQLite database";
    {
        std::ofstream file(db_path, std::ios::binary);
        file << invalid_file;
    }
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), false);
        REQUIRE_EQ(database.isOpen(), false);
        REQUIRE_EQ(error.empty(), false);
        REQUIRE_EQ(database.loadAvailable(recovered, recovered_composites, &error), false);
        REQUIRE_EQ(recovered.entries().empty(), true);
        REQUIRE_EQ(recovered_composites.entries().empty(), true);
    }
    {
        std::ifstream file(db_path, std::ios::binary);
        std::ostringstream contents;
        contents << file.rdbuf();
        REQUIRE_EQ(contents.str(), invalid_file);
    }
    std::filesystem::remove(db_path, remove_error);
}

void testSccMorphDistributionPersistence() {
    using namespace mgstc::engine;
    REQUIRE_EQ(SccMorphTransition{}.distribution_mode,
        SccMorphDistributionMode::AdaptiveDistribution);
    auto original = defaultCompositeTimbre();
    original.layers = {original.layers[1]};
    auto& layer = original.layers.front();
    seedDefaultLayerTimbre(original, layer);
    REQUIRE_EQ(layer.base_timbre.has_value(), true);
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    const SccMorphDistributionMode modes[] = {
        SccMorphDistributionMode::AdaptiveDistribution,
        SccMorphDistributionMode::TimeDistribution,
        SccMorphDistributionMode::ToneDistribution};
    for (std::size_t i = 0; i < 3; ++i) {
        layer.timbre_automation.push_back({
            .kind = EnvelopeEventKind::Timbre,
            .count = static_cast<std::uint32_t>((i + 1) * 20),
            .target_library_id = layer.base_timbre->library_id,
            .scc_morph = {.enabled = true, .intermediate_count = 2,
                .curve = 2.0, .distribution_mode = modes[i]}});
    }
    layer.timbre_automation[0].scc_morph.explicit_plan =
        SccMorphPlan{{{0.0, 0}, {0.2, 7}, {0.7, 14}, {1.0, 20}}};
    std::string error;
    const auto payload = serializeCompositeSoundPayload(original);
    const auto decoded = deserializeCompositeSoundPayload(
        payload, kCompositeSoundPayloadVersion, &error);
    REQUIRE_EQ(decoded.has_value(), true);
    REQUIRE_EQ(decoded->layers, original.layers);
    REQUIRE_EQ(decoded->scc_morph_algorithm_version, 3U);
    const auto file = CompositeTimbreLibrary::serializeTimbreFile(original, 1);
    const auto loaded = CompositeTimbreLibrary::deserializeTimbreFile(file, &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(*loaded, original);
    const auto db_path = std::filesystem::temp_directory_path()
        / "mgstc_morph_distribution_payload_test.sqlite";
    std::error_code remove_error;
    std::filesystem::remove(db_path, remove_error);
    CompositeTimbreLibrary saved_library;
    const auto id = saved_library.add(original, 1);
    TimbreLibrary singles;
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(db_path.string(), &error), true);
        REQUIRE_EQ(database.replaceAll(singles, saved_library, &error), true);
        CompositeTimbreLibrary restored_library;
        REQUIRE_EQ(database.load(singles, restored_library, &error), true);
        REQUIRE_EQ(database.userVersion(), ToneLibraryDatabase::kSchemaVersion);
        REQUIRE_EQ(restored_library.find(id) != nullptr, true);
        REQUIRE_EQ(restored_library.find(id)->timbre, original);
    }
    std::filesystem::remove(db_path, remove_error);

    // A single controlled event permits stripping exactly the two v23 fields
    // without relying on changing arbitrary bytes in the historical layout.
    auto old = original;
    old.scc_morph_algorithm_version = 2;
    old.layers[0].scc_output_allocation = SccOutputAllocationMode::LegacyBank;
    old.layers[0].scc_output_start.reset();
    old.layers[0].timbre_automation.resize(1);
    auto& event = old.layers[0].timbre_automation[0];
    event.scc_morph.explicit_plan.reset();
    event.scc_morph.distribution_mode = SccMorphDistributionMode::ToneDistribution;
    std::string marker;
    const auto append = [&](std::uint64_t value, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i)
            marker.push_back(static_cast<char>((value >> (i * 8)) & 255));
    };
    append(static_cast<std::uint8_t>(event.kind), 1);
    append(static_cast<std::uint32_t>(event.value), 4);
    append(static_cast<std::uint32_t>(event.secondary), 4);
    append(event.count, 4);
    append(event.target_library_id, 8);
    append(static_cast<std::uint8_t>(event.timbre_pick), 1);
    append(event.after_loop_start, 1);
    append(event.automatic, 1);
    append(event.precise, 1);
    append(event.scc_morph.enabled, 1);
    append(event.scc_morph.intermediate_count, 1);
    append(std::bit_cast<std::uint64_t>(event.scc_morph.curve), 8);
    const auto current_old = serializeCompositeSoundPayload(old);
    const auto at = current_old.find(marker);
    REQUIRE_EQ(at != std::string::npos, true);
    REQUIRE_EQ(current_old.find(marker, at + 1), std::string::npos);
    REQUIRE_EQ(static_cast<unsigned char>(current_old[at + marker.size()]), 2U);
    REQUIRE_EQ(current_old[at + marker.size() + 1], '\0');
    auto old_payload = current_old;
    removeUnsetNoiseAuthoringFromSingleLayerFixture(old_payload);
    old_payload.erase(old_payload.size() - 21, 12); // v24 empty profile vectors
    old_payload.erase(at + marker.size(), 6); // v23 fields + v24 command order
    const auto hex = [](std::string_view value) {
        std::string result;
        constexpr char digits[] = "0123456789ABCDEF";
        for (const unsigned char byte : value) {
            result += digits[byte >> 4];
            result += digits[byte & 15];
        }
        return result;
    };
    const auto current_file = CompositeTimbreLibrary::serializeTimbreFile(old, 1);
    const auto line = current_file.find("\nC\t");
    REQUIRE_EQ(line != std::string::npos, true);
    const auto blob_at = current_file.rfind('\t') + 1;
    const auto blob_end = current_file.find_first_of("\r\n", blob_at);
    auto encoded = current_file.substr(blob_at, blob_end - blob_at);
    const auto encoded_at = encoded.find(hex(marker));
    REQUIRE_EQ(encoded_at != std::string::npos, true);
    REQUIRE_EQ(encoded.substr(encoded.size() - 22, 4), std::string("0000"));
    encoded.erase(encoded.size() - 22, 4); // v26 absent track mixer fields.
    // Hex payload uses two characters per byte; remove the same validated
    // v25 Noise addition as in the binary fixture before the v24 vectors.
    std::string unset_noise(19, '\0');
    unset_noise[6] = 1;
    unset_noise[7] = 1;
    REQUIRE_EQ(encoded.substr(encoded.size() - 84, 38), hex(unset_noise));
    encoded.erase(encoded.size() - 84, 38);
    encoded.erase(encoded.size() - 42, 24); // v24 empty profile vectors
    encoded.erase(encoded_at + marker.size() * 2, 12);
    for (const auto version : {21U, 22U}) {
        auto legacy_payload = old_payload;
        auto legacy_encoded = encoded;
        // Little-endian format version: 21=15, 22=16 (hex).
        legacy_encoded.replace(0, 8, version == 21 ? "15000000" : "16000000");
        if (version == 21) {
            legacy_payload.erase(legacy_payload.size() - 11, 2);
            legacy_encoded.erase(legacy_encoded.size() - 22, 4);
        }
        const auto old_decoded = deserializeCompositeSoundPayload(
            legacy_payload, version == 21 ? 3 : 4, &error);
        REQUIRE_EQ(old_decoded.has_value(), true);
        REQUIRE_EQ(old_decoded->layers, old.layers);
        REQUIRE_EQ(old_decoded->scc_morph_algorithm_version, 2U);
        auto legacy_file = current_file;
        legacy_file.replace(blob_at, blob_end - blob_at, legacy_encoded);
        const auto old_loaded = CompositeTimbreLibrary::deserializeTimbreFile(legacy_file, &error);
        REQUIRE_EQ(old_loaded.has_value(), true);
        REQUIRE_EQ(old_loaded->layers, old.layers);
        REQUIRE_EQ(old_loaded->scc_morph_algorithm_version, 2U);
        if (version == 22) {
            // Exercise the SQLite reader's version gate, not only the decoder.
            const auto legacy_db_path = std::filesystem::temp_directory_path()
                / "mgstc_morph_legacy_v4_payload_test.sqlite";
            std::filesystem::remove(legacy_db_path, remove_error);
            CompositeTimbreLibrary legacy_library;
            const auto legacy_id = legacy_library.add(old, 1);
            {
                ToneLibraryDatabase database;
                REQUIRE_EQ(database.open(legacy_db_path.string(), &error), true);
                REQUIRE_EQ(database.replaceAll(singles, legacy_library, &error), true);
            }
            sqlite3* raw = nullptr;
            REQUIRE_EQ(sqlite3_open(legacy_db_path.string().c_str(), &raw), SQLITE_OK);
            sqlite3_stmt* update = nullptr;
            REQUIRE_EQ(sqlite3_prepare_v2(raw,
                "UPDATE composite_timbres SET payload_version = 4, payload = ? WHERE id = ?;",
                -1, &update, nullptr), SQLITE_OK);
            REQUIRE_EQ(sqlite3_bind_blob(update, 1, legacy_payload.data(),
                static_cast<int>(legacy_payload.size()), SQLITE_TRANSIENT), SQLITE_OK);
            REQUIRE_EQ(sqlite3_bind_int64(update, 2,
                static_cast<sqlite3_int64>(legacy_id)), SQLITE_OK);
            REQUIRE_EQ(sqlite3_step(update), SQLITE_DONE);
            sqlite3_finalize(update);
            sqlite3_close(raw);
            {
                ToneLibraryDatabase database;
                CompositeTimbreLibrary restored;
                REQUIRE_EQ(database.open(legacy_db_path.string(), &error), true);
                REQUIRE_EQ(database.load(singles, restored, &error), true);
                REQUIRE_EQ(restored.find(legacy_id) != nullptr, true);
                REQUIRE_EQ(restored.find(legacy_id)->timbre.layers, old.layers);
            }
            std::filesystem::remove(legacy_db_path, remove_error);
        }
    }
    // Existing disabled events also read Tone when no distribution field exists.
    auto disabled = current_old;
    disabled[at + marker.size() - 10] = 0;
    removeUnsetNoiseAuthoringFromSingleLayerFixture(disabled);
    disabled.erase(disabled.size() - 21, 12);
    disabled.erase(at + marker.size(), 6);
    const auto disabled_decoded = deserializeCompositeSoundPayload(disabled, 4, &error);
    REQUIRE_EQ(disabled_decoded.has_value(), true);
    REQUIRE_EQ(disabled_decoded->layers[0].timbre_automation[0].scc_morph.enabled, false);
    REQUIRE_EQ(disabled_decoded->layers[0].timbre_automation[0].scc_morph.distribution_mode,
        SccMorphDistributionMode::ToneDistribution);

    const auto rejects = [&](const CompositeTimbre& invalid) {
        return !deserializeCompositeSoundPayload(serializeCompositeSoundPayload(invalid),
            kCompositeSoundPayloadVersion).has_value();
    };
    auto invalid = original;
    invalid.layers[0].timbre_automation[0].scc_morph.distribution_mode =
        static_cast<SccMorphDistributionMode>(255);
    REQUIRE_EQ(rejects(invalid), true);
    invalid = original;
    invalid.layers[0].timbre_automation[0].scc_morph.explicit_plan->points[1].morph_position =
        std::numeric_limits<double>::quiet_NaN();
    REQUIRE_EQ(rejects(invalid), true);
    invalid = original;
    invalid.layers[0].timbre_automation[0].scc_morph.explicit_plan->points[1].event_count = 0;
    REQUIRE_EQ(rejects(invalid), true);
    invalid = original;
    invalid.layers[0].timbre_automation[0].scc_morph.explicit_plan->points.pop_back();
    REQUIRE_EQ(rejects(invalid), true);
    invalid = original;
    invalid.scc_morph_algorithm_version = 99;
    REQUIRE_EQ(rejects(invalid), true);
}

void testPreviousCompositeLibraryPayloadLoadsAndUpgradesOnSave() {
    using namespace mgstc::engine;
    auto legacy = defaultCompositeTimbre();
    // Historical payloads predate generation revision 2; keep this fixture's
    // metadata at revision 1 while new authored timbres default to revision 2.
    legacy.scc_morph_algorithm_version = 1;
    legacy.layers = {legacy.layers[2]};
    legacy.name = "Previous OPLL";
    legacy.memo = "keep memo";
    legacy.tags = {"favorite", "old"};
    legacy.favorite = true;
    legacy.playback_tempo = 147;
    REQUIRE_EQ(legacy.embedded_timbres.empty(), true);

    // Keep the historical payload fixtures free of event records. The current
    // format appends morph settings to each event, so the legacy rows below
    // isolate only the versioned tails they are meant to cover.
    legacy.layers[0].volume_envelope.events.clear();
    legacy.layers[0].pitch_envelope.events.clear();
    legacy.layers[0].timbre_automation.clear();

    // v1 is the pre-modulation body. v2 added the four per-layer modulation
    // settings; both older versions predate the five-byte morph metadata tail.
    const auto current_blob = serializeCompositeSoundPayload(legacy);
    REQUIRE_EQ(current_blob.size() >= static_cast<std::size_t>(33), true);
    REQUIRE_EQ(std::all_of(
        current_blob.end() - 9, current_blob.end() - 5,
        [](char byte) { return byte == 0; }), true);
    REQUIRE_EQ(current_blob[current_blob.size() - 5], '\0');
    REQUIRE_EQ(current_blob[current_blob.size() - 4], '\1');
    REQUIRE_EQ(current_blob[current_blob.size() - 3], '\0');
    REQUIRE_EQ(current_blob[current_blob.size() - 2], '\0');
    REQUIRE_EQ(current_blob[current_blob.size() - 1], '\0');
    auto previous_v1_blob = current_blob;
    removeUnsetNoiseAuthoringFromSingleLayerFixture(previous_v1_blob);
    previous_v1_blob.erase(previous_v1_blob.size() - 21, 12); // v24 empty profile vectors
    previous_v1_blob.erase(previous_v1_blob.size() - 11, 2); // v4 per-layer allocation bytes
    previous_v1_blob.erase(previous_v1_blob.size() - 5, 5);
    previous_v1_blob.erase(previous_v1_blob.size() - 28, 24);
    std::string error;
    const auto decoded_v1 = deserializeCompositeSoundPayload(
        previous_v1_blob, 1, &error);
    REQUIRE_EQ(decoded_v1.has_value(), true);
    REQUIRE_EQ(serializeCompositeSoundPayload(*decoded_v1), current_blob);
    REQUIRE_EQ(deserializeCompositeSoundPayload(
        previous_v1_blob, kCompositeSoundPayloadVersion, &error).has_value(),
        false);
    auto current = legacy;
    current.name = "Current Pitch";
    current.layers[0].pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepUp,
        .speed = 2,
        .roughness = 3,
    };
    auto current_blob_with_modulation = serializeCompositeSoundPayload(current);
    auto previous_v2_blob = current_blob_with_modulation;
    removeUnsetNoiseAuthoringFromSingleLayerFixture(previous_v2_blob);
    previous_v2_blob.erase(previous_v2_blob.size() - 21, 12); // v24 empty profile vectors
    previous_v2_blob.erase(previous_v2_blob.size() - 11, 2); // v4 per-layer allocation bytes
    previous_v2_blob.erase(previous_v2_blob.size() - 5, 5);
    const auto decoded_v2 = deserializeCompositeSoundPayload(
        previous_v2_blob, 2, &error);
    REQUIRE_EQ(decoded_v2.has_value(), true);
    REQUIRE_EQ(decoded_v2->layers[0].pitch_modulation,
        current.layers[0].pitch_modulation);
    REQUIRE_EQ(serializeCompositeSoundPayload(*decoded_v2),
        current_blob_with_modulation);
    REQUIRE_EQ(deserializeCompositeSoundPayload(
        previous_v2_blob, kCompositeSoundPayloadVersion, &error).has_value(),
        false);
    REQUIRE_EQ(deserializeCompositeSoundPayload(
        previous_v2_blob, 99, &error).has_value(), false);

    CompositeTimbreLibrary composites;
    const auto legacy_id = composites.add(legacy, 100);
    const auto current_id = composites.add(current, 101);
    TimbreLibrary singles;
    const auto db_path = std::filesystem::temp_directory_path()
        / "mgstc_previous_composite_payload_test.sqlite";
    std::error_code remove_error;
    std::filesystem::remove(db_path, remove_error);
    const auto path = db_path.string();
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.replaceAll(singles, composites, &error), true);
    }
    sqlite3* raw = nullptr;
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* update = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(raw,
        "UPDATE composite_timbres SET payload_version = ?, payload = ? "
        "WHERE id = ?;", -1, &update, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_int(update, 1, 1), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_blob(update, 2, previous_v1_blob.data(),
        static_cast<int>(previous_v1_blob.size()), SQLITE_TRANSIENT), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_int64(update, 3,
        static_cast<sqlite3_int64>(legacy_id)), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(update), SQLITE_DONE);
    REQUIRE_EQ(sqlite3_reset(update), SQLITE_OK);
    REQUIRE_EQ(sqlite3_clear_bindings(update), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_int(update, 1, 2), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_blob(update, 2, previous_v2_blob.data(),
        static_cast<int>(previous_v2_blob.size()), SQLITE_TRANSIENT), SQLITE_OK);
    REQUIRE_EQ(sqlite3_bind_int64(update, 3,
        static_cast<sqlite3_int64>(current_id)), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(update), SQLITE_DONE);
    sqlite3_finalize(update);
    sqlite3_close(raw);

    TimbreLibrary loaded_singles;
    CompositeTimbreLibrary loaded;
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.load(loaded_singles, loaded, &error), true);
        REQUIRE_EQ(database.userVersion(), ToneLibraryDatabase::kSchemaVersion);
    }
    REQUIRE_EQ(loaded.entries().size(), static_cast<std::size_t>(2));
    const auto* old_entry = loaded.find(legacy_id);
    const auto* new_entry = loaded.find(current_id);
    REQUIRE_EQ(old_entry != nullptr, true);
    REQUIRE_EQ(new_entry != nullptr, true);
    REQUIRE_EQ(old_entry->timbre.name, legacy.name);
    REQUIRE_EQ(old_entry->timbre.memo, legacy.memo);
    REQUIRE_EQ(old_entry->timbre.tags, legacy.tags);
    REQUIRE_EQ(old_entry->timbre.favorite, true);
    REQUIRE_EQ(old_entry->timbre.playback_tempo, 147);
    REQUIRE_EQ(old_entry->timbre.layers[0].pitch_modulation.enabled, false);
    REQUIRE_EQ(old_entry->timbre.scc_morph_bank_base, 0);
    REQUIRE_EQ(old_entry->timbre.scc_morph_algorithm_version, 1);
    REQUIRE_EQ(new_entry->timbre.layers[0].pitch_modulation,
        current.layers[0].pitch_modulation);
    REQUIRE_EQ(new_entry->timbre.scc_morph_bank_base, 0);
    REQUIRE_EQ(new_entry->timbre.scc_morph_algorithm_version, 1);
    REQUIRE_EQ(serializeCompositeSoundPayload(old_entry->timbre), current_blob);

    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(path, &error), true);
        REQUIRE_EQ(database.replaceAll(loaded_singles, loaded, &error), true);
    }
    REQUIRE_EQ(sqlite3_open(path.c_str(), &raw), SQLITE_OK);
    sqlite3_stmt* versions = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(raw,
        "SELECT payload_version FROM composite_timbres ORDER BY id;",
        -1, &versions, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(versions), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(versions, 0),
        static_cast<int>(kCompositeSoundPayloadVersion));
    REQUIRE_EQ(sqlite3_step(versions), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(versions, 0),
        static_cast<int>(kCompositeSoundPayloadVersion));
    REQUIRE_EQ(sqlite3_step(versions), SQLITE_DONE);
    sqlite3_finalize(versions);
    sqlite3_close(raw);
    std::filesystem::remove(db_path, remove_error);
}

void testWavePcmCycleConvertsToScc() {
    constexpr std::uint32_t sample_rate = 8000;
    constexpr std::uint16_t sample_count = 64;
    std::vector<std::uint8_t> wav(44 + sample_count * 2, 0);
    const auto put16 = [&](std::size_t offset, std::uint16_t value) {
        wav[offset] = static_cast<std::uint8_t>(value);
        wav[offset + 1] = static_cast<std::uint8_t>(value >> 8);
    };
    const auto put32 = [&](std::size_t offset, std::uint32_t value) {
        for (int byte = 0; byte < 4; ++byte) {
            wav[offset + byte] =
                static_cast<std::uint8_t>(value >> (byte * 8));
        }
    };
    std::copy_n("RIFF", 4, wav.begin());
    put32(4, static_cast<std::uint32_t>(wav.size() - 8));
    std::copy_n("WAVEfmt ", 8, wav.begin() + 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 1);
    put32(24, sample_rate);
    put32(28, sample_rate * 2);
    put16(32, 2);
    put16(34, 16);
    std::copy_n("data", 4, wav.begin() + 36);
    put32(40, sample_count * 2);
    for (std::size_t index = 0; index < sample_count; ++index) {
        const auto sample = static_cast<std::int16_t>(std::lround(
            std::sin(2.0 * std::numbers::pi * index / sample_count)
            * 30000.0));
        put16(44 + index * 2, static_cast<std::uint16_t>(sample));
    }
    mgstc::engine::WavePcm pcm;
    std::string error;
    REQUIRE_EQ(parseWavePcm(wav, pcm, &error), true);
    REQUIRE_EQ(pcm.sample_rate, sample_rate);
    const auto analysis = analyzeWaveCycle(pcm);
    REQUIRE_EQ(analysis.cycle.size(), static_cast<std::size_t>(sample_count));
    const auto scc = waveCycleToScc(analysis.cycle);
    REQUIRE_EQ(std::abs(static_cast<int>(scc[0])) <= 1, true);
    REQUIRE_EQ(static_cast<int>(scc[8]) >= 125, true);
    REQUIRE_EQ(std::abs(static_cast<int>(scc[16])) <= 1, true);
    REQUIRE_EQ(static_cast<int>(scc[24]) <= -125, true);
}

void testWaveCycleProducesValidOpllApproximation() {
    std::array<float, 64> cycle{};
    for (std::size_t index = 0; index < cycle.size(); ++index) {
        cycle[index] = static_cast<float>(
            std::sin(2.0 * std::numbers::pi * index / cycle.size())
            + 0.35 * std::sin(
                4.0 * std::numbers::pi * index / cycle.size()));
    }
    const auto patch = approximateWaveCycleWithOpll(cycle);
    REQUIRE_EQ(patch.modulator.multiplier <= 15, true);
    REQUIRE_EQ(patch.carrier.multiplier >= 1, true);
    REQUIRE_EQ(patch.carrier.multiplier <= 15, true);
    REQUIRE_EQ(patch.modulator.total_level <= 63, true);
    REQUIRE_EQ(patch.feedback <= 7, true);
}

std::vector<float> renderSccAtRuntimeMidi(
    const SccWaveform& waveform,
    std::uint8_t midi_note) {
    NotePitch pitch{};
    REQUIRE_EQ(notePitch(midi_note, pitch), true);
    mgstc::engine::SccAdapter chip;
    REQUIRE_EQ(chip.valid(), true);
    for (std::uint8_t index = 0; index < waveform.size(); ++index) {
        REQUIRE_EQ(
            chip.write(
                0,
                index,
                static_cast<std::uint8_t>(waveform[index])),
            true);
    }
    REQUIRE_EQ(
        chip.write(
            1,
            0,
            static_cast<std::uint8_t>(pitch.psg_scc_period & 0xFF)),
        true);
    REQUIRE_EQ(
        chip.write(
            1,
            1,
            static_cast<std::uint8_t>((pitch.psg_scc_period >> 8) & 0x0F)),
        true);
    REQUIRE_EQ(chip.write(2, 0, 15), true);
    REQUIRE_EQ(chip.write(3, 0, 1), true);
    for (std::size_t index = 0; index < 4'800; ++index) {
        static_cast<void>(chip.renderSample());
    }
    std::vector<float> samples(12'000);
    for (auto& sample : samples) {
        sample = chip.renderSample();
    }
    return samples;
}

std::vector<float> renderOpllAtRuntimeMidi(
    const mgstc::engine::OpllPatchParameters& patch,
    std::uint8_t midi_note) {
    NotePitch pitch{};
    REQUIRE_EQ(notePitch(midi_note, pitch), true);
    mgstc::engine::Ym2413Adapter chip;
    REQUIRE_EQ(chip.valid(), true);
    const auto registers = encodeOpllPatch(patch);
    for (std::size_t index = 0; index < registers.size(); ++index) {
        REQUIRE_EQ(
            chip.write(
                static_cast<std::uint8_t>(index),
                registers[index]),
            true);
    }
    REQUIRE_EQ(chip.write(0x30, 0x00), true);
    REQUIRE_EQ(
        chip.write(
            0x10,
            static_cast<std::uint8_t>(pitch.opll.f_number & 0xFF)),
        true);
    REQUIRE_EQ(
        chip.write(
            0x20,
            static_cast<std::uint8_t>(
                0x10
                | ((pitch.opll.block & 7) << 1)
                | ((pitch.opll.f_number >> 8) & 1))),
        true);
    for (std::size_t index = 0; index < 4'800; ++index) {
        static_cast<void>(chip.renderSample());
    }
    std::vector<float> samples(12'000);
    for (auto& sample : samples) {
        sample = chip.renderSample();
    }
    return samples;
}

float estimateRenderedFrequency(std::vector<float> samples) {
    const auto difference = [&samples](std::size_t lag) {
        double error{};
        double energy{};
        for (std::size_t index = 0; index + lag < samples.size(); ++index) {
            const double a = samples[index];
            const double b = samples[index + lag];
            const double delta = a - b;
            error += delta * delta;
            energy += a * a + b * b;
        }
        return energy > 1.0e-12
            ? static_cast<float>(error / energy)
            : std::numeric_limits<float>::max();
    };
    constexpr std::size_t minimum_lag = 48'000 / 2'000;
    const std::size_t maximum_lag =
        std::min<std::size_t>(48'000 / 40, samples.size() / 2);
    std::size_t best_lag = minimum_lag;
    float best_error = std::numeric_limits<float>::max();
    for (std::size_t lag = minimum_lag; lag <= maximum_lag; ++lag) {
        const float error = difference(lag);
        if (error < best_error) {
            best_error = error;
            best_lag = lag;
        }
    }
    // Fractional chip periods can make an integer multiple fit slightly
    // better. Select the shortest period whose normalized mismatch is still
    // effectively tied with the global minimum.
    const float competitive_error =
        std::max(best_error * 1.15F, best_error + 0.004F);
    for (std::size_t lag = minimum_lag; lag < best_lag; ++lag) {
        if (difference(lag) <= competitive_error) {
            best_lag = lag;
            break;
        }
    }
    return 48'000.0F / static_cast<float>(best_lag);
}

void testSccApproximationMatchesSameRuntimeMidiPitch() {
    constexpr std::uint8_t midi_note = 60;
    const auto exercise = [](const SccWaveform& waveform) {
        const float scc_hz =
            estimateRenderedFrequency(renderSccAtRuntimeMidi(waveform, midi_note));
        const auto candidates =
            approximateSccWaveformCandidatesWithOpll(
                waveform,
                mgstc::engine::OpllApproximationOptions{8});
        REQUIRE_EQ(candidates.empty(), false);
        const float opll_hz = estimateRenderedFrequency(
            renderOpllAtRuntimeMidi(candidates.front(), midi_note));
        const float ratio = opll_hz / scc_hz;
        REQUIRE_EQ(ratio > 0.90F, true);
        REQUIRE_EQ(ratio < 1.10F, true);
        return candidates;
    };

    SccWaveform sine{};
    for (std::size_t index = 0; index < sine.size(); ++index) {
        sine[index] = static_cast<std::int8_t>(std::lround(
            127.0 * std::sin(
                2.0 * std::numbers::pi * static_cast<double>(index)
                / sine.size())));
    }
    const auto eight_workers = exercise(sine);
    const auto& sine_patch = eight_workers.front();
    // MGSDRV's same-key OPLL base oscillator is one octave below SCC, so a
    // sine fit invariantly needs CAR MULT=2. A doubled result reproduces the
    // reported octave-high sound; halving both MULT fields restores the fit.
    REQUIRE_EQ(
        sine_patch.carrier.multiplier,
        static_cast<std::uint8_t>(2));
    const float sine_scc_hz =
        estimateRenderedFrequency(renderSccAtRuntimeMidi(sine, midi_note));
    auto octave_high = sine_patch;
    octave_high.modulator.multiplier = static_cast<std::uint8_t>(
        std::min<int>(15, sine_patch.modulator.multiplier * 2));
    octave_high.carrier.multiplier = static_cast<std::uint8_t>(
        std::min<int>(15, sine_patch.carrier.multiplier * 2));
    const float octave_high_ratio =
        estimateRenderedFrequency(
            renderOpllAtRuntimeMidi(octave_high, midi_note))
        / sine_scc_hz;
    REQUIRE_EQ(octave_high_ratio > 1.85F, true);
    REQUIRE_EQ(octave_high_ratio < 2.15F, true);
    octave_high.modulator.multiplier /= 2;
    octave_high.carrier.multiplier /= 2;
    const float compensated_ratio =
        estimateRenderedFrequency(
            renderOpllAtRuntimeMidi(octave_high, midi_note))
        / sine_scc_hz;
    REQUIRE_EQ(compensated_ratio > 0.90F, true);
    REQUIRE_EQ(compensated_ratio < 1.10F, true);

    SccWaveform saw{};
    for (std::size_t index = 0; index < saw.size(); ++index) {
        saw[index] = static_cast<std::int8_t>(
            -120 + static_cast<int>(index) * 240
                / static_cast<int>(saw.size() - 1));
    }
    static_cast<void>(exercise(saw));

    const auto one_worker =
        approximateSccWaveformCandidatesWithOpll(
            sine,
            mgstc::engine::OpllApproximationOptions{1});
    REQUIRE_EQ(one_worker, eight_workers);
    REQUIRE_EQ(one_worker.size() <= 12, true);
    for (std::size_t first_index = 0;
         first_index < one_worker.size();
         ++first_index) {
        for (std::size_t second_index = first_index + 1;
             second_index < one_worker.size();
             ++second_index) {
            REQUIRE_EQ(
                encodeOpllPatch(one_worker[first_index])
                    == encodeOpllPatch(one_worker[second_index]),
                false);
        }
    }
}

void testSineReferencePeriodIsNotOctaveDoubled() {
    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = 48000;
    pcm.mono_samples.resize(48000);
    constexpr double frequency = 261.625565;
    for (std::size_t index = 0; index < pcm.mono_samples.size(); ++index) {
        const double time =
            static_cast<double>(index) / pcm.sample_rate;
        pcm.mono_samples[index] = static_cast<float>(
            std::sin(2.0 * std::numbers::pi * frequency * time));
    }
    const auto analysis = analyzeWaveCycle(pcm);
    REQUIRE_EQ(analysis.estimated_frequency_hz > 240.0F, true);
    REQUIRE_EQ(analysis.estimated_frequency_hz < 290.0F, true);
}

void testOpllToSccReferenceCapturePitchAndCycle() {
    // OPLL→SCC capture follows the MGSDRV o4 pitch used by live audition.
    NotePitch pitch{};
    REQUIRE_EQ(notePitch(60, pitch), true);
    REQUIRE_EQ(pitch.opll.f_number, static_cast<std::uint16_t>(0xAC));
    REQUIRE_EQ(pitch.opll.block, static_cast<std::uint8_t>(3));

    NotePitch same_physical_scc_pitch{};
    REQUIRE_EQ(notePitch(48, same_physical_scc_pitch), true);
    const double scc_hz = 3579545.0
        / ((static_cast<double>(same_physical_scc_pitch.psg_scc_period) + 1.0)
           * 32.0);
    const double opll_hz = pitch.opll.f_number * 3579545.0
        / (72.0 * static_cast<double>(1u << (19 - pitch.opll.block)));
    REQUIRE_EQ(opll_hz / scc_hz > 0.94, true);
    REQUIRE_EQ(opll_hz / scc_hz < 1.06, true);

    mgstc::engine::Ym2413Adapter opll;
    REQUIRE_EQ(opll.valid(), true);
    const auto patch = defaultOpllPatch();
    const auto registers = encodeOpllPatch(patch);
    for (std::size_t index = 0; index < registers.size(); ++index) {
        REQUIRE_EQ(
            opll.write(
                static_cast<std::uint8_t>(index), registers[index]),
            true);
    }
    REQUIRE_EQ(opll.write(0x30, 0x00), true);
    REQUIRE_EQ(
        opll.write(
            0x10, static_cast<std::uint8_t>(pitch.opll.f_number & 0xFF)),
        true);
    REQUIRE_EQ(
        opll.write(
            0x20,
            static_cast<std::uint8_t>(
                0x10
                | ((pitch.opll.block & 7) << 1)
                | ((pitch.opll.f_number >> 8) & 1))),
        true);
    for (int index = 0; index < 4800; ++index) {
        static_cast<void>(opll.renderSample());
    }
    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = 48000;
    pcm.mono_samples.resize(8192);
    for (auto& sample : pcm.mono_samples) {
        sample = opll.renderSample();
    }
    const auto analysis = analyzeWaveCycle(pcm);
    REQUIRE_EQ(analysis.cycle.size() >= 2, true);
    REQUIRE_EQ(analysis.estimated_frequency_hz > 120.0F, true);
    REQUIRE_EQ(analysis.estimated_frequency_hz < 145.0F, true);
}

void testWavePcmProducesDeterministicTimedOpllApproximation() {
    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = 8000;
    pcm.mono_samples.resize(800);
    for (std::size_t index = 0; index < pcm.mono_samples.size(); ++index) {
        const float time = static_cast<float>(index) / pcm.sample_rate;
        const float attack = std::min(1.0F, time / 0.012F);
        const float decay = std::exp(-time * 7.0F);
        pcm.mono_samples[index] =
            attack * decay
            * static_cast<float>(
                std::sin(2.0 * std::numbers::pi * 200.0 * time)
                + 0.28 * std::sin(
                    2.0 * std::numbers::pi * 400.0 * time));
    }
    const auto first_candidates =
        approximateWavePcmCandidatesWithOpll(
            pcm,
            mgstc::engine::OpllApproximationOptions{1});
    const auto second_candidates =
        approximateWavePcmCandidatesWithOpll(
            pcm,
            mgstc::engine::OpllApproximationOptions{8});
    REQUIRE_EQ(first_candidates.empty(), false);
    REQUIRE_EQ(first_candidates, second_candidates);
    REQUIRE_EQ(first_candidates.size() <= 6, true);
    for (std::size_t first_index = 0;
         first_index < first_candidates.size();
         ++first_index) {
        for (std::size_t second_index = first_index + 1;
             second_index < first_candidates.size();
             ++second_index) {
            REQUIRE_EQ(
                encodeOpllPatch(first_candidates[first_index])
                    == encodeOpllPatch(first_candidates[second_index]),
                false);
        }
    }
    const auto& first = first_candidates.front();
    const auto second = approximateWavePcmWithOpll(
        mgstc::engine::WavePcm{});
    REQUIRE_EQ(second, defaultOpllPatch());
    REQUIRE_EQ(first.modulator.multiplier <= 15, true);
    REQUIRE_EQ(first.carrier.multiplier <= 15, true);
    REQUIRE_EQ(first.modulator.total_level <= 63, true);
    REQUIRE_EQ(first.feedback <= 7, true);
    REQUIRE_EQ(first.modulator.attack_rate <= 15, true);
    REQUIRE_EQ(first.modulator.decay_rate <= 15, true);
    REQUIRE_EQ(first.modulator.sustain_level <= 15, true);
    REQUIRE_EQ(first.modulator.release_rate <= 15, true);
    REQUIRE_EQ(first.carrier.attack_rate <= 15, true);
    REQUIRE_EQ(first.carrier.decay_rate <= 15, true);
    REQUIRE_EQ(first.carrier.sustain_level <= 15, true);
    REQUIRE_EQ(first.carrier.release_rate <= 15, true);
}

void testOpllContinuousTimeoutNeverPublishesPartialCandidates() {
    using namespace mgstc::engine;
    using namespace std::chrono_literals;
    WavePcm pcm;
    pcm.sample_rate = 48'000;
    pcm.mono_samples.resize(2'000);
    for (std::size_t index = 0; index < pcm.mono_samples.size(); ++index) {
        pcm.mono_samples[index] = static_cast<float>(
            std::sin(2.0 * std::numbers::pi * static_cast<double>(index) / 200.0));
    }

    auto hooks = std::make_shared<OpllContinuousTestHooks>();
    auto now = std::chrono::steady_clock::time_point{};
    hooks->time_limit = 10ms;
    hooks->now = [&] { return now; };
    hooks->batch_completed = [&](OpllApproximationPhase phase, auto rep, auto, auto) {
        if (phase == OpllApproximationPhase::RepresentativeCycle && rep != 0) now += 10ms;
    };
    OpllContinuousOptions options;
    options.max_workers = 1;
    options.test_hooks = hooks;
    options.control = std::make_shared<OpllApproximationControl>();
    unsigned published{};
    options.candidate_ready = [&](const auto&) { ++published; };
    const auto result = approximateWavePcmContinuouslyWithOpll(pcm, options);
    REQUIRE_EQ(result.completion, OpllContinuousCompletion::TimedOut);
    REQUIRE_EQ(result.representative_evaluations > 0, true);
    REQUIRE_EQ(result.representative_evaluations < 48'000, true);
    REQUIRE_EQ(result.full_evaluations, std::uint64_t{0});
    REQUIRE_EQ(result.ranked.empty(), true);
    REQUIRE_EQ(published, 0U);

    options.control->requestCancel();
    const auto cancelled = approximateWavePcmContinuouslyWithOpll(pcm, options);
    REQUIRE_EQ(cancelled.completion, OpllContinuousCompletion::Cancelled);
    REQUIRE_EQ(cancelled.ranked.empty(), true);
    REQUIRE_EQ(published, 0U);
}

void testOpllThoroughCompactProgressAndWorkerDeterminism() {
    std::array<float, 64> cycle{};
    for (std::size_t index = 0; index < cycle.size(); ++index) {
        cycle[index] = static_cast<float>(
            std::sin(2.0 * std::numbers::pi * index / cycle.size())
            + 0.2 * std::sin(
                6.0 * std::numbers::pi * index / cycle.size()));
    }

    auto one_control =
        std::make_shared<mgstc::engine::OpllApproximationControl>();
    mgstc::engine::OpllApproximationOptions one_options;
    one_options.max_workers = 1;
    one_options.effort =
        mgstc::engine::OpllApproximationEffort::Thorough;
    one_options.profile =
        mgstc::engine::OpllApproximationProfile::Compact;
    one_options.control = one_control;
    mgstc::engine::OpllApproximationResult one_result;
    std::atomic<bool> done{false};
    std::thread worker([&] {
        one_result = approximateWaveCycleWithOpllResult(cycle, one_options);
        done.store(true, std::memory_order_release);
    });
    std::uint64_t previous{};
    while (!done.load(std::memory_order_acquire)) {
        const auto progress = one_control->progress();
        REQUIRE_EQ(progress.completed >= previous, true);
        REQUIRE_EQ(progress.completed <= progress.total, true);
        previous = progress.completed;
        std::this_thread::yield();
    }
    worker.join();
    const auto finished = one_control->progress();
    REQUIRE_EQ(
        one_result.completion,
        mgstc::engine::OpllApproximationCompletion::Completed);
    REQUIRE_EQ(finished.completed, finished.total);
    REQUIRE_EQ(
        finished.phase,
        mgstc::engine::OpllApproximationPhase::Completed);

    auto eight_options = one_options;
    eight_options.max_workers = 8;
    eight_options.control.reset();
    const auto eight_result =
        approximateWaveCycleWithOpllResult(cycle, eight_options);
    REQUIRE_EQ(one_result.candidates, eight_result.candidates);
    REQUIRE_EQ(one_result.candidates.size() <= 12U, true);
    for (std::size_t left = 0; left < one_result.candidates.size(); ++left) {
        const auto registers = encodeOpllPatch(one_result.candidates[left]);
        REQUIRE_EQ(one_result.candidates[left].feedback <= 7, true);
        for (std::size_t right = left + 1;
             right < one_result.candidates.size();
             ++right) {
            REQUIRE_EQ(
                registers
                    == encodeOpllPatch(one_result.candidates[right]),
                false);
        }
    }

    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = 8'000;
    pcm.mono_samples.resize(240);
    for (std::size_t index = 0; index < pcm.mono_samples.size(); ++index) {
        const float time = static_cast<float>(index) / pcm.sample_rate;
        pcm.mono_samples[index] = std::exp(-time * 8.0F)
            * static_cast<float>(
                std::sin(2.0 * std::numbers::pi * 200.0 * time));
    }
    one_options.control.reset();
    const auto wav_one = approximateWavePcmWithOpllResult(pcm, one_options);
    const auto wav_eight =
        approximateWavePcmWithOpllResult(pcm, eight_options);
    REQUIRE_EQ(wav_one.candidates, wav_eight.candidates);
    REQUIRE_EQ(wav_one.candidates.empty(), false);
    REQUIRE_EQ(wav_one.candidates.size() <= 6U, true);
}

void testOpllControlledCancellationDiscardsCandidates() {
    SccWaveform waveform{};
    for (std::size_t index = 0; index < waveform.size(); ++index) {
        waveform[index] = static_cast<std::int8_t>(std::lround(
            127.0 * std::sin(
                2.0 * std::numbers::pi * index / waveform.size())));
    }
    mgstc::engine::OpllApproximationOptions options;
    options.max_workers = 1;
    options.effort = mgstc::engine::OpllApproximationEffort::Thorough;
    options.profile = mgstc::engine::OpllApproximationProfile::Compact;
    options.control =
        std::make_shared<mgstc::engine::OpllApproximationControl>();
    options.control->requestCancel();
    const auto pre_cancelled =
        approximateSccWaveformWithOpllResult(waveform, options);
    REQUIRE_EQ(
        pre_cancelled.completion,
        mgstc::engine::OpllApproximationCompletion::Cancelled);
    REQUIRE_EQ(pre_cancelled.candidates.empty(), true);

    options.control =
        std::make_shared<mgstc::engine::OpllApproximationControl>();
    mgstc::engine::OpllApproximationResult scc_result;
    std::thread scc_worker([&] {
        scc_result =
            approximateSccWaveformWithOpllResult(waveform, options);
    });
    while (options.control->progress().completed == 0) {
        std::this_thread::yield();
    }
    options.control->requestCancel();
    scc_worker.join();
    REQUIRE_EQ(
        scc_result.completion,
        mgstc::engine::OpllApproximationCompletion::Cancelled);
    REQUIRE_EQ(scc_result.candidates.empty(), true);

    mgstc::engine::WavePcm pcm;
    pcm.sample_rate = 8'000;
    pcm.mono_samples.resize(400);
    for (std::size_t index = 0; index < pcm.mono_samples.size(); ++index) {
        pcm.mono_samples[index] = static_cast<float>(
            std::sin(
                2.0 * std::numbers::pi * 200.0 * index / pcm.sample_rate));
    }
    constexpr std::array wav_cancel_phases{
        mgstc::engine::OpllApproximationPhase::RepresentativeCycle,
        mgstc::engine::OpllApproximationPhase::ShortTimbre,
        mgstc::engine::OpllApproximationPhase::FullEnvelope,
    };
    for (const auto requested_phase : wav_cancel_phases) {
        options.control =
            std::make_shared<mgstc::engine::OpllApproximationControl>();
        mgstc::engine::OpllApproximationResult wav_result;
        std::atomic<bool> wav_done{false};
        std::thread wav_worker([&] {
            wav_result = approximateWavePcmWithOpllResult(pcm, options);
            wav_done.store(true, std::memory_order_release);
        });
        bool observed_phase = false;
        while (!wav_done.load(std::memory_order_acquire)) {
            if (options.control->progress().phase == requested_phase) {
                observed_phase = true;
                options.control->requestCancel();
                break;
            }
            std::this_thread::yield();
        }
        if (!observed_phase) {
            options.control->requestCancel();
        }
        wav_worker.join();
        REQUIRE_EQ(observed_phase, true);
        REQUIRE_EQ(
            wav_result.completion,
            mgstc::engine::OpllApproximationCompletion::Cancelled);
        REQUIRE_EQ(wav_result.candidates.empty(), true);
        const auto cancelled = options.control->progress();
        REQUIRE_EQ(
            cancelled.phase,
            mgstc::engine::OpllApproximationPhase::Cancelled);
        REQUIRE_EQ(cancelled.completed <= cancelled.total, true);
    }
}

void testDefaultCompositeTimbreHasThreeAudibleSources() {
    const auto timbre = mgstc::engine::defaultCompositeTimbre();
    REQUIRE_EQ(timbre.layers.size(), 3U);
    REQUIRE_EQ(
        timbre.layers[0].source,
        mgstc::engine::TimbreSource::Psg);
    REQUIRE_EQ(
        timbre.layers[1].source,
        mgstc::engine::TimbreSource::Scc);
    REQUIRE_EQ(
        timbre.layers[2].source,
        mgstc::engine::TimbreSource::Opll);
    REQUIRE_EQ(
        mgstc::engine::layerIsAudible(timbre, 0), true);
    REQUIRE_EQ(
        mgstc::engine::layerIsAudible(timbre, 1), true);
    REQUIRE_EQ(
        mgstc::engine::layerIsAudible(timbre, 2), true);
    REQUIRE_EQ(timbre.layers[0].envelope_number, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(timbre.layers[1].envelope_number, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(timbre.layers[2].envelope_number, static_cast<std::uint8_t>(2));

    const auto validation =
        mgstc::engine::validateCompositeTimbre(timbre);
    REQUIRE_EQ(validation.valid(), true);
    REQUIRE_EQ(validation.psg_channels, 1);
    REQUIRE_EQ(validation.scc_channels, 1);
    REQUIRE_EQ(validation.opll_channels, 1);
}

void testMgsCompositeSourceRoundTrip() {
    using namespace mgstc::engine;

    auto original = defaultCompositeTimbre();
    original.name = "MGSC composite";
    original.playback_tempo = 180;

    auto& scc = original.layers[1];
    scc.base_timbre = SavedTimbreReference{
        .library_id = 101,
        .revision = 3,
        .name = "SCC snapshot",
        .source = TimbreSource::Scc,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 15,
        .scc_waveform = [] {
            std::array<std::uint8_t, 32> bytes{};
            const auto waveform =
                generateSccPreset(SccWavePreset::Triangle, SccHarmonic::Two);
            std::transform(
                waveform.begin(),
                waveform.end(),
                bytes.begin(),
                [](const auto sample) {
                    return static_cast<std::uint8_t>(sample);
                });
            return bytes;
        }(),
    };
    // This fixture verifies the historical manual-number roundtrip.
    scc.scc_output_allocation = SccOutputAllocationMode::LegacyBank;
    scc.relative_semitones = -5;
    scc.detune = 2;
    scc.micro_detune = -12;
    scc.start_delay_form = StartDelayForm::NoteLength;
    scc.start_delay_value = 8;
    scc.envelope_timeline = {
        .length_counts = 8,
        .loop_start_count = 2,
        .loop_end_count = 6,
    };
    scc.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 8, 0, 4},
    };
    scc.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, -2, 0, 2, 0,
         TimbrePick::Library, true},
    };
    scc.timbre_automation = {
        {EnvelopeEventKind::Timbre, 15, 0, 3, 101},
    };

    auto& opll = original.layers[2];
    opll.base_timbre = SavedTimbreReference{
        .library_id = 202,
        .revision = 2,
        .name = "OPLL snapshot",
        .source = TimbreSource::Opll,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 16,
        .opll_registers = encodeOpllPatch(defaultOpllPatch()),
    };
    opll.opll_sustain = true;
    opll.software_lfo = {
        .enabled = true,
        .delay = 3,
        .depth = 4,
        .speed = 5,
        .roughness = -2,
        .extra_roughness = 0,
    };

    const auto formatted = formatMgsComposite(original);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.source.find("; #opll_mode 0") != std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("#opll_mode 9") == std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("; #tempo 180") != std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("#title") == std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("@s15") != std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("@v16") != std::string::npos, true);
    REQUIRE_EQ(formatted.source.find("@e1") != std::string::npos, true);

    const auto scc_preview = formatMgsCompositeLayerTimbres(original, 1);
    REQUIRE_EQ(scc_preview.valid(), true);
    REQUIRE_EQ(scc_preview.source.find("@s15") != std::string::npos, true);
    REQUIRE_EQ(scc_preview.source.find("@v16"), std::string::npos);
    REQUIRE_EQ(extractMgsSourceDefinitions(scc_preview.source, 's').size(), 1U);
    const auto opll_preview = formatMgsCompositeLayerTimbres(original, 2);
    REQUIRE_EQ(opll_preview.valid(), true);
    REQUIRE_EQ(opll_preview.source.find("@v16") != std::string::npos, true);
    REQUIRE_EQ(opll_preview.source.find("@s15"), std::string::npos);
    REQUIRE_EQ(formatMgsCompositeLayerTimbres(original, 0).source.empty(), true);
    REQUIRE_EQ(formatMgsCompositeLayerTimbres(original, 3).valid(), false);
    auto with_slide = original;
    auto slide_tone = *with_slide.layers[1].base_timbre;
    slide_tone.library_id = 303;
    slide_tone.manual_number = 19;
    slide_tone.name = "Slide target";
    slide_tone.scc_waveform[0] ^= 127;
    with_slide.embedded_timbres.push_back(slide_tone);
    with_slide.layers[1].timbre_automation[0].target_library_id = 303;
    const auto slide_preview = formatMgsCompositeLayerTimbres(with_slide, 1);
    REQUIRE_EQ(slide_preview.valid(), true);
    REQUIRE_EQ(extractMgsSourceDefinitions(slide_preview.source, 's').size(), 2U);
    REQUIRE_EQ(slide_preview.source.find("@s19") != std::string::npos, true);
    const auto slide_full = formatMgsComposite(with_slide);
    REQUIRE_EQ(slide_full.valid(), true);
    REQUIRE_EQ(slide_full.source.find(slide_preview.source) != std::string::npos, true);

    const auto parsed = parseMgsComposite(formatted.source);
    REQUIRE_EQ(parsed.valid(), true);
    REQUIRE_EQ(parsed.timbre.name, original.name);
    REQUIRE_EQ(parsed.timbre.playback_tempo, 180);
    REQUIRE_EQ(parsed.timbre.layers.size(), 3U);
    REQUIRE_EQ(
        parsed.timbre.layers[1].base_timbre->scc_waveform,
        scc.base_timbre->scc_waveform);
    REQUIRE_EQ(
        parsed.timbre.layers[2].base_timbre->opll_registers,
        opll.base_timbre->opll_registers);
    REQUIRE_EQ(parsed.timbre.layers[1].relative_semitones, -5);
    REQUIRE_EQ(parsed.timbre.layers[1].detune, 2);
    REQUIRE_EQ(parsed.timbre.layers[1].micro_detune, -12);
    REQUIRE_EQ(
        parsed.timbre.layers[1].start_delay_form,
        StartDelayForm::NoteLength);
    REQUIRE_EQ(parsed.timbre.layers[1].start_delay_value, 8U);
    REQUIRE_EQ(
        parsed.timbre.layers[1].envelope_timeline,
        scc.envelope_timeline);
    REQUIRE_EQ(
        parsed.timbre.layers[1].pitch_envelope.events[0].after_loop_start,
        true);
    REQUIRE_EQ(
        parsed.timbre.layers[1].timbre_automation[0].target_library_id,
        parsed.timbre.layers[1].base_timbre->library_id);
    REQUIRE_EQ(parsed.timbre.layers[2].opll_sustain, true);
    REQUIRE_EQ(parsed.timbre.layers[2].software_lfo, opll.software_lfo);
}

void testMgsCompositeMissingOpllBase() {
    using namespace mgstc::engine;
    const auto missing = parseMgsComposite("@e0 = { f }\n9 v15 @e0\n");
    REQUIRE_EQ(missing.valid(), true);
    REQUIRE_EQ(missing.completed_missing_opll_base, true);
    REQUIRE_EQ(missing.timbre.layers.front().base_opll_rom,
        std::optional<std::uint8_t>{2});
    REQUIRE_EQ(missing.timbre.layers.front().base_timbre.has_value(), false);
    const auto explicit_piano = parseMgsComposite("@e0 = { f }\n9 v15 @2 @e0\n");
    REQUIRE_EQ(explicit_piano.valid(), true);
    REQUIRE_EQ(explicit_piano.completed_missing_opll_base, false);
    const auto formatted = formatMgsComposite(missing.timbre);
    const auto explicit_formatted = formatMgsComposite(explicit_piano.timbre);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(explicit_formatted.valid(), true);
    REQUIRE_EQ(formatted.source, explicit_formatted.source);
    REQUIRE_EQ(formatted.source.find("@2") != std::string::npos, true);
    REQUIRE_EQ(extractMgsSourceDefinitions(formatted.source, 'v').empty(), true);
    const auto explicit_violin = parseMgsComposite("9 v15 @0\n");
    REQUIRE_EQ(explicit_violin.valid(), true);
    REQUIRE_EQ(explicit_violin.completed_missing_opll_base, false);
    REQUIRE_EQ(explicit_violin.timbre.layers.front().base_opll_rom,
        std::optional<std::uint8_t>{0});
    for (const auto* text : {"9 @15\n", "9 @32\n", "9 @-1\n"}) {
        const auto invalid = parseMgsComposite(text);
        REQUIRE_EQ(invalid.valid(), false);
        REQUIRE_EQ(invalid.completed_missing_opll_base, false);
        REQUIRE_EQ(invalid.timbre.layers.front().base_opll_rom.has_value(), false);
    }
    const auto scc = parseMgsComposite("4 v15\n");
    REQUIRE_EQ(scc.valid(), true);
    REQUIRE_EQ(scc.completed_missing_opll_base, false);
    REQUIRE_EQ(scc.timbre.layers.front().base_timbre.has_value(), false);
}

void testCompositeLayerRemovalReusesFreedChannel() {
    using namespace mgstc::engine;

    auto timbre = defaultCompositeTimbre();
    auto second_scc = timbre.layers[1];
    second_scc.name = "SCC Ch.2";
    second_scc.channel = 1;
    timbre.layers.push_back(second_scc);

    REQUIRE_EQ(
        firstAvailableChannel(timbre, TimbreSource::Scc),
        std::optional<std::uint8_t>{2});
    REQUIRE_EQ(removeCompositeLayer(timbre, 3), true);
    REQUIRE_EQ(timbre.layers.size(), 3U);
    REQUIRE_EQ(
        firstAvailableChannel(timbre, TimbreSource::Scc),
        std::optional<std::uint8_t>{1});

    const auto unchanged_size = timbre.layers.size();
    REQUIRE_EQ(removeCompositeLayer(timbre, 99), false);
    REQUIRE_EQ(timbre.layers.size(), unchanged_size);

    auto second_psg = timbre.layers[0];
    second_psg.channel = 1;
    timbre.layers.push_back(second_psg);
    auto third_psg = second_psg;
    third_psg.channel = 2;
    timbre.layers.push_back(third_psg);
    REQUIRE_EQ(
        firstAvailableChannel(timbre, TimbreSource::Psg).has_value(),
        false);
}

void testCompositeLayerDuplicateUsesLowestFreeSameSourceChannel() {
    using namespace mgstc::engine;

    auto timbre = defaultCompositeTimbre();
    timbre.layers[1].volume_envelope.events.front().value = 9;
    timbre.layers[1].relative_semitones = 12;

    const auto copied = duplicateCompositeLayer(timbre, 1);
    REQUIRE_EQ(copied.has_value(), true);
    REQUIRE_EQ(*copied, 3U);
    REQUIRE_EQ(timbre.layers.size(), 4U);
    REQUIRE_EQ(timbre.layers[3].source, TimbreSource::Scc);
    REQUIRE_EQ(timbre.layers[3].channel, std::uint8_t{1});
    REQUIRE_EQ(timbre.layers[3].name, std::string("SCC Ch.2"));
    REQUIRE_EQ(timbre.layers[3].envelope_number, std::uint8_t{0});
    REQUIRE_EQ(timbre.layers[3].relative_semitones, std::int8_t{12});
    REQUIRE_EQ(timbre.layers[3].volume_envelope.events.front().value, 9);
    REQUIRE_EQ(timbre.layers[1].channel, std::uint8_t{0});

    REQUIRE_EQ(duplicateCompositeLayer(timbre, 99).has_value(), false);

    auto second_psg = timbre.layers[0];
    second_psg.channel = 1;
    timbre.layers.push_back(second_psg);
    auto third_psg = second_psg;
    third_psg.channel = 2;
    timbre.layers.push_back(third_psg);
    REQUIRE_EQ(duplicateCompositeLayer(timbre, 0).has_value(), false);

    timbre.layers[2].opll_tl_auto.mode = OpllRegisterAutoMode::Rise;
    const auto opll_copy = duplicateCompositeLayer(timbre, 2);
    REQUIRE_EQ(opll_copy.has_value(), true);
    REQUIRE_EQ(timbre.layers[*opll_copy].source, TimbreSource::Opll);
    REQUIRE_EQ(timbre.layers[*opll_copy].opll_tl_auto.active(), false);
    REQUIRE_EQ(timbre.layers[2].opll_tl_auto.active(), true);
}

void testEnvelopeTimelineInspectorRangeNormalization() {
    using namespace mgstc::engine;

    EnvelopeTimeline timeline;
    setEnvelopeTimelineRange(timeline, 200, 150, 40);
    REQUIRE_EQ(timeline.length_counts, std::uint32_t{200});
    REQUIRE_EQ(
        timeline.loop_start_count,
        std::optional<std::uint32_t>{40});
    REQUIRE_EQ(
        timeline.loop_end_count,
        std::optional<std::uint32_t>{150});

    setEnvelopeTimelineRange(timeline, 0, std::nullopt, 10);
    REQUIRE_EQ(timeline.length_counts, std::uint32_t{1});
    REQUIRE_EQ(timeline.loop_start_count.has_value(), false);
    REQUIRE_EQ(
        timeline.loop_end_count,
        std::optional<std::uint32_t>{1});

    setEnvelopeTimelineRange(timeline, 70'000, 70'000, std::nullopt);
    REQUIRE_EQ(
        timeline.length_counts,
        EnvelopeTimeline::kMaximumLengthCounts);
    REQUIRE_EQ(
        timeline.loop_start_count,
        std::optional<std::uint32_t>{
            EnvelopeTimeline::kMaximumLengthCounts});
    REQUIRE_EQ(timeline.loop_end_count.has_value(), false);
}

void testStartDelayMillisecondsFollowsMgscTempoForRAndRPercent() {
    using namespace mgstc::engine;

    // MGSC %48 is a quarter note; both rest forms follow tempo.
    const auto ms = [](StartDelayForm form, std::uint32_t value, int tempo) {
        return static_cast<int>(
            std::lround(startDelayMilliseconds(form, value, tempo)));
    };

    REQUIRE_EQ(ms(StartDelayForm::NoteLength, 4, 120), 500);
    REQUIRE_EQ(ms(StartDelayForm::NoteLength, 4, 60), 1000);

    REQUIRE_EQ(ms(StartDelayForm::AbsoluteTicks, 48, 120), 500);
    REQUIRE_EQ(ms(StartDelayForm::AbsoluteTicks, 48, 60), 1000);
    REQUIRE_EQ(ms(StartDelayForm::AbsoluteTicks, 30, 200), 188);

    REQUIRE_EQ(
        startDelayGridCounts(StartDelayForm::AbsoluteTicks, 24, 120),
        15U);
    REQUIRE_EQ(
        startDelayGridCounts(StartDelayForm::NoteLength, 4, 120),
        30U);
}

void testOpllRegisterAutoExclusivityAndExpandFlags() {
    using namespace mgstc::engine;

    auto timbre = defaultCompositeTimbre();
    REQUIRE_EQ(timbre.layers.size() >= 3, true);
    auto second = timbre.layers[2];
    second.name = "OPLL Layer 2";
    second.channel = 1;
    timbre.layers.push_back(second);

    // layer2: TL only. layer3: TL (duplicate) + FB — exclusivity clears TL on 3.
    timbre.layers[2].opll_tl_auto = {
        .mode = OpllRegisterAutoMode::Rise,
        .start_count = 0,
        .depth = 8,
        .change_speed = 1,
        .coarseness = 1,
        .stop_position = 8,
    };
    timbre.layers[3].opll_tl_auto = {
        .mode = OpllRegisterAutoMode::Lfo,
        .start_count = 0,
        .depth = 5,
        .change_speed = 1,
        .coarseness = 1,
        .stop_position = 5,
    };
    timbre.layers[3].opll_fb_auto = {
        .mode = OpllRegisterAutoMode::Rise,
        .start_count = 0,
        .depth = 3,
        .change_speed = 1,
        .coarseness = 1,
        .stop_position = 3,
    };

    REQUIRE_EQ(
        opllRegisterAutoOwnerLayer(
            timbre, OpllRegisterAutoTarget::TotalLevel),
        std::optional<std::size_t>{2});
    REQUIRE_EQ(
        opllRegisterAutoOwnedByLayer(
            timbre, 3, OpllRegisterAutoTarget::TotalLevel),
        false);
    REQUIRE_EQ(
        opllRegisterAutoOwnedByLayer(
            timbre, 3, OpllRegisterAutoTarget::Feedback),
        true);

    REQUIRE_EQ(enforceOpllRegisterAutoExclusivity(timbre), true);
    REQUIRE_EQ(timbre.layers[2].opll_tl_auto.active(), true);
    REQUIRE_EQ(timbre.layers[3].opll_tl_auto.active(), false);
    REQUIRE_EQ(timbre.layers[3].opll_fb_auto.active(), true);

    timbre.layers[2].envelope_timeline = {.length_counts = 4};
    timbre.layers[2].base_timbre = SavedTimbreReference{
        .library_id = 1,
        .revision = 1,
        .name = "orig",
        .source = TimbreSource::Opll,
        .opll_registers = {0, 0, 0xC0, 0xF8, 0, 0, 0, 0},
    };
    const auto both = expandOpllLayerRegisterAutos(
        timbre.layers[2], nullptr, true, true);
    const auto tl_only = expandOpllLayerRegisterAutos(
        timbre.layers[2], nullptr, true, false);
    const auto none = expandOpllLayerRegisterAutos(
        timbre.layers[2], nullptr, false, false);
    REQUIRE_EQ(none.empty(), true);
    REQUIRE_EQ(tl_only.empty(), false);
    REQUIRE_EQ(both.size() >= tl_only.size(), true);
    for (const auto& event : tl_only) {
        REQUIRE_EQ(event.value, 2);
    }
}

void testOpllRegisterAutoRiseExpandsToYInMgsc() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers[2];
    REQUIRE_EQ(layer.source == TimbreSource::Opll, true);
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 20};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };
    layer.opll_tl_auto = {
        .mode = OpllRegisterAutoMode::Rise,
        .start_count = 2,
        .depth = 10,
        .change_speed = 5,
        .coarseness = 2,
        .stop_position = 20,
    };
    // Preserve upper KSL bits from base register 2 if present.
    if (!layer.base_timbre) {
        layer.base_timbre = SavedTimbreReference{};
        layer.base_timbre->source = TimbreSource::Opll;
        layer.base_timbre->library_id = 1;
        layer.base_timbre->revision = 1;
    }
    layer.base_timbre->source = TimbreSource::Opll;
    layer.base_timbre->library_id = 1;
    layer.base_timbre->opll_registers[2] = 0x80;  // MOD KSL=2, TL=0
    layer.base_timbre->opll_registers[3] = 0x58;  // CAR KSL=1, waves, FB=0

    const auto events = expandOpllLayerRegisterAutos(layer, nullptr);
    REQUIRE_EQ(events.size(), 3U);
    REQUIRE_EQ(events[0].count, 2U);
    REQUIRE_EQ(events[0].value, 2);
    REQUIRE_EQ(events[0].secondary, 0x80 | 10);
    REQUIRE_EQ(events[1].count, 4U);
    REQUIRE_EQ(events[1].secondary, 0x80 | 15);
    REQUIRE_EQ(events[2].count, 6U);
    REQUIRE_EQ(events[2].secondary, 0x80 | 20);

    const auto formatted = formatMgsCompositeEnvelope(layer, 5);
    REQUIRE_EQ(formatted.valid(), true);
    // 0x8A = 138 with KSL preserved from 0x80 | 10
    REQUIRE_EQ(formatted.body.find("y2,138") != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("y2,143") != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("y2,148") != std::string::npos, true);
}

void testLeadingBaseAtRestoresOriginalToneForYAndTlFbAuto() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers[2];
    REQUIRE_EQ(layer.source == TimbreSource::Opll, true);
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 8};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };
    layer.base_timbre = SavedTimbreReference{
        .library_id = 42,
        .revision = 1,
        .name = "orig",
        .source = TimbreSource::Opll,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 16,
        .opll_registers = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88},
    };

    // No y / no TL·FB auto → no leading `@` (track-side `@` alone).
    REQUIRE_EQ(layerEnvelopeNeedsOriginalToneRestore(layer), false);
    REQUIRE_EQ(layerEnvelopeNeedsLeadingBasePatch(layer), false);
    auto plain = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(plain.valid(), true);
    REQUIRE_EQ(plain.body.rfind(",,f", 0) == 0, true);
    REQUIRE_EQ(plain.body.find("@16") == std::string::npos, true);

    // Manual original y → leading `@16` before the write.
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 2,
         .secondary = 0xAB,
         .count = 2},
    };
    REQUIRE_EQ(layerEnvelopeNeedsOriginalToneRestore(layer), true);
    auto with_y = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(with_y.valid(), true);
    REQUIRE_EQ(with_y.body.rfind(",,@16.", 0) == 0, true);
    REQUIRE_EQ(with_y.body.find("y2,171") != std::string::npos, true);

    // Already leading `@16` → do not duplicate.
    layer.timbre_automation.insert(
        layer.timbre_automation.begin(),
        {.kind = EnvelopeEventKind::Timbre,
         .value = 16,
         .count = 0,
         .target_library_id = 42,
         .timbre_pick = TimbrePick::Library});
    auto dup = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(dup.valid(), true);
    REQUIRE_EQ(dup.body.rfind(",,@16.", 0) == 0, true);
    const auto first_at = dup.body.find("@16");
    const auto second_at = dup.body.find("@16", first_at + 1);
    REQUIRE_EQ(second_at == std::string::npos, true);

    // TL auto alone also triggers restore; ROM base does not.
    layer.timbre_automation.clear();
    layer.opll_tl_auto = {
        .mode = OpllRegisterAutoMode::Rise,
        .start_count = 1,
        .depth = 4,
        .change_speed = 1,
        .coarseness = 1,
        .stop_position = 4,
    };
    REQUIRE_EQ(layerEnvelopeNeedsOriginalToneRestore(layer), true);
    auto with_tl = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(with_tl.valid(), true);
    REQUIRE_EQ(with_tl.body.rfind(",,@16.", 0) == 0, true);
    REQUIRE_EQ(with_tl.body.find("y2,") != std::string::npos, true);

    layer.base_opll_rom = 3;
    layer.base_timbre.reset();
    REQUIRE_EQ(layerEnvelopeNeedsOriginalToneRestore(layer), false);
    // ROM base + TL auto: no original restore `@` (and expand skips ROM).
    auto rom = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(rom.valid(), true);
    REQUIRE_EQ(rom.body.find("@3") == std::string::npos, true);
}

void testOpllRegisterAutoPacksFromActiveOriginalAndSkipsRom() {
    using namespace mgstc::engine;

    TimbreLibrary library;
    TimbreLibraryEntry patch_a;
    patch_a.category = TimbreCategory::Opll;
    patch_a.name = "A";
    patch_a.opll_registers[2] = 0x80;  // KSL=2
    patch_a.opll_registers[3] = 0x10;  // CAR wave, FB=0
    const auto id_a = library.add(patch_a, 1);

    TimbreLibraryEntry patch_b;
    patch_b.category = TimbreCategory::Opll;
    patch_b.name = "B";
    patch_b.opll_registers[2] = 0xC0;  // KSL=3
    patch_b.opll_registers[3] = 0x48;  // CAR KSL=1, MOD wave, FB=0
    const auto id_b = library.add(patch_b, 2);

    auto layer = defaultCompositeTimbre().layers[2];
    layer.envelope_timeline = {.length_counts = 30};
    layer.base_timbre = makeSavedTimbreReference(*library.find(id_a));
    layer.timbre_automation = {
        {
            .kind = EnvelopeEventKind::Timbre,
            .value = 0,
            .count = 5,
            .timbre_pick = TimbrePick::OpllRom,
        },
        {
            .kind = EnvelopeEventKind::Timbre,
            .value = 0,
            .count = 10,
            .target_library_id = id_b,
            .timbre_pick = TimbrePick::Library,
        },
        {
            .kind = EnvelopeEventKind::RegisterWrite,
            .value = 2,
            .secondary = 0xC5,  // manual y on B's reg2 before auto at 12
            .count = 11,
        },
    };
    layer.opll_tl_auto = {
        .mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 0,
        .coarseness = 1,
        .free_curve = {20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 30},
    };
    layer.opll_fb_auto = {
        .mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 0,
        .coarseness = 5,
        .free_curve = {3, 3, 4},  // counts 0, 5, 10
    };

    REQUIRE_EQ(opllRegisterAutoAvailableAt(layer, 0), true);
    REQUIRE_EQ(opllRegisterAutoAvailableAt(layer, 5), false);
    REQUIRE_EQ(opllRegisterAutoAvailableAt(layer, 10), true);

    REQUIRE_EQ(
        packOpllRegisterAutoByte(
            OpllRegisterAutoTarget::TotalLevel, 0x80, 20),
        0x94);
    REQUIRE_EQ(
        packOpllRegisterAutoByte(
            OpllRegisterAutoTarget::Feedback, 0x48, 4),
        0x4C);

    const auto events = expandOpllLayerRegisterAutos(layer, &library);
    // count 0: TL y2 from A (0x80|20=0x94), FB y3 from A (0x10|3=0x13)
    // count 5: ROM — no emit (even though schedules have values)
    // count 10: TL from B (0xC0|20=0xD4), FB from B (0x48|4=0x4C)
    // count 11: manual y only (not in auto expand)
    // count 12: TL from running image after manual (0xC5 high bits | 30)
    bool saw_c0_tl = false;
    bool saw_c5_rom = false;
    bool saw_c10_tl = false;
    bool saw_c10_fb = false;
    bool saw_c12_tl = false;
    for (const auto& event : events) {
        if (event.count == 0 && event.value == 2) {
            REQUIRE_EQ(event.secondary, 0x94);
            saw_c0_tl = true;
        }
        if (event.count == 0 && event.value == 3) {
            REQUIRE_EQ(event.secondary, 0x13);
        }
        if (event.count == 5) {
            saw_c5_rom = true;
        }
        if (event.count == 10 && event.value == 2) {
            REQUIRE_EQ(event.secondary, 0xD4);
            saw_c10_tl = true;
        }
        if (event.count == 10 && event.value == 3) {
            REQUIRE_EQ(event.secondary, 0x4C);
            saw_c10_fb = true;
        }
        if (event.count == 12 && event.value == 2) {
            // After @B load (0xC0) then manual y2,197 (0xC5), TL auto 30
            // → (0xC5 & 0xC0) | 30 = 0xDE
            REQUIRE_EQ(event.secondary, 0xDE);
            saw_c12_tl = true;
        }
    }
    REQUIRE_EQ(saw_c0_tl, true);
    REQUIRE_EQ(saw_c5_rom, false);
    REQUIRE_EQ(saw_c10_tl, true);
    REQUIRE_EQ(saw_c10_fb, true);
    REQUIRE_EQ(saw_c12_tl, true);
}

void testOpllOriginalRegisterImageAtAppliesPriorYAndExcludesSameCount() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers[2];
    REQUIRE_EQ(layer.source == TimbreSource::Opll, true);
    layer.base_timbre = SavedTimbreReference{
        .library_id = 1,
        .revision = 1,
        .name = "orig",
        .source = TimbreSource::Opll,
        .opll_registers = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88},
    };
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 2,
         .secondary = 0xAB,
         .count = 3},
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 3,
         .secondary = 0xCD,
         .count = 5},
        {.kind = EnvelopeEventKind::Timbre,
         .value = 0,
         .secondary = 0,
         .count = 7,
         .timbre_pick = TimbrePick::OpllRom},
    };

    const auto at2 = opllOriginalRegisterImageAt(layer, 2, nullptr, true);
    REQUIRE_EQ(at2.has_value(), true);
    REQUIRE_EQ((*at2)[2], 0x33);

    const auto at5_before = opllOriginalRegisterImageAt(
        layer, 5, nullptr, false);
    REQUIRE_EQ(at5_before.has_value(), true);
    REQUIRE_EQ((*at5_before)[2], 0xAB);
    REQUIRE_EQ((*at5_before)[3], 0x44);

    const auto at5 = opllOriginalRegisterImageAt(layer, 5, nullptr, true);
    REQUIRE_EQ(at5.has_value(), true);
    REQUIRE_EQ((*at5)[2], 0xAB);
    REQUIRE_EQ((*at5)[3], 0xCD);

    const auto at7 = opllOriginalRegisterImageAt(layer, 7, nullptr, true);
    REQUIRE_EQ(at7.has_value(), false);
}

void testOpllOriginalRegisterImageIncludesRegisterAuto() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers[2];
    REQUIRE_EQ(layer.source == TimbreSource::Opll, true);
    layer.envelope_timeline.length_counts = 16;
    layer.base_timbre = SavedTimbreReference{
        .library_id = 1,
        .revision = 1,
        .name = "orig",
        .source = TimbreSource::Opll,
        .opll_registers = {0x11, 0x22, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00},
    };
    layer.timbre_automation.clear();
    layer.opll_tl_auto = {
        .mode = OpllRegisterAutoMode::Rise,
        .start_count = 2,
        .depth = 10,
        .change_speed = 5,
        .coarseness = 2,
        .stop_position = 20,
    };
    layer.opll_fb_auto = {};

    const auto before_auto =
        opllOriginalRegisterImageAt(layer, 1, nullptr, true, true);
    REQUIRE_EQ(before_auto.has_value(), true);
    REQUIRE_EQ((*before_auto)[2] & 0x3F, 0);

    const auto at_auto =
        opllOriginalRegisterImageAt(layer, 2, nullptr, true, true);
    REQUIRE_EQ(at_auto.has_value(), true);
    REQUIRE_EQ((*at_auto)[2] & 0x3F, 10);
    REQUIRE_EQ((*at_auto)[2] & 0xC0, 0xC0);

    const auto without_flag =
        opllOriginalRegisterImageAt(layer, 2, nullptr, true, false);
    REQUIRE_EQ(without_flag.has_value(), true);
    REQUIRE_EQ((*without_flag)[2] & 0x3F, 0);
}

void testCompositeEnvelopeFormatsOneSharedMgscLoop() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers[1];
    layer.volume = 15;
    layer.envelope_timeline = {
        .length_counts = 10,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 8, 0, 10},
    };
    layer.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, -3, 0, 4},
    };
    layer.timbre_automation = {
        {EnvelopeEventKind::Timbre, 17, 0, 4},
    };

    const auto linear = formatMgsCompositeEnvelope(layer, 3);
    REQUIRE_EQ(linear.valid(), true);
    REQUIRE_EQ(
        linear.body,
        std::string(",,f:4.\\-3.@17.f:6.8"));
    REQUIRE_EQ(
        linear.definition,
        std::string("@e3 = { ,,f:4.\\-3.@17.f:6.8 } ; (SCC Ch.1)\r\n"));

    layer.envelope_timeline = {
        .length_counts = 8,
        .loop_start_count = 2,
        .loop_end_count = 6,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 12, 0, 2},
    };
    layer.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, 2, 0, 3},
    };
    layer.timbre_automation = {
        {EnvelopeEventKind::Timbre, 4, 0, 5},
    };
    const auto looped = formatMgsCompositeEnvelope(layer, 4);
    REQUIRE_EQ(looped.valid(), true);
    REQUIRE_EQ(looped.body.find('[') != std::string::npos, true);
    REQUIRE_EQ(looped.body.find(']') != std::string::npos, true);
    REQUIRE_EQ(
        std::count(looped.body.begin(), looped.body.end(), '['),
        static_cast<std::ptrdiff_t>(1));
    REQUIRE_EQ(
        std::count(looped.body.begin(), looped.body.end(), ']'),
        static_cast<std::ptrdiff_t>(1));

    // §6.2.3: zero-time at loop-start count defaults before `[`;
    // after_loop_start=true lands after `[`. (SCC layer: @ / \ only.)
    layer.envelope_timeline = {
        .length_counts = 6,
        .loop_start_count = 2,
        .loop_end_count = 5,
    };
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };
    layer.pitch_envelope.events.clear();
    {
        EnvelopeEvent before_pitch{
            .kind = EnvelopeEventKind::Pitch,
            .value = 1,
            .count = 2,
            .after_loop_start = false,
        };
        EnvelopeEvent after_pitch{
            .kind = EnvelopeEventKind::Pitch,
            .value = 2,
            .count = 2,
            .after_loop_start = true,
        };
        layer.pitch_envelope.events = {before_pitch, after_pitch};
    }
    layer.timbre_automation.clear();
    {
        EnvelopeEvent before_timbre{
            .kind = EnvelopeEventKind::Timbre,
            .value = 4,
            .count = 2,
            .after_loop_start = false,
        };
        EnvelopeEvent after_timbre{
            .kind = EnvelopeEventKind::Timbre,
            .value = 5,
            .count = 2,
            .after_loop_start = true,
        };
        layer.timbre_automation = {before_timbre, after_timbre};
    }
    const auto anchored = formatMgsCompositeEnvelope(layer, 7);
    REQUIRE_EQ(anchored.valid(), true);
    const auto open = anchored.body.find('[');
    REQUIRE_EQ(open != std::string::npos, true);
    REQUIRE_EQ(anchored.body.find("@4") < open, true);
    REQUIRE_EQ(anchored.body.find("\\1") < open, true);
    REQUIRE_EQ(anchored.body.find("@5") > open, true);
    REQUIRE_EQ(anchored.body.find("\\2") > open, true);

    const auto too_long = formatMgsCompositeEnvelope(layer, 4, 1);
    REQUIRE_EQ(
        too_long.hasIssue(
            MgsEnvelopeIssue::DefinitionLengthExceeded),
        true);

    layer.envelope_timeline.loop_end_count.reset();
    const auto incomplete = formatMgsCompositeEnvelope(layer, 4);
    REQUIRE_EQ(
        incomplete.hasIssue(MgsEnvelopeIssue::IncompleteLoop),
        true);

    layer.envelope_timeline.loop_start_count.reset();
    layer.envelope_timeline.loop_end_count.reset();
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.envelope_timeline.length_counts = 1;
    const auto fit = maxEnvelopeLengthFittingBodyLimit(layer);
    REQUIRE_EQ(fit >= 1, true);
    layer.envelope_timeline.length_counts = fit;
    const auto at_fit = formatMgsCompositeEnvelope(layer, 4);
    REQUIRE_EQ(at_fit.valid(), true);
    REQUIRE_EQ(
        at_fit.compiled_bytes <= kMgscEnvelopeCompiledByteLimit, true);
    REQUIRE_EQ(fit <= kMgscEnvelopeUiLengthCap, true);
}

void testCompositeEnvelopeLoopPrefixAndBodyPitchSemantics() {
    using namespace mgstc::engine;
    const auto makeLayer = [](std::int32_t pitch_delta,
                              bool after_loop_start) {
        auto layer = defaultCompositeTimbre().layers[1];
        layer.volume = 15;
        layer.envelope_timeline = {
            .length_counts = 4,
            .loop_start_count = 1,
            .loop_end_count = 3,
        };
        layer.volume_envelope.events = {
            {EnvelopeEventKind::Volume, 15, 0, 0},
            {EnvelopeEventKind::Volume, 15, 0, 1},
        };
        layer.pitch_envelope.events = {
            {
                .kind = EnvelopeEventKind::Pitch,
                .value = pitch_delta,
                .count = 1,
                .after_loop_start = after_loop_start,
            },
        };
        return layer;
    };
    const auto pitchSumAfterTicks = [](const std::vector<std::uint8_t>& code,
                                       int ticks) {
        SequenceEnvelopeRuntime runtime(code);
        runtime.resetForKeyOn(15);
        EventBuffer buffer(16);
        std::int32_t total = 0;
        for (int tick = 0; tick < ticks; ++tick) {
            buffer.clear();
            REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
            for (std::size_t i = 0; i < buffer.size(); ++i) {
                if (buffer.events()[i].kind
                    == MeaningEventKind::FrequencyDelta) {
                    total += buffer.events()[i].arg0;
                }
            }
        }
        return total;
    };

    const TimbreNumberResolution numbers{};
    auto once_before = makeLayer(1, false);
    auto once_text = formatMgsCompositeEnvelope(once_before, 3);
    REQUIRE_EQ(once_text.valid(), true);
    const auto once_loop = once_text.body.find('[');
    const auto once_pitch = once_text.body.find("\\1");
    REQUIRE_EQ(once_loop != std::string::npos, true);
    REQUIRE_EQ(once_pitch < once_loop, true);
    REQUIRE_EQ(once_text.body.find('f', once_loop) != std::string::npos, true);
    const auto once_pitch_code = compileCompositeEnvelopeLane(
        once_before, CompositeEnvelopeLane::Pitch, numbers);
    const auto once_at_warmup = pitchSumAfterTicks(once_pitch_code, 12);
    REQUIRE_EQ(once_at_warmup, 1);
    REQUIRE_EQ(pitchSumAfterTicks(once_pitch_code, 40), once_at_warmup);

    auto repeated = makeLayer(1, true);
    auto repeated_text = formatMgsCompositeEnvelope(repeated, 4);
    REQUIRE_EQ(repeated_text.valid(), true);
    const auto repeated_loop = repeated_text.body.find('[');
    const auto repeated_pitch = repeated_text.body.find("\\1");
    REQUIRE_EQ(repeated_loop != std::string::npos, true);
    REQUIRE_EQ(repeated_pitch > repeated_loop, true);
    REQUIRE_EQ(repeated_text.body.find('f', repeated_loop) != std::string::npos, true);
    const auto repeated_pitch_code = compileCompositeEnvelopeLane(
        repeated, CompositeEnvelopeLane::Pitch, numbers);
    REQUIRE_EQ(pitchSumAfterTicks(repeated_pitch_code, 40) > 1, true);

    auto down = makeLayer(-1, true);
    down.pitch_envelope.events[0].count = 2;
    auto down_text = formatMgsCompositeEnvelope(down, 5);
    REQUIRE_EQ(down_text.valid(), true);
    const auto down_loop = down_text.body.find('[');
    const auto down_pitch = down_text.body.find("\\-1");
    REQUIRE_EQ(down_pitch > down_loop, true);
    REQUIRE_EQ(down_text.body.find('f', down_loop) < down_pitch, true);
    const auto down_pitch_code = compileCompositeEnvelopeLane(
        down, CompositeEnvelopeLane::Pitch, numbers);
    REQUIRE_EQ(pitchSumAfterTicks(down_pitch_code, 40) < -1, true);

    auto up = makeLayer(1, true);
    up.pitch_envelope.events[0].count = 2;
    const auto up_text = formatMgsCompositeEnvelope(up, 6);
    REQUIRE_EQ(up_text.valid(), true);
    const auto up_loop = up_text.body.find('[');
    const auto up_pitch = up_text.body.find("\\1");
    REQUIRE_EQ(up_pitch > up_loop, true);
    REQUIRE_EQ(up_text.body.find('f', up_loop) < up_pitch, true);
    const auto up_pitch_code = compileCompositeEnvelopeLane(
        up, CompositeEnvelopeLane::Pitch, numbers);
    REQUIRE_EQ(pitchSumAfterTicks(up_pitch_code, 40) > 0, true);

    // `f` is an absolute volume command (15). Relative `\\` pitch changes
    // inside a permanent loop must never be interpreted as volume changes.
    const auto volume_code = compileCompositeEnvelopeLane(
        down, CompositeEnvelopeLane::Volume, numbers);
    SequenceEnvelopeRuntime volume_runtime(volume_code);
    volume_runtime.resetForKeyOn(0);
    EventBuffer volume_buffer(16);
    for (int tick = 0; tick < 40; ++tick) {
        volume_buffer.clear();
        REQUIRE_EQ(volume_runtime.processTick(volume_buffer), SequenceError::None);
        REQUIRE_EQ(volume_runtime.volume(), static_cast<std::uint8_t>(15));
    }
}

void testCompositeEnvelopeMgscOutputRules() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.relative_semitones = 12;
    layer.envelope_timeline = {.length_counts = 8};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 15, 0, 1},
        {EnvelopeEventKind::Volume, 14, 0, 2},
        {EnvelopeEventKind::Volume, 13, 0, 3},
        {EnvelopeEventKind::Volume, 13, 0, 4},
        {EnvelopeEventKind::Volume, 13, 0, 5},
        {EnvelopeEventKind::Volume, 13, 0, 6},
        {EnvelopeEventKind::Volume, 13, 0, 7},
    };
    const auto coalesced = formatMgsCompositeEnvelope(
        layer, 0, kMgscEnvelopeCompiledByteLimit, nullptr, nullptr, "Lead");
    REQUIRE_EQ(coalesced.valid(), true);
    REQUIRE_EQ(coalesced.body, std::string(",,f:2.e.d"));
    REQUIRE_EQ(
        coalesced.definition,
        std::string(
            "@e0 = { ,,f:2.e.d } ; Lead (PSG Ch.1) ※12度高い音階で演奏させる\r\n"));

    layer.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, 1, 0, 4},
    };
    const auto mid_split = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(mid_split.valid(), true);
    REQUIRE_EQ(mid_split.body, std::string(",,f:2.e.d.\\1.d"));

    layer.pitch_envelope.events.clear();
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {EnvelopeEventKind::Volume, 12, 0, 2},
    };
    layer.envelope_timeline = {
        .length_counts = 8,
        .loop_start_count = 2,
        .loop_end_count = 6,
    };
    const auto looped = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(looped.valid(), true);
    REQUIRE_EQ(looped.body.find(":4.]") != std::string::npos
            || looped.body.find("c:4]") != std::string::npos,
        true);
    REQUIRE_EQ(looped.body.back() == ']', true);

    layer.envelope_timeline = {.length_counts = 1};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };
    layer.pitch_envelope.events.clear();
    for (std::uint32_t count = 0; count < 70; ++count) {
        layer.pitch_envelope.events.push_back(
            {EnvelopeEventKind::Pitch, 1, 0, count});
    }
    layer.envelope_timeline.length_counts = 70;
    const auto wrapped = formatMgsCompositeEnvelope(
        layer, 0, kMgscEnvelopeCompiledByteLimit, nullptr, nullptr, "Wrap");
    REQUIRE_EQ(wrapped.valid(), true);
    REQUIRE_EQ(wrapped.definition.find("\r\n\t") != std::string::npos, true);
    REQUIRE_EQ(
        wrapped.definition.find("@e0 = { ,, ; Wrap (PSG Ch.1)") == 0, true);
    REQUIRE_EQ(wrapped.definition.find(" } ; ") == std::string::npos, true);
    std::size_t line_begin = 0;
    while (line_begin < wrapped.definition.size()) {
        auto line_end = wrapped.definition.find("\r\n", line_begin);
        if (line_end == std::string::npos) {
            line_end = wrapped.definition.size();
        }
        REQUIRE_EQ(
            line_end - line_begin <= kMgscEnvelopeSourceLineLimit, true);
        if (line_end == wrapped.definition.size()) {
            break;
        }
        line_begin = line_end + 2;
    }
    const auto parsed_wrap = parseMgsComposite(
        "1 v15 @e0\n" + wrapped.definition);
    REQUIRE_EQ(parsed_wrap.valid(), true);

    layer.envelope_timeline = {.length_counts = 200};
    layer.pitch_envelope.events.clear();
    layer.volume_envelope.events.clear();
    for (std::uint32_t count = 0; count < 130; ++count) {
        layer.volume_envelope.events.push_back(
            {EnvelopeEventKind::Volume,
             (count % 2 == 0) ? 15 : 14,
             0,
             count});
        layer.pitch_envelope.events.push_back(
            {EnvelopeEventKind::Pitch, 1, 0, count});
    }
    const auto over_bytes = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(over_bytes.valid(), true);
    REQUIRE_EQ(over_bytes.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(over_bytes.compiled_bytes <= kMgscEnvelopeCompiledByteLimit, true);
}

void testCompositeAutomaticVolumeRoundTripsThroughMgsc() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 20};
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 8,
         .count = 10,
         .automatic = true},
    };
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body, std::string(",,f.8=10.8"));

    const auto parsed = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,f.8=10.8:10 }\n");
    REQUIRE_EQ(parsed.valid(), true);
    REQUIRE_EQ(parsed.timbre.layers.size(), 1U);
    const auto& events =
        parsed.timbre.layers.front().volume_envelope.events;
    REQUIRE_EQ(events.size(), 2U);
    REQUIRE_EQ(events.front().count, 0U);
    REQUIRE_EQ(events.front().value, 15);
    REQUIRE_EQ(events.front().automatic, false);
    REQUIRE_EQ(events.back().count, 11U);
    REQUIRE_EQ(events.back().secondary, 2);
    REQUIRE_EQ(events.back().value, 8);
    REQUIRE_EQ(events.back().automatic, true);

    const auto parsed_bare = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,8=10.8:10 }\n");
    REQUIRE_EQ(parsed_bare.valid(), true);
    const auto& bare_events =
        parsed_bare.timbre.layers.front().volume_envelope.events;
    REQUIRE_EQ(bare_events.size(), 1U);
    REQUIRE_EQ(bare_events.front().count, 10U);
    REQUIRE_EQ(bare_events.front().secondary, 1);
    REQUIRE_EQ(bare_events.front().value, 8);
    REQUIRE_EQ(bare_events.front().automatic, true);

    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 2},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 6,
         .automatic = true},
    };
    layer.envelope_timeline = {.length_counts = 8};
    const auto held = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(held.valid(), true);
    REQUIRE_EQ(held.body, std::string(",,f:2.0=4.0"));

    const auto parsed_wrap = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,c.0=254 }\n");
    REQUIRE_EQ(parsed_wrap.valid(), true);
    const auto& wrap_events =
        parsed_wrap.timbre.layers.front().volume_envelope.events;
    REQUIRE_EQ(wrap_events.size(), 2U);
    REQUIRE_EQ(wrap_events.front().count, 0U);
    REQUIRE_EQ(wrap_events.front().value, 12);
    REQUIRE_EQ(wrap_events.front().automatic, false);
    REQUIRE_EQ(wrap_events.back().count, 255U);
    REQUIRE_EQ(wrap_events.back().secondary, 2);
    REQUIRE_EQ(wrap_events.back().value, 0);
    REQUIRE_EQ(wrap_events.back().automatic, true);

    // Consecutive automatic targets keep emitting `=` (not a hold of the
    // first target). Origin volume is not re-emitted between ramps.
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 8,
         .count = 10,
         .automatic = true},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 20,
         .automatic = true},
    };
    layer.envelope_timeline = {.length_counts = 24};
    layer.pitch_envelope.events.clear();
    const auto chained = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(chained.valid(), true);
    REQUIRE_EQ(chained.body, std::string(",,f.8=10.0=10.0"));

    // Zero-time commands inside an automatic span split the MGSC `=`
    // output at interpolated volumes. After the command, continue with
    // `target=<n>` only (a 1-count origin would add an extra step).
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 10,
         .automatic = true},
    };
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 5},
    };
    layer.envelope_timeline = {.length_counts = 16};
    const auto split = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(split.valid(), true);
    REQUIRE_EQ(split.body, std::string(",,f.8=5.\\20.0=5.0"));
    REQUIRE_EQ(layer.volume_envelope.events.size(), 2U);
    REQUIRE_EQ(layer.volume_envelope.events.back().automatic, true);
    REQUIRE_EQ(layer.volume_envelope.events.back().count, 10U);

    const auto parsed_split = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,f.8=5.\\20.0=5.0:6 }\n");
    REQUIRE_EQ(parsed_split.valid(), true);

    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 10,
         .automatic = true},
    };
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 3},
        {.kind = EnvelopeEventKind::Pitch, .value = 10, .count = 7},
    };
    layer.envelope_timeline = {.length_counts = 16};
    const auto two_cmds = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(two_cmds.valid(), true);
    REQUIRE_EQ(two_cmds.body, std::string(",,f.b=3.\\20.5=4.\\10.0=3.0"));

    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 8,
         .count = 10,
         .automatic = true},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 20,
         .automatic = true},
    };
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 15},
    };
    layer.envelope_timeline = {.length_counts = 24};
    const auto second_span = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(second_span.valid(), true);
    REQUIRE_EQ(
        second_span.body, std::string(",,f.8=10.4=5.\\20.0=5.0"));

    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 5},
    };
    const auto first_span_cmd = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(first_span_cmd.valid(), true);
    REQUIRE_EQ(
        first_span_cmd.body, std::string(",,f.c=5.\\20.8=5.0=10.0"));

    // Command 1 count after origin: emit a 1-count letter, not `=1`,
    // and do not insert a junction origin before the next `=`.
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 3,
         .count = 5,
         .automatic = true},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 15,
         .automatic = true},
    };
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 1},
        {.kind = EnvelopeEventKind::Pitch, .value = 10, .count = 3},
    };
    layer.envelope_timeline = {.length_counts = 20};
    const auto near_origin = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(near_origin.valid(), true);
    REQUIRE_EQ(
        near_origin.body, std::string(",,f.d.\\20.8=2.\\10.3=2.0=10.0"));
}

void testTrackSetupRejectsOutOfRangeEnvelopeNumber() {
    using namespace mgstc::engine;
    for (const auto kind : {EnvelopeKind::Sequence, EnvelopeKind::Rate}) {
        auto timbre = defaultCompositeTimbre();
        auto& layer = timbre.layers.front();
        layer.volume_envelope.kind = kind;
        layer.envelope_timeline = {.length_counts = 8};
        layer.volume_envelope.events = {
            {.kind = EnvelopeEventKind::Volume, .value = 15},
            {.kind = EnvelopeEventKind::Volume, .value = 8, .count = 4}};
        layer.envelope_number = 31;
        std::string error = "old error";
        REQUIRE_EQ(formatMgsCompositeTrackSetup(layer, nullptr, &error).empty(), false);
        REQUIRE_EQ(error.empty(), true);
        for (const auto number : {32, 255}) {
            layer.envelope_number = static_cast<std::uint8_t>(number);
            REQUIRE_EQ(formatMgsCompositeTrackSetup(layer, nullptr, &error).empty(), true);
            REQUIRE_EQ(error, std::string("invalid envelope definition number"));
            REQUIRE_EQ(formatMgsCompositeTrackPreview(layer).empty(), true);
            REQUIRE_EQ(formatMgsComposite(timbre).valid(), false);
        }
    }
}

void testSingleCountAutomaticVolumeIsImmediate() {
    using namespace mgstc::engine;
    for (const auto source : {TimbreSource::Psg, TimbreSource::Scc, TimbreSource::Opll}) {
        for (const bool precise : {false, true}) {
            for (const bool rising : {false, true}) {
                CompositeLayer layer;
                layer.source = source;
                std::vector<std::string> issues;
                REQUIRE_EQ(parseMgsSequenceBody(rising ? ",,0.f=1" : ",,f.0=1", layer, issues), true);
                REQUIRE_EQ(issues.empty(), true);
                REQUIRE_EQ(layer.volume_envelope.events.back().automatic, true);
                REQUIRE_EQ(layer.volume_envelope.events.back().secondary, 2);
                layer.volume_envelope.events.back().precise = precise;
                const auto formatted = formatMgsCompositeEnvelope(layer, 0);
                REQUIRE_EQ(formatted.valid(), true);
                const auto expected_body = std::string(",,")
                    + (rising ? "0.f" : "f.0");
                if (formatted.body != expected_body) {
                    std::cerr << "span1 source=" << static_cast<int>(source)
                        << " precise=" << precise << " rising=" << rising
                        << " actual=" << formatted.body << '\n';
                }
                REQUIRE_EQ(formatted.body, expected_body);
                REQUIRE_EQ(formatted.bytecode,
                    (rising ? std::vector<std::uint8_t>{0, 15} : std::vector<std::uint8_t>{15, 0}));
                REQUIRE_EQ(formatted.hasIssue(MgsEnvelopeIssue::InvalidAutomaticVolumeDuration), false);

                // The same stored ramp marker is used by binary imports.
                auto timbre = defaultCompositeTimbre();
                timbre.layers.front() = layer;
                const auto restored = deserializeCompositeSoundPayload(
                    serializeCompositeSoundPayload(timbre), kCompositeSoundPayloadVersion);
                REQUIRE_EQ(restored.has_value(), true);
                REQUIRE_EQ(restored->layers.front().volume_envelope, layer.volume_envelope);
                REQUIRE_EQ(formatMgsCompositeEnvelope(restored->layers.front(), 0).bytecode, formatted.bytecode);

                // A zero-time command at the imported start must not turn
                // a one-count immediate target back into a sampled ramp.
                layer.pitch_envelope.events = {
                    {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 1}};
                const auto with_command = formatMgsCompositeEnvelope(layer, 0);
                REQUIRE_EQ(with_command.valid(), true);
                REQUIRE_EQ(with_command.bytecode, (rising
                    ? std::vector<std::uint8_t>{0, 0x12, 1, 15}
                    : std::vector<std::uint8_t>{15, 0x12, 1, 0}));
                layer.pitch_envelope.events.clear();

                // A newly authored one-count segment has no imported marker.
                layer.volume_envelope.events.back().secondary = 0;
                layer.volume_envelope.events.back().count = 1;
                const auto authored = formatMgsCompositeEnvelope(layer, 0);
                REQUIRE_EQ(authored.valid(), true);
                REQUIRE_EQ(authored.bytecode, formatted.bytecode);
            }
        }
    }
}

void testImportedAutomaticRampKeepsOriginalExecutionTiming() {
    using namespace mgstc::engine;
    struct Case {
        const char* body;
        std::uint32_t pitch_count;
        std::int32_t first_ramp_start_marker;
    };
    constexpr std::array cases{
        Case{"f.8=10.\\1.8", 11, 2},
        Case{"f:5.8=10.\\1.8", 15, 6},
        Case{"8=10.\\1.8", 10, 1},
        Case{"f.8=10.0=10.\\2.8", 21, 2},
    };
    for (const auto& item : cases) {
        const auto source = std::string("1 v15 @e0\n@e0 = { ,,")
            + item.body + " }\n";
        const auto imported = parseMgsComposite(source);
        REQUIRE_EQ(imported.valid(), true);
        const auto& layer = imported.timbre.layers.front();
        const auto first_ramp = std::find_if(
            layer.volume_envelope.events.begin(),
            layer.volume_envelope.events.end(),
            [](const EnvelopeEvent& event) { return event.automatic; });
        REQUIRE_EQ(first_ramp != layer.volume_envelope.events.end(), true);
        REQUIRE_EQ(first_ramp->secondary, item.first_ramp_start_marker);
        REQUIRE_EQ(layer.pitch_envelope.events.front().count,
            item.pitch_count);
        const auto formatted = formatMgsCompositeEnvelope(layer, 0);
        REQUIRE_EQ(formatted.valid(), true);
        REQUIRE_EQ(formatted.body.find("8=10") != std::string::npos, true);
        REQUIRE_EQ(formatted.body.find('\\') != std::string::npos, true);

        SequenceEnvelopeRuntime runtime(formatted.bytecode);
        runtime.resetForKeyOn(15);
        EventBuffer output(32);
        std::vector<std::uint32_t> pitch_ticks;
        for (std::uint32_t tick = 0; tick <= item.pitch_count; ++tick) {
            output.clear();
            REQUIRE_EQ(runtime.processTick(output), SequenceError::None);
            for (std::size_t i = 0; i < output.size(); ++i) {
                if (output.events()[i].kind
                    == MeaningEventKind::FrequencyDelta) {
                    pitch_ticks.push_back(tick);
                }
            }
        }
        REQUIRE_EQ(pitch_ticks,
            (std::vector<std::uint32_t>{item.pitch_count}));

        const auto blob = serializeCompositeSoundPayload(imported.timbre);
        std::string error;
        const auto saved = deserializeCompositeSoundPayload(
            blob, kCompositeSoundPayloadVersion, &error);
        REQUIRE_EQ(saved.has_value(), true);
        REQUIRE_EQ(error.empty(), true);
        REQUIRE_EQ(formatMgsCompositeEnvelope(saved->layers.front(), 0).body,
            formatted.body);
    }

    auto edited = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,f.8=10.\\1.8 }\n");
    REQUIRE_EQ(edited.valid(), true);
    edited.timbre.layers.front().volume_envelope.events.push_back({
        .kind = EnvelopeEventKind::Volume, .value = 10, .count = 5});
    REQUIRE_EQ(formatMgsCompositeEnvelope(
        edited.timbre.layers.front(), 0).valid(), true);

    const auto original_prefix = parseMgsComposite(
        "9 v15 @e0\n@e0 = { ,,f:5.\\-45.f.e.d.\\53.b=6."
        "\\-29.b=3.\\-29.b.\\96.b=2.\\29.b }\n");
    REQUIRE_EQ(original_prefix.valid(), true);
    const auto& original_layer = original_prefix.timbre.layers.front();
    const auto original_formatted = formatMgsCompositeEnvelope(
        original_layer, 0);
    REQUIRE_EQ(original_formatted.valid(), true);
    REQUIRE_EQ(original_formatted.body.find("b=6.\\-29")
        != std::string::npos, true);
    std::vector<std::uint32_t> original_pitch_counts;
    for (const auto& event : original_layer.pitch_envelope.events) {
        original_pitch_counts.push_back(event.count);
    }
    REQUIRE_EQ(original_pitch_counts,
        (std::vector<std::uint32_t>{5, 8, 14, 17, 18, 20}));

    const auto looped = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,f.[.8=3.\\1.8.] }\n");
    REQUIRE_EQ(looped.valid(), true);
    const auto looped_format = formatMgsCompositeEnvelope(
        looped.timbre.layers.front(), 0);
    REQUIRE_EQ(looped_format.valid(), true);
    SequenceEnvelopeRuntime loop_runtime(looped_format.bytecode);
    loop_runtime.resetForKeyOn(15);
    EventBuffer loop_output(32);
    std::vector<std::uint32_t> loop_pitch_ticks;
    for (std::uint32_t tick = 0; tick < 9; ++tick) {
        loop_output.clear();
        REQUIRE_EQ(loop_runtime.processTick(loop_output), SequenceError::None);
        for (std::size_t i = 0; i < loop_output.size(); ++i) {
            if (loop_output.events()[i].kind
                == MeaningEventKind::FrequencyDelta) {
                loop_pitch_ticks.push_back(tick);
            }
        }
    }
    REQUIRE_EQ(loop_pitch_ticks,
        (std::vector<std::uint32_t>{4, 8}));

    // Legacy authored targets retain the established control-point rule.
    auto authored = defaultCompositeTimbre().layers.front();
    authored.volume = 15;
    authored.envelope_timeline = {.length_counts = 20};
    authored.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
        {.kind = EnvelopeEventKind::Volume, .value = 8,
         .count = 10, .automatic = true},
    };
    REQUIRE_EQ(formatMgsCompositeEnvelope(authored, 0).body.find("8=10")
        != std::string::npos, true);
}

void testMgscEnvelope253ByteBoundary() {
    using namespace mgstc::engine;
    auto timbre = defaultCompositeTimbre();
    timbre.layers = {timbre.layers.front()};
    auto& layer = timbre.layers.front();
    const auto setVolumeSteps = [&](std::uint32_t count) {
        layer.envelope_timeline = {.length_counts = count};
        layer.volume_envelope.events.clear();
        for (std::uint32_t tick = 0; tick < count; ++tick) {
            layer.volume_envelope.events.push_back({
                .kind = EnvelopeEventKind::Volume,
                .value = tick % 2 ? 14 : 15,
                .count = tick,
            });
        }
    };
    REQUIRE_EQ(kMgscEnvelopeCompiledByteLimit, 253U);
    for (const auto count : {253U, 254U, 255U, 256U}) {
        setVolumeSteps(count);
        const auto formatted = formatMgsCompositeEnvelope(layer, 0);
        REQUIRE_EQ(formatted.valid(), true);
        REQUIRE_EQ(formatted.compiled_bytes <= 253U, true);
        REQUIRE_EQ(formatted.bytecode.empty(), false);
        REQUIRE_EQ(formatted.output_cutoff_count.has_value(), count > 253U);
        if (count > 253U) {
            REQUIRE_EQ(*formatted.output_cutoff_count, 253U);
        } else {
            REQUIRE_EQ(formatted.compiled_bytes, count);
        }
        REQUIRE_EQ(formatMgsComposite(timbre).valid(), true);
        EngineCore engine;
        REQUIRE_EQ(compileCompositeProgram(engine, timbre, {}), true);
    }
    // A frequency command consumes two bytes; one literal volume consumes one.
    setVolumeSteps(251);
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 9, .count = 0},
    };
    const auto with_pitch = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(with_pitch.compiled_bytes, 253U);
    REQUIRE_EQ(with_pitch.valid(), true);
    setVolumeSteps(252);
    const auto with_extra_volume = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(with_extra_volume.valid(), true);
    REQUIRE_EQ(with_extra_volume.compiled_bytes, 253U);
    REQUIRE_EQ(with_extra_volume.output_cutoff_count.has_value(), true);
}

std::vector<std::vector<mgstc::engine::MeaningEvent>> sampleEnvelopeEvents(
    const std::vector<std::uint8_t>& bytecode, std::size_t ticks);

void testOversizedPitchModulationEnvelopeExportsAndAuditionsPlayablePrefix() {
    using namespace mgstc::engine;
    auto timbre = defaultCompositeTimbre();
    timbre.layers = {timbre.layers[2]};
    auto& layer = timbre.layers.front();
    layer.envelope_number = 0;
    layer.envelope_timeline = {.length_counts = 180};
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
    };
    // A later manual command prevents the proven single-modulation loop.
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 4},
    };
    layer.pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 4,
        .depth = 7,
        .speed = 1,
        .roughness = 9,
    };
    const auto envelope = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(envelope.valid(), true);
    REQUIRE_EQ(envelope.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(envelope.compiled_bytes <= kMgscEnvelopeCompiledByteLimit,
        true);
    REQUIRE_EQ(envelope.bytecode.empty(), false);
    const auto source = formatMgsComposite(timbre);
    REQUIRE_EQ(source.valid(), true);
    REQUIRE_EQ(source.source.empty(), false);
    EngineCore engine;
    REQUIRE_EQ(compileCompositeProgram(engine, timbre, {}), true);
}

void testOverLimitEnvelopeUsesSameOrderedPrefixForExportAndCompile() {
    using namespace mgstc::engine;
    auto timbre = defaultCompositeTimbre();
    timbre.layers = {timbre.layers[2]};
    auto& layer = timbre.layers.front();
    layer.envelope_timeline = {.length_counts = 300};
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.volume = 15;
    for (std::uint32_t count = 0; count < 300; ++count) {
        layer.volume_envelope.events.push_back({
            .kind = EnvelopeEventKind::Volume,
            .value = count % 2U == 0U ? 15 : 14,
            .count = count,
        });
    }
    layer.base_timbre = SavedTimbreReference{
        .library_id = 1,
        .revision = 1,
        .name = "prefix test OPLL",
        .source = TimbreSource::Opll,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 16,
        .opll_registers = {0x21, 0x18, 0xCA, 0xB2, 0x31, 0x42, 0x53, 0x64},
    };
    // These same-count Y writes are indivisible: a byte limit that leaves room
    // for one write must stop before both, preserving the ordered event stream.
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 1, .secondary = 0x22, .count = 0},
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 2, .secondary = 0xC5, .count = 246},
        {.kind = EnvelopeEventKind::RegisterWrite,
         .value = 3, .secondary = 0x48, .count = 246},
    };

    const auto numbers = resolveTimbreNumbers(timbre);
    constexpr std::uint32_t grouped_write_count = 246;
    auto before_y = layer;
    before_y.envelope_timeline.length_counts = grouped_write_count;
    before_y.volume_envelope.events.erase(
        std::remove_if(before_y.volume_envelope.events.begin(),
                       before_y.volume_envelope.events.end(),
                       [](const EnvelopeEvent& event) {
                           return event.count >= grouped_write_count;
                       }),
        before_y.volume_envelope.events.end());
    before_y.timbre_automation.erase(
        before_y.timbre_automation.begin() + 1,
        before_y.timbre_automation.end());
    const auto before_y_output = formatMgsCompositeEnvelope(
        before_y, 0, std::numeric_limits<std::size_t>::max(), &numbers);
    REQUIRE_EQ(before_y_output.valid(), true);
    const auto prefix = formatMgsCompositeEnvelope(
        layer, 0, kMgscEnvelopeCompiledByteLimit, &numbers);
    const auto complete = formatMgsCompositeEnvelope(
        layer, 0, std::numeric_limits<std::size_t>::max(), &numbers);
    REQUIRE_EQ(prefix.valid(), true);
    REQUIRE_EQ(prefix.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(*prefix.output_cutoff_count, grouped_write_count);
    REQUIRE_EQ(prefix.compiled_bytes, 251U);
    REQUIRE_EQ(before_y_output.compiled_bytes < kMgscEnvelopeCompiledByteLimit,
        true);
    REQUIRE_EQ(complete.valid(), true);
    REQUIRE_EQ(complete.body.find("y2,") != std::string::npos, true);
    REQUIRE_EQ(complete.body.find("y3,") != std::string::npos, true);
    REQUIRE_EQ(
        sampleEnvelopeEvents(prefix.bytecode, *prefix.output_cutoff_count),
        sampleEnvelopeEvents(complete.bytecode, *prefix.output_cutoff_count));

    const auto programs = compileCompositeEnvelopes(layer, numbers);
    REQUIRE_EQ(programs.volume, prefix.bytecode);
    const auto secondary = compileCompositeEnvelopes(
        layer, numbers, nullptr, false, false, false);
    auto primary_events = sampleEnvelopeEvents(prefix.bytecode, 300);
    for (auto& tick : primary_events) {
        std::erase_if(tick, [](const MeaningEvent& event) {
            return (event.kind == MeaningEventKind::RegisterWrite
                && event.arg0 >= 0 && event.arg0 <= 7)
                || (event.kind == MeaningEventKind::Patch && event.tick == 0);
        });
    }
    REQUIRE_EQ(sampleEnvelopeEvents(secondary.volume, 300), primary_events);
    EngineCore engine;
    REQUIRE_EQ(compileCompositeProgram(engine, timbre, {}), true);

    // Invalid authoring data anywhere remains a hard error, even when it lies
    // beyond the first output cutoff.
    auto invalid = layer;
    invalid.pitch_envelope.events.push_back({
        .kind = EnvelopeEventKind::Pitch,
        .value = 128,
        .count = 299,
    });
    const auto rejected = formatMgsCompositeEnvelope(invalid, 0, 253, &numbers);
    REQUIRE_EQ(rejected.valid(), false);
    REQUIRE_EQ(rejected.hasIssue(MgsEnvelopeIssue::InvalidPitch), true);

    auto invalid_volume_timbre = defaultCompositeTimbre();
    auto& invalid_volume_layer = invalid_volume_timbre.layers.front();
    invalid_volume_layer.envelope_timeline = {.length_counts = 300};
    invalid_volume_layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 16, .count = 299},
    };
    invalid_volume_layer.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 1,
        .depth = 1,
        .speed = 2,
        .roughness = 1,
    };
    const auto invalid_volume = formatMgsCompositeEnvelope(
        invalid_volume_layer, 0);
    REQUIRE_EQ(invalid_volume.valid(), false);
    REQUIRE_EQ(invalid_volume.hasIssue(MgsEnvelopeIssue::InvalidVolume), true);
    EngineCore invalid_volume_engine;
    REQUIRE_EQ(compileCompositeProgram(
        invalid_volume_engine, invalid_volume_timbre, {}), false);

    auto invalid_ramp_timbre = defaultCompositeTimbre();
    auto& invalid_ramp_layer = invalid_ramp_timbre.layers.front();
    invalid_ramp_layer.envelope_timeline = {.length_counts = 300};
    invalid_ramp_layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 8,
         .count = 240, .automatic = true},
    };
    invalid_ramp_layer.volume_modulation = invalid_volume_layer.volume_modulation;
    const auto invalid_ramp = formatMgsCompositeEnvelope(invalid_ramp_layer, 0);
    REQUIRE_EQ(invalid_ramp.valid(), false);
    REQUIRE_EQ(invalid_ramp.hasIssue(
        MgsEnvelopeIssue::InvalidAutomaticVolumeDuration), true);
    EngineCore invalid_ramp_engine;
    REQUIRE_EQ(compileCompositeProgram(invalid_ramp_engine, invalid_ramp_timbre, {}),
        false);
}

void testOverLimitPrefixKeepsAutomaticVolumeRampWhole() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.envelope_timeline = {.length_counts = 300};
    layer.volume_envelope.events.clear();
    for (std::uint32_t count = 0; count <= 230; ++count) {
        layer.volume_envelope.events.push_back({
            .kind = EnvelopeEventKind::Volume,
            .value = count % 2U == 0U ? 15 : 14,
            .count = count,
        });
    }
    layer.volume_envelope.events.push_back({
        .kind = EnvelopeEventKind::Volume,
        .value = 9,
        .count = 240,
        .automatic = true,
    });
    for (std::uint32_t count = 241; count < 300; ++count) {
        layer.volume_envelope.events.push_back({
            .kind = EnvelopeEventKind::Volume,
            .value = count % 2U == 0U ? 10 : 9,
            .count = count,
        });
    }
    const auto partial = formatMgsCompositeEnvelope(layer, 0);
    const auto complete = formatMgsCompositeEnvelope(
        layer, 0, std::numeric_limits<std::size_t>::max());
    REQUIRE_EQ(partial.valid(), true);
    REQUIRE_EQ(partial.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(*partial.output_cutoff_count > 240U, true);
    REQUIRE_EQ(partial.compiled_bytes <= kMgscEnvelopeCompiledByteLimit, true);
    REQUIRE_EQ(complete.valid(), true);
    REQUIRE_EQ(partial.body.find("9=10") != std::string::npos, true);
    REQUIRE_EQ(
        sampleEnvelopeEvents(partial.bytecode, *partial.output_cutoff_count),
        sampleEnvelopeEvents(complete.bytecode, *partial.output_cutoff_count));
}

void testOverLimitAuthoredLoopIsExportedAsSafeFinitePrefix() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[0];
    layer.envelope_timeline = {
        .length_counts = 300,
        .loop_start_count = 250,
        .loop_end_count = 280,
    };
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    for (std::uint32_t count = 0; count < 300; ++count) {
        layer.volume_envelope.events.push_back({
            .kind = EnvelopeEventKind::Volume,
            .value = count % 2U == 0U ? 15 : 14,
            .count = count,
        });
    }
    const auto partial = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(partial.valid(), true);
    REQUIRE_EQ(partial.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(partial.compiled_bytes <= kMgscEnvelopeCompiledByteLimit, true);
    REQUIRE_EQ(partial.body.find('[') == std::string::npos, true);
    REQUIRE_EQ(partial.body.find(']') == std::string::npos, true);

    // An unusably small budget cannot emit the count-zero command group and
    // remains an error, as does a malformed authored loop.
    const auto impossible = formatMgsCompositeEnvelope(layer, 0, 0);
    REQUIRE_EQ(impossible.valid(), false);
    REQUIRE_EQ(impossible.hasIssue(MgsEnvelopeIssue::DefinitionLengthExceeded),
        true);
    layer.envelope_timeline.loop_end_count.reset();
    const auto malformed = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(malformed.valid(), false);
    REQUIRE_EQ(malformed.hasIssue(MgsEnvelopeIssue::IncompleteLoop), true);
}

void testDefaultWaitDoesNotBlockAutomaticOscillateLoopOptimization() {
    using namespace mgstc::engine;
    enum class Target { Pitch, Volume, OpllTl, OpllFb };
    for (const auto target : {Target::Pitch, Target::Volume,
                              Target::OpllTl, Target::OpllFb}) {
        const bool opll = target == Target::OpllTl
            || target == Target::OpllFb;
        auto layer = defaultCompositeTimbre().layers[opll ? 2U : 1U];
        layer.envelope_timeline = {.length_counts = 120};
        // Keep the factory's Volume + Wait(60) data intact. New layers use
        // this legacy default, and the ignored Wait must not act as a barrier.
        REQUIRE_EQ(layer.volume_envelope.events.size(), 2U);
        REQUIRE_EQ(layer.volume_envelope.events[1].kind,
            EnvelopeEventKind::Wait);
        REQUIRE_EQ(layer.volume_envelope.events[1].count, 60U);
        layer.pitch_envelope.events.clear();
        layer.timbre_automation.clear();
        if (opll) {
            layer.base_timbre = SavedTimbreReference{
                .library_id = 1,
                .revision = 1,
                .name = "default Wait OPLL",
                .source = TimbreSource::Opll,
                .number_mode = TimbreNumberMode::Manual,
                .manual_number = 16,
                .opll_registers = {0x21, 0x18, 0xCA, 0xB2, 0x31, 0x42, 0x53, 0x64},
            };
        }
        const ModulationParameters modulation{
            .enabled = true,
            .mode = ModulationMode::Oscillate,
            .delay = 1,
            .depth = 0,
            .speed = 2,
            .roughness = 4,
        };
        switch (target) {
        case Target::Pitch: layer.pitch_modulation = modulation; break;
        case Target::Volume: layer.volume_modulation = modulation; break;
        case Target::OpllTl: layer.opll_tl_modulation = modulation; break;
        case Target::OpllFb: layer.opll_fb_modulation = modulation; break;
        }
        const auto expanded = expandCompositeLayerModulations(layer);
        REQUIRE_EQ(expanded.envelope_timeline.loop_start_count.has_value(), true);
        REQUIRE_EQ(expanded.envelope_timeline.loop_end_count.has_value(), true);
        const auto optimized = formatMgsCompositeEnvelope(layer, 0);
        REQUIRE_EQ(optimized.valid(), true);
        REQUIRE_EQ(optimized.body.find('[') != std::string::npos, true);

        auto finite = expandCompositeLayerModulations(layer, nullptr, false);
        finite.pitch_modulation.enabled = false;
        finite.volume_modulation.enabled = false;
        const auto register_events = expandOpllLayerRegisterAutos(finite);
        finite.timbre_automation.insert(finite.timbre_automation.end(),
            register_events.begin(), register_events.end());
        finite.opll_tl_modulation.enabled = false;
        finite.opll_fb_modulation.enabled = false;
        const auto finite_output = formatMgsCompositeEnvelope(
            finite, 0, std::numeric_limits<std::size_t>::max());
        REQUIRE_EQ(finite_output.valid(), true);
        REQUIRE_EQ(optimized.compiled_bytes < finite_output.compiled_bytes, true);
        REQUIRE_EQ(sampleEnvelopeEvents(optimized.bytecode, 100),
            sampleEnvelopeEvents(finite_output.bytecode, 100));
    }
}

void testPreciseAutomaticKeepsUnsplitRampVolumes() {
    using namespace mgstc::engine;

    const auto unsplit = sampleAutomaticRampVolumes(15, 0, 10, true);
    REQUIRE_EQ(unsplit.size(), 10U);
    std::vector<std::uint8_t> letters;
    letters.reserve(unsplit.size() + 2);
    for (std::size_t i = 0; i < unsplit.size(); ++i) {
        if (i == 5) {
            letters.push_back(0x12);
            letters.push_back(20);
        }
        letters.push_back(static_cast<std::uint8_t>(unsplit[i] & 0x0F));
    }
    const auto with_command =
        sampleSequenceEnvelopeVolumes(letters, unsplit.size());
    REQUIRE_EQ(with_command, unsplit);

    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 16};
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 10,
         .automatic = true,
         .precise = true},
    };
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 5},
    };
    const auto conventional = formatMgsCompositeEnvelope(
        [&layer]() {
            auto copy = layer;
            copy.volume_envelope.events.back().precise = false;
            return copy;
        }(),
        0);
    REQUIRE_EQ(conventional.valid(), true);
    REQUIRE_EQ(conventional.body, std::string(",,f.8=5.\\20.0=5.0"));

    const auto precise = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(precise.valid(), true);
    REQUIRE_EQ(precise.body.find('=') == std::string::npos, true);
    REQUIRE_EQ(precise.body.find("\\20") != std::string::npos, true);
    REQUIRE_EQ(precise.body == conventional.body, false);
    REQUIRE_EQ(layer.volume_envelope.events.size(), 2U);
    REQUIRE_EQ(layer.volume_envelope.events.back().precise, true);
}

void testCompositeAutomaticVolumeRejectsMgscCount240() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 250};
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume,
         .value = 0,
         .count = 240,
         .automatic = true},
    };
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), false);
    REQUIRE_EQ(
        formatted.hasIssue(MgsEnvelopeIssue::InvalidAutomaticVolumeDuration),
        true);

    const auto parsed = parseMgsComposite(
        "1 v15 @e0\n@e0 = { ,,f.0=240 }\n");
    REQUIRE_EQ(parsed.valid(), false);
}

void testCompositeSequenceEnvelopeHeaderModeNoise() {
    using namespace mgstc::engine;

    auto layer = defaultCompositeTimbre().layers.front();
    REQUIRE_EQ(layer.source, TimbreSource::Psg);
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 4};
    layer.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 15, 0, 0},
    };

    auto omitted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(omitted.valid(), true);
    REQUIRE_EQ(omitted.body.substr(0, 2), std::string(",,"));

    layer.volume_envelope.rate.tone_mode = 2;
    layer.volume_envelope.rate.noise = 9;
    auto explicit_header = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(explicit_header.valid(), true);
    REQUIRE_EQ(explicit_header.body.substr(0, 4), std::string("2,9,"));
    REQUIRE_EQ(
        explicit_header.definition.find("@e0 = { 2,9,") == 0, true);

    CompositeLayer parsed;
    parsed.source = TimbreSource::Psg;
    std::vector<std::string> issues;
    REQUIRE_EQ(parseMgsSequenceBody("2,9,f", parsed, issues), true);
    REQUIRE_EQ(parsed.volume_envelope.rate.tone_mode, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(parsed.volume_envelope.rate.noise, static_cast<std::uint8_t>(9));
    REQUIRE_EQ(parsed.volume_envelope.events.empty(), false);
    REQUIRE_EQ(parsed.volume_envelope.events.front().value, 15);
    parsed.timbre_automation = {
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 0, .count = 0,
         .command_order = 1},
        {.kind = EnvelopeEventKind::Noise, .value = 31, .count = 0,
         .command_order = 2},
    };
    const auto live_mode_noise = formatMgsCompositeEnvelope(parsed, 0);
    REQUIRE_EQ(live_mode_noise.valid(), true);
    REQUIRE_EQ(live_mode_noise.body.find("/0.n31") != std::string::npos, true);
    CompositeLayer parsed_live;
    parsed_live.source = TimbreSource::Psg;
    issues.clear();
    REQUIRE_EQ(parseMgsSequenceBody("1,2,f./3.n31", parsed_live, issues), true);
    REQUIRE_EQ(issues.empty(), true);
    REQUIRE_EQ(parsed_live.timbre_automation.size(), std::size_t{2});
    REQUIRE_EQ(parsed_live.timbre_automation[0].kind, EnvelopeEventKind::ToneNoiseMode);
    REQUIRE_EQ(parsed_live.timbre_automation[0].value, 3);
    REQUIRE_EQ(parsed_live.timbre_automation[0].count, 1);
    REQUIRE_EQ(parsed_live.timbre_automation[1].kind, EnvelopeEventKind::Noise);
    REQUIRE_EQ(parsed_live.timbre_automation[1].value, 31);
    REQUIRE_EQ(parsed_live.timbre_automation[1].count, 1);

    CompositeLayer volume_zero;
    volume_zero.source = TimbreSource::Psg;
    issues.clear();
    REQUIRE_EQ(parseMgsSequenceBody("0.f", volume_zero, issues), true);
    REQUIRE_EQ(rateEnvelopeIsUnset(volume_zero.volume_envelope.rate), true);
    REQUIRE_EQ(volume_zero.volume_envelope.events.size() >= 2, true);
}

void testPsgModeNoiseBothSidesOfSameLoopCount() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.source = TimbreSource::Psg;
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 12, .loop_start_count = 8, .loop_end_count = 10};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 1, .count = 8,
         .after_loop_start = false, .command_order = 1},
        {.kind = EnvelopeEventKind::Noise, .value = 5, .count = 8,
         .after_loop_start = false, .command_order = 2},
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 2, .count = 8,
         .after_loop_start = true, .command_order = 3},
        {.kind = EnvelopeEventKind::Noise, .value = 20, .count = 8,
         .after_loop_start = true, .command_order = 4},
    };
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::ToneNoiseMode, 8, false), 1);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::Noise, 8, false), 5);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::ToneNoiseMode, 8, true), 2);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::Noise, 8, true), 20);
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    const auto bracket = formatted.body.find('[');
    REQUIRE_EQ(bracket != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("/1.n5") < bracket, true);
    REQUIRE_EQ(formatted.body.find("/2.n20") > bracket, true);
    const auto compiled = compileCompositeEnvelopes(layer, {}).volume;
    REQUIRE_EQ(compiled, formatted.bytecode);
    CompositeLayer parsed;
    parsed.source = TimbreSource::Psg;
    std::vector<std::string> issues;
    REQUIRE_EQ(parseMgsSequenceBody(formatted.body, parsed, issues), true);
    REQUIRE_EQ(issues.empty(), true);
    REQUIRE_EQ(parsed.timbre_automation.size(), std::size_t{4});
    for (std::size_t index = 0; index < parsed.timbre_automation.size(); ++index) {
        const auto& event = parsed.timbre_automation[index];
        REQUIRE_EQ(event.count, 8U);
        REQUIRE_EQ(event.after_loop_start, index >= 2);
        REQUIRE_EQ(event.kind, layer.timbre_automation[index].kind);
        REQUIRE_EQ(event.value, layer.timbre_automation[index].value);
    }
    REQUIRE_EQ(compileCompositeEnvelopes(parsed, {}).volume, compiled);
    SequenceEnvelopeRuntime runtime(compiled);
    runtime.resetForKeyOn();
    EventBuffer buffer(32);
    std::vector<MeaningEvent> commands;
    for (int count = 0; count <= 12; ++count) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
        for (const auto& event : buffer.events())
            if (event.kind == MeaningEventKind::ToneNoiseMode || event.kind == MeaningEventKind::Noise)
                commands.push_back(event);
    }
    const std::vector<MeaningEvent> expected{
        {8, MeaningEventKind::ToneNoiseMode, 1, 0},
        {8, MeaningEventKind::Noise, 5, 0},
        {8, MeaningEventKind::ToneNoiseMode, 2, 0},
        {8, MeaningEventKind::Noise, 20, 0},
        {10, MeaningEventKind::ToneNoiseMode, 2, 0},
        {10, MeaningEventKind::Noise, 20, 0},
        {12, MeaningEventKind::ToneNoiseMode, 2, 0},
        {12, MeaningEventKind::Noise, 20, 0},
    };
    REQUIRE_EQ(commands, expected);
}

void testCompositeSoloPitchAndChannelValidation() {
    auto timbre = mgstc::engine::defaultCompositeTimbre();
    timbre.layers[1].solo = true;
    REQUIRE_EQ(
        mgstc::engine::layerIsAudible(timbre, 0), false);
    REQUIRE_EQ(
        mgstc::engine::layerIsAudible(timbre, 1), true);

    timbre.layers[1].relative_semitones = 12;
    REQUIRE_EQ(
        mgstc::engine::layerMidiNote(timbre.layers[1], 60),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(72)});
    timbre.layers[1].relative_semitones = 80;
    REQUIRE_EQ(
        mgstc::engine::layerMidiNote(timbre.layers[1], 60)
            .has_value(),
        false);

    auto duplicate = timbre.layers[0];
    duplicate.name = "Duplicate PSG";
    timbre.layers.push_back(duplicate);
    const auto validation =
        mgstc::engine::validateCompositeTimbre(timbre);
    REQUIRE_EQ(validation.valid(), false);
    REQUIRE_EQ(validation.warnings.empty(), false);

    auto out_of_range = mgstc::engine::defaultCompositeTimbre();
    out_of_range.layers[0].channel = 3;
    out_of_range.layers[1].channel = 5;
    out_of_range.layers[2].channel = 9;
    REQUIRE_EQ(
        mgstc::engine::validateCompositeTimbre(out_of_range).valid(),
        false);
}

void testCompositeSavedTimbreRevisionAndNumberAssignment() {
    using namespace mgstc::engine;

    TimbreLibrary library;
    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "SCC Lead";
    scc.scc_waveform[0] = 0x7F;
    const auto scc_id = library.add(scc, 10);
    TimbreLibraryEntry opll;
    opll.category = TimbreCategory::Opll;
    opll.name = "OPLL Lead";
    opll.opll_registers[0] = 0x31;
    const auto opll_id = library.add(opll, 11);

    auto composite = defaultCompositeTimbre();
    composite.favorite = true;
    composite.layers[1].base_timbre =
        makeSavedTimbreReference(*library.find(scc_id));
    composite.layers[1].base_timbre->number_mode =
        TimbreNumberMode::Manual;
    composite.layers[1].base_timbre->manual_number =
        static_cast<std::uint8_t>(25);
    composite.layers[2].base_timbre =
        makeSavedTimbreReference(*library.find(opll_id));

    auto duplicate_scc = composite.layers[1];
    duplicate_scc.name = "SCC Echo";
    duplicate_scc.channel = 1;
    composite.layers.push_back(duplicate_scc);

    const auto numbers = resolveTimbreNumbers(composite);
    REQUIRE_EQ(numbers.valid(), true);
    REQUIRE_EQ(numbers.assignments.size(), static_cast<std::size_t>(3));
    REQUIRE_EQ(numbers.assignments[0].number, static_cast<std::uint8_t>(25));
    REQUIRE_EQ(numbers.assignments[1].number, static_cast<std::uint8_t>(15));
    REQUIRE_EQ(numbers.assignments[2].number, static_cast<std::uint8_t>(25));
    REQUIRE_EQ(numbers.assignments[0].manually_assigned, true);
    REQUIRE_EQ(numbers.assignments[1].manually_assigned, false);

    auto second_scc = duplicate_scc;
    TimbreLibraryEntry other_scc = scc;
    other_scc.name = "Other SCC";
    const auto other_id = library.add(other_scc, 12);
    second_scc.base_timbre =
        makeSavedTimbreReference(*library.find(other_id));
    second_scc.base_timbre->number_mode =
        TimbreNumberMode::Manual;
    second_scc.base_timbre->manual_number =
        static_cast<std::uint8_t>(25);
    composite.layers.push_back(second_scc);
    REQUIRE_EQ(resolveTimbreNumbers(composite).valid(), false);
}

void testOriginalTimbreSessionAllocationStarts() {
    using namespace mgstc::engine;
    CompositeTimbre sound;
    const auto add = [&](TimbreSource source, std::uint64_t id) {
        CompositeLayer layer;
        layer.source = source;
        SavedTimbreReference reference;
        reference.source = source;
        reference.library_id = id;
        if (source == TimbreSource::Scc) reference.scc_waveform[0] = static_cast<std::uint8_t>(id);
        layer.base_timbre = reference;
        sound.layers.push_back(layer);
    };
    add(TimbreSource::Scc, 101);
    add(TimbreSource::Opll, 102);
    add(TimbreSource::Scc, 103);
    sound.original_timbre_allocation_starts = OriginalTimbreAllocationStarts{20, 24};
    auto numbers = resolveTimbreNumbers(sound);
    REQUIRE_EQ(numbers.valid(), true);
    REQUIRE_EQ(numbers.assignments[0].number, 20);
    REQUIRE_EQ(numbers.assignments[1].number, 24);
    REQUIRE_EQ(numbers.assignments[2].number, 21);

    const auto restricted = resolveTimbreNumbers(sound, 16, 31);
    REQUIRE_EQ(restricted.valid(), true);
    REQUIRE_EQ(restricted.assignments[0].number, 16);
    REQUIRE_EQ(restricted.assignments[1].number, 16);
    sound.layers[0].base_timbre->number_mode = TimbreNumberMode::Manual;
    sound.layers[0].base_timbre->manual_number = 0;
    sound.layers[1].base_timbre->number_mode = TimbreNumberMode::Manual;
    sound.layers[1].base_timbre->manual_number = 15;
    auto rom = CompositeLayer{};
    rom.source = TimbreSource::Opll;
    rom.base_opll_rom = 4;
    sound.layers.push_back(rom);
    numbers = resolveTimbreNumbers(sound);
    REQUIRE_EQ(numbers.valid(), true);
    REQUIRE_EQ(numbers.assignments.size(), std::size_t{3});
    REQUIRE_EQ(numbers.assignments[0].number, 0);
    REQUIRE_EQ(numbers.assignments[1].number, 15);
    REQUIRE_EQ(numbers.assignments[2].number, 20);
    REQUIRE_EQ(sound.layers.back().base_opll_rom, std::optional<std::uint8_t>{4});
    REQUIRE_EQ(resolveTimbreNumbers(sound, 16, 31).valid(), false);

    auto automatic = sound;
    automatic.layers.resize(3);
    for (auto& layer : automatic.layers) {
        layer.base_timbre->number_mode = TimbreNumberMode::Automatic;
        layer.base_timbre->manual_number.reset();
    }
    automatic.original_timbre_allocation_starts = OriginalTimbreAllocationStarts{31, 31};
    const auto shortage = resolveTimbreNumbers(automatic);
    REQUIRE_EQ(shortage.valid(), false);
    REQUIRE_EQ(shortage.automatic_allocations.size(), std::size_t{2});
    REQUIRE_EQ(shortage.automatic_allocations[0].source, TimbreSource::Scc);
    REQUIRE_EQ(shortage.automatic_allocations[0].required, std::size_t{2});
    REQUIRE_EQ(shortage.automatic_allocations[0].available, std::size_t{1});
    auto identical = automatic;
    identical.layers[2].base_timbre->scc_waveform = identical.layers[0].base_timbre->scc_waveform;
    const auto identical_numbers = resolveTimbreNumbers(identical);
    REQUIRE_EQ(identical_numbers.valid(), true);
    REQUIRE_EQ(identical_numbers.assignments[0].number, 31);
    REQUIRE_EQ(identical_numbers.assignments[2].number, 31);
    REQUIRE_EQ(identical_numbers.automatic_allocations[0].required, std::size_t{1});
    auto shared = automatic;
    shared.layers[2].base_timbre = shared.layers[0].base_timbre;
    const auto shared_numbers = resolveTimbreNumbers(shared);
    REQUIRE_EQ(shared_numbers.valid(), true);
    REQUIRE_EQ(shared_numbers.automatic_allocations[0].required, std::size_t{1});
    shared.layers[2].base_timbre->library_id = 201;
    shared.layers[2].base_timbre->number_mode = TimbreNumberMode::Manual;
    shared.layers[2].base_timbre->manual_number = 31;
    ++shared.layers[2].base_timbre->scc_waveform[0];
    const auto reserved = resolveTimbreNumbers(shared);
    REQUIRE_EQ(reserved.valid(), false);
    REQUIRE_EQ(reserved.automatic_allocations[0].required, std::size_t{1});
    REQUIRE_EQ(reserved.automatic_allocations[0].available, std::size_t{0});
    automatic.original_timbre_allocation_starts = OriginalTimbreAllocationStarts{32, 16};
    REQUIRE_EQ(resolveTimbreNumbers(automatic).valid(), false);
    automatic.original_timbre_allocation_starts = OriginalTimbreAllocationStarts{0, 15};
    REQUIRE_EQ(resolveTimbreNumbers(automatic).valid(), false);
    automatic.original_timbre_allocation_starts.reset();
    REQUIRE_EQ(resolveTimbreNumbers(automatic).assignments[0].number, 15);

    // Event-only originals use the same source-specific start as layer bases.
    sound.layers[0].timbre_automation.push_back({
        .kind = EnvelopeEventKind::Timbre,
        .target_library_id = 104,
    });
    SavedTimbreReference extra;
    extra.source = TimbreSource::Scc;
    extra.library_id = 104;
    sound.embedded_timbres.push_back(extra);
    numbers = resolveTimbreNumbers(sound);
    REQUIRE_EQ(numbers.valid(), true);
    REQUIRE_EQ(assignedNumberForLibraryId(numbers, 104),
        std::optional<std::uint8_t>{21});
}

void testReconcileLayerTimbreIdentitySharesAndSplits() {
    using namespace mgstc::engine;

    auto composite = defaultCompositeTimbre();
    SavedTimbreReference lead;
    lead.library_id = kCompositeOwnedTimbreIdBase;
    lead.name = "Lead";
    lead.source = TimbreSource::Scc;
    lead.number_mode = TimbreNumberMode::Manual;
    lead.manual_number = 16;
    lead.scc_waveform[0] = 0x11;
    composite.layers[1].base_timbre = lead;

    auto echo = composite.layers[1];
    echo.name = "Echo";
    echo.channel = 1;
    echo.base_timbre->library_id = kCompositeOwnedTimbreIdBase + 1;
    echo.base_timbre->name = "Echo wave";
    echo.base_timbre->scc_waveform[0] = 0x22;
    echo.base_timbre->manual_number = 17;
    composite.layers.push_back(echo);

    composite.layers.back().base_timbre->manual_number = 16;
    REQUIRE_EQ(reconcileLayerTimbreIdentity(composite, 3), true);
    REQUIRE_EQ(
        composite.layers[3].base_timbre->library_id,
        composite.layers[1].base_timbre->library_id);
    REQUIRE_EQ(composite.layers[3].base_timbre->scc_waveform[0], 0x11);
    REQUIRE_EQ(resolveTimbreNumbers(composite).valid(), true);

    composite.layers[3].base_timbre->manual_number = 18;
    REQUIRE_EQ(reconcileLayerTimbreIdentity(composite, 3), true);
    REQUIRE_EQ(
        composite.layers[3].base_timbre->library_id
            == composite.layers[1].base_timbre->library_id,
        false);
    REQUIRE_EQ(composite.layers[3].base_timbre->scc_waveform[0], 0x11);
    REQUIRE_EQ(composite.layers[1].base_timbre->scc_waveform[0], 0x11);
    REQUIRE_EQ(resolveTimbreNumbers(composite).valid(), true);

    SavedTimbreReference opll;
    opll.library_id = kCompositeOwnedTimbreIdBase + 9;
    opll.name = "FM";
    opll.source = TimbreSource::Opll;
    opll.number_mode = TimbreNumberMode::Manual;
    opll.manual_number = 16;
    opll.opll_registers[0] = 0x31;
    composite.layers[2].base_timbre = opll;
    composite.layers[2].base_opll_rom.reset();
    REQUIRE_EQ(reconcileLayerTimbreIdentity(composite, 2), false);
    REQUIRE_EQ(
        composite.layers[2].base_timbre->library_id,
        kCompositeOwnedTimbreIdBase + 9);
}

void testCompositeTimbreDependencyUpdatePreservesAssignment() {
    using namespace mgstc::engine;

    TimbreLibrary library;
    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "Bass";
    scc.scc_waveform[0] = 1;
    const auto id = library.add(scc, 10);
    auto composite = defaultCompositeTimbre();
    composite.name = "Layered Bass";
    composite.layers[1].base_timbre =
        makeSavedTimbreReference(*library.find(id));
    composite.layers[1].base_timbre->number_mode =
        TimbreNumberMode::Manual;
    composite.layers[1].base_timbre->manual_number =
        static_cast<std::uint8_t>(19);
    std::vector<CompositeTimbre> composites{composite};

    const auto uses = findTimbreUses(composites, id);
    REQUIRE_EQ(uses.size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(uses[0].composite_name, std::string("Layered Bass"));
    REQUIRE_EQ(uses[0].layer_name, std::string("SCC Layer"));

    auto updated = *library.find(id);
    updated.scc_waveform[0] = 0x7F;
    REQUIRE_EQ(library.update(id, updated, 20), true);
    REQUIRE_EQ(
        updateTimbreReferences(composites, *library.find(id)),
        static_cast<std::size_t>(1));
    const auto& reference =
        *composites[0].layers[1].base_timbre;
    REQUIRE_EQ(reference.revision, static_cast<std::uint32_t>(2));
    REQUIRE_EQ(reference.scc_waveform[0], static_cast<std::uint8_t>(0x7F));
    REQUIRE_EQ(reference.number_mode, TimbreNumberMode::Manual);
    REQUIRE_EQ(
        reference.manual_number,
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(19)});
}

void testSoftwareLfoTriangleDelayAndRoughness() {
    using namespace mgstc::engine;
    SoftwareLfoSettings settings;
    settings.enabled = true;
    settings.delay = 0;
    settings.depth = 10;
    settings.speed = 0;
    settings.roughness = 3;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(0, 0), 1U);
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 0), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 1), static_cast<std::int32_t>(3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 2), static_cast<std::int32_t>(6));
    settings.roughness = -3;
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 0), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 1), static_cast<std::int32_t>(-3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 2), static_cast<std::int32_t>(-6));
    settings.roughness = 3;
    settings.delay = 2;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(2, 0), 3U);
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 0), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 2), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 3), static_cast<std::int32_t>(3));
    settings.delay = 0;
    settings.speed = 2;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(0, 2), 3U);
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 2), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 3), static_cast<std::int32_t>(3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 5), static_cast<std::int32_t>(3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 6), static_cast<std::int32_t>(6));
    settings.delay = 2;
    settings.speed = 2;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(2, 2), 5U);
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 4), static_cast<std::int32_t>(0));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 5), static_cast<std::int32_t>(3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 7), static_cast<std::int32_t>(3));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 8), static_cast<std::int32_t>(6));
    settings.speed = 0;
    settings.delay = 254;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(254, 0), 255U);
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 254),
        static_cast<std::int32_t>(0));
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 255),
        static_cast<std::int32_t>(3));
    settings.delay = 255;
    settings.speed = 255;
    REQUIRE_EQ(softwareLfoFirstUpdateTick(255, 255), 255U);
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 254),
        static_cast<std::int32_t>(0));
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 255),
        static_cast<std::int32_t>(3));
    settings.delay = 0;
    settings.speed = 0;
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 5), static_cast<std::int32_t>(15));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 6), static_cast<std::int32_t>(12));
    settings.delay = 0;
    settings.speed = 0;
    settings.extra_roughness = 5;
    mgstc::engine::PsgSccModulationBase c4{};
    REQUIRE_EQ(psgSccModulationBase(60, 0, c4), true);
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 1, true, c4),
        static_cast<std::int32_t>(-1));
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 1, false), static_cast<std::int32_t>(3));
    std::int32_t min_offset = 0;
    std::int32_t max_offset = 0;
    settings.extra_roughness = 0;
    settings.depth = 8;
    settings.roughness = 2;
    for (std::uint32_t tick = 0; tick < 80; ++tick) {
        const auto offset = softwareLfoOffsetAtTick(settings, tick);
        min_offset = std::min(min_offset, offset);
        max_offset = std::max(max_offset, offset);
    }
    REQUIRE_EQ(min_offset < 0, true);
    REQUIRE_EQ(max_offset > 0, true);
    settings.depth = 0;
    settings.roughness = 3;
    REQUIRE_EQ(
        softwareLfoOffsetAtTick(settings, 1),
        static_cast<std::int32_t>(-3));
    settings.enabled = false;
    REQUIRE_EQ(softwareLfoOffsetAtTick(settings, 1), static_cast<std::int32_t>(0));
}

void testSoftwareLfoTrackSetupAndLibraryRoundTrip() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[0];
    layer.software_lfo.enabled = true;
    layer.software_lfo.delay = 2;
    layer.software_lfo.depth = 40;
    layer.software_lfo.speed = 8;
    layer.software_lfo.roughness = -3;
    layer.software_lfo.extra_roughness = -1000;
    const auto line = formatMgsCompositeTrackSetup(layer);
    REQUIRE_EQ(line.find(" h2,40,8,-3") != std::string::npos, true);
    REQUIRE_EQ(line.find(" @p-1000") != std::string::npos, true);

    auto opll = defaultCompositeTimbre().layers[2];
    opll.software_lfo.enabled = true;
    opll.software_lfo.depth = 20;
    opll.software_lfo.extra_roughness = 99;
    const auto opll_line = formatMgsCompositeTrackSetup(opll);
    REQUIRE_EQ(opll_line.find(" h0,20,0,0") != std::string::npos, true);
    REQUIRE_EQ(opll_line.find("@p") == std::string::npos, true);

    auto composite = defaultCompositeTimbre();
    composite.layers[1].software_lfo = layer.software_lfo;
    CompositeTimbreLibrary library;
    const auto id = library.add(composite, 1);
    std::string error;
    auto loaded = CompositeTimbreLibrary::deserialize(library.serialize(), &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    REQUIRE_EQ(
        loaded->find(id)->timbre.layers[1].software_lfo,
        layer.software_lfo);
}

void testSoftwareLfoStatefulUpdatesAndReset() {
    using namespace mgstc::engine;
    // Checked against original-driver 744D/748C: mode 0 reverses before
    // the update; -32768 keeps its sign under 16-bit negation.
    for (const bool wide : {false, true}) {
        for (const auto extra : {-32768, -5, 0, 5, 32767}) {
            for (const auto delay : {0, 2, 254, 255}) {
                SoftwareLfoSettings settings{
                    .enabled = true, .delay = static_cast<std::uint8_t>(delay),
                    .depth = 10, .speed = 2, .roughness = 3,
                    .extra_roughness = extra};
                const PsgSccModulationBase base{3424, 3};
                SoftwareLfoRuntime runtime;
                runtime.setSettings(settings, wide);
                runtime.bindPitchBase(base, 7);
                runtime.resetForKeyOn();
                for (std::uint32_t tick = 0; tick < 800; ++tick) {
                    static_cast<void>(runtime.advance());
                    REQUIRE_EQ(runtime.applied(),
                        softwareLfoOffsetAtTick(settings, tick, wide, base, 7));
                    const auto last = softwareLfoLastUpdateTick(settings, tick);
                    const bool updated = last && *last == tick;
                    REQUIRE_EQ(runtime.periodUpdate().has_value(),
                        wide && extra != 0 && updated);
                }
                runtime.resetForKeyOn();
                REQUIRE_EQ(runtime.applied(), 0);
                REQUIRE_EQ(runtime.periodUpdate().has_value(), false);
                REQUIRE_EQ(runtime.advance(), 0);
                runtime.clear();
                REQUIRE_EQ(runtime.enabled(), false);
                REQUIRE_EQ(runtime.advance(), 0);
            }
        }
    }
    SoftwareLfoSettings slow{.enabled = true, .delay = 255, .speed = 255};
    REQUIRE_EQ(softwareLfoLastUpdateTick(slow, 254).has_value(), false);
    REQUIRE_EQ(*softwareLfoLastUpdateTick(slow, 255), 255U);
    REQUIRE_EQ(*softwareLfoLastUpdateTick(slow, 510), 255U);
    REQUIRE_EQ(*softwareLfoLastUpdateTick(slow, 511), 511U);
}

void testCompositeModulationStepModesRespectDelayAndDirection() {
    using namespace mgstc::engine;
    ModulationParameters settings;
    settings.enabled = true;
    settings.mode = ModulationMode::StepUp;
    settings.delay = 2;
    settings.speed = 1;
    settings.depth = 0;
    settings.roughness = 3;

    // ENV count zero is key-on. Delay and speed defer the first change;
    // depth does not limit one-way movement.
    REQUIRE_EQ(modulationOffsetAtCount(settings, 0), 0);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 2), 0);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 3), 0);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 4), 3);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 6), 6);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 7), 6);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 10), 12);

    settings.mode = ModulationMode::StepDown;
    REQUIRE_EQ(modulationOffsetAtCount(settings, 4), -3);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 7), -6);
    REQUIRE_EQ(modulationOffsetAtCount(settings, 10), -12);

    settings.enabled = false;
    REQUIRE_EQ(modulationOffsetAtCount(settings, 100), 0);
    REQUIRE_EQ(
        modulationEffectiveValueAtCount(settings, 100, 11, 0, 15), 11);

    settings.enabled = true;
    settings.mode = ModulationMode::StepUp;
    REQUIRE_EQ(
        modulationEffectiveValueAtCount(settings, 10, 14, 0, 15), 15);
}

void testCompositeModulationClampsStoredRangeBoundaries() {
    using namespace mgstc::engine;
    ModulationParameters settings;
    settings.enabled = true;
    settings.mode = ModulationMode::StepDown;
    settings.delay = 255;
    settings.depth = 200;
    settings.speed = 0;
    settings.roughness = std::numeric_limits<std::int8_t>::min();

    const auto clamped = clampModulation(settings);
    REQUIRE_EQ(clamped.enabled, true);
    REQUIRE_EQ(clamped.mode, ModulationMode::StepDown);
    REQUIRE_EQ(clamped.delay, static_cast<std::uint8_t>(255));
    REQUIRE_EQ(clamped.depth, static_cast<std::uint8_t>(127));
    REQUIRE_EQ(clamped.speed, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(clamped.roughness, static_cast<std::int8_t>(-127));
}

void testCompositeModulationOscillateIsBoundedAndRepeats() {
    using namespace mgstc::engine;
    ModulationParameters settings;
    settings.enabled = true;
    settings.mode = ModulationMode::Oscillate;
    settings.depth = 3;
    settings.speed = 1;
    settings.roughness = 2;

    const auto first_update = softwareLfoFirstUpdateTick(
        settings.delay, settings.speed);
    const auto period = softwareLfoSpeedPeriod(settings.speed);
    const auto cycle_ticks = period * 2U * (settings.depth + 1U);
    const auto first = modulationOffsetAtCount(settings, first_update);
    const auto next = modulationOffsetAtCount(
        settings, first_update + cycle_ticks);
    REQUIRE_EQ(first, 2);
    REQUIRE_EQ(next, first);

    std::int32_t peak = 0;
    for (std::uint32_t count = first_update;
         count < first_update + cycle_ticks;
         ++count) {
        peak = std::max(
            peak, std::abs(modulationOffsetAtCount(settings, count)));
    }
    REQUIRE_EQ(peak <= static_cast<std::int32_t>((settings.depth + 1) * 2), true);
}

enum class AutoLoopTarget : std::uint8_t {
    Pitch,
    Volume,
    OpllTl,
    OpllFb,
};

mgstc::engine::CompositeLayer makeAutoLoopModulationLayer(
    AutoLoopTarget target,
    mgstc::engine::ModulationMode mode) {
    using namespace mgstc::engine;
    auto layer = target == AutoLoopTarget::OpllTl
            || target == AutoLoopTarget::OpllFb
        ? defaultCompositeTimbre().layers[2]
        : defaultCompositeTimbre().layers[0];
    layer.envelope_timeline = {.length_counts = 768};
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.volume = target == AutoLoopTarget::Volume ? 5 : 10;
    const ModulationParameters modulation{
        .enabled = true,
        .mode = mode,
        .delay = 5,
        .depth = 3,
        .speed = 2,
        .roughness = static_cast<std::int8_t>(
            mode == ModulationMode::Oscillate ? -2 : -1),
    };
    switch (target) {
    case AutoLoopTarget::Pitch:
        layer.pitch_modulation = modulation;
        break;
    case AutoLoopTarget::Volume:
        layer.volume_modulation = modulation;
        break;
    case AutoLoopTarget::OpllTl:
        layer.base_timbre = SavedTimbreReference{
            .library_id = 1,
            .revision = 1,
            .name = "loop-test OPLL",
            .source = TimbreSource::Opll,
            .opll_registers = {0x21, 0x18, 0xCA, 0xB2, 0x31, 0x42, 0x53, 0x64},
        };
        layer.opll_tl_modulation = modulation;
        break;
    case AutoLoopTarget::OpllFb:
        layer.base_timbre = SavedTimbreReference{
            .library_id = 1,
            .revision = 1,
            .name = "loop-test OPLL",
            .source = TimbreSource::Opll,
            .opll_registers = {0x21, 0x18, 0xCA, 0xB2, 0x31, 0x42, 0x53, 0x64},
        };
        layer.opll_fb_modulation = modulation;
        break;
    }
    return layer;
}

std::vector<std::vector<mgstc::engine::MeaningEvent>> sampleEnvelopeEvents(
    const std::vector<std::uint8_t>& bytecode,
    std::size_t ticks) {
    using namespace mgstc::engine;
    SequenceEnvelopeRuntime runtime(bytecode);
    runtime.resetForKeyOn(15);
    EventBuffer buffer(64);
    std::vector<std::vector<MeaningEvent>> result;
    result.reserve(ticks);
    for (std::size_t count = 0; count < ticks; ++count) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
        result.emplace_back(buffer.events().begin(), buffer.events().end());
    }
    return result;
}

void testEqualPeriodModulationsShareLoopDespiteDifferentDelays() {
    using namespace mgstc::engine;
    for (const unsigned mask : {3U, 5U, 10U, 12U, 15U}) {
      for (const bool pitch_step : {false, true}) {
        auto layer = makeAutoLoopModulationLayer(
            AutoLoopTarget::OpllTl, ModulationMode::Oscillate);
        layer.envelope_timeline.length_counts = 700;
        ModulationParameters* mods[] = {&layer.pitch_modulation,
            &layer.volume_modulation, &layer.opll_tl_modulation,
            &layer.opll_fb_modulation};
        for (std::size_t index = 0; index < 4; ++index) {
            *mods[index] = {
                .enabled = (mask & (1U << index)) != 0,
                .mode = index == 0 && pitch_step
                    ? ModulationMode::StepDown : ModulationMode::Oscillate,
                .delay = static_cast<std::uint8_t>(1 + index * 5),
                .depth = static_cast<std::uint8_t>(index % 2 == 0 ? 1 : 3),
                .speed = static_cast<std::uint8_t>(index == 0 && pitch_step
                    ? 7 : index % 2 == 0 ? 1 : 0),
                .roughness = static_cast<std::int8_t>(index == 2 ? 20 : -2),
            };
        }
        const auto optimized = formatMgsCompositeEnvelope(layer, 0);
        REQUIRE_EQ(optimized.valid(), true);
        REQUIRE_EQ(optimized.body.find('[') != std::string::npos, true);
        REQUIRE_EQ(optimized.output_cutoff_count.has_value(), false);
        auto finite = expandCompositeLayerModulations(layer, nullptr, false);
        finite.opll_tl_modulation.enabled = false;
        finite.opll_fb_modulation.enabled = false;
        // Register modulations remain enabled in expanded layers, so derive
        // their finite y stream explicitly before disabling the settings.
        const auto ys = expandOpllLayerRegisterAutos(layer);
        finite.timbre_automation.insert(finite.timbre_automation.end(), ys.begin(), ys.end());
        const auto uncompressed = formatMgsCompositeEnvelope(
            finite, 0, std::numeric_limits<std::size_t>::max());
        REQUIRE_EQ(uncompressed.valid(), true);
        REQUIRE_EQ(optimized.compiled_bytes < uncompressed.compiled_bytes, true);
        const auto optimized_events = sampleEnvelopeEvents(optimized.bytecode, 600);
        const auto uncompressed_events = sampleEnvelopeEvents(uncompressed.bytecode, 600);
        if (optimized_events != uncompressed_events) {
            for (std::size_t tick = 0; tick < optimized_events.size(); ++tick) {
                if (optimized_events[tick] == uncompressed_events[tick]) continue;
                std::cerr << "modulation loop mismatch mask=" << mask
                    << " pitch_step=" << pitch_step << " tick=" << tick << '\n';
                for (const auto& event : optimized_events[tick])
                    std::cerr << "optimized " << static_cast<int>(event.kind)
                        << ' ' << event.arg0 << ' ' << event.arg1 << '\n';
                for (const auto& event : uncompressed_events[tick])
                    std::cerr << "uncompressed " << static_cast<int>(event.kind)
                        << ' ' << event.arg0 << ' ' << event.arg1 << '\n';
                break;
            }
        }
        REQUIRE_EQ(optimized_events, uncompressed_events);
        if (mask == 15U && !pitch_step) {
            auto mismatch = layer;
            mismatch.opll_fb_modulation.speed = 2;
            REQUIRE_EQ(expandCompositeLayerModulations(mismatch)
                .envelope_timeline.loop_start_count.has_value(), false);
            for (std::size_t index = 1; index < 4; ++index) {
                auto absolute_step = layer;
                ModulationParameters* absolute[] = {&absolute_step.volume_modulation,
                    &absolute_step.opll_tl_modulation, &absolute_step.opll_fb_modulation};
                absolute[index - 1]->mode = ModulationMode::StepUp;
                REQUIRE_EQ(expandCompositeLayerModulations(absolute_step)
                    .envelope_timeline.loop_start_count.has_value(), false);
            }
        }
      }
    }
}

void testAutomaticOscillateLoopsSaveCompiledBytesAndPreserveRuntimeStream() {
    using namespace mgstc::engine;
    const std::array targets{
        AutoLoopTarget::Pitch,
        AutoLoopTarget::Volume,
        AutoLoopTarget::OpllTl,
        AutoLoopTarget::OpllFb,
    };
    TimbreNumberResolution numbers{};
    numbers.assignments.push_back({
        .layer_index = 2,
        .library_id = 1,
        .number = 0,
        .manually_assigned = false,
    });
    for (const auto target : targets) {
        auto optimized_layer = makeAutoLoopModulationLayer(
            target, ModulationMode::Oscillate);
        // A later zero-delta manual command suppresses automatic loop
        // optimization while preserving the full finite LFO expansion.
        auto finite_layer = optimized_layer;
        finite_layer.pitch_envelope.events.push_back({
            .kind = EnvelopeEventKind::Pitch,
            .value = 0,
            .count = 700,
        });
        REQUIRE_EQ(expandCompositeLayerModulations(finite_layer)
            .envelope_timeline.loop_start_count.has_value(), false);

        const auto optimized_loop = expandCompositeLayerModulations(
            optimized_layer);
        REQUIRE_EQ(optimized_loop.envelope_timeline.loop_start_count.has_value(), true);
        REQUIRE_EQ(optimized_loop.envelope_timeline.loop_end_count.has_value(), true);

        // Verify the canonical formatter used by MGSC export and audition.
        // The old auxiliary lane compiler retains unreachable tail commands.
        const auto optimized_export = formatMgsCompositeEnvelope(
            optimized_layer, 0, kMgscEnvelopeCompiledByteLimit, &numbers);
        const auto finite_export = formatMgsCompositeEnvelope(
            finite_layer, 0, 65'535, &numbers);
        REQUIRE_EQ(optimized_export.valid(), true);
        REQUIRE_EQ(finite_export.valid(), true);
        REQUIRE_EQ(optimized_export.body.find('[') != std::string::npos, true);
        REQUIRE_EQ(optimized_export.compiled_bytes < finite_export.compiled_bytes, true);
        REQUIRE_EQ(optimized_export.compiled_bytes <= kMgscEnvelopeCompiledByteLimit, true);

        // Compare the ordered runtime events over many cycles, including the
        // startup prefix and the first several traversals of the recurring body.
        constexpr std::size_t comparison_ticks = 600;
        const auto optimized_events = sampleEnvelopeEvents(
            optimized_export.bytecode, comparison_ticks);
        const auto finite_events = sampleEnvelopeEvents(
            finite_export.bytecode, comparison_ticks);
        REQUIRE_EQ(optimized_events, finite_events);
        if (target == AutoLoopTarget::OpllTl
            || target == AutoLoopTarget::OpllFb) {
            const auto reg = target == AutoLoopTarget::OpllTl ? 2 : 3;
            const auto preserved_mask = target == AutoLoopTarget::OpllTl
                ? 0xC0 : 0xF8;
            const auto preserved_bits = target == AutoLoopTarget::OpllTl
                ? 0xC0 : 0xB0;
            for (const auto& tick_events : optimized_events) {
                for (const auto& event : tick_events) {
                    if (event.kind == MeaningEventKind::RegisterWrite
                        && event.arg0 == reg) {
                        REQUIRE_EQ(event.arg1 & preserved_mask, preserved_bits);
                    }
                }
            }
        }

    }
}

void testAutomaticStepLoopsPreserveDelayedSignedTransitions() {
    using namespace mgstc::engine;
    const TimbreNumberResolution numbers{};
    for (const auto mode : {ModulationMode::StepUp, ModulationMode::StepDown}) {
        auto optimized_layer = makeAutoLoopModulationLayer(
            AutoLoopTarget::Pitch, mode);
        const auto optimized_loop = expandCompositeLayerModulations(
            optimized_layer);
        REQUIRE_EQ(optimized_loop.envelope_timeline.loop_start_count.has_value(), true);
        REQUIRE_EQ(optimized_loop.envelope_timeline.loop_end_count.has_value(), true);

        auto finite_layer = optimized_layer;
        finite_layer.pitch_envelope.events.push_back({
            .kind = EnvelopeEventKind::Pitch,
            .value = 0,
            .count = 700,
        });
        const auto optimized_bytecode = compileCompositeEnvelopeLane(
            optimized_layer, CompositeEnvelopeLane::Pitch, numbers);
        const auto finite_bytecode = compileCompositeEnvelopeLane(
            finite_layer, CompositeEnvelopeLane::Pitch, numbers);
        REQUIRE_EQ(optimized_bytecode.size() < finite_bytecode.size(), true);
        REQUIRE_EQ(
            sampleEnvelopeEvents(optimized_bytecode, 600),
            sampleEnvelopeEvents(finite_bytecode, 600));
        const auto optimized_export = formatMgsCompositeEnvelope(
            optimized_layer, 0, kMgscEnvelopeCompiledByteLimit, &numbers);
        const auto finite_export = formatMgsCompositeEnvelope(
            finite_layer, 0, 65'535, &numbers);
        REQUIRE_EQ(optimized_export.valid(), true);
        REQUIRE_EQ(finite_export.valid(), true);
        REQUIRE_EQ(optimized_export.body.find('[') != std::string::npos, true);
        REQUIRE_EQ(optimized_export.compiled_bytes < finite_export.compiled_bytes, true);
        REQUIRE_EQ(sampleEnvelopeEvents(optimized_export.bytecode, 600),
            sampleEnvelopeEvents(finite_export.bytecode, 600));
    }

    // The 8-bit delay/speed sum can make the first update occur at count0.
    // A manual command at that same count remains in the one-time prefix.
    auto at_zero = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::StepUp);
    at_zero.pitch_modulation.delay = 255;
    at_zero.pitch_modulation.speed = 0;
    at_zero.pitch_envelope.events.push_back({
        .kind = EnvelopeEventKind::Pitch, .value = 7, .count = 0,
    });
    auto zero_baseline = at_zero;
    zero_baseline.pitch_envelope.events.push_back({
        .kind = EnvelopeEventKind::Pitch, .value = 0, .count = 700,
    });
    const auto zero_export = formatMgsCompositeEnvelope(at_zero, 0);
    const auto zero_finite = formatMgsCompositeEnvelope(
        zero_baseline, 0, 65'535);
    REQUIRE_EQ(zero_export.valid(), true);
    REQUIRE_EQ(zero_finite.valid(), true);
    REQUIRE_EQ(zero_export.body.find('[') != std::string::npos, true);
    REQUIRE_EQ(sampleEnvelopeEvents(zero_export.bytecode, 600),
        sampleEnvelopeEvents(zero_finite.bytecode, 600));
}

void testAutomaticLoopFallsBackForShortCyclesAndLaterBarriers() {
    using namespace mgstc::engine;
    auto short_layer = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    short_layer.envelope_timeline.length_counts = 4;
    REQUIRE_EQ(expandCompositeLayerModulations(short_layer)
        .envelope_timeline.loop_start_count.has_value(), false);

    auto one_cycle = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    const auto candidate = expandCompositeLayerModulations(one_cycle);
    one_cycle.envelope_timeline.length_counts =
        *candidate.envelope_timeline.loop_end_count;
    // A complete candidate exists, but brackets cost more than the single
    // finite cycle. The product formatter must choose the smaller output.
    REQUIRE_EQ(expandCompositeLayerModulations(one_cycle)
        .envelope_timeline.loop_start_count.has_value(), true);
    const auto no_savings = formatMgsCompositeEnvelope(one_cycle, 0);
    REQUIRE_EQ(no_savings.valid(), true);
    REQUIRE_EQ(no_savings.body.find('[') == std::string::npos, true);

    auto later_pitch = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    later_pitch.pitch_envelope.events.push_back({
        .kind = EnvelopeEventKind::Pitch,
        .value = 0,
        .count = 700,
    });
    REQUIRE_EQ(expandCompositeLayerModulations(later_pitch)
        .envelope_timeline.loop_start_count.has_value(), false);

    auto later_timbre = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    later_timbre.timbre_automation.push_back({
        .kind = EnvelopeEventKind::RegisterWrite,
        .value = 20,
        .secondary = 7,
        .count = 700,
    });
    REQUIRE_EQ(expandCompositeLayerModulations(later_timbre)
        .envelope_timeline.loop_start_count.has_value(), false);

    auto second_modulation = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    second_modulation.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .roughness = 1,
    };
    REQUIRE_EQ(expandCompositeLayerModulations(second_modulation)
        .envelope_timeline.loop_start_count.has_value(), false);

    auto automatic_ramp = makeAutoLoopModulationLayer(
        AutoLoopTarget::Pitch, ModulationMode::Oscillate);
    automatic_ramp.volume_envelope.events.push_back({
        .kind = EnvelopeEventKind::Volume,
        .value = 12,
        .secondary = 2,
        .count = 0,
        .automatic = true,
    });
    REQUIRE_EQ(expandCompositeLayerModulations(automatic_ramp)
        .envelope_timeline.loop_start_count.has_value(), false);
}

void testAbsoluteStepModulationDoesNotRepeatWritesAfterClamp() {
    using namespace mgstc::engine;
    const TimbreNumberResolution numbers{};
    for (const auto target : {AutoLoopTarget::Volume,
                              AutoLoopTarget::OpllTl,
                              AutoLoopTarget::OpllFb}) {
      for (const auto mode : {ModulationMode::StepUp, ModulationMode::StepDown}) {
        auto layer = makeAutoLoopModulationLayer(target, mode);
        auto& settings = target == AutoLoopTarget::Volume
            ? layer.volume_modulation
            : target == AutoLoopTarget::OpllTl
                ? layer.opll_tl_modulation
                : layer.opll_fb_modulation;
        settings.roughness = 4;
        const auto expanded = expandCompositeLayerModulations(layer);
        REQUIRE_EQ(expanded.envelope_timeline.loop_start_count.has_value(), false);
        const auto lane = target == AutoLoopTarget::Volume
            ? CompositeEnvelopeLane::Volume
            : CompositeEnvelopeLane::Timbre;
        const auto code = compileCompositeEnvelopeLane(
            layer, lane, numbers);
        auto finite_layer = layer;
        finite_layer.pitch_envelope.events.push_back({
            .kind = EnvelopeEventKind::Pitch,
            .value = 0,
            .count = 700,
        });
        const auto finite_code = compileCompositeEnvelopeLane(
            finite_layer, lane, numbers);
        REQUIRE_EQ(sampleEnvelopeEvents(code, 600),
            sampleEnvelopeEvents(finite_code, 600));
        SequenceEnvelopeRuntime runtime(code);
        runtime.resetForKeyOn(15);
        EventBuffer events(64);
        const auto base_value = target == AutoLoopTarget::OpllTl
            ? 10 : target == AutoLoopTarget::OpllFb ? 2 : 5;
        const auto maximum = target == AutoLoopTarget::OpllTl
            ? 63 : target == AutoLoopTarget::OpllFb ? 7 : 15;
        const auto updates_to_clamp = static_cast<std::uint32_t>(mode
                == ModulationMode::StepUp
            ? (maximum - base_value + 3) / 4
            : (base_value + 3) / 4);
        const auto first_update = softwareLfoFirstUpdateTick(
            settings.delay, settings.speed);
        const auto clamp_tick = first_update
            + (updates_to_clamp - 1U)
                * softwareLfoSpeedPeriod(settings.speed);
        std::size_t writes_after_clamp = 0;
        for (std::uint32_t count = 0; count < 700; ++count) {
            events.clear();
            REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
            for (const auto& event : events.events()) {
                const bool target_write = target == AutoLoopTarget::Volume
                    ? event.kind == MeaningEventKind::Volume
                    : event.kind == MeaningEventKind::RegisterWrite
                        && event.arg0 == (target == AutoLoopTarget::OpllTl
                            ? 2 : 3);
                if (!target_write) {
                    continue;
                }
                if (target != AutoLoopTarget::Volume
                    && event.tick > clamp_tick) {
                    ++writes_after_clamp;
                }
            }
        }
        if (target != AutoLoopTarget::Volume) {
            REQUIRE_EQ(writes_after_clamp, 0U);
        } else {
            REQUIRE_EQ(std::any_of(
                expanded.volume_envelope.events.begin(),
                expanded.volume_envelope.events.end(),
                [clamp_tick](const EnvelopeEvent& event) {
                    return event.kind == EnvelopeEventKind::Volume
                        && event.count > clamp_tick;
                }), false);
        }
      }
    }
}

void testOscillatingPitchLoopHasZeroNetDelta() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[0];
    layer.envelope_timeline.length_counts = 32;
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 0,
        .depth = 3,
        .speed = 0,
        .roughness = 2,
    };
    const auto expanded = expandCompositeLayerModulations(layer);
    REQUIRE_EQ(expanded.envelope_timeline.loop_start_count.has_value(), true);
    REQUIRE_EQ(expanded.envelope_timeline.loop_end_count.has_value(), true);
    const auto start = *expanded.envelope_timeline.loop_start_count;
    const auto end = *expanded.envelope_timeline.loop_end_count;
    REQUIRE_EQ(start, 4U);
    REQUIRE_EQ(end - start, 8U);
    int body_delta = 0;
    for (const auto& event : expanded.pitch_envelope.events) {
        if (event.count >= start && event.count < end) {
            body_delta += event.value;
        }
    }
    REQUIRE_EQ(body_delta, 0);
    REQUIRE_EQ(modulationOffsetAtCount(layer.pitch_modulation, start - 1),
        modulationOffsetAtCount(layer.pitch_modulation, end - 1));

    const TimbreNumberResolution numbers{};
    auto bytecode = compileCompositeEnvelopeLane(
        layer, CompositeEnvelopeLane::Pitch, numbers);
    SequenceEnvelopeRuntime runtime(std::move(bytecode));
    runtime.resetForKeyOn(15);
    EventBuffer buffer(16);
    int accumulated = 0;
    for (std::uint32_t tick = 0; tick < 100; ++tick) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
        for (std::size_t i = 0; i < buffer.size(); ++i) {
            if (buffer.events()[i].kind == MeaningEventKind::FrequencyDelta) {
                accumulated += buffer.events()[i].arg0;
            }
        }
        REQUIRE_EQ(accumulated,
            modulationOffsetAtCount(layer.pitch_modulation, tick));
    }
}

void testPitchLoopOptimizerHonorsBarriers() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[0];
    layer.envelope_timeline.length_counts = 32;
    layer.volume_envelope.events.clear();
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .depth = 1,
        .roughness = 1,
    };
    REQUIRE_EQ(expandCompositeLayerModulations(layer)
        .envelope_timeline.loop_start_count.has_value(), true);

    layer.volume_envelope.events.push_back({
        .kind = EnvelopeEventKind::Volume,
        .value = 10,
        .count = 20,
    });
    REQUIRE_EQ(expandCompositeLayerModulations(layer)
        .envelope_timeline.loop_start_count.has_value(), false);

    layer.volume_envelope.events.clear();
    layer.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .roughness = 1,
    };
    REQUIRE_EQ(expandCompositeLayerModulations(layer)
        .envelope_timeline.loop_start_count.has_value(), false);
}

void testOpllModulationLoopBoundaryWriteRepeats() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[2];
    layer.base_timbre = SavedTimbreReference{
        .library_id = 1,
        .revision = 1,
        .name = "original",
        .source = TimbreSource::Opll,
        .opll_registers = {0, 0, 10, 0, 0, 0, 0, 0},
    };
    layer.envelope_timeline = {
        .length_counts = 8,
        .loop_start_count = 3,
        .loop_end_count = 7,
    };
    layer.opll_tl_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 0,
        .depth = 1,
        .speed = 0,
        .roughness = 1,
    };
    REQUIRE_EQ(compositeModulationLoopRepresentable(layer), true);
    const auto events = expandOpllLayerRegisterAutos(layer);
    bool boundary_write_in_body = false;
    for (const auto& event : events) {
        if (event.count == 3 && event.value == 2
            && event.secondary == 9 && event.after_loop_start) {
            boundary_write_in_body = true;
        }
    }
    REQUIRE_EQ(boundary_write_in_body, true);
    const auto formatted = formatMgsCompositeEnvelope(layer, 2);
    REQUIRE_EQ(formatted.valid(), true);
    const auto anchor = formatted.body.find('[');
    const auto boundary_write = formatted.body.find("y2,9");
    REQUIRE_EQ(anchor != std::string::npos, true);
    REQUIRE_EQ(boundary_write > anchor, true);
    REQUIRE_EQ(boundary_write < formatted.body.find(']'), true);
}

void testCompositeModulationAllTargetsRoundTripThroughLibrary() {
    using namespace mgstc::engine;
    auto composite = defaultCompositeTimbre();
    auto& layer = composite.layers[2];
    layer.pitch_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepUp,
        .delay = 2,
        .depth = 17,
        .speed = 3,
        .roughness = 4,
    };
    layer.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .delay = 5,
        .depth = 23,
        .speed = 7,
        .roughness = -2,
    };
    layer.opll_tl_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 11,
        .depth = 31,
        .speed = 13,
        .roughness = 6,
    };
    layer.opll_fb_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 19,
        .depth = 47,
        .speed = 29,
        .roughness = -8,
    };
    auto& psg = composite.layers[0];
    psg.psg_noise_modulation = {
        .enabled = true,
        .mode = ModulationMode::Oscillate,
        .delay = 3,
        .depth = 5,
        .speed = 2,
        .roughness = -1,
    };
    psg.psg_noise_auto = {
        .mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 4,
        .free_curve = {0, 31, 255},
    };

    CompositeTimbreLibrary library;
    const auto id = library.add(composite, 100);
    std::string error;
    auto loaded = CompositeTimbreLibrary::deserialize(
        library.serialize(), &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    const auto* entry = loaded->find(id);
    REQUIRE_EQ(entry != nullptr, true);
    REQUIRE_EQ(entry->timbre.layers[2].pitch_modulation, layer.pitch_modulation);
    REQUIRE_EQ(entry->timbre.layers[2].volume_modulation, layer.volume_modulation);
    REQUIRE_EQ(entry->timbre.layers[2].opll_tl_modulation, layer.opll_tl_modulation);
    REQUIRE_EQ(entry->timbre.layers[2].opll_fb_modulation, layer.opll_fb_modulation);
    REQUIRE_EQ(entry->timbre.layers[0].psg_noise_modulation, psg.psg_noise_modulation);
    REQUIRE_EQ(entry->timbre.layers[0].psg_noise_auto, psg.psg_noise_auto);
}

void testPsgTrackAndEnvelopeMixerAreIndependent() {
    using namespace mgstc::engine;
    auto tone = defaultCompositeTimbre();
    tone.layers = {tone.layers.front()};
    auto& layer = tone.layers.front();
    layer.volume_envelope.events = {{.kind=EnvelopeEventKind::Volume,.value=15}};
    layer.pitch_envelope.events.clear();
    layer.timbre_automation.clear();
    layer.volume_envelope.rate = {};
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
    layer.psg_tone_mode = 2;
    layer.psg_noise = 5;
    const auto fixed = formatMgsComposite(tone);
    REQUIRE_EQ(fixed.valid(), true);
    REQUIRE_EQ(fixed.source.find(" /2 n5") != std::string::npos, true);
    REQUIRE_EQ(fixed.source.find("@e") == std::string::npos, true);
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
    {
        auto mute = tone;
        mute.layers.front().psg_tone_mode = 0;
        mute.layers.front().psg_noise = 0;
        const auto blob = serializeCompositeSoundPayload(mute);
        const auto zero = deserializeCompositeSoundPayload(blob, kCompositeSoundPayloadVersion);
        REQUIRE_EQ(zero.has_value(), true);
        REQUIRE_EQ(zero->layers.front().psg_tone_mode, std::optional<std::uint8_t>{0});
        REQUIRE_EQ(zero->layers.front().psg_noise, std::optional<std::uint8_t>{0});
        EngineCore engine;
        REQUIRE_EQ(compileCompositeProgram(engine, mute), true);
        REQUIRE_EQ(engine.session().queueNoteOn(0,60), true);
        REQUIRE_EQ(engine.session().processTick().ok(), true);
        REQUIRE_EQ(engine.session().mapper().psgMirror()[7] & 9, 9);
    }
    // Cached ADSR values do not turn an unset sequence mixer into a header.
    layer.volume_envelope.rate.attack_rate = 64;
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
    layer.volume_envelope.events.push_back({.kind=EnvelopeEventKind::Volume,.value=9,.count=4});
    REQUIRE_EQ(formatMgsCompositeEnvelope(layer, 0).body.starts_with("0,0,"), true);
    auto output = formatMgsComposite(tone);
    auto parsed = parseMgsComposite(output.source);
    REQUIRE_EQ(parsed.valid(), true);
    REQUIRE_EQ(parsed.timbre.layers.front().psg_tone_mode, layer.psg_tone_mode);
    REQUIRE_EQ(parsed.timbre.layers.front().psg_noise, layer.psg_noise);
    REQUIRE_EQ(parsed.timbre.layers.front().volume_envelope.rate.tone_mode, 0);
    REQUIRE_EQ(psgInitialMixer(parsed.timbre.layers.front()).tone_mode, 2);
    REQUIRE_EQ(psgInitialMixer(parsed.timbre.layers.front()).noise, 5);
    layer.volume_envelope.events.resize(1);
    layer.volume_envelope.rate = {};
    for (const auto values : {std::pair{1,0}, std::pair{0,7}, std::pair{3,0}}) {
        layer.volume_envelope.rate.tone_mode = static_cast<std::uint8_t>(values.first);
        layer.volume_envelope.rate.noise = static_cast<std::uint8_t>(values.second);
        REQUIRE_EQ(layerUsesSequenceEnvelope(layer), true);
        output = formatMgsComposite(tone);
        REQUIRE_EQ(output.valid(), true);
        parsed = parseMgsComposite(output.source);
        REQUIRE_EQ(parsed.valid(), true);
        REQUIRE_EQ(parsed.timbre.layers.front().volume_envelope.rate.tone_mode, values.first);
        REQUIRE_EQ(parsed.timbre.layers.front().volume_envelope.rate.noise, values.second);
    }
    struct Case { int header_mode, header_noise, expected_mode, expected_noise; };
    for (const auto kind : {EnvelopeKind::Sequence, EnvelopeKind::Rate}) {
        for (const Case item : {Case{0,0,2,5}, Case{0,11,2,5}, Case{1,19,1,5}, Case{2,0,2,0}, Case{3,31,3,31}}) {
            layer.volume_envelope.kind = kind;
            layer.volume_envelope.rate = {};
            layer.volume_envelope.rate.tone_mode = static_cast<std::uint8_t>(item.header_mode);
            layer.volume_envelope.rate.noise = static_cast<std::uint8_t>(item.header_noise);
            EngineCore engine;
            REQUIRE_EQ(compileCompositeProgram(engine, tone), true);
            REQUIRE_EQ(engine.session().queueNoteOn(0,60), true);
            REQUIRE_EQ(engine.session().processTick().ok(), true);
            const auto& registers = engine.session().mapper().psgMirror();
            const auto mask = static_cast<unsigned>((item.expected_mode & 1 ? 0 : 1)
                | (item.expected_mode & 2 ? 0 : 8));
            REQUIRE_EQ(static_cast<unsigned>(registers[7] & 9), mask);
            REQUIRE_EQ(registers[6], item.expected_noise);
        }
    }
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.rate = {};
    layer.timbre_automation = {{.kind=EnvelopeEventKind::ToneNoiseMode,.value=0,.count=0},
        {.kind=EnvelopeEventKind::Noise,.value=31,.count=0}};
    EngineCore muted;
    REQUIRE_EQ(compileCompositeProgram(muted, tone), true);
    REQUIRE_EQ(muted.session().queueNoteOn(0,60), true);
    REQUIRE_EQ(muted.session().processTick().ok(), true);
    REQUIRE_EQ(muted.session().mapper().psgMirror()[7] & 9, 9);
    REQUIRE_EQ(muted.session().mapper().psgMirror()[6], 31);

    const auto file = CompositeTimbreLibrary::serializeTimbreFile(tone, 1);
    const auto restored = CompositeTimbreLibrary::deserializeTimbreFile(file);
    REQUIRE_EQ(restored.has_value(), true);
    REQUIRE_EQ(restored->layers, tone.layers);
    const auto payload = serializeCompositeSoundPayload(tone);
    const auto restored_payload = deserializeCompositeSoundPayload(payload, kCompositeSoundPayloadVersion);
    REQUIRE_EQ(restored_payload.has_value(), true);
    REQUIRE_EQ(restored_payload->layers, tone.layers);
    auto invalid = tone;
    invalid.layers.front().psg_tone_mode = 4;
    REQUIRE_EQ(deserializeCompositeSoundPayload(serializeCompositeSoundPayload(invalid), kCompositeSoundPayloadVersion).has_value(), false);
    invalid = tone;
    invalid.layers.front().psg_noise = 32;
    REQUIRE_EQ(deserializeCompositeSoundPayload(serializeCompositeSoundPayload(invalid), kCompositeSoundPayloadVersion).has_value(), false);

    auto old = tone;
    old.layers.front().psg_tone_mode.reset();
    old.layers.front().psg_noise.reset();
    old.embedded_timbres.clear();
    auto previous_payload = serializeCompositeSoundPayload(old);
    REQUIRE_EQ(previous_payload.substr(previous_payload.size()-11,2), std::string(2,'\0'));
    previous_payload.erase(previous_payload.size()-11,2);
    const auto previous = deserializeCompositeSoundPayload(previous_payload, 7);
    REQUIRE_EQ(previous.has_value(), true);
    REQUIRE_EQ(previous->layers, old.layers);
    auto previous_file = CompositeTimbreLibrary::serializeTimbreFile(old,1);
    const auto blob_at = previous_file.rfind('\t')+1;
    const auto blob_end = previous_file.find_first_of("\r\n", blob_at);
    auto encoded = previous_file.substr(blob_at,blob_end-blob_at);
    REQUIRE_EQ(encoded.substr(encoded.size()-22,4), std::string("0000"));
    encoded.erase(encoded.size()-22,4);
    encoded.replace(0,8,"19000000");
    previous_file.replace(blob_at,blob_end-blob_at,encoded);
    const auto previous_portable = CompositeTimbreLibrary::deserializeTimbreFile(previous_file);
    REQUIRE_EQ(previous_portable.has_value(), true);
    REQUIRE_EQ(previous_portable->layers, old.layers);
}
void testPsgNoiseAutomationUsesNoiseRangeAndMixerInitialValue() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.source = TimbreSource::Psg;
    layer.envelope_timeline.length_counts = 8;
    layer.volume_envelope.rate.tone_mode = 3;
    layer.volume_envelope.rate.noise = 7;
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::ToneNoiseMode, 0), 3);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::Noise, 0), 7);

    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 2, .count = 2},
        {.kind = EnvelopeEventKind::Noise, .value = 29, .count = 3},
    };
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::ToneNoiseMode, 1), 3);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::ToneNoiseMode, 2), 2);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::Noise, 2), 7);
    REQUIRE_EQ(psgEnvelopeValueAt(layer, EnvelopeEventKind::Noise, 3), 29);

    const auto free_curve = expandOpllRegisterAuto(
        {.mode = OpllRegisterAutoMode::FreeCurve, .start_count = 1,
         .free_curve = {0, 31, 255}},
        OpllRegisterAutoTarget::Noise, 0, 8);
    REQUIRE_EQ(free_curve.size(), std::size_t{3});
    REQUIRE_EQ(free_curve[0].kind, EnvelopeEventKind::Noise);
    REQUIRE_EQ(free_curve[0].value, 0);
    REQUIRE_EQ(free_curve[1].value, 31);
    REQUIRE_EQ(free_curve[2].value, 31);
    auto direct = layer;
    direct.timbre_automation.push_back({.kind = EnvelopeEventKind::RegisterWrite,
        .value = 6, .secondary = 0xBD, .count = 4});
    REQUIRE_EQ(psgEnvelopeValueAt(direct, EnvelopeEventKind::Noise, 4), 29);
    REQUIRE_EQ(psgNoiseValueAtCount(direct, 4, true, direct.timbre_automation), 29);
    direct.timbre_automation.push_back({.kind = EnvelopeEventKind::RegisterWrite,
        .value = 7, .secondary = 0xF6, .count = 5});
    REQUIRE_EQ(psgEnvelopeValueAt(direct, EnvelopeEventKind::ToneNoiseMode, 5), 3);

    layer.psg_noise_modulation = {
        .enabled = true, .mode = ModulationMode::StepUp,
        .delay = 0, .depth = 100, .speed = 0, .roughness = 3};
    const auto modulated = expandCompositeLayerModulations(layer, nullptr, false);
    const auto generated = std::count_if(
        modulated.timbre_automation.begin(), modulated.timbre_automation.end(),
        [](const auto& event) { return event.kind == EnvelopeEventKind::Noise; });
    REQUIRE_EQ(generated > 0, true);
    REQUIRE_EQ(std::all_of(modulated.timbre_automation.begin(),
        modulated.timbre_automation.end(), [](const auto& event) {
            return event.kind != EnvelopeEventKind::Noise
                || (event.value >= 0 && event.value <= 31);
        }), true);
}
void testPsgNoiseAutomationCountsAndOffRestore() {
    using namespace mgstc::engine;
    OpllRegisterAutoLane lane{.mode = OpllRegisterAutoMode::Rise,
        .start_count = 2, .depth = 4, .change_speed = 3, .coarseness = 2,
        .stop_position = 11};
    const auto rise = expandOpllRegisterAuto(lane, OpllRegisterAutoTarget::Noise, 0, 10);
    REQUIRE_EQ(rise.size(), std::size_t{4});
    for (std::size_t i = 0; i < rise.size(); ++i) {
        REQUIRE_EQ(rise[i].count, 2U + static_cast<unsigned>(i) * 2U);
        REQUIRE_EQ(rise[i].value, std::min(11, 4 + static_cast<int>(i) * 3));
    }
    lane.mode = OpllRegisterAutoMode::Fall;
    lane.depth = 11;
    lane.stop_position = 4;
    const auto fall = expandOpllRegisterAuto(lane, OpllRegisterAutoTarget::Noise, 0, 10);
    REQUIRE_EQ(fall.size(), std::size_t{4});
    REQUIRE_EQ(fall[0].value, 11);
    REQUIRE_EQ(fall[1].value, 8);
    REQUIRE_EQ(fall[2].value, 5);
    REQUIRE_EQ(fall[3].value, 4);
    lane = {.mode = OpllRegisterAutoMode::Lfo, .start_count = 1,
        .depth = 4, .change_speed = 1, .coarseness = 1, .stop_position = 8};
    const auto lfo = expandOpllRegisterAuto(lane, OpllRegisterAutoTarget::Noise, 0, 5);
    REQUIRE_EQ(lfo.size(), std::size_t{5});
    REQUIRE_EQ(lfo[0].value, 4);
    REQUIRE_EQ(lfo[1].value, 8);
    REQUIRE_EQ(lfo[2].value, 12);
    REQUIRE_EQ(lfo[3].value, 8);
    REQUIRE_EQ(lfo[4].value, 4);

    CompositeLayer layer;
    layer.source = TimbreSource::Psg;
    layer.envelope_timeline.length_counts = 8;
    assignSequenceEnvelopeMixer(layer.volume_envelope.rate, 3, 7);
    layer.psg_noise_modulation = {.enabled = true, .mode = ModulationMode::StepUp,
        .roughness = 2};
    layer.modulation_profiles.push_back({CompositeModulationTarget::Noise, 4, false, {}});
    const auto expanded = expandCompositeLayerModulations(layer, nullptr, false);
    REQUIRE_EQ(psgNoiseValueAtCount(layer, 4, true, expanded.timbre_automation), 7);
    REQUIRE_EQ(psgNoiseValueAtCount(layer, 7, true, expanded.timbre_automation), 7);
    // A profile before a same-count n must use the old baseline, then the
    // ordinary generator runs after explicitly ordered commands.
    layer.psg_noise_modulation = {};
    layer.modulation_profiles = {{CompositeModulationTarget::Noise, 2, false,
        {.enabled = true, .mode = ModulationMode::StepUp, .roughness = 2}, 1}};
    layer.timbre_automation = {{.kind = EnvelopeEventKind::Noise, .value = 20,
        .count = 2, .command_order = 2}};
    const auto ordered = expandCompositeLayerModulations(layer, nullptr, false);
    const auto first_profile_write = std::find_if(ordered.timbre_automation.begin(),
        ordered.timbre_automation.end(), [](const auto& event) {
            return event.kind == EnvelopeEventKind::Noise && event.count == 2 && event.command_order == 1;
        });
    REQUIRE_EQ(first_profile_write != ordered.timbre_automation.end(), true);
    REQUIRE_EQ(first_profile_write->value, 11);
    REQUIRE_EQ(psgNoiseValueAtCount(layer, 2, true, ordered.timbre_automation), 24);
    layer.psg_noise_modulation = {};
    layer.modulation_profiles.clear();
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Noise, .value = 23, .count = 2},
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 2, .count = 3}};
    const auto inserted = editCompositeSteps(layer, CompositeStepEditLane::All, 2, 2);
    REQUIRE_EQ(inserted.accepted, true);
    REQUIRE_EQ(psgEnvelopeValueAt(inserted.layer, EnvelopeEventKind::Noise, 3), 7);
    REQUIRE_EQ(psgEnvelopeValueAt(inserted.layer, EnvelopeEventKind::Noise, 4), 23);
    REQUIRE_EQ(psgEnvelopeValueAt(inserted.layer, EnvelopeEventKind::ToneNoiseMode, 5), 2);
    const auto removed = editCompositeSteps(layer, CompositeStepEditLane::All, 4, -3);
    REQUIRE_EQ(removed.accepted, true);
    REQUIRE_EQ(psgEnvelopeValueAt(removed.layer, EnvelopeEventKind::Noise, 1), 23);
    REQUIRE_EQ(psgEnvelopeValueAt(removed.layer, EnvelopeEventKind::ToneNoiseMode, 1), 2);
}

void testAuthoredModulationLoopRepeatsFirstBodyAndInheritsState() {
    using namespace mgstc::engine;
    auto makeComposite = [](std::uint32_t loop_start,
                            std::uint32_t loop_end) {
        auto timbre = defaultCompositeTimbre();
        for (auto& layer : timbre.layers) {
            layer.enabled = false;
        }
        auto& layer = timbre.layers[0];
        layer.enabled = true;
        layer.envelope_timeline = {
            .length_counts = loop_end + 1,
            .loop_start_count = loop_start,
            .loop_end_count = loop_end,
        };
        layer.pitch_modulation = {
            .enabled = true,
            .mode = ModulationMode::StepUp,
            .delay = 0,
            .depth = 5,
            .speed = 0,
            .roughness = 1,
        };
        return timbre;
    };

    // Authored [] repeats the first body's generated commands even when it
    // does not match an indefinitely continuous modulation clock.
    auto incompatible = makeComposite(0, 2);
    const auto& incompatible_layer = incompatible.layers[0];
    REQUIRE_EQ(
        compositeModulationLoopRepresentable(incompatible_layer), false);
    const auto first_body = formatMgsCompositeEnvelope(
        incompatible_layer, 0);
    REQUIRE_EQ(first_body.valid(), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        incompatible_layer, CompositeModulationTarget::Pitch), true);
    EngineCore first_body_engine;
    REQUIRE_EQ(compileCompositeProgram(first_body_engine, incompatible, {}), true);
    REQUIRE_EQ(compileCompositeEnvelopes(incompatible_layer, {}).volume,
        first_body.bytecode);
    SequenceEnvelopeRuntime first_body_runtime(first_body.bytecode);
    first_body_runtime.resetForKeyOn();
    EventBuffer first_body_events(32);
    int inherited_pitch = 0;
    for (int tick = 0; tick < 12; ++tick) {
        first_body_events.clear();
        REQUIRE_EQ(first_body_runtime.processTick(first_body_events), SequenceError::None);
        for (const auto& event : first_body_events.events())
            if (event.kind == MeaningEventKind::FrequencyDelta)
                inherited_pitch += event.arg0;
        REQUIRE_EQ(inherited_pitch, (tick + 1) / 2);
    }

    // Starting on the first update and repeating on the same one-tick phase
    // boundary preserves the continuous StepUp stream across every loop pass.
    auto aligned = makeComposite(1, 3);
    const auto& aligned_layer = aligned.layers[0];
    REQUIRE_EQ(compositeModulationLoopRepresentable(aligned_layer), true);
    const auto accepted = formatMgsCompositeEnvelope(aligned_layer, 0);
    REQUIRE_EQ(accepted.valid(), true);
    EngineCore aligned_engine;
    REQUIRE_EQ(compileCompositeProgram(aligned_engine, aligned, {}), true);

    const TimbreNumberResolution numbers{};
    const auto aligned_pitch = compileCompositeEnvelopeLane(
        aligned_layer, CompositeEnvelopeLane::Pitch, numbers);
    SequenceEnvelopeRuntime pitch_runtime(aligned_pitch);
    pitch_runtime.resetForKeyOn(15);
    EventBuffer pitch_buffer(16);
    std::int32_t accumulated_pitch = 0;
    std::optional<std::int32_t> pitch_after_warmup;
    for (int tick = 0; tick < 40; ++tick) {
        pitch_buffer.clear();
        REQUIRE_EQ(pitch_runtime.processTick(pitch_buffer), SequenceError::None);
        for (std::size_t i = 0; i < pitch_buffer.size(); ++i) {
            if (pitch_buffer.events()[i].kind
                == MeaningEventKind::FrequencyDelta) {
                accumulated_pitch += pitch_buffer.events()[i].arg0;
            }
        }
        if (tick == 11) {
            pitch_after_warmup = accumulated_pitch;
        }
    }
    REQUIRE_EQ(pitch_after_warmup.has_value(), true);
    REQUIRE_EQ(accumulated_pitch > *pitch_after_warmup, true);

    // Absolute Tremolo repeats first-pass values, rather than continuing to
    // descend on each pass. Export and audition use that same byte stream.
    auto unclamped_volume = makeComposite(1, 3);
    auto& volume_layer = unclamped_volume.layers[0];
    volume_layer.pitch_modulation = {};
    volume_layer.volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .delay = 0,
        .depth = 0,
        .speed = 0,
        .roughness = 1,
    };
    REQUIRE_EQ(
        compositeModulationLoopRepresentable(volume_layer), false);
    const auto repeated_volume = formatMgsCompositeEnvelope(volume_layer, 0);
    REQUIRE_EQ(repeated_volume.valid(), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        volume_layer, CompositeModulationTarget::Volume), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        volume_layer, CompositeModulationTarget::Pitch), false);
    EngineCore volume_engine;
    REQUIRE_EQ(compileCompositeProgram(volume_engine, unclamped_volume, {}), true);
    SequenceEnvelopeRuntime volume_runtime(repeated_volume.bytecode);
    volume_runtime.resetForKeyOn();
    EventBuffer volume_events(16);
    for (int tick = 0; tick < 12; ++tick) {
        volume_events.clear();
        REQUIRE_EQ(volume_runtime.processTick(volume_events), SequenceError::None);
        REQUIRE_EQ(volume_runtime.volume(), tick == 0 ? 15 : tick % 2 ? 14 : 13);
    }

    // The first clamp transition belongs in the one-time prefix. Replaying
    // that transition from a loop body would add an extra write each pass.
    auto at_clamp = makeComposite(15, 17);
    at_clamp.layers[0].pitch_modulation = {};
    at_clamp.layers[0].volume_modulation = {
        .enabled = true,
        .mode = ModulationMode::StepDown,
        .speed = 0,
        .roughness = 1,
    };
    REQUIRE_EQ(compositeModulationLoopRepresentable(at_clamp.layers[0]), false);
    auto after_clamp = at_clamp.layers[0];
    after_clamp.envelope_timeline.loop_start_count = 16;
    REQUIRE_EQ(compositeModulationLoopRepresentable(after_clamp), true);
}

void testAuthoredLoopRegisterStateAndFirstPassWaveformClassification() {
    using namespace mgstc::engine;
    CompositeLayer sparse_volume;
    sparse_volume.envelope_timeline = {.length_counts = 5, .loop_start_count = 1,
        .loop_end_count = 4};
    sparse_volume.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 7, .count = 2}};
    // The canonical formatter splits the hold at [ and emits an absolute
    // f for the first body count. The jump preserves state, then that body
    // command restores 15 on both passes; sparse authoring is not sparse
    // bytecode. Preserve that established serializer behavior.
    const auto sparse_formatted = formatMgsCompositeEnvelope(sparse_volume, 0);
    REQUIRE_EQ(sparse_formatted.valid(), true);
    REQUIRE_EQ(sparse_formatted.bytecode,
        (std::vector<std::uint8_t>{0x0F, 0x40, 0x0F, 0xE7, 0x02, 0x60}));
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_volume, CompositeModulationTarget::Volume), false);
    const auto sparse_values = sampleCompositeVolumeLane(sparse_volume, 8);
    REQUIRE_EQ(sparse_values[1], 15);
    REQUIRE_EQ(sparse_values[4], 15);
    sparse_volume.volume_envelope.events.push_back({.kind = EnvelopeEventKind::Volume,
        .value = 15, .count = 1, .after_loop_start = true});
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_volume, CompositeModulationTarget::Volume), false);
    auto layer = defaultCompositeTimbre().layers[2];
    layer.base_timbre = SavedTimbreReference{
        .library_id = 1, .source = TimbreSource::Opll,
        .opll_registers = {0, 0, 0xC6, 0xD2, 0, 0, 0, 0}};
    layer.envelope_timeline = {.length_counts = 5, .loop_start_count = 1,
        .loop_end_count = 4};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.opll_tl_auto = {.mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 2, .free_curve = {10, 11}};
    layer.opll_fb_auto = {.mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 2, .free_curve = {4, 5}};
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(compileCompositeEnvelopes(layer, {}).volume, formatted.bytecode);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::TotalLevel), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::Feedback), true);
    auto profiled = layer;
    profiled.register_auto_profiles = {
        {OpllRegisterAutoTarget::TotalLevel, 2, true, layer.opll_tl_auto},
        {OpllRegisterAutoTarget::Feedback, 2, true, layer.opll_fb_auto}};
    profiled.opll_tl_auto = {};
    profiled.opll_fb_auto = {};
    // The first entry uses the base field, but the next entry inherits the
    // profile's final field even though its setting was OFF at loop start.
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        profiled, CompositeModulationTarget::TotalLevel), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        profiled, CompositeModulationTarget::Feedback), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        profiled, CompositeModulationTarget::Pitch), false);
    const auto profiled_format = formatMgsCompositeEnvelope(profiled, 0);
    REQUIRE_EQ(profiled_format.valid(), true);
    REQUIRE_EQ(profiled_format.bytecode, formatted.bytecode);
    SequenceEnvelopeRuntime runtime(formatted.bytecode);
    runtime.resetForKeyOn();
    EventBuffer events(32);
    int tl = 0xC6, fb = 0xD2;
    for (int tick = 0; tick < 13; ++tick) {
        events.clear();
        REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
        for (const auto& event : events.events()) {
            if (event.kind != MeaningEventKind::RegisterWrite) continue;
            if (event.arg0 == 2) tl = event.arg1;
            if (event.arg0 == 3) fb = event.arg1;
        }
        // No loop-entry command resets state: the last step's packed bytes
        // remain until the body reaches its next absolute y commands.
        REQUIRE_EQ(tl, tick < 2 ? 0xC6 : tick % 3 == 2 ? 0xCA : 0xCB);
        REQUIRE_EQ(fb, tick < 2 ? 0xD2 : tick % 3 == 2 ? 0xD4 : 0xD5);
    }
    layer.opll_fb_auto = {};
    layer.opll_tl_auto = {.mode = OpllRegisterAutoMode::Lfo, .depth = 2,
        .change_speed = 1, .coarseness = 1, .stop_position = 5};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::TotalLevel), true);
    layer.envelope_timeline.length_counts = 6;
    layer.envelope_timeline.loop_end_count = 5;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::TotalLevel), true);
    // Legacy auto anchor writes precede [. An explicitly every-pass
    // anchor restores the field before each later body traversal.
    layer.register_auto_profiles = {
        {OpllRegisterAutoTarget::TotalLevel, 1, true, layer.opll_tl_auto}};
    layer.opll_tl_auto = {};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::TotalLevel), false);

    auto sparse_register = layer;
    sparse_register.register_auto_profiles.clear();
    sparse_register.envelope_timeline = {.length_counts = 5,
        .loop_start_count = 1, .loop_end_count = 4};
    sparse_register.opll_tl_auto = {.mode = OpllRegisterAutoMode::Lfo,
        .start_count = 2, .depth = 0, .stop_position = 5};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), true);
    sparse_register.opll_tl_auto = {};
    sparse_register.timbre_automation = {{.kind = EnvelopeEventKind::RegisterWrite,
        .value = 2, .secondary = 0xCB, .count = 2}};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::Feedback), false);
    sparse_register.timbre_automation.push_back({.kind = EnvelopeEventKind::RegisterWrite,
        .value = 2, .secondary = 0xC6, .count = 1, .after_loop_start = true});
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), false);
    sparse_register.timbre_automation.pop_back();
    sparse_register.timbre_automation.front().secondary = 0xC6;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), false);
    sparse_register.timbre_automation.front().secondary = 0xD5;
    sparse_register.timbre_automation.front().value = 3;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::Feedback), true);
    sparse_register.timbre_automation.front() = {
        .kind = EnvelopeEventKind::Timbre, .count = 2,
        .target_library_id = 999};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), true);
    sparse_register.timbre_automation.front().target_library_id =
        sparse_register.base_timbre->library_id;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), false);
    sparse_register.source = TimbreSource::Scc;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), false);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::Feedback), false);
    sparse_register.source = TimbreSource::Psg;
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        sparse_register, CompositeModulationTarget::TotalLevel), false);

    CompositeLayer manual_pitch;
    manual_pitch.envelope_timeline = {.length_counts = 4, .loop_start_count = 0,
        .loop_end_count = 3};
    manual_pitch.pitch_envelope.events = {{.kind = EnvelopeEventKind::Pitch,
        .value = 1, .count = 1, .after_loop_start = true}};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        manual_pitch, CompositeModulationTarget::Pitch), true);
    manual_pitch.pitch_envelope.events.push_back({.kind = EnvelopeEventKind::Pitch,
        .value = -1, .count = 2, .after_loop_start = true});
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        manual_pitch, CompositeModulationTarget::Pitch), false);
    manual_pitch.pitch_envelope.events.clear();
    manual_pitch.software_lfo = {.enabled = true, .depth = 1, .roughness = 1};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        manual_pitch, CompositeModulationTarget::Pitch), true);
    manual_pitch.envelope_timeline = {.length_counts = 8, .loop_start_count = 3,
        .loop_end_count = 7};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        manual_pitch, CompositeModulationTarget::Pitch), false);
    manual_pitch.software_lfo = {};
    manual_pitch.pitch_sweep = {.enabled = true, .value = 1};
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        manual_pitch, CompositeModulationTarget::Pitch), true);
}

void testAllCompositeModulationOffPreservesBaseEnvelopeOutput() {
    using namespace mgstc::engine;
    auto baseline = defaultCompositeTimbre().layers[1];
    baseline.volume = 12;
    baseline.envelope_timeline.length_counts = 8;
    baseline.volume_envelope.events = {
        {EnvelopeEventKind::Volume, 12, 0, 0},
        {EnvelopeEventKind::Volume, 7, 0, 4},
    };
    baseline.pitch_envelope.events = {
        {EnvelopeEventKind::Pitch, -2, 0, 3},
    };
    const auto base_volumes = baseline.volume_envelope.events;
    const auto base_pitches = baseline.pitch_envelope.events;

    auto disabled = baseline;
    disabled.pitch_modulation = {
        .enabled = false,
        .mode = ModulationMode::StepDown,
        .delay = 4,
        .depth = 80,
        .speed = 7,
        .roughness = -3,
    };
    disabled.volume_modulation = {
        .enabled = false,
        .mode = ModulationMode::StepUp,
        .delay = 8,
        .depth = 50,
        .speed = 9,
        .roughness = 2,
    };
    disabled.opll_tl_modulation.enabled = false;
    disabled.opll_fb_modulation.enabled = false;

    const auto baseline_mml = formatMgsCompositeEnvelope(baseline, 2);
    const auto disabled_mml = formatMgsCompositeEnvelope(disabled, 2);
    REQUIRE_EQ(baseline_mml.valid(), true);
    REQUIRE_EQ(disabled_mml.valid(), true);
    REQUIRE_EQ(disabled_mml.definition, baseline_mml.definition);
    REQUIRE_EQ(disabled_mml.body, baseline_mml.body);

    const TimbreNumberResolution numbers{};
    const auto baseline_programs = compileCompositeEnvelopes(baseline, numbers);
    const auto disabled_programs = compileCompositeEnvelopes(disabled, numbers);
    REQUIRE_EQ(disabled_programs.volume, baseline_programs.volume);
    REQUIRE_EQ(disabled_programs.pitch, baseline_programs.pitch);
    REQUIRE_EQ(disabled.volume_envelope.events, base_volumes);
    REQUIRE_EQ(disabled.pitch_envelope.events, base_pitches);
}

void testRuntimeSoftwareLfoWritesFrequencyDeltas() {
    RuntimeSession session(64, 256);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(session.setPsgToneNoise(0, 1, 0), true);
    mgstc::engine::SoftwareLfoSettings lfo;
    lfo.enabled = true;
    lfo.delay = 0;
    lfo.depth = 20;
    lfo.speed = 0;
    lfo.roughness = 8;
    REQUIRE_EQ(session.setTrackSoftwareLfo(0, lfo), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    std::optional<int> first_period;
    auto read_period = [](const auto& writes) -> std::optional<int> {
        int low = -1;
        int high = -1;
        for (const auto& write : writes) {
            if (write.chip != ChipId::Psg) {
                continue;
            }
            if (write.address == 0) {
                low = write.value;
            }
            if (write.address == 1) {
                high = write.value & 0x0F;
            }
        }
        if (low < 0 || high < 0) {
            return std::nullopt;
        }
        return (high << 8) | low;
    };
    first_period = read_period(session.writes());
    REQUIRE_EQ(first_period.has_value(), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    const auto second_period = read_period(session.writes());
    REQUIRE_EQ(second_period.has_value(), true);
    REQUIRE_EQ(*second_period != *first_period, true);
}

void testRuntimeWideLfoReplacesEnvelopePitch() {
    using namespace mgstc::engine;
    for (const std::uint8_t track : {std::uint8_t{0}, std::uint8_t{3}}) {
        RuntimeSession session(64, 256);
        REQUIRE_EQ(session.setSequenceEnvelope(track,
            {0x12, 10, 0x0F, 0x12, 20, 0x0F,
             0x12, 30, 0x0F, 0x12, 40, 0x0F}), true);
        REQUIRE_EQ(session.setTrackDetune(track, 7, 3), true);
        REQUIRE_EQ(session.setTrackKeyOffHang(track, 8), true);
        REQUIRE_EQ(session.setTrackSoftwareLfo(track,
            {.enabled = true, .depth = 20, .speed = 1,
             .roughness = 3, .extra_roughness = 5}), true);
        REQUIRE_EQ(session.queueNoteOn(track, 60), true);
        const auto periods = [&]() {
            std::vector<std::uint16_t> result;
            int low = -1;
            for (const auto& write : session.writes()) {
                if (write.track != track || write.reason != WriteReason::Frequency) {
                    continue;
                }
                if (write.address == 0) {
                    low = write.value;
                } else if (write.address == 1 && low >= 0) {
                    result.push_back(static_cast<std::uint16_t>(
                        low | (static_cast<unsigned>(write.value) << 8)));
                    low = -1;
                }
            }
            return result;
        };
        // C4: (3421 + @\3) >> 3 = 428. Track \7 applies only
        // initially. ENV deltas precede each same-tick @p replacement.
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().back(), std::uint16_t{411});
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().back(), std::uint16_t{391});
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods(), (std::vector<std::uint16_t>{361, 428}));
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().back(), std::uint16_t{388});
        // k release freezes ENV but keeps wide LFO phase running.
        REQUIRE_EQ(session.queueKeyOff(track), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods(), (std::vector<std::uint16_t>{429}));
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().empty(), true);
        // New key-on resets both the pre-shift word and LFO counters.
        REQUIRE_EQ(session.queueNoteOn(track, 72), true);
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().back(), std::uint16_t{197});
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods().back(), std::uint16_t{177});
        REQUIRE_EQ(session.processTick().ok(), true);
        REQUIRE_EQ(periods(), (std::vector<std::uint16_t>{147, 214}));
    }
}

void testRuntimeWideLfoPreservesRawPeriodAndZeroN4() {
    using namespace mgstc::engine;
    for (const std::uint8_t track : {std::uint8_t{0}, std::uint8_t{3}}) {
        for (const int note : {24, 108}) {
            for (const int extra : {1, 32767, -32768, -3421}) {
                RuntimeSession session(64, 256);
                REQUIRE_EQ(session.setSequenceEnvelope(track, {0x12, 10, 0x0F}), true);
                REQUIRE_EQ(session.setTrackSoftwareLfo(track,
                    {.enabled = true, .depth = 20, .roughness = 0,
                     .extra_roughness = extra}), true);
                REQUIRE_EQ(session.queueNoteOn(track, static_cast<std::uint8_t>(note)), true);
                REQUIRE_EQ(session.processTick().ok(), true);
                REQUIRE_EQ(session.processTick().ok(), true);
                int low = -1;
                int high = -1;
                for (const auto& write : session.writes()) {
                    if (write.track != track || write.reason != WriteReason::Frequency) {
                        continue;
                    }
                    if (write.address == 0) low = write.value;
                    if (write.address == 1) high = write.value;
                }
                REQUIRE_EQ(low >= 0 && high >= 0, true);
                // MGSDRV keeps full 16-bit output, including zero and high bits
                // beyond the chip's effective 12-bit period. No clamping.
                const auto expected = static_cast<std::uint16_t>(3421 + extra)
                    >> ((note - 24) / 12);
                REQUIRE_EQ(low | (high << 8), static_cast<int>(expected));
            }
        }
    }
}

void testUnusedSequenceEnvelopeIsOmittedWithoutReservingNumber() {
    using namespace mgstc::engine;
    auto composite = defaultCompositeTimbre();
    for (auto& layer : composite.layers) {
        layer.envelope_number = 7;
        layer.volume = 9;
        REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
        REQUIRE_EQ(formatMgsCompositeTrackSetup(layer).find("@e"),
                   std::string::npos);
        REQUIRE_EQ(formatMgsCompositeTrackPreview(layer).find("@e"),
                   std::string::npos);
    }
    REQUIRE_EQ(nextFreeEnvelopeNumber(composite), std::uint8_t{0});
    REQUIRE_EQ(validateCompositeTimbre(composite).valid(), true);
    const auto output = formatMgsComposite(composite);
    REQUIRE_EQ(output.valid(), true);
    REQUIRE_EQ(output.source.find("@e"), std::string::npos);
    const auto parsed = parseMgsComposite(output.source);
    REQUIRE_EQ(parsed.valid(), true);
    REQUIRE_EQ(parsed.timbre.layers.size(), 3U);
    for (const auto& layer : parsed.timbre.layers) {
        REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
        REQUIRE_EQ(layer.volume, std::uint8_t{9});
    }
    REQUIRE_EQ(formatMgsComposite(parsed.timbre).source.find("@e"),
               std::string::npos);

    auto& active = composite.layers.front();
    active.envelope_number = 0;
    active.volume_envelope.events.front().value = 10;
    REQUIRE_EQ(layerUsesSequenceEnvelope(active), true);
    REQUIRE_EQ(nextFreeEnvelopeNumber(composite), std::uint8_t{1});
    REQUIRE_EQ(formatMgsComposite(composite).source.find("@e0")
                   != std::string::npos, true);
    REQUIRE_EQ(formatMgsComposite(composite).source.find("@e7"),
               std::string::npos);

    auto layer = defaultCompositeTimbre().layers.front();
    layer.software_lfo.enabled = true; // Track h does not need @e.
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
    layer.pitch_envelope.events = {{
        .kind = EnvelopeEventKind::Pitch, .value = 1, .count = 3}};
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), true);
    layer.pitch_envelope.events.clear();
    layer.timbre_automation = {{
        .kind = EnvelopeEventKind::RegisterWrite, .value = 1,
        .secondary = 2, .count = 3}};
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), true);
    layer.timbre_automation.clear();
    layer.volume_envelope.rate.tone_mode = 2;
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), true);
    layer.volume_envelope.kind = EnvelopeKind::Rate;
    REQUIRE_EQ(layerUsesSequenceEnvelope(layer), false);
    REQUIRE_EQ(formatMgsCompositeTrackSetup(layer).find("@r")
                   != std::string::npos, true);
}

void testTrackSetupEnvelopeNumberAndPreKeyOnCommands() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers[0];
    layer.volume_envelope.events.front().value = 14;
    layer.envelope_number = 7;
    layer.key_off_hang = 12;
    layer.pitch_sweep.enabled = true;
    layer.pitch_sweep.value = 130;
    layer.software_lfo.enabled = false;
    const auto line = formatMgsCompositeTrackSetup(layer);
    REQUIRE_EQ(line.find(" k12") != std::string::npos, true);
    REQUIRE_EQ(line.find(" @e7") != std::string::npos, true);
    REQUIRE_EQ(line.find(" p130") != std::string::npos, true);
    REQUIRE_EQ(line.find(" h") == std::string::npos, true);

    auto opll = defaultCompositeTimbre().layers[2];
    opll.volume_envelope.events.front().value = 14;
    opll.envelope_number = 3;
    opll.opll_sustain = true;
    opll.key_off_hang = 9;
    opll.pitch_sweep.enabled = true;
    opll.pitch_sweep.value = 200;
    const auto opll_line = formatMgsCompositeTrackSetup(opll);
    REQUIRE_EQ(opll_line.find(" so") != std::string::npos, true);
    REQUIRE_EQ(opll_line.find(" @e3") != std::string::npos, true);
    REQUIRE_EQ(opll_line.find(" k") == std::string::npos, true);
    REQUIRE_EQ(opll_line.find(" p") == std::string::npos, true);

    auto composite = defaultCompositeTimbre();
    composite.layers[0].volume_envelope.events.front().value = 14;
    composite.layers[1].volume_envelope.events.front().value = 14;
    composite.layers[0].envelope_number = 4;
    composite.layers[1].envelope_number = 4;
    const auto collision = validateCompositeTimbre(composite);
    REQUIRE_EQ(collision.valid(), false);
    REQUIRE_EQ(collision.warnings.empty(), false);

    composite.layers[1].envelope_number = 5;
    composite.layers[1].key_off_hang = 3;
    composite.layers[1].pitch_sweep.enabled = true;
    composite.layers[1].pitch_sweep.value = 140;
    composite.layers[2].opll_sustain = true;
    CompositeTimbreLibrary library;
    const auto id = library.add(composite, 1);
    std::string error;
    auto loaded = CompositeTimbreLibrary::deserialize(
        library.serialize(), &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    const auto* found = loaded->find(id);
    REQUIRE_EQ(found != nullptr, true);
    REQUIRE_EQ(found->timbre.format_version, CompositeTimbre::kFormatVersion);
    REQUIRE_EQ(
        found->timbre.layers[1].key_off_hang, static_cast<std::uint8_t>(3));
    REQUIRE_EQ(found->timbre.layers[1].pitch_sweep.value, static_cast<std::uint8_t>(140));
    REQUIRE_EQ(found->timbre.layers[2].opll_sustain, true);
}

void testCompositeTrackPreviewChannelLabels() {
    using namespace mgstc::engine;
    const auto base = defaultCompositeTimbre().layers;
    const auto check = [&](TimbreSource source, int channel, char expected) {
        auto layer = base[source == TimbreSource::Psg ? 0
            : source == TimbreSource::Scc ? 1 : 2];
        layer.channel = static_cast<std::uint8_t>(channel);
        const auto text = formatMgsCompositeTrackPreview(layer);
        REQUIRE_EQ(text.empty(), false);
        REQUIRE_EQ(text.front(), expected);
    };
    for (int channel = 0; channel < 3; ++channel)
        check(TimbreSource::Psg, channel, static_cast<char>('1' + channel));
    for (int channel = 0; channel < 5; ++channel)
        check(TimbreSource::Scc, channel, static_cast<char>('4' + channel));
    check(TimbreSource::Opll, 0, '9');
    for (int channel = 1; channel < 9; ++channel)
        check(TimbreSource::Opll, channel, static_cast<char>('A' + channel - 1));
}

void testRuntimePitchSweepAndKeyOffHangAndOpllSustain() {
    using namespace mgstc::engine;
    RuntimeSession session(64, 256);
    REQUIRE_EQ(session.setSequenceEnvelope(0, {0x0F}), true);
    REQUIRE_EQ(session.setPsgToneNoise(0, 1, 0), true);
    PitchSweepSettings sweep;
    sweep.enabled = true;
    sweep.value = 140;
    REQUIRE_EQ(session.setTrackPitchSweep(0, sweep), true);
    REQUIRE_EQ(session.queueNoteOn(0, 60), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    auto read_period = [](const auto& writes) -> std::optional<int> {
        int low = -1;
        int high = -1;
        for (const auto& write : writes) {
            if (write.chip != ChipId::Psg) {
                continue;
            }
            if (write.address == 0) {
                low = write.value;
            }
            if (write.address == 1) {
                high = write.value & 0x0F;
            }
        }
        if (low < 0 || high < 0) {
            return std::nullopt;
        }
        return (high << 8) | low;
    };
    const auto first_period = read_period(session.writes());
    REQUIRE_EQ(first_period.has_value(), true);
    REQUIRE_EQ(session.processTick().ok(), true);
    const auto second_period = read_period(session.writes());
    REQUIRE_EQ(second_period.has_value(), true);
    REQUIRE_EQ(*second_period, *first_period + 60);

    auto last_psg_volume = [](const auto& writes) -> std::optional<int> {
        std::optional<int> value;
        for (const auto& write : writes) {
            if (write.chip == ChipId::Psg && write.address == 8) {
                value = write.value & 0x0F;
            }
        }
        return value;
    };

    std::uint8_t progress = 0;
    std::uint8_t volume = 15;
    REQUIRE_EQ(
        stepSequenceKeyOffDecay(0, progress, volume),
        KeyOffDecayWrite::Volume);
    REQUIRE_EQ(volume, static_cast<std::uint8_t>(0));
    progress = 0;
    volume = 15;
    REQUIRE_EQ(
        stepSequenceKeyOffDecay(1, progress, volume),
        KeyOffDecayWrite::Volume);
    REQUIRE_EQ(volume, static_cast<std::uint8_t>(14));
    progress = 0;
    volume = 15;
    REQUIRE_EQ(
        stepSequenceKeyOffDecay(2, progress, volume),
        KeyOffDecayWrite::None);
    REQUIRE_EQ(progress, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(volume, static_cast<std::uint8_t>(15));
    REQUIRE_EQ(
        stepSequenceKeyOffDecay(2, progress, volume),
        KeyOffDecayWrite::Volume);
    REQUIRE_EQ(volume, static_cast<std::uint8_t>(14));
    REQUIRE_EQ(progress, static_cast<std::uint8_t>(0));

    RuntimeSession immediate(64, 256);
    REQUIRE_EQ(immediate.setSequenceEnvelope(0, {0xEF, 200}), true);
    REQUIRE_EQ(immediate.setPsgToneNoise(0, 1, 0), true);
    REQUIRE_EQ(immediate.setPsgFixedVolume(0, 15), true);
    REQUIRE_EQ(immediate.setTrackKeyOffHang(0, 0), true);
    REQUIRE_EQ(immediate.queueNoteOn(0, 60), true);
    REQUIRE_EQ(immediate.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(immediate.writes()), std::optional<int>{15});
    REQUIRE_EQ(immediate.queueKeyOff(0), true);
    REQUIRE_EQ(immediate.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(immediate.writes()), std::optional<int>{0});
    REQUIRE_EQ(immediate.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(immediate.writes()), std::nullopt);

    RuntimeSession hang(64, 256);
    REQUIRE_EQ(hang.setSequenceEnvelope(0, {0xEF, 200}), true);
    REQUIRE_EQ(hang.setPsgToneNoise(0, 1, 0), true);
    REQUIRE_EQ(hang.setPsgFixedVolume(0, 15), true);
    REQUIRE_EQ(hang.setTrackKeyOffHang(0, 2), true);
    REQUIRE_EQ(hang.queueNoteOn(0, 60), true);
    REQUIRE_EQ(hang.processTick().ok(), true);
    REQUIRE_EQ(hang.queueKeyOff(0), true);
    REQUIRE_EQ(hang.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(hang.writes()), std::nullopt);
    REQUIRE_EQ(hang.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(hang.writes()), std::optional<int>{14});
    REQUIRE_EQ(hang.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(hang.writes()), std::nullopt);
    REQUIRE_EQ(hang.processTick().ok(), true);
    REQUIRE_EQ(last_psg_volume(hang.writes()), std::optional<int>{13});

    RuntimeSession opll(64, 256);
    REQUIRE_EQ(opll.setTrackOpllSustain(8, true), true);
    REQUIRE_EQ(opll.queueNoteOn(8, 60), true);
    REQUIRE_EQ(opll.processTick().ok(), true);
    bool saw_sustain = false;
    for (const auto& write : opll.writes()) {
        if (write.chip == ChipId::Opll
            && write.address == 0x20
            && (write.value & 0x20) != 0) {
            saw_sustain = true;
        }
    }
    REQUIRE_EQ(saw_sustain, true);
}

void testCompositeTimbreLibraryRoundTripAndRevision() {
    using namespace mgstc::engine;

    TimbreLibrary timbres;
    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "Library SCC";
    scc.scc_waveform[0] = 0x80;
    const auto scc_id = timbres.add(scc, 10);

    auto composite = defaultCompositeTimbre();
    composite.name = "Unicode Composite";
    composite.tags = {"lead", "layered"};
    composite.memo = "round-trip\nmemo";
    composite.layers[1].base_timbre =
        makeSavedTimbreReference(*timbres.find(scc_id));
    composite.layers[1].base_timbre->number_mode =
        TimbreNumberMode::Manual;
    composite.layers[1].base_timbre->manual_number =
        static_cast<std::uint8_t>(22);
    composite.layers[1].relative_semitones = -12;
    composite.layers[1].detune = -37;
    composite.layers[1].volume_envelope.events = {
        {
            .kind = EnvelopeEventKind::Volume,
            .value = 8,
            .count = 10,
            .automatic = true,
            .precise = true,
        },
    };
    composite.layers[1].pitch_envelope.events = {
        {
            .kind = EnvelopeEventKind::Pitch,
            .value = -5,
            .secondary = 7,
            .count = 12,
        },
    };
    composite.layers[1].envelope_timeline = {
        .length_counts = 4096,
        .loop_start_count = 128,
        .loop_end_count = 3072,
    };
    composite.layers[1].timbre_automation = {
        {
            .kind = EnvelopeEventKind::Timbre,
            .value = 17,
            .count = 30,
        },
    };

    CompositeTimbreLibrary library;
    const auto id = library.add(composite, 100);
    REQUIRE_EQ(id, static_cast<std::uint64_t>(1));
    REQUIRE_EQ(
        library.uniqueName(composite.name),
        std::string("Unicode Composite(1)"));

    const auto serialized = library.serialize();
    std::string error;
    auto loaded =
        CompositeTimbreLibrary::deserialize(serialized, &error);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(error.empty(), true);
    REQUIRE_EQ(loaded->entries().size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(loaded->find(id)->timbre, composite);
    REQUIRE_EQ(
        loaded->find(id)->revision,
        static_cast<std::uint32_t>(1));
    const auto revision_before_touch = loaded->find(id)->revision;
    REQUIRE_EQ(loaded->touch(id, 110), true);
    REQUIRE_EQ(
        loaded->find(id)->last_used_unix_seconds,
        static_cast<std::int64_t>(110));
    REQUIRE_EQ(
        loaded->find(id)->use_count,
        static_cast<std::uint32_t>(1));
    REQUIRE_EQ(loaded->find(id)->revision, revision_before_touch);

    auto renamed = composite;
    renamed.name = "Updated Composite";
    REQUIRE_EQ(loaded->update(id, renamed, 120), true);
    REQUIRE_EQ(
        loaded->find(id)->revision,
        static_cast<std::uint32_t>(2));
    REQUIRE_EQ(
        loaded->find(id)->created_unix_seconds,
        static_cast<std::int64_t>(100));
    REQUIRE_EQ(
        loaded->find(id)->updated_unix_seconds,
        static_cast<std::int64_t>(120));

    auto favorite_only = loaded->find(id)->timbre;
    favorite_only.favorite = true;
    REQUIRE_EQ(loaded->update(id, favorite_only, 121), true);
    REQUIRE_EQ(loaded->find(id)->timbre.favorite, true);
    REQUIRE_EQ(
        loaded->find(id)->revision,
        static_cast<std::uint32_t>(2));

    REQUIRE_EQ(
        CompositeTimbreLibrary::deserialize(
            "MGSTC_COMPOSITE_TIMBRE_LIBRARY\t3\r\n",
            &error)
            .has_value(),
        true);
    REQUIRE_EQ(
        CompositeTimbreLibrary::deserialize(
            "MGSTC_COMPOSITE_TIMBRE_LIBRARY\t3\r\n"
            "C\t1\t2\t3\t1\t0Z\r\n",
            &error)
            .has_value(),
        false);
}

void testCompositeLibraryDependencyIndexAndPropagation() {
    using namespace mgstc::engine;

    TimbreLibrary timbres;
    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "Shared SCC";
    scc.scc_waveform[0] = 1;
    const auto timbre_id = timbres.add(scc, 10);

    auto first = defaultCompositeTimbre();
    first.name = "First Composite";
    first.layers[1].base_timbre =
        makeSavedTimbreReference(*timbres.find(timbre_id));
    auto second = defaultCompositeTimbre();
    second.name = "Second Composite";
    second.layers[1].base_timbre =
        makeSavedTimbreReference(*timbres.find(timbre_id));
    second.layers.push_back(second.layers[1]);
    second.layers.back().name = "Second SCC Echo";
    second.layers.back().channel = 1;

    CompositeTimbreLibrary composites;
    const auto first_id = composites.add(first, 20);
    const auto second_id = composites.add(second, 21);
    const auto uses = composites.findTimbreUses(timbre_id);
    REQUIRE_EQ(uses.size(), static_cast<std::size_t>(3));
    REQUIRE_EQ(uses[0].composite_name, std::string("First Composite"));
    REQUIRE_EQ(uses[2].layer_name, std::string("Second SCC Echo"));

    auto replacement = *timbres.find(timbre_id);
    replacement.scc_waveform[0] = 0x7F;
    REQUIRE_EQ(timbres.update(timbre_id, replacement, 30), true);
    REQUIRE_EQ(
        composites.updateTimbreReferences(
            *timbres.find(timbre_id), 31),
        static_cast<std::size_t>(3));
    REQUIRE_EQ(
        composites.find(first_id)->revision,
        static_cast<std::uint32_t>(2));
    REQUIRE_EQ(
        composites.find(second_id)->revision,
        static_cast<std::uint32_t>(2));
    REQUIRE_EQ(
        composites.find(second_id)
            ->timbre.layers.back()
            .base_timbre
            ->revision,
        static_cast<std::uint32_t>(2));
    REQUIRE_EQ(
        composites.find(first_id)
            ->timbre.layers[1]
            .base_timbre
            ->scc_waveform[0],
        static_cast<std::uint8_t>(0x7F));
}

void testAdoptLibraryTimbreCopiesAndBreaksLink() {
    using namespace mgstc::engine;

    TimbreLibrary timbres;
    TimbreLibraryEntry scc;
    scc.category = TimbreCategory::Scc;
    scc.name = "Library SCC";
    scc.scc_waveform[0] = 0x11;
    scc.scc_waveform[31] = 0x22;
    const auto library_id = timbres.add(scc, 10);
    REQUIRE_EQ(isStandaloneLibraryTimbreId(library_id), true);

    auto composite = defaultCompositeTimbre();
    CompositeLayer seeded;
    seeded.source = TimbreSource::Scc;
    seedDefaultLayerTimbre(composite, seeded);
    REQUIRE_EQ(seeded.base_timbre.has_value(), true);
    REQUIRE_EQ(
        isStandaloneLibraryTimbreId(seeded.base_timbre->library_id), false);
    composite.layers[1] = std::move(seeded);

    auto adopted = adoptLibraryTimbre(composite, *timbres.find(library_id));
    REQUIRE_EQ(adopted.name, std::string("Library SCC"));
    REQUIRE_EQ(adopted.scc_waveform[0], static_cast<std::uint8_t>(0x11));
    REQUIRE_EQ(isStandaloneLibraryTimbreId(adopted.library_id), false);
    REQUIRE_EQ(adopted.library_id == library_id, false);
    REQUIRE_EQ(
        adopted.library_id == composite.layers[1].base_timbre->library_id,
        false);

    composite.layers[1].base_timbre = adopted;
    auto edited = adopted;
    edited.scc_waveform[0] = 0x7F;
    REQUIRE_EQ(replaceOwnedTimbreSnapshot(composite, edited), true);
    REQUIRE_EQ(
        composite.layers[1].base_timbre->scc_waveform[0],
        static_cast<std::uint8_t>(0x7F));
    REQUIRE_EQ(timbres.find(library_id)->scc_waveform[0], static_cast<std::uint8_t>(0x11));
}

void testPcKeyboardPhysicalLayoutAndOctaveSlide() {
    using mgstc::engine::pcKeyboardMidiNoteFromScanCode;

    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x2C, 4),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(60)});
    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x10, 4),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(72)});
    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x03, 4),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(73)});
    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x10, 5),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(84)});
    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x03, 5),
        std::optional<std::uint8_t>{
            static_cast<std::uint8_t>(85)});
    REQUIRE_EQ(
        pcKeyboardMidiNoteFromScanCode(0x01, 4).has_value(),
        false);
}

void testSequentialVoiceAllocatorPolyMonoAndStealing() {
    mgstc::engine::SequentialVoiceAllocator voices(3);
    const auto first = voices.noteOn(60);
    const auto second = voices.noteOn(64);
    const auto third = voices.noteOn(67);
    REQUIRE_EQ(first.channel, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(second.channel, static_cast<std::uint8_t>(1));
    REQUIRE_EQ(third.channel, static_cast<std::uint8_t>(2));
    REQUIRE_EQ(voices.activeVoiceCount(), static_cast<std::size_t>(3));

    const auto stolen = voices.noteOn(69);
    REQUIRE_EQ(stolen.channel, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(stolen.stolen_note, std::optional<std::uint8_t>{60});
    REQUIRE_EQ(voices.noteOff(64), std::optional<std::uint8_t>{1});
    REQUIRE_EQ(voices.noteOn(71).channel, static_cast<std::uint8_t>(1));

    voices.setPolyphonic(false);
    REQUIRE_EQ(voices.activeVoiceCount(), static_cast<std::size_t>(0));
    REQUIRE_EQ(voices.noteOn(72).channel, static_cast<std::uint8_t>(0));
    const auto mono_replacement = voices.noteOn(74);
    REQUIRE_EQ(mono_replacement.channel, static_cast<std::uint8_t>(0));
    REQUIRE_EQ(
        mono_replacement.stolen_note,
        std::optional<std::uint8_t>{72});
    REQUIRE_EQ(voices.noteOff(72).has_value(), false);
    REQUIRE_EQ(voices.noteOff(74), std::optional<std::uint8_t>{0});
}

#ifdef _WIN32
void testWasapiSinkConstructsWithoutOpeningDevice() {
    WasapiAudioSink sink;
    REQUIRE_EQ(sink.running(), false);
    REQUIRE_EQ(sink.masterVolumePercent(), std::uint32_t{100});
    sink.setMasterVolumePercent(37);
    REQUIRE_EQ(sink.masterVolumePercent(), std::uint32_t{37});
    sink.setMasterVolumePercent(101);
    REQUIRE_EQ(sink.masterVolumePercent(), std::uint32_t{100});
    mgstc::audio::AudioSinkStatus status{};
    REQUIRE_EQ(sink.pollStatus(status), false);
    sink.stop();
}
#endif

#include "tone_import_tests.inc.cpp"
#include "mamidi_recovery_tests.inc.cpp"
#include "mamidi_transition_tests.inc.cpp"
#include "mgs_command_conflict_tests.inc.cpp"


mgstc::app::HardwareControlResult waitForHardwareControl(
    mgstc::app::HardwareOutputControl& control) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        if (auto result = control.collect()) return std::move(*result);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Hardware control did not finish in the fixture window");
}

void testHardwareControlSingleFlightOwnsResultAndStorageFailure() {
    using namespace mgstc::app;
    auto host = std::make_unique<mgstc::engine::RealtimeEngineHost>();
    HardwareOutputControl control(*host);
    std::mutex mutex;
    std::condition_variable wake;
    bool entered = false, released = false;
    struct Release {
        std::mutex& mutex;
        std::condition_variable& wake;
        bool& released;
        ~Release() { { std::lock_guard lock(mutex); released = true; } wake.notify_all(); }
    } release{mutex, wake, released};
    HardwareControlRequest request;
    request.kind = HardwareControlRequest::Kind::Settings;
    request.settings.host = "127.0.0.1";
    request.settings.port = 39138;
    request.silence_seconds = 13;
    const auto admitted = control.request(request, [&](HardwareControlResult& result) {
        REQUIRE_EQ(result.host_accepted, true);
        REQUIRE_EQ(result.request.settings.port, std::uint16_t{39138});
        std::unique_lock lock(mutex);
        entered = true;
        wake.notify_all();
        if (!wake.wait_for(lock, std::chrono::seconds(3), [&] { return released; }))
            throw std::runtime_error("Fixture release was not delivered");
        throw std::runtime_error("fixture storage failure");
    });
    REQUIRE_EQ(admitted.status, HardwareRequestStatus::Accepted);
    request.settings.port = 1; // The worker must own the admitted value copy.
    {
        std::unique_lock lock(mutex);
        REQUIRE_EQ(wake.wait_for(lock, std::chrono::seconds(2), [&] { return entered; }), true);
    }
    REQUIRE_EQ(control.pending(), true);
    const auto start = std::chrono::steady_clock::now();
    for (int marker = 0; marker < 32; ++marker) {
        REQUIRE_EQ(control.collect().has_value(), false);
        REQUIRE_EQ(control.request(request).status, HardwareRequestStatus::RejectedBusy);
    }
    REQUIRE_EQ(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(250), true);
    {
        std::lock_guard lock(mutex);
        released = true;
    }
    wake.notify_all();
    const auto result = waitForHardwareControl(control);
    REQUIRE_EQ(result.id, admitted.id);
    REQUIRE_EQ(result.lifetime_id, control.lifetimeId());
    REQUIRE_EQ(result.host_accepted, true);
    REQUIRE_EQ(result.connection_succeeded, true); // Inactive local settings need no RPC.
    REQUIRE_EQ(result.request.settings.port, std::uint16_t{39138});
    REQUIRE_EQ(result.request.silence_seconds, 13);
    REQUIRE_EQ(result.storage_error, std::string("fixture storage failure"));
    REQUIRE_EQ(control.pending(), false);
    REQUIRE_EQ(control.collect().has_value(), false);
    const auto retry = control.request(request);
    REQUIRE_EQ(retry.status, HardwareRequestStatus::Accepted);
    REQUIRE_EQ(retry.id > admitted.id, true);
    REQUIRE_EQ(waitForHardwareControl(control).host_accepted, true);
    REQUIRE_EQ(control.shutdown().has_value(), false);
    REQUIRE_EQ(control.request(request).status, HardwareRequestStatus::RejectedClosing);
}

void testHardwareControlKeepsAcceptedSettingsOnConnectionFailureAndCloseWarning() {
    using namespace mgstc::app;
    using namespace mgstc::engine;
    RecoveryRpcServer mock(39139);
    auto host = std::make_unique<RealtimeEngineHost>();
    HardwareOutputControl control(*host);
    HardwareControlRequest settings;
    settings.kind = HardwareControlRequest::Kind::Settings;
    settings.settings = {.host = "127.0.0.1", .port = 39139};
    REQUIRE_EQ(control.request(settings).accepted(), true);
    REQUIRE_EQ(waitForHardwareControl(control).host_accepted, true);
    HardwareControlRequest mode;
    mode.kind = HardwareControlRequest::Kind::Mode;
    mode.hardware = true;
    REQUIRE_EQ(control.request(mode).status, HardwareRequestStatus::Accepted);
    REQUIRE_EQ(waitForHardwareControl(control).connection_succeeded, true);
    REQUIRE_EQ(control.request(mode).status, HardwareRequestStatus::AlreadyCurrent);

    auto edit = host->beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    auto* remote = dynamic_cast<MAmidiMemoSoundOutput*>(edit.engine->outputBackend());
    REQUIRE_EQ(remote != nullptr, true);
    REQUIRE_EQ(host->discardProgramEdit(edit), true);
    REQUIRE_EQ(remote->waitForIdle(2000), true);
    mock.fail.store(true, std::memory_order_release);
    REQUIRE_EQ(remote->enqueueChipAccess({11, 0, 8, 0}), true);
    const auto fail_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (host->hardwareOutputConnected() && std::chrono::steady_clock::now() < fail_deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE_EQ(host->hardwareOutputConnected(), false);
    mode.hardware = false;
    REQUIRE_EQ(control.request(mode).status, HardwareRequestStatus::Accepted);
    const auto released = waitForHardwareControl(control);
    REQUIRE_EQ(released.host_accepted, true);
    REQUIRE_EQ(released.actual_kind, SoundOutputKind::Emulator);
    REQUIRE_EQ(released.owned, false);
    REQUIRE_EQ(released.close_acknowledged, false);
    mock.fail.store(false, std::memory_order_release);

    mode.hardware = true;
    REQUIRE_EQ(control.request(mode).accepted(), true);
    REQUIRE_EQ(waitForHardwareControl(control).connection_succeeded, true);
    settings.settings.port = 39140; // No server: settings are still accepted and retained.
    bool saved = false;
    REQUIRE_EQ(control.request(settings, [&](HardwareControlResult& result) {
        saved = result.host_accepted && result.request.settings.port == 39140;
    }).accepted(), true);
    const auto failed_connection = waitForHardwareControl(control);
    REQUIRE_EQ(failed_connection.host_accepted, true);
    REQUIRE_EQ(failed_connection.connection_succeeded, false);
    REQUIRE_EQ(failed_connection.actual_kind, SoundOutputKind::MAmidiMemo);
    REQUIRE_EQ(failed_connection.owned, true);
    REQUIRE_EQ(saved, true);
    REQUIRE_EQ(failed_connection.request.settings.port, std::uint16_t{39140});
    REQUIRE_EQ(failed_connection.error.empty(), false);
    mode.hardware = false;
    REQUIRE_EQ(control.request(mode).accepted(), true);
    REQUIRE_EQ(waitForHardwareControl(control).host_accepted, true);
    mock.server.stop();
}

void testCompositeLoopPitchProfilesUseAbsoluteCountsAndRepeatDrift() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline.length_counts = 8;
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    editCompositeModulationAt(layer, CompositeModulationTarget::Pitch, 4, false) = {
        .enabled = true, .mode = ModulationMode::StepUp, .roughness = 1};
    editCompositeModulationAt(layer, CompositeModulationTarget::Pitch, 4, true) = {
        .enabled = true, .mode = ModulationMode::StepUp, .roughness = 3};
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    SequenceEnvelopeRuntime runtime(formatted.bytecode);
    runtime.resetForKeyOn();
    EventBuffer output(16);
    for (int tick = 0; tick <= 4; ++tick) {
        output.clear();
        REQUIRE_EQ(runtime.processTick(output), SequenceError::None);
    }
    REQUIRE_EQ(output.size(), std::size_t{3});
    REQUIRE_EQ(output.events()[0].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(output.events()[0].arg0, 4); // Four absolute key-on updates, not a reset at count 4.
    REQUIRE_EQ(output.events()[1].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(output.events()[1].arg0, 8); // Intermediate profile transition is retained.
    output.clear();
    REQUIRE_EQ(runtime.processTick(output), SequenceError::None);
    REQUIRE_EQ(output.events()[0].arg0, 3);
    layer.envelope_timeline.loop_start_count = 4;
    layer.envelope_timeline.loop_end_count = 8;
    const auto looped = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(looped.valid(), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::Pitch), true);
    REQUIRE_EQ(layer.modulation_profiles.size(), std::size_t{2});

    CompositeLayer disabled;
    disabled.envelope_timeline.length_counts = 65;
    disabled.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    disabled.pitch_modulation = {.enabled = true, .mode = ModulationMode::StepUp, .roughness = 2};
    editCompositeModulationAt(disabled, CompositeModulationTarget::Pitch, 64, false) = {};
    const auto negative = formatMgsCompositeEnvelope(disabled, 0);
    REQUIRE_EQ(negative.valid(), true);
    REQUIRE_EQ(negative.body.find("\\-127.\\-1") != std::string::npos, true);

    CompositeLayer prior;
    prior.envelope_timeline = {.length_counts = 8, .loop_start_count = 2, .loop_end_count = 8};
    prior.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    prior.pitch_modulation = {.enabled = true, .mode = ModulationMode::StepUp, .roughness = 1};
    editCompositeModulationAt(prior, CompositeModulationTarget::Pitch, 2, true) = {};
    clearCompositeLoop(prior);
    const auto flat = formatMgsCompositeEnvelope(prior, 0);
    REQUIRE_EQ(flat.valid(), true);
    REQUIRE_EQ(flat.body.find("\\1.\\-2") != std::string::npos, true);
}

void testCompositeLoopProfilesPreserveRegisterPackingAndIntermediateWrites() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.source = TimbreSource::Opll;
    layer.base_timbre = SavedTimbreReference{.library_id = 42,
        .source = TimbreSource::Opll, .number_mode = TimbreNumberMode::Manual,
        .manual_number = 15, .opll_registers = {0, 0, 0xC6, 0xD2, 0, 0, 0, 0}};
    layer.envelope_timeline = {.length_counts = 8, .loop_start_count = 2, .loop_end_count = 8};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 0xC4, .count = 2},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 0x44, .count = 2,
         .after_loop_start = true}};
    editCompositeRegisterAutoAt(layer, OpllRegisterAutoTarget::TotalLevel, 2, false) = {
        .mode = OpllRegisterAutoMode::FreeCurve, .start_count = 2, .free_curve = {10}};
    editCompositeRegisterAutoAt(layer, OpllRegisterAutoTarget::TotalLevel, 2, true) = {
        .mode = OpllRegisterAutoMode::FreeCurve, .start_count = 2, .free_curve = {20}};
    const auto initial = expandOpllLayerRegisterAutos(layer);
    REQUIRE_EQ(initial.size(), std::size_t{2});
    REQUIRE_EQ(initial[0].secondary, 0xCA);
    REQUIRE_EQ(initial[0].after_loop_start, false);
    REQUIRE_EQ(initial[1].secondary, 0x54);
    REQUIRE_EQ(initial[1].after_loop_start, true);
    const auto before = opllOriginalRegisterImageAt(layer, 2, nullptr, true, true, false);
    const auto after = opllOriginalRegisterImageAt(layer, 2, nullptr, true, true, true);
    REQUIRE_EQ(before.has_value(), true);
    REQUIRE_EQ(after.has_value(), true);
    REQUIRE_EQ((*before)[2], 0xCA);
    REQUIRE_EQ((*after)[2], 0x54);
    clearCompositeLoop(layer);
    const auto flattened = expandOpllLayerRegisterAutos(layer);
    REQUIRE_EQ(flattened.size(), std::size_t{2});
    REQUIRE_EQ(flattened[0].secondary, 0xCA);
    REQUIRE_EQ(flattened[1].secondary, 0x54);
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body.find("y2,196.y2,202.y2,68.y2,84") != std::string::npos, true);

    // An authored manual command after a generated profile slot must win.
    layer.register_auto_profiles.resize(1);
    const auto ordered = expandOpllLayerRegisterAutos(layer);
    const auto image = opllOriginalRegisterImageAt(layer, 2, nullptr, true, true, true, &ordered);
    REQUIRE_EQ(image.has_value(), true);
    REQUIRE_EQ((*image)[2], 0x44);
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::Timbre, .value = 3, .count = 2,
         .timbre_pick = TimbrePick::OpllRom, .after_loop_start = true},
        {.kind = EnvelopeEventKind::Timbre, .count = 2, .target_library_id = 42}};
    REQUIRE_EQ(opllRegisterAutoAvailableAt(layer, 2, false), true);
    REQUIRE_EQ(opllRegisterAutoAvailableAt(layer, 2, true), false);

    CompositeLayer stopped;
    stopped.source = TimbreSource::Opll;
    stopped.base_timbre = layer.base_timbre;
    stopped.envelope_timeline.length_counts = 4;
    stopped.opll_tl_modulation = {.enabled = true, .mode = ModulationMode::StepUp, .roughness = 2};
    editCompositeModulationAt(stopped, CompositeModulationTarget::TotalLevel, 2, true) = {};
    const auto disabled = expandOpllLayerRegisterAutos(stopped);
    REQUIRE_EQ(disabled.size(), std::size_t{3});
    REQUIRE_EQ(disabled[0].secondary, 0xC8);
    REQUIRE_EQ(disabled[1].secondary, 0xCA);
    REQUIRE_EQ(disabled[2].secondary, 0xC6);

    auto off_only = stopped;
    off_only.opll_tl_modulation = {};
    REQUIRE_EQ(expandOpllLayerRegisterAutos(off_only).empty(), true);
}

void testCompositePitchProfileLoopChecksGeneratedBodyDelta() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline = {.length_counts = 12, .loop_start_count = 4, .loop_end_count = 8};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    const ModulationParameters oscillate{
        .enabled = true, .mode = ModulationMode::Oscillate,
        .delay = 0, .depth = 1, .speed = 0, .roughness = 1};
    editCompositeModulationAt(layer, CompositeModulationTarget::Pitch, 4, true) = oscillate;
    const auto body_delta = [](const CompositeLayer& source) {
        const auto expanded = expandCompositeLayerModulations(source, nullptr, false);
        int sum = 0;
        for (const auto& event : expanded.pitch_envelope.events)
            if (event.kind == EnvelopeEventKind::Pitch
                && ((event.count > 4 && event.count < 8)
                    || (event.count == 4 && event.after_loop_start)))
                sum += event.value;
        return sum;
    };
    // Both profiles evaluate to zero at count 4, but the disabled prefix
    // omits the +1 update which closes the repeated Oscillate body.
    REQUIRE_EQ(modulationOffsetAtCount(oscillate, 4), 0);
    REQUIRE_EQ(body_delta(layer), -1);
    REQUIRE_EQ(compositeModulationLoopRepresentable(layer), false);
    const auto drifting = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(drifting.valid(), true);
    REQUIRE_EQ(compositeLoopEffectiveWaveformFirstPassOnly(
        layer, CompositeModulationTarget::Pitch), true);
    SequenceEnvelopeRuntime drifting_runtime(drifting.bytecode);
    drifting_runtime.resetForKeyOn();
    EventBuffer drifting_events(32);
    int inherited = 0;
    for (int tick = 0; tick < 20; ++tick) {
        drifting_events.clear();
        REQUIRE_EQ(drifting_runtime.processTick(drifting_events), SequenceError::None);
        for (const auto& event : drifting_events.events())
            if (event.kind == MeaningEventKind::FrequencyDelta) inherited += event.arg0;
        if (tick >= 7 && tick % 4 == 3) REQUIRE_EQ(inherited, -(tick - 3) / 4);
    }
    layer.modulation_profiles.front().parameters.roughness = -3;
    REQUIRE_EQ(body_delta(layer), 3);
    REQUIRE_EQ(compositeModulationLoopRepresentable(layer), false);

    // An aligned profile handoff remains representable. Verify several
    // runtime traversals against the continuous key-on clock, not only sum.
    layer.pitch_modulation = oscillate;
    layer.modulation_profiles.front().parameters = oscillate;
    REQUIRE_EQ(body_delta(layer), 0);
    REQUIRE_EQ(compositeModulationLoopRepresentable(layer), true);
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    SequenceEnvelopeRuntime runtime(formatted.bytecode);
    runtime.resetForKeyOn();
    EventBuffer output(32);
    int offset = 0;
    for (int tick = 0; tick < 24; ++tick) {
        output.clear();
        REQUIRE_EQ(runtime.processTick(output), SequenceError::None);
        for (const auto& event : output.events())
            if (event.kind == MeaningEventKind::FrequencyDelta) offset += event.arg0;
        REQUIRE_EQ(offset, modulationOffsetAtCount(oscillate, tick));
    }
    // A nonzero, steady Step body is intentional and must stay accepted.
    layer.pitch_modulation.mode = ModulationMode::StepUp;
    layer.modulation_profiles.front().parameters = layer.pitch_modulation;
    REQUIRE_EQ(body_delta(layer), 4);
    REQUIRE_EQ(compositeModulationLoopRepresentable(layer), true);
    REQUIRE_EQ(formatMgsCompositeEnvelope(layer, 0).valid(), true);
}

void testCompositeLoopEndOutsideWritesDoNotPackInsideAutos() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.source = TimbreSource::Opll;
    layer.base_timbre = SavedTimbreReference{.library_id = 42,
        .source = TimbreSource::Opll, .number_mode = TimbreNumberMode::Manual,
        .manual_number = 15, .opll_registers = {0, 0, 0xC6, 0xD2, 0, 0, 0, 0}};
    layer.envelope_timeline = {.length_counts = 8, .loop_start_count = 2, .loop_end_count = 4};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 0x46, .count = 4,
         .command_order = 1},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 3, .secondary = 0x22, .count = 4,
         .command_order = 2}};
    layer.register_auto_profiles = {
        {OpllRegisterAutoTarget::TotalLevel, 4, true,
         {.mode = OpllRegisterAutoMode::FreeCurve, .start_count = 4, .free_curve = {10}}, 3},
        {OpllRegisterAutoTarget::Feedback, 4, true,
         {.mode = OpllRegisterAutoMode::FreeCurve, .start_count = 4, .free_curve = {5}}, 4}};
    const auto inside_writes = [](const CompositeLayer& source) {
        auto events = expandOpllLayerRegisterAutos(source);
        std::erase_if(events, [](const auto& event) {
            return event.count != 4 || !event.after_loop_start;
        });
        return events;
    };
    const auto initial = inside_writes(layer);
    REQUIRE_EQ(initial.size(), std::size_t{2});
    REQUIRE_EQ(initial[0].secondary, 0xCA);
    REQUIRE_EQ(initial[1].secondary, 0xD5);
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    const auto tl_position = formatted.body.find("y2,202");
    const auto fb_position = formatted.body.find("y3,213");
    if (tl_position == std::string::npos || fb_position == std::string::npos)
        std::cerr << "loop-end auto body: " << formatted.body << '\n';
    REQUIRE_EQ(tl_position != std::string::npos, true);
    REQUIRE_EQ(fb_position > tl_position && fb_position < formatted.body.find(']'), true);
    REQUIRE_EQ(formatted.body.find("y2,70"), std::string::npos);
    REQUIRE_EQ(formatted.body.find("y3,34"), std::string::npos);

    // An unreachable ROM switch also must not suppress inside writes.
    layer.timbre_automation.push_back({.kind = EnvelopeEventKind::Timbre,
        .value = 3, .count = 4, .timbre_pick = TimbrePick::OpllRom});
    REQUIRE_EQ(inside_writes(layer), initial);
    // Inside writes still execute in their explicit order and affect the
    // shared bits of the following auto; no intermediate write is collapsed.
    layer.timbre_automation.push_back({.kind = EnvelopeEventKind::RegisterWrite,
        .value = 2, .secondary = 0x86, .count = 4,
        .after_loop_start = true, .command_order = 2});
    const auto changed = inside_writes(layer);
    REQUIRE_EQ(changed.size(), std::size_t{2});
    REQUIRE_EQ(changed[0].secondary, 0x8A);
    REQUIRE_EQ(changed[1].secondary, 0xD5);
    const auto ordered = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(ordered.valid(), true);
    const auto manual_position = ordered.body.find("y2,134");
    const auto changed_tl_position = ordered.body.find("y2,138");
    const auto changed_fb_position = ordered.body.find("y3,213");
    REQUIRE_EQ(manual_position != std::string::npos, true);
    REQUIRE_EQ(changed_tl_position > manual_position && changed_tl_position < changed_fb_position, true);
    REQUIRE_EQ(changed_fb_position < ordered.body.find(']'), true);
}

void testCompositeLoopProfileRoundTripAndLegacyPayload() {
    using namespace mgstc::engine;
    CompositeTimbre tone;
    tone.layers.emplace_back();
    auto& layer = tone.layers.front();
    layer.envelope_timeline.length_counts = 24;
    for (auto target : {CompositeModulationTarget::Pitch, CompositeModulationTarget::Volume,
                        CompositeModulationTarget::TotalLevel, CompositeModulationTarget::Feedback}) {
        auto& initial = editCompositeModulationAt(layer, target, 6, false);
        initial = {.enabled = true, .mode = ModulationMode::StepUp,
            .delay = 1, .depth = 2, .speed = 1, .roughness = 1};
        const auto initial_copy = initial;
        auto& repeated = editCompositeModulationAt(layer, target, 6, true);
        REQUIRE_EQ(repeated, initial_copy);
        repeated.roughness = 2;
        REQUIRE_EQ(compositeModulationAt(layer, target, 6, false).roughness, 1);
        REQUIRE_EQ(compositeModulationAt(layer, target, 6, true).roughness, 2);
        REQUIRE_EQ(compositeModulationAt(layer, target, 7).roughness, 2);
    }
    for (auto target : {OpllRegisterAutoTarget::TotalLevel, OpllRegisterAutoTarget::Feedback}) {
        editCompositeRegisterAutoAt(layer, target, 6, false) = {
            .mode = OpllRegisterAutoMode::FreeCurve, .start_count = 6,
            .free_curve = {1, 2, 3}};
        auto& repeated = editCompositeRegisterAutoAt(layer, target, 6, true);
        repeated.free_curve = {3, 2, 1};
    }
    REQUIRE_EQ(setCompositeLoopStart(layer, 6), true);
    clearCompositeLoop(layer);
    REQUIRE_EQ(layer.modulation_profiles.size(), std::size_t{8});
    REQUIRE_EQ(layer.register_auto_profiles.size(), std::size_t{4});
    const auto restored = deserializeCompositeSoundPayload(
        serializeCompositeSoundPayload(tone), kCompositeSoundPayloadVersion);
    REQUIRE_EQ(restored.has_value(), true);
    REQUIRE_EQ(restored->layers, tone.layers);
    const auto file = CompositeTimbreLibrary::serializeTimbreFile(tone, 1);
    const auto loaded = CompositeTimbreLibrary::deserializeTimbreFile(file);
    REQUIRE_EQ(loaded.has_value(), true);
    REQUIRE_EQ(loaded->layers, tone.layers);

    CompositeTimbre old;
    old.layers.emplace_back(); // No events or profile records in this fixture.
    auto old_payload = serializeCompositeSoundPayload(old);
    removeUnsetNoiseAuthoringFromSingleLayerFixture(old_payload);
    const auto previous_v6 = deserializeCompositeSoundPayload(old_payload, 6);
    REQUIRE_EQ(previous_v6.has_value(), true);
    REQUIRE_EQ(previous_v6->layers, old.layers);
    old_payload.erase(old_payload.size() - 21, 12); // Remove v24 profile/placement vector counts.
    const auto legacy = deserializeCompositeSoundPayload(old_payload, 5);
    REQUIRE_EQ(legacy.has_value(), true);
    REQUIRE_EQ(legacy->layers, old.layers);
    REQUIRE_EQ(legacy->layers.front().modulation_profiles.empty(), true);
    REQUIRE_EQ(legacy->layers.front().derived_command_placements.empty(), true);

    const auto empty = deserializeCompositeSoundPayload(
        serializeCompositeSoundPayload(old), kCompositeSoundPayloadVersion);
    REQUIRE_EQ(empty.has_value(), true);
    REQUIRE_EQ(empty->layers, old.layers);
    CompositeTimbre two;
    two.layers.emplace_back();
    auto& ordered = two.layers.front();
    ordered.register_auto_profiles = {
        {OpllRegisterAutoTarget::TotalLevel, 2, false,
         {.mode = OpllRegisterAutoMode::FreeCurve, .free_curve = {20}}, 2},
        {OpllRegisterAutoTarget::TotalLevel, 2, false,
         {.mode = OpllRegisterAutoMode::FreeCurve, .free_curve = {10}}, 1}};
    ordered.modulation_profiles = {
        {CompositeModulationTarget::Pitch, 2, false, {.roughness = 2}, 2},
        {CompositeModulationTarget::Pitch, 2, false, {.roughness = 1}, 1}};
    ordered.derived_command_placements = {{2, CompositeModulationTarget::Pitch, false, 3}};
    REQUIRE_EQ(compositeRegisterAutoAt(ordered, OpllRegisterAutoTarget::TotalLevel, 2).free_curve.front(), 20);
    REQUIRE_EQ(compositeModulationAt(ordered, CompositeModulationTarget::Pitch, 2).roughness, 2);
    REQUIRE_EQ(editCompositeModulationAt(ordered, CompositeModulationTarget::Pitch, 2, false).roughness, 2);
    REQUIRE_EQ(editCompositeRegisterAutoAt(ordered, OpllRegisterAutoTarget::TotalLevel, 2, false).free_curve.front(), 20);
    const auto pair = deserializeCompositeSoundPayload(
        serializeCompositeSoundPayload(two), kCompositeSoundPayloadVersion);
    REQUIRE_EQ(pair.has_value(), true);
    REQUIRE_EQ(pair->layers, two.layers);

    CompositeLayer joined;
    joined.envelope_timeline.length_counts = 8;
    joined.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    joined.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = -3, .count = 2, .command_order = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 4, .count = 3, .command_order = 1}};
    joined.modulation_profiles = {
        {CompositeModulationTarget::Pitch, 2, false, {.roughness = 1}, 3},
        {CompositeModulationTarget::Pitch, 3, false, {.roughness = 3}, 2}};
    const auto removed = editCompositeSteps(joined, CompositeStepEditLane::All, 3, -1, 65535);
    REQUIRE_EQ(removed.accepted, true);
    REQUIRE_EQ(removed.layer.pitch_envelope.events[0].count, std::uint32_t{2});
    REQUIRE_EQ(removed.layer.pitch_envelope.events[1].count, std::uint32_t{2});
    REQUIRE_EQ(removed.layer.pitch_envelope.events[0].command_order
        < removed.layer.pitch_envelope.events[1].command_order, true);
    REQUIRE_EQ(compositeModulationAt(removed.layer, CompositeModulationTarget::Pitch, 2).roughness, 3);
    const auto joined_format = formatMgsCompositeEnvelope(removed.layer, 0);
    REQUIRE_EQ(joined_format.valid(), true);
    REQUIRE_EQ(joined_format.body.find("\\-3.\\4") != std::string::npos, true);
    joined.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 10,
         .count = 6, .command_order = 9}};
    joined.modulation_profiles.push_back({CompositeModulationTarget::TotalLevel, 3, false,
        {.roughness = 1}, 7});
    joined.register_auto_profiles.push_back({OpllRegisterAutoTarget::Feedback, 4, false, {}, 8});
    joined.derived_command_placements = {{2, CompositeModulationTarget::TotalLevel, false, 6}};
    const auto pitch_only = editCompositeSteps(joined, CompositeStepEditLane::Pitch, 3, -1, 65535);
    REQUIRE_EQ(pitch_only.accepted, true);
    REQUIRE_EQ(pitch_only.layer.volume_envelope, joined.volume_envelope);
    REQUIRE_EQ(pitch_only.layer.timbre_automation, joined.timbre_automation);
    REQUIRE_EQ(pitch_only.layer.envelope_timeline, joined.envelope_timeline);
    REQUIRE_EQ(pitch_only.layer.modulation_profiles.back(), joined.modulation_profiles.back());
    REQUIRE_EQ(pitch_only.layer.register_auto_profiles, joined.register_auto_profiles);
    REQUIRE_EQ(pitch_only.layer.derived_command_placements, joined.derived_command_placements);
    REQUIRE_EQ(compositeModulationAt(pitch_only.layer, CompositeModulationTarget::Pitch, 2).roughness, 3);

    CompositeLayer legacy_join;
    legacy_join.source = TimbreSource::Opll;
    legacy_join.envelope_timeline.length_counts = 8;
    legacy_join.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    legacy_join.timbre_automation = {{.kind = EnvelopeEventKind::RegisterWrite,
        .value = 16, .secondary = 32, .count = 2}};
    legacy_join.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = -3, .count = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 4, .count = 3}};
    for (bool ordered : {false, true}) {
        auto edited = legacy_join;
        if (ordered) {
            edited.pitch_envelope.events[0].command_order = 1;
            edited.pitch_envelope.events[1].command_order = 2;
        }
        const auto joined_result = editCompositeSteps(edited, CompositeStepEditLane::Pitch, 3, -1, 65535);
        if (ordered) {
            REQUIRE_EQ(joined_result.accepted, false);
            REQUIRE_EQ(joined_result.layer, edited);
            REQUIRE_EQ(joined_result.error.empty(), false);
            continue;
        }
        REQUIRE_EQ(joined_result.accepted, true);
        REQUIRE_EQ(joined_result.layer.timbre_automation, edited.timbre_automation);
        if (!ordered) REQUIRE_EQ(joined_result.layer.pitch_envelope.events[0].command_order, std::uint32_t{0});
        const auto joined_output = formatMgsCompositeEnvelope(joined_result.layer, 0);
        REQUIRE_EQ(joined_output.valid(), true);
        REQUIRE_EQ(joined_output.body.find("\\-3.\\4.y16,32") != std::string::npos, true);
        SequenceEnvelopeRuntime joined_runtime(joined_output.bytecode);
        joined_runtime.resetForKeyOn();
        EventBuffer joined_buffer(16);
        for (int tick = 0; tick <= 2; ++tick) {
            joined_buffer.clear();
            REQUIRE_EQ(joined_runtime.processTick(joined_buffer), SequenceError::None);
        }
        REQUIRE_EQ(joined_buffer.events()[0].kind, MeaningEventKind::FrequencyDelta);
        REQUIRE_EQ(joined_buffer.events()[0].arg0, -3);
        REQUIRE_EQ(joined_buffer.events()[1].kind, MeaningEventKind::FrequencyDelta);
        REQUIRE_EQ(joined_buffer.events()[1].arg0, 4);
        REQUIRE_EQ(joined_buffer.events()[2].kind, MeaningEventKind::RegisterWrite);
    }
    auto body_volume = legacy_join;
    body_volume.envelope_timeline.loop_start_count = 2;
    body_volume.envelope_timeline.loop_end_count = 8;
    body_volume.volume_envelope.events.push_back({.kind = EnvelopeEventKind::Volume, .value = 9, .count = 2});
    const auto before_profile = formatMgsCompositeEnvelope(body_volume, 0);
    REQUIRE_EQ(before_profile.valid(), true);
    editCompositeModulationAt(body_volume, CompositeModulationTarget::Volume, 2, false) = {};
    REQUIRE_EQ(body_volume.modulation_profiles.back().after_loop_start, true);
    REQUIRE_EQ(formatMgsCompositeEnvelope(body_volume, 0).body, before_profile.body);
    auto inherited_auto = legacy_join;
    inherited_auto.timbre_automation.clear();
    inherited_auto.pitch_envelope.events[0].command_order = 1;
    inherited_auto.pitch_envelope.events[1].command_order = 2;
    inherited_auto.opll_tl_auto = {.mode = OpllRegisterAutoMode::FreeCurve,
        .start_count = 0, .free_curve = {1, 2, 3}};
    editCompositeRegisterAutoAt(inherited_auto, OpllRegisterAutoTarget::TotalLevel, 2, false) = {};
    const auto unsafe_join = editCompositeSteps(inherited_auto, CompositeStepEditLane::Pitch, 3, -1, 65535);
    REQUIRE_EQ(unsafe_join.accepted, false);
    REQUIRE_EQ(unsafe_join.layer, inherited_auto);
}

void testCompositeZeroTimeDefaultOrderAndExplicitOrder() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.source = TimbreSource::Psg;
    layer.volume = 15;
    layer.envelope_timeline = {.length_counts = 8, .loop_start_count = 2, .loop_end_count = 6};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 4, .count = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = -2, .count = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 2, .after_loop_start = true}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 9, .count = 2},
        {.kind = EnvelopeEventKind::Timbre, .value = 5, .count = 2},
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 1, .count = 2},
        {.kind = EnvelopeEventKind::Noise, .value = 3, .count = 2},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 3, .secondary = 11, .count = 2,
         .after_loop_start = true},
        {.kind = EnvelopeEventKind::Timbre, .value = 6, .count = 2, .after_loop_start = true},
        {.kind = EnvelopeEventKind::ToneNoiseMode, .value = 2, .count = 2, .after_loop_start = true},
        {.kind = EnvelopeEventKind::Noise, .value = 7, .count = 2, .after_loop_start = true}};
    const auto defaults = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(defaults.valid(), true);
    REQUIRE_EQ(defaults.body.find("n3./1.\\4.\\-2.@5.y2,9.[.n7./2.\\1.@6.y3,11")
        != std::string::npos, true);

    // Explicitly ordered commands retain their order before the default group.
    layer.timbre_automation[0].command_order = 1;
    layer.timbre_automation[2].command_order = 2;
    const auto mixed = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(mixed.valid(), true);
    REQUIRE_EQ(mixed.body.find("y2,9./1.n3.\\4.\\-2.@5.[.n7./2.\\1.@6.y3,11")
        != std::string::npos, true);
    SequenceEnvelopeRuntime runtime(mixed.bytecode);
    runtime.resetForKeyOn();
    EventBuffer events(32);
    for (int tick = 0; tick <= 2; ++tick) {
        events.clear();
        REQUIRE_EQ(runtime.processTick(events), SequenceError::None);
    }
    REQUIRE_EQ(events.events()[0].kind, MeaningEventKind::RegisterWrite);
    REQUIRE_EQ(events.events()[0].arg0, 2);
    REQUIRE_EQ(events.events()[1].kind, MeaningEventKind::ToneNoiseMode);
    REQUIRE_EQ(events.events()[2].kind, MeaningEventKind::Noise);
    REQUIRE_EQ(events.events()[3].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(events.events()[3].arg0, 4);
    REQUIRE_EQ(events.events()[4].arg0, -2);
    // Outside an actual loop anchor the stored side flag is dormant.
    layer.envelope_timeline.loop_start_count.reset();
    layer.envelope_timeline.loop_end_count.reset();
    layer.timbre_automation[0].command_order = 0;
    layer.timbre_automation[2].command_order = 0;
    // Keep one restricted command of each kind at this ordinary count.
    layer.timbre_automation.resize(5);
    const auto ordinary = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(ordinary.valid(), true);
    REQUIRE_EQ(ordinary.body.find("n3./1.\\4.\\-2.\\1.@5.y2,9.y3,11")
        != std::string::npos, true);

    CompositeLayer imported;
    std::vector<std::string> issues;
    REQUIRE_EQ(parseMgsSequenceBody(",,f.y2,20.\\10.@5.\\-2.f", imported, issues), true);
    REQUIRE_EQ(issues.empty(), true);
    const auto preserved = formatMgsCompositeEnvelope(imported, 0);
    REQUIRE_EQ(preserved.valid(), true);
    REQUIRE_EQ(preserved.body.find("y2,20.\\10.@5.\\-2") != std::string::npos, true);
}

void testCompositeLoopFlattenRetainsMixedCommandExecutionOrder() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline = {.length_counts = 8, .loop_start_count = 2, .loop_end_count = 8};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 20, .count = 2},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 10, .count = 2,
         .after_loop_start = true}};
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = -3, .count = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 2, .after_loop_start = true}};
    clearCompositeLoop(layer);
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body.find("\\-3.y2,20.\\3.y2,10") != std::string::npos, true);
    SequenceEnvelopeRuntime runtime(formatted.bytecode);
    runtime.resetForKeyOn();
    EventBuffer buffer(16);
    for (int tick = 0; tick <= 2; ++tick) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
    }
    REQUIRE_EQ(buffer.size(), std::size_t{5}); // Four commands, then held volume.
    REQUIRE_EQ(buffer.events()[0].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(buffer.events()[0].arg0, -3);
    REQUIRE_EQ(buffer.events()[1].kind, MeaningEventKind::RegisterWrite);
    REQUIRE_EQ(buffer.events()[1].arg1, 20);
    REQUIRE_EQ(buffer.events()[2].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(buffer.events()[2].arg0, 3);
    REQUIRE_EQ(buffer.events()[3].kind, MeaningEventKind::RegisterWrite);
    REQUIRE_EQ(buffer.events()[3].arg1, 10);
}

void testCompositeLoopEndRetainsMixedCommandExecutionOrder() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline = {.length_counts = 8, .loop_start_count = 0, .loop_end_count = 4};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 4,
         .after_loop_start = true, .command_order = 1}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 0, .secondary = 10, .count = 4,
         .after_loop_start = true, .command_order = 2},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 0, .secondary = 20, .count = 4,
         .command_order = 3}};
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body.find("\\3.y0,10.]") != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("y0,20"), std::string::npos);
    SequenceEnvelopeRuntime runtime(formatted.bytecode);
    runtime.resetForKeyOn();
    EventBuffer buffer(16);
    for (int tick = 0; tick <= 4; ++tick) {
        buffer.clear();
        REQUIRE_EQ(runtime.processTick(buffer), SequenceError::None);
    }
    REQUIRE_EQ(buffer.size(), std::size_t{3});
    REQUIRE_EQ(buffer.events()[0].kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(buffer.events()[1].kind, MeaningEventKind::RegisterWrite);
    REQUIRE_EQ(buffer.events()[2].kind, MeaningEventKind::Volume);
    // Data without explicit ordinals uses the default kind order.
    layer.pitch_envelope.events[0].command_order = 0;
    layer.timbre_automation[0].command_order = 0;
    const auto legacy = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(legacy.valid(), true);
    REQUIRE_EQ(legacy.body.find("\\3.y0,10.]") != std::string::npos, true);
    REQUIRE_EQ(legacy.body.find("y0,20"), std::string::npos);
}

void testCompositeLoopRangeMovesEndCommandsInsideAndPreservesOrder() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline = {.length_counts = 12, .loop_start_count = 2, .loop_end_count = 8};
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    layer.pitch_envelope.events = {{.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 6}};
    REQUIRE_EQ(setCompositeLoopEnd(layer, 6), true);
    REQUIRE_EQ(layer.pitch_envelope.events.front().after_loop_start, true);
    const auto shortened = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(shortened.valid(), true);
    REQUIRE_EQ(shortened.body.find("\\3.]" ) != std::string::npos, true);
    SequenceEnvelopeRuntime runtime(shortened.bytecode);
    runtime.resetForKeyOn();
    EventBuffer output(16);
    for (int tick = 0; tick <= 6; ++tick) {
        output.clear();
        REQUIRE_EQ(runtime.processTick(output), SequenceError::None);
    }
    REQUIRE_EQ(output.events().front().kind, MeaningEventKind::FrequencyDelta);
    REQUIRE_EQ(output.events().front().arg0, 3);
    const auto unchanged = layer;
    REQUIRE_EQ(setCompositeLoopEnd(layer, 2), false);
    REQUIRE_EQ(setCompositeLoopRange(layer, 5, 13), false);
    REQUIRE_EQ(layer, unchanged);

    CompositeLayer moved;
    moved.envelope_timeline = {.length_counts = 12, .loop_start_count = 2, .loop_end_count = 8};
    moved.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
    moved.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 1, .count = 2,
         .after_loop_start = true, .command_order = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 8,
         .after_loop_start = true, .command_order = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 5, .count = 10}};
    moved.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 0, .secondary = 20, .count = 2,
         .command_order = 1},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 0, .secondary = 40, .count = 8,
         .command_order = 1},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 0, .secondary = 50, .count = 10}};
    REQUIRE_EQ(setCompositeLoopRange(moved, 4, 10), true);
    REQUIRE_EQ(moved.pitch_envelope.events.back().after_loop_start, true);
    REQUIRE_EQ(moved.timbre_automation.back().after_loop_start, true);
    const auto formatted = formatMgsCompositeEnvelope(moved, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.body.find("y0,20.\\1" ) != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("\\3.y0,40" ) != std::string::npos, true);
    REQUIRE_EQ(formatted.body.find("\\5.y0,50.]" ) != std::string::npos, true);
    // Choosing the existing endpoints preserves deliberate outside settings.
    moved.pitch_envelope.events.back().after_loop_start = false;
    const auto reselected = moved;
    REQUIRE_EQ(setCompositeLoopRange(moved, 4, 10), true);
    REQUIRE_EQ(moved, reselected);

    // Side flags at an ordinary destination do not override explicit order.
    // Both start and end moves must retain every intermediate write.
    for (bool move_start : {false, true}) {
        CompositeLayer destination;
        destination.envelope_timeline = {.length_counts = 12, .loop_start_count = 2, .loop_end_count = 8};
        destination.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15}};
        destination.timbre_automation = {
            {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 16,
             .count = 6, .after_loop_start = move_start, .command_order = 1},
            {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 32,
             .count = 6, .after_loop_start = !move_start, .command_order = 2}};
        REQUIRE_EQ(move_start ? setCompositeLoopStart(destination, 6)
                             : setCompositeLoopEnd(destination, 6), true);
        const auto ordered = formatMgsCompositeEnvelope(destination, 0);
        REQUIRE_EQ(ordered.valid(), true);
        REQUIRE_EQ(ordered.body.find("y2,16.y2,32") != std::string::npos, true);
        destination.envelope_timeline = {.length_counts = 12, .loop_start_count = 2, .loop_end_count = 8};
        destination.timbre_automation = {
            {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 32,
             .count = 6, .after_loop_start = true},
            {.kind = EnvelopeEventKind::RegisterWrite, .value = 2, .secondary = 16, .count = 6}};
        REQUIRE_EQ(formatMgsCompositeEnvelope(destination, 0).body.find("y2,32.y2,16") != std::string::npos, true);
        REQUIRE_EQ(move_start ? setCompositeLoopStart(destination, 6)
                             : setCompositeLoopEnd(destination, 6), true);
        REQUIRE_EQ(formatMgsCompositeEnvelope(destination, 0).body.find("y2,32.y2,16") != std::string::npos, true);
    }
}

void testCompositeLoopEditingPreservesEveryCommandAndZone() {
    using namespace mgstc::engine;
    CompositeLayer layer;
    layer.envelope_timeline.length_counts = 12;
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 8, .count = 2,
         .after_loop_start = true},
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 2}};
    layer.pitch_envelope.events = {
        {.kind = EnvelopeEventKind::Pitch, .value = 3, .count = 2,
         .after_loop_start = true},
        {.kind = EnvelopeEventKind::Pitch, .value = -3, .count = 2},
        {.kind = EnvelopeEventKind::Pitch, .value = 4, .count = 5},
        {.kind = EnvelopeEventKind::Pitch, .value = -4, .count = 5}};
    layer.timbre_automation = {
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2,
         .secondary = 10, .count = 2, .after_loop_start = true},
        {.kind = EnvelopeEventKind::RegisterWrite, .value = 2,
         .secondary = 20, .count = 2}};
    REQUIRE_EQ(setCompositeLoopStart(layer, 2), true);
    REQUIRE_EQ(layer.envelope_timeline.loop_end_count,
        std::optional<std::uint32_t>{12});
    layer.pitch_envelope.events[1].after_loop_start = false;
    layer.timbre_automation[1].after_loop_start = false;
    layer.volume_envelope.events[1].after_loop_start = false;
    // Clicking the same start never destroys independently edited zones.
    const auto unchanged = layer;
    REQUIRE_EQ(setCompositeLoopStart(layer, 2), true);
    REQUIRE_EQ(layer, unchanged);
    REQUIRE_EQ(setCompositeLoopStart(layer, 12), false);
    REQUIRE_EQ(layer, unchanged);
    REQUIRE_EQ(setCompositeLoopStart(layer, 5), true);
    REQUIRE_EQ(layer.pitch_envelope.events.size(), std::size_t{4});
    REQUIRE_EQ(layer.pitch_envelope.events[0].value, -3);
    REQUIRE_EQ(layer.pitch_envelope.events[1].value, 3);
    REQUIRE_EQ(layer.pitch_envelope.events[0].after_loop_start, false);
    REQUIRE_EQ(layer.pitch_envelope.events[2].after_loop_start, true);
    REQUIRE_EQ(layer.pitch_envelope.events[3].after_loop_start, true);
    REQUIRE_EQ(layer.timbre_automation[0].secondary, 20);
    REQUIRE_EQ(layer.timbre_automation[1].secondary, 10);
    REQUIRE_EQ(layer.volume_envelope.events.size(), std::size_t{2});
    REQUIRE_EQ(layer.volume_envelope.events[0].value, 15);
    REQUIRE_EQ(layer.volume_envelope.events[1].value, 8);
    layer.pitch_envelope.events[3].after_loop_start = false;
    CompositeTimbre timbre;
    timbre.layers.push_back(layer);
    const auto payload = serializeCompositeSoundPayload(timbre);
    const auto restored = deserializeCompositeSoundPayload(
        payload, kCompositeSoundPayloadVersion);
    REQUIRE_EQ(restored.has_value(), true);
    REQUIRE_EQ(restored->layers.front(), layer);
    clearCompositeLoop(layer);
    REQUIRE_EQ(layer.envelope_timeline.loop_start_count.has_value(), false);
    REQUIRE_EQ(layer.envelope_timeline.loop_end_count.has_value(), false);
    REQUIRE_EQ(layer.pitch_envelope.events[2].value, -4);
    REQUIRE_EQ(layer.pitch_envelope.events[3].value, 4);
    REQUIRE_EQ(layer.timbre_automation.size(), std::size_t{2});
    for (const auto& event : layer.pitch_envelope.events)
        REQUIRE_EQ(event.after_loop_start, false);
    layer.envelope_timeline.loop_start_count = 5;
    REQUIRE_EQ(setCompositeLoopStart(layer, 5), true);
    REQUIRE_EQ(layer.envelope_timeline.loop_end_count,
        std::optional<std::uint32_t>{12});
}

std::string readBinaryFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(
        std::istreambuf_iterator<char>(input),
        std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> testFurnaceWaveFile(
    int width,
    int maximum,
    const std::vector<int>& samples) {
    std::vector<std::uint8_t> bytes;
    const char magic[] = "-Furnace waveta-";
    bytes.insert(bytes.end(), magic, magic + 16);
    const auto push16 = [&](int value) {
        bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    };
    const auto push32 = [&](int value) {
        push16(value);
        push16(value >> 16);
    };
    push16(232);
    push16(0);
    bytes.insert(bytes.end(), {'W', 'A', 'V', 'E'});
    const auto size_at = bytes.size();
    push32(0);
    const auto payload_at = bytes.size();
    bytes.push_back(0);
    push32(width);
    push32(0);
    push32(maximum);
    for (const int sample : samples) {
        push32(sample);
    }
    const int size = static_cast<int>(bytes.size() - payload_at);
    bytes[size_at] = static_cast<std::uint8_t>(size & 0xFF);
    bytes[size_at + 1] = static_cast<std::uint8_t>((size >> 8) & 0xFF);
    bytes[size_at + 2] = static_cast<std::uint8_t>((size >> 16) & 0xFF);
    bytes[size_at + 3] = static_cast<std::uint8_t>((size >> 24) & 0xFF);
    return bytes;
}

void testFurnaceWaveListByteCountBoundaries() {
    using namespace mgstc::engine;
    TimbreLibraryEntry entry;
    entry.category = TimbreCategory::Opll;
    entry.name = "WL count";
    entry.opll_registers = encodeOpllPatch(defaultOpllPatch());
    const auto exported = exportFurnaceInstruments(entry);
    REQUIRE_EQ(exported.files.size(), std::size_t{1});
    const auto wave_file = writeFurnaceWavetable("WL", SccWaveform{});
    REQUIRE_EQ(wave_file.size() > 20, true);
    struct Fixture {
        std::vector<std::uint8_t> bytes;
        std::size_t count_at{};
        std::size_t pointers_at{};
        std::size_t list_end{};
    };
    const auto fixture = [&](std::uint8_t count) {
        Fixture value{exported.files[0].bytes};
        value.bytes.insert(value.bytes.end(), {'W', 'L'});
        appendU16(value.bytes, static_cast<std::uint16_t>(1 + 5 * count));
        value.count_at = value.bytes.size();
        value.bytes.push_back(count);
        for (int index = 0; index < count; ++index) {
            value.bytes.push_back(static_cast<std::uint8_t>(index + 1));
        }
        value.pointers_at = value.bytes.size();
        for (int index = 0; index < count; ++index) appendU32(value.bytes, 0);
        value.list_end = value.bytes.size();
        value.bytes.insert(value.bytes.end(), {'E', 'N'});
        const auto wave_at = static_cast<std::uint32_t>(value.bytes.size());
        value.bytes.insert(value.bytes.end(), wave_file.begin() + 20, wave_file.end());
        for (int index = 0; index < count; ++index) {
            for (std::size_t byte = 0; byte < 4; ++byte) {
                value.bytes[value.pointers_at + static_cast<std::size_t>(index) * 4 + byte]
                    = static_cast<std::uint8_t>(wave_at >> (byte * 8));
            }
        }
        return value;
    };
    for (const auto count : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{255}}) {
        const auto input = fixture(count);
        const auto result = importFurnaceTones(input.bytes, "wl.fui");
        REQUIRE_EQ(result.valid(), true);
        REQUIRE_EQ(result.candidates.size(), std::size_t{1});
        REQUIRE_EQ(encodeOpllPatch(std::get<OpllPatchParameters>(result.candidates[0].data)),
            entry.opll_registers);
    }
    const auto rejected = [](const std::vector<std::uint8_t>& bytes) {
        const auto result = importFurnaceTones(bytes, "cut-wl.fui");
        REQUIRE_EQ(result.valid(), false);
        REQUIRE_EQ(result.candidates.empty(), true);
    };
    auto missing_count = fixture(0);
    missing_count.bytes.resize(missing_count.count_at);
    rejected(missing_count.bytes);
    auto missing_pointer = fixture(255);
    missing_pointer.bytes.resize(missing_pointer.list_end - 1);
    rejected(missing_pointer.bytes);
    auto invalid_pointer = fixture(255);
    std::fill_n(invalid_pointer.bytes.begin()
        + static_cast<std::ptrdiff_t>(invalid_pointer.pointers_at + 254 * 4), 4, 0xFF);
    rejected(invalid_pointer.bytes);
    auto short_wave = fixture(255);
    short_wave.bytes.pop_back();
    rejected(short_wave.bytes);
}

void testFurnaceWavetableAndInstrumentExchange() {
    using namespace mgstc::engine;
    SccWaveform wave{};
    for (std::size_t index = 0; index < wave.size(); ++index) {
        wave[index] = static_cast<std::int8_t>(
            static_cast<int>(index) * 8 - 128);
    }
    wave[0] = -128;
    wave[16] = 0;
    wave[31] = 127;
    const auto written = writeFurnaceWavetable("Saw", wave);
    const auto restored = importFurnaceTones(written, "Saw.fuw");
    REQUIRE_EQ(restored.valid(), true);
    REQUIRE_EQ(restored.candidates.size(), std::size_t{1});
    REQUIRE_EQ(restored.candidates[0].furnace_wave_converted, false);
    REQUIRE_EQ(std::get<SccWaveform>(restored.candidates[0].data), wave);

    std::vector<int> coarse(8);
    for (int index = 0; index < 8; ++index) {
        coarse[static_cast<std::size_t>(index)] = 10 + index * 20;
    }
    const auto short_wave = importFurnaceTones(
        testFurnaceWaveFile(8, 255, coarse), "coarse.fuw");
    REQUIRE_EQ(short_wave.candidates.size(), std::size_t{1});
    REQUIRE_EQ(short_wave.candidates[0].furnace_wave_converted, true);
    const auto& short_samples = std::get<SccWaveform>(short_wave.candidates[0].data);
    for (int index = 0; index < 32; ++index) {
        const int source = coarse[static_cast<std::size_t>((index * 8) / 32)];
        REQUIRE_EQ(static_cast<int>(short_samples[static_cast<std::size_t>(index)]), source - 128);
    }

    std::vector<int> long_wave(64);
    for (int index = 0; index < 64; ++index) {
        long_wave[static_cast<std::size_t>(index)] = index;
    }
    const auto decimated = importFurnaceTones(
        testFurnaceWaveFile(64, 255, long_wave), "long.fuw");
    const auto& decimated_samples = std::get<SccWaveform>(decimated.candidates[0].data);
    for (int index = 0; index < 32; ++index) {
        REQUIRE_EQ(
            static_cast<int>(decimated_samples[static_cast<std::size_t>(index)]),
            long_wave[static_cast<std::size_t>(index * 2)] - 128);
        if (index > 0) {
            const int previous = decimated_samples[static_cast<std::size_t>(index - 1)];
            const int current = decimated_samples[static_cast<std::size_t>(index)];
            REQUIRE_EQ(current - previous == 1, false);
        }
    }

    const auto bad = importFurnaceTones(std::vector<std::uint8_t>{'F', 'I', 'N', 'S'}, "x.fui");
    REQUIRE_EQ(bad.candidates.empty(), true);
    REQUIRE_EQ(bad.valid(), false);
    auto truncated = testFurnaceWaveFile(32, 255, std::vector<int>(32, 128));
    truncated.resize(20);
    REQUIRE_EQ(importFurnaceTones(truncated, "cut.fuw").candidates.empty(), true);

    TimbreLibraryEntry opll;
    opll.category = TimbreCategory::Opll;
    opll.name = "Flute";
    opll.opll_registers = encodeOpllPatch([] {
        auto patch = defaultOpllPatch();
        patch.feedback = 5;
        patch.modulator.total_level = 20;
        patch.modulator.amplitude_modulation = true;
        patch.modulator.sustained_tone = true;
        patch.carrier.pitch_modulation = true;
        patch.carrier.waveform = true;
        patch.modulator.waveform = true;
        return patch;
    }());
    const auto fui = exportFurnaceInstruments(opll);
    REQUIRE_EQ(fui.files.size(), std::size_t{1});
    const auto opll_back = importFurnaceTones(fui.files[0].bytes, "Flute.fui");
    REQUIRE_EQ(opll_back.candidates.size(), std::size_t{1});
    REQUIRE_EQ(opll_back.candidates[0].type, ImportedToneType::Opll);
    REQUIRE_EQ(
        encodeOpllPatch(std::get<OpllPatchParameters>(opll_back.candidates[0].data)),
        opll.opll_registers);

    auto rom = defaultCompositeTimbre();
    rom.name = "Rom";
    rom.layers.resize(1);
    rom.layers[0].source = TimbreSource::Opll;
    rom.layers[0].name = "Rom";
    rom.layers[0].base_timbre.reset();
    rom.layers[0].base_opll_rom = 4;
    rom.layers[0].opll_sustain = true;
    const auto rom_file = exportFurnaceInstruments(rom);
    const auto rom_back = importFurnaceTones(rom_file.files[0].bytes, "Rom.fui");
    REQUIRE_EQ(rom_back.candidates[0].type, ImportedToneType::Composite);
    const auto& rom_timbre = std::get<CompositeTimbre>(rom_back.candidates[0].data);
    REQUIRE_EQ(rom_timbre.layers[0].base_opll_rom.has_value(), true);
    REQUIRE_EQ(*rom_timbre.layers[0].base_opll_rom, std::uint8_t{4});
    REQUIRE_EQ(rom_timbre.layers[0].opll_sustain, true);

    std::vector<std::uint8_t> drums{'F', 'I', 'N', 'S'};
    const auto push16 = [&](std::vector<std::uint8_t>& out, int value) {
        out.push_back(static_cast<std::uint8_t>(value & 0xFF));
        out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    };
    push16(drums, 232);
    push16(drums, 13);
    drums.insert(drums.end(), {'F', 'M'});
    push16(drums, 21);
    drums.push_back(2);
    drums.push_back(0);
    drums.push_back(0);
    drums.push_back(16);
    drums.push_back(0);
    drums.insert(drums.end(), 16, 0);
    const auto drum_result = importFurnaceTones(drums, "drum.fui");
    REQUIRE_EQ(drum_result.candidates.empty(), true);
    REQUIRE_EQ(drum_result.errors.empty(), false);

    std::vector<std::uint8_t> adsr = fui.files[0].bytes;
    std::vector<std::uint8_t> macro;
    const auto push_macro16 = [](std::vector<std::uint8_t>& out, int value) {
        out.push_back(static_cast<std::uint8_t>(value & 0xFF));
        out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    };
    push_macro16(macro, 8);
    macro.insert(macro.end(), {0, 2, 255, 255, 0, 0x02, 0, 1, 1, 2});
    adsr.insert(adsr.end(), {'M', 'A'});
    push_macro16(adsr, static_cast<int>(macro.size()));
    adsr.insert(adsr.end(), macro.begin(), macro.end());
    const auto adsr_result = importFurnaceTones(adsr, "adsr.fui");
    REQUIRE_EQ(adsr_result.candidates.size(), std::size_t{1});
    REQUIRE_EQ(adsr_result.candidates[0].warnings.empty(), false);

    const auto installed = std::filesystem::path(
        "C:/Program Files/Furnace/instruments/OPLL/Soft_Flute.fui");
    std::error_code error;
    if (std::filesystem::exists(installed, error)) {
        std::ifstream input(installed, std::ios::binary);
        const std::istreambuf_iterator<char> begin(input);
        const std::istreambuf_iterator<char> end;
        const std::vector<std::uint8_t> file(begin, end);
        const auto live = importFurnaceTones(file, "Soft_Flute.fui");
        REQUIRE_EQ(live.candidates.size(), std::size_t{1});
        REQUIRE_EQ(live.candidates[0].type, ImportedToneType::Composite);
        const auto& live_timbre = std::get<CompositeTimbre>(live.candidates[0].data);
        REQUIRE_EQ(*live_timbre.layers[0].base_opll_rom, std::uint8_t{7});
    }

    std::vector<std::uint8_t> tl_macro;
    push_macro16(tl_macro, 8);
    tl_macro.insert(tl_macro.end(), {6, 2, 255, 255, 0, 0, 0, 1, 10, 20});
    std::vector<std::uint8_t> tl_file = fui.files[0].bytes;
    tl_file.insert(tl_file.end(), {'O', '1'});
    push_macro16(tl_file, static_cast<int>(tl_macro.size()));
    tl_file.insert(tl_file.end(), tl_macro.begin(), tl_macro.end());
    const auto tl_result = importFurnaceTones(tl_file, "tl.fui");
    REQUIRE_EQ(tl_result.candidates.size(), std::size_t{1});
    REQUIRE_EQ(tl_result.candidates[0].type, ImportedToneType::Composite);
    const auto& tl_timbre = std::get<CompositeTimbre>(tl_result.candidates[0].data);
    REQUIRE_EQ(tl_timbre.layers[0].opll_tl_auto.mode, OpllRegisterAutoMode::FreeCurve);
    REQUIRE_EQ(tl_timbre.layers[0].opll_tl_auto.free_curve.size(), std::size_t{2});
    REQUIRE_EQ(tl_timbre.layers[0].opll_tl_auto.free_curve[0], std::uint8_t{10});
    REQUIRE_EQ(tl_timbre.layers[0].opll_tl_auto.free_curve[1], std::uint8_t{20});

    TimbreLibraryEntry scc_entry;
    scc_entry.category = TimbreCategory::Scc;
    scc_entry.name = "Wave";
    const auto scc_file = exportFurnaceInstruments(scc_entry);
    REQUIRE_EQ(scc_file.files.size(), std::size_t{1});
    REQUIRE_EQ(
        importFurnaceTones(scc_file.files[0].bytes, "Wave.fui").candidates.size(),
        std::size_t{1});
    SccWaveform shape{};
    shape.fill(static_cast<std::int8_t>(10));
    auto wave_block = writeFurnaceWavetable("Wave", shape);
    wave_block.erase(wave_block.begin(), wave_block.begin() + 20);
    std::vector<std::uint8_t> arp_file{'F', 'I', 'N', 'S'};
    push_macro16(arp_file, 232);
    push_macro16(arp_file, 18);
    const std::vector<std::uint8_t> arp_name{'W', 'a', 'v', 'e', 0};
    arp_file.insert(arp_file.end(), {'N', 'A'});
    push_macro16(arp_file, static_cast<int>(arp_name.size()));
    arp_file.insert(arp_file.end(), arp_name.begin(), arp_name.end());
    std::vector<std::uint8_t> arp_macros;
    push_macro16(arp_macros, 8);
    arp_macros.insert(arp_macros.end(), {3, 1, 255, 255, 0, 0, 0, 1, 0});
    arp_macros.insert(arp_macros.end(), {1, 2, 255, 255, 0, 0, 0, 1, 0, 3, 255});
    arp_file.insert(arp_file.end(), {'M', 'A'});
    push_macro16(arp_file, static_cast<int>(arp_macros.size()));
    arp_file.insert(arp_file.end(), arp_macros.begin(), arp_macros.end());
    arp_file.insert(arp_file.end(), {'W', 'L'});
    push_macro16(arp_file, 6);
    arp_file.push_back(1);
    arp_file.push_back(0);
    const auto pointer_at = arp_file.size();
    push_macro16(arp_file, 0);
    push_macro16(arp_file, 0);
    arp_file.insert(arp_file.end(), {'E', 'N'});
    const auto wave_at = static_cast<int>(arp_file.size());
    arp_file.insert(arp_file.end(), wave_block.begin(), wave_block.end());
    arp_file[pointer_at] = static_cast<std::uint8_t>(wave_at & 0xFF);
    arp_file[pointer_at + 1] = static_cast<std::uint8_t>((wave_at >> 8) & 0xFF);
    arp_file[pointer_at + 2] = static_cast<std::uint8_t>((wave_at >> 16) & 0xFF);
    arp_file[pointer_at + 3] = static_cast<std::uint8_t>((wave_at >> 24) & 0xFF);
    const auto arp_result = importFurnaceTones(arp_file, "arp.fui");
    REQUIRE_EQ(arp_result.candidates.size(), std::size_t{1});
    REQUIRE_EQ(arp_result.candidates[0].warnings.empty(), false);

    auto two = defaultCompositeTimbre();
    two.name = "Two";
    two.layers.clear();
    SavedTimbreReference moving_base{
        .library_id = 11,
        .revision = 1,
        .name = "Move",
        .source = TimbreSource::Scc,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 3,
    };
    moving_base.scc_waveform.fill(40);
    SavedTimbreReference moving_next{
        .library_id = 12,
        .revision = 1,
        .name = "Next@5_",
        .source = TimbreSource::Scc,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 8,
    };
    moving_next.scc_waveform.fill(80);
    SavedTimbreReference still_base{
        .library_id = 13,
        .revision = 1,
        .name = "Still",
        .source = TimbreSource::Scc,
        .number_mode = TimbreNumberMode::Manual,
        .manual_number = 5,
    };
    still_base.scc_waveform.fill(120);
    CompositeLayer moving;
    moving.source = TimbreSource::Scc;
    moving.name = "Move";
    moving.base_timbre = moving_base;
    moving.envelope_timeline.length_counts = 8;
    moving.timbre_automation.push_back(EnvelopeEvent{
        .kind = EnvelopeEventKind::Timbre,
        .count = 4,
        .target_library_id = moving_next.library_id,
    });
    two.embedded_timbres.push_back(moving_base);
    two.embedded_timbres.push_back(moving_next);
    two.layers.push_back(std::move(moving));
    CompositeLayer still;
    still.source = TimbreSource::Scc;
    still.name = "Still";
    still.base_timbre = still_base;
    two.embedded_timbres.push_back(still_base);
    two.layers.push_back(std::move(still));
    const auto two_waves = exportFurnaceWavetables(two);
    const auto has_tone = [&](int tone) {
        const auto key = "@" + std::to_string(tone) + "_";
        return std::any_of(
            two_waves.files.begin(),
            two_waves.files.end(),
            [&](const FurnaceExportFile& file) {
                return file.filename.find(key) != std::string::npos;
            });
    };
    REQUIRE_EQ(has_tone(8), true);
    REQUIRE_EQ(has_tone(5), true);
    // The patch slide emits a leading @3 restore, then @8; the static
    // second layer contributes @5. All three are required by spec 6.5.1/10.
    std::fprintf(stderr, "FUW number regression: %zu files\n", two_waves.files.size());
    for (const auto& file : two_waves.files)
        std::fprintf(stderr, "FUW number regression: %s\n", file.filename.c_str());
    REQUIRE_EQ(two_waves.files.size(), std::size_t{3});
    // A tone number embedded in a user name is not an exported assignment.
    two.layers[1].timbre_automation.push_back(EnvelopeEvent{
        .kind = EnvelopeEventKind::Timbre,
        .count = 0,
        .target_library_id = still_base.library_id,
    });
    REQUIRE_EQ(exportFurnaceWavetables(two).files.size(), std::size_t{3});
}

void testMgstcToneSetFileRoundTripAndFailedWrite() {
    using namespace mgstc::engine;
    TimbreLibraryEntry opll;
    opll.id = 4;
    opll.category = TimbreCategory::Opll;
    opll.name = "Bell";
    opll.tags = {"lead", "bright"};
    opll.memo = "memo";
    opll.favorite = true;
    opll.created_unix_seconds = 10;
    opll.updated_unix_seconds = 11;
    opll.last_used_unix_seconds = 12;
    opll.use_count = 3;
    opll.data_version = 1;
    opll.revision = 2;
    opll.opll_registers = {1, 2, 3, 4, 5, 6, 7, 8};

    TimbreLibraryEntry scc;
    scc.id = 9;
    scc.category = TimbreCategory::Scc;
    scc.name = "Saw";
    scc.memo = "scc memo";
    scc.created_unix_seconds = 20;
    scc.updated_unix_seconds = 21;
    scc.data_version = 1;
    scc.revision = 1;
    for (std::size_t index = 0; index < scc.scc_waveform.size(); ++index) {
        scc.scc_waveform[index] = static_cast<std::uint8_t>(index * 3);
    }

    auto composite_timbre = defaultCompositeTimbre();
    composite_timbre.name = "Stack";
    composite_timbre.tags = {"pad"};
    composite_timbre.memo = "layer memo";
    composite_timbre.favorite = true;
    CompositeTimbreLibraryEntry composite;
    composite.id = 6;
    composite.revision = 2;
    composite.created_unix_seconds = 30;
    composite.updated_unix_seconds = 31;
    composite.timbre = composite_timbre;

    TimbreLibrary old_timbres;
    old_timbres.installEntries({opll});
    const auto old_text = old_timbres.serialize();
    REQUIRE_EQ(
        detectMgstcFileKind(old_text), MgstcPortableKind::TimbreLibrary);
    auto old_restored = TimbreLibrary::deserialize(old_text);
    REQUIRE_EQ(old_restored.has_value(), true);
    REQUIRE_EQ(old_restored->entries().front().name, std::string("Bell"));

    CompositeTimbreLibrary old_composites;
    old_composites.installEntries({composite});
    REQUIRE_EQ(
        detectMgstcFileKind(old_composites.serialize()),
        MgstcPortableKind::CompositeLibrary);

    MgstcToneSetDocument document;
    document.name = "Leads";
    document.memo = "set memo";
    document.members.emplace_back(opll);
    document.members.emplace_back(scc);
    document.members.emplace_back(composite);
    std::string error;
    const auto text = serializeMgstcToneSet(document, &error);
    REQUIRE_EQ(text.has_value(), true);
    REQUIRE_EQ(detectMgstcFileKind(*text), MgstcPortableKind::ToneSet);
    auto restored = deserializeMgstcToneSet(*text, &error);
    REQUIRE_EQ(restored.has_value(), true);
    REQUIRE_EQ(restored->name, document.name);
    REQUIRE_EQ(restored->memo, document.memo);
    REQUIRE_EQ(restored->members.size(), std::size_t{3});
    const auto* restored_opll =
        std::get_if<TimbreLibraryEntry>(&restored->members[0]);
    const auto* restored_scc =
        std::get_if<TimbreLibraryEntry>(&restored->members[1]);
    const auto* restored_composite =
        std::get_if<CompositeTimbreLibraryEntry>(&restored->members[2]);
    REQUIRE_EQ(restored_opll != nullptr, true);
    REQUIRE_EQ(restored_scc != nullptr, true);
    REQUIRE_EQ(restored_composite != nullptr, true);
    REQUIRE_EQ(restored_opll->name, opll.name);
    REQUIRE_EQ(restored_opll->tags, opll.tags);
    REQUIRE_EQ(restored_opll->memo, opll.memo);
    REQUIRE_EQ(restored_opll->favorite, true);
    REQUIRE_EQ(restored_opll->opll_registers, opll.opll_registers);
    REQUIRE_EQ(restored_scc->scc_waveform, scc.scc_waveform);
    REQUIRE_EQ(restored_composite->timbre.name, composite.timbre.name);
    REQUIRE_EQ(restored_composite->timbre.tags, composite.timbre.tags);
    REQUIRE_EQ(restored_composite->timbre.memo, composite.timbre.memo);
    REQUIRE_EQ(restored_composite->timbre.favorite, true);
    REQUIRE_EQ(
        serializeMgstcToneSet(*restored, &error).has_value(), true);

    REQUIRE_EQ(deserializeMgstcToneSet("MGSTC_TONE_SET\t1\r\n", &error).has_value(), false);
    REQUIRE_EQ(
        deserializeMgstcToneSet("MGSTC_TONE_SET\t1\r\nSET\t\t\r\n", &error).has_value(),
        false);
    REQUIRE_EQ(
        deserializeMgstcToneSet("MGSTC_TONE_SET\t1\r\nNOPE\t41\t\r\n", &error).has_value(),
        false);
    REQUIRE_EQ(detectMgstcFileKind("not a library"), MgstcPortableKind::Unknown);

    const auto directory =
        std::filesystem::temp_directory_path() / "mgstc_tone_set_file";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const auto kept = directory / "kept.mgstc";
    {
        std::ofstream output(kept, std::ios::binary | std::ios::trunc);
        output << "KEEP";
    }
    MgstcToneSetDocument rejected;
    REQUIRE_EQ(writeMgstcToneSetFile(kept, rejected, &error), false);
    REQUIRE_EQ(readBinaryFile(kept), std::string("KEEP"));

    const auto blocked = directory / "blocked.mgstc";
    {
        std::ofstream output(blocked, std::ios::binary | std::ios::trunc);
        output << "ORIGINAL";
    }
    std::filesystem::create_directory(
        directory / "blocked.mgstc.writing");
#ifdef _WIN32
    REQUIRE_EQ(
        replaceFileBytesAtomically(blocked, "CHANGED", &error), false);
    REQUIRE_EQ(readBinaryFile(blocked), std::string("ORIGINAL"));
#else
    REQUIRE_EQ(replaceFileBytesAtomically(blocked, "CHANGED", &error), true);
    REQUIRE_EQ(readBinaryFile(blocked), std::string("CHANGED"));
    REQUIRE_EQ(std::filesystem::is_directory(directory / "blocked.mgstc.writing"), true);

    const auto blocked_destination = directory / "destination_directory";
    std::filesystem::create_directory(blocked_destination);
    REQUIRE_EQ(replaceFileBytesAtomically(blocked_destination, "REJECT", &error), false);
    REQUIRE_EQ(std::filesystem::is_empty(blocked_destination), true);

    const std::string first_payload(1024 * 1024, 'A');
    const std::string second_payload(1024 * 1024, 'B');
    std::barrier start_writers(2);
    bool first_ok = false;
    bool second_ok = false;
    {
        std::jthread first([&] {
            start_writers.arrive_and_wait();
            first_ok = replaceFileBytesAtomically(blocked, first_payload);
        });
        std::jthread second([&] {
            start_writers.arrive_and_wait();
            second_ok = replaceFileBytesAtomically(blocked, second_payload);
        });
    }
    REQUIRE_EQ(first_ok && second_ok, true);
    const auto concurrent_result = readBinaryFile(blocked);
    REQUIRE_EQ(concurrent_result == first_payload || concurrent_result == second_payload, true);
    REQUIRE_EQ(std::distance(std::filesystem::directory_iterator(directory),
        std::filesystem::directory_iterator{}), std::ptrdiff_t{4});
#endif
    std::filesystem::remove_all(directory / "blocked.mgstc.writing");
    REQUIRE_EQ(writeMgstcToneSetFile(blocked, document, &error), true);
    auto from_disk = deserializeMgstcToneSet(readBinaryFile(blocked), &error);
    REQUIRE_EQ(from_disk.has_value(), true);
    REQUIRE_EQ(from_disk->name, document.name);
    REQUIRE_EQ(
        std::filesystem::exists(directory / "blocked.mgstc.writing"),
        false);

    TimbreLibrary library;
    TimbreLibraryEntry existing = opll;
    existing.id = 1;
    existing.name = "Bell";
    library.add(existing, 100);
    const auto existing_id = library.entries().front().id;
    CompositeTimbreLibrary composites;
    std::vector<ToneSetRecord> sets(1);
    sets[0].id = 3;
    sets[0].name = "Leads";
    sets[0].memo = "stay";
    std::vector<ToneSetMemberRecord> members;
    auto imported = importMgstcToneSet(
        document, library, composites, sets, members, 400, &error);
    REQUIRE_EQ(imported.has_value(), true);
    REQUIRE_EQ(imported->set_name, std::string("Leads (2)"));
    REQUIRE_EQ(library.entries().front().id, existing_id);
    REQUIRE_EQ(library.entries().front().name, std::string("Bell"));
    REQUIRE_EQ(library.entries().size(), std::size_t{3});
    REQUIRE_EQ(library.entries()[1].name, std::string("Bell(1)"));
    REQUIRE_EQ(composites.entries().size(), std::size_t{1});
    REQUIRE_EQ(sets.size(), std::size_t{2});
    REQUIRE_EQ(sets[0].memo, std::string("stay"));
    REQUIRE_EQ(members.size(), std::size_t{3});
    REQUIRE_EQ(members[0].set_id, imported->set_id);
    REQUIRE_EQ(members[0].timbre_id, library.entries()[1].id);
    REQUIRE_EQ(members[2].composite_id, composites.entries().front().id);

    const auto db_path = directory / "library.sqlite";
    TimbreLibrary stored;
    TimbreLibraryEntry original;
    original.category = TimbreCategory::Scc;
    original.name = "Original";
    original.data_version = 1;
    stored.add(original, 50);
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(db_path.string(), &error), true);
        REQUIRE_EQ(database.replaceAll(stored, CompositeTimbreLibrary(), &error), true);
    }
    TimbreLibrary changed = stored;
    changed.find(changed.entries().front().id)->name = "Changed";
    std::vector<ToneSetRecord> bad_sets(1);
    bad_sets[0].id = 1;
    bad_sets[0].name = "Bad";
    std::vector<ToneSetMemberRecord> bad_members(1);
    bad_members[0].set_id = 1;
    bad_members[0].timbre_id = 999;
    {
        ToneLibraryDatabase database;
        REQUIRE_EQ(database.open(db_path.string(), &error), true);
        REQUIRE_EQ(
            database.replaceAllAndToneSets(
                changed, CompositeTimbreLibrary(), bad_sets, bad_members, &error),
            false);
    }
    {
        ToneLibraryDatabase database;
        TimbreLibrary loaded_timbres;
        CompositeTimbreLibrary loaded_composites;
        std::vector<ToneSetRecord> loaded_sets;
        std::vector<ToneSetMemberRecord> loaded_members;
        REQUIRE_EQ(database.open(db_path.string(), &error), true);
        REQUIRE_EQ(database.load(loaded_timbres, loaded_composites, &error), true);
        REQUIRE_EQ(database.loadToneSets(loaded_sets, loaded_members, &error), true);
        REQUIRE_EQ(loaded_timbres.entries().size(), std::size_t{1});
        REQUIRE_EQ(loaded_timbres.entries().front().name, std::string("Original"));
        REQUIRE_EQ(loaded_sets.empty(), true);
    }
    std::filesystem::remove_all(directory);
}

void testEditorSetFilterAndMembershipAppend() {
    using namespace mgstc::engine;
    const std::vector<ToneSetMemberRecord> members = {
        {1, 5, 0, 0},
        {1, 0, 8, 1},
        {2, 9, 0, 0},
    };
    REQUIRE_EQ(
        toneVisibleInSetFilter(5, 0, ToneSetListFilter::All, 0, members),
        true);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            5, 0, ToneSetListFilter::Unassigned, 0, members),
        false);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            7, 0, ToneSetListFilter::Unassigned, 0, members),
        true);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            5, 0, ToneSetListFilter::NamedSet, 1, members),
        true);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            5, 0, ToneSetListFilter::NamedSet, 2, members),
        false);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            0, 5, ToneSetListFilter::NamedSet, 1, members),
        false);
    REQUIRE_EQ(
        toneVisibleInSetFilter(
            0, 8, ToneSetListFilter::NamedSet, 1, members),
        true);

    std::vector<ToneSetMemberRecord> stored = members;
    REQUIRE_EQ(
        appendToneSetMember(stored, 1, 7, 0),
        ToneSetMembershipAppend::Added);
    REQUIRE_EQ(stored.back().position, 2);
    REQUIRE_EQ(stored.back().timbre_id, std::uint64_t{7});
    REQUIRE_EQ(stored.back().composite_id, std::uint64_t{0});
    REQUIRE_EQ(
        appendToneSetMember(stored, 1, 7, 0),
        ToneSetMembershipAppend::AlreadyPresent);
    REQUIRE_EQ(stored.size(), std::size_t{4});
    REQUIRE_EQ(
        appendToneSetMember(stored, 0, 7, 0),
        ToneSetMembershipAppend::Rejected);
    REQUIRE_EQ(
        appendToneSetMember(stored, 1, 7, 8),
        ToneSetMembershipAppend::Rejected);
    REQUIRE_EQ(
        appendToneSetMember(stored, 1, 0, 0),
        ToneSetMembershipAppend::Rejected);
    REQUIRE_EQ(stored.size(), std::size_t{4});

    std::vector<ToneSetMemberRecord> empty;
    REQUIRE_EQ(
        appendToneSetMember(empty, 3, 0, 4),
        ToneSetMembershipAppend::Added);
    REQUIRE_EQ(empty.front().position, 0);
    REQUIRE_EQ(empty.front().composite_id, std::uint64_t{4});
}

void testToneLibrarySchemaV2PreservesMembers() {
    using namespace mgstc::engine;
    const auto directory =
        std::filesystem::temp_directory_path() / "mgstc_tone_library_v2";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const auto db_path = directory / "tone_library.sqlite";
    const auto utf8 = db_path.string();

    auto composite = defaultCompositeTimbre();
    composite.name = "Kept Composite";
    composite.memo = "composite memo";
    composite.tags = {"kept"};
    const auto payload = serializeCompositeSoundPayload(composite);

    sqlite3* raw = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8.c_str(), &raw), SQLITE_OK);
    const char* schema = R"SQL(
CREATE TABLE timbres (
    id INTEGER PRIMARY KEY, category INTEGER NOT NULL, name TEXT NOT NULL,
    memo TEXT NOT NULL DEFAULT '', favorite INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL,
    last_used_at INTEGER NOT NULL DEFAULT 0, use_count INTEGER NOT NULL DEFAULT 0,
    revision INTEGER NOT NULL DEFAULT 1, payload BLOB NOT NULL);
CREATE TABLE composite_timbres (
    id INTEGER PRIMARY KEY, name TEXT NOT NULL, memo TEXT NOT NULL DEFAULT '',
    favorite INTEGER NOT NULL DEFAULT 0, created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL, last_used_at INTEGER NOT NULL DEFAULT 0,
    use_count INTEGER NOT NULL DEFAULT 0, revision INTEGER NOT NULL DEFAULT 1,
    payload_version INTEGER NOT NULL, payload BLOB NOT NULL);
CREATE TABLE tags (id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE);
CREATE TABLE timbre_tags (
    timbre_id INTEGER NOT NULL, tag_id INTEGER NOT NULL,
    PRIMARY KEY (timbre_id, tag_id));
CREATE TABLE composite_tags (
    composite_id INTEGER NOT NULL, tag_id INTEGER NOT NULL,
    PRIMARY KEY (composite_id, tag_id));
)SQL";
    char* sql_error = nullptr;
    REQUIRE_EQ(sqlite3_exec(raw, schema, nullptr, nullptr, &sql_error), SQLITE_OK);
    REQUIRE_EQ(
        sqlite3_exec(
            raw,
            "PRAGMA application_id = 0x4D47544C; PRAGMA user_version = 1;"
            "INSERT INTO tags(id, name) VALUES (1, 'bright');"
            "INSERT INTO timbre_tags(timbre_id, tag_id) VALUES (1, 1), (2, 1);"
            "INSERT INTO composite_tags(composite_id, tag_id) VALUES (9, 1);",
            nullptr,
            nullptr,
            &sql_error),
        SQLITE_OK);
    sqlite3_stmt* insert_timbre = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(
            raw,
            "INSERT INTO timbres(id, category, name, memo, favorite, created_at, "
            "updated_at, last_used_at, use_count, revision, payload) "
            "VALUES (?, ?, ?, 'memo', 1, 10, 11, 12, 3, 4, ?);",
            -1,
            &insert_timbre,
            nullptr),
        SQLITE_OK);
    const std::uint8_t opll_payload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::uint8_t scc_payload[32] = {};
    auto bind_timbre = [&](int id, int category, const char* name,
                           const std::uint8_t* bytes, int size) {
        sqlite3_reset(insert_timbre);
        sqlite3_bind_int64(insert_timbre, 1, id);
        sqlite3_bind_int(insert_timbre, 2, category);
        sqlite3_bind_text(insert_timbre, 3, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_blob(insert_timbre, 4, bytes, size, SQLITE_TRANSIENT);
        REQUIRE_EQ(sqlite3_step(insert_timbre), SQLITE_DONE);
    };
    bind_timbre(1, 0, "Low OPLL", opll_payload, 8);
    bind_timbre(2, 1, "High SCC", scc_payload, 32);
    sqlite3_finalize(insert_timbre);
    sqlite3_stmt* insert_composite = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(
            raw,
            "INSERT INTO composite_timbres(id, name, memo, favorite, created_at, "
            "updated_at, last_used_at, use_count, revision, payload_version, payload) "
            "VALUES (9, 'Kept Composite', 'composite memo', 1, 20, 21, 22, 5, 6, ?, ?);",
            -1,
            &insert_composite,
            nullptr),
        SQLITE_OK);
    sqlite3_bind_int(insert_composite, 1, kCompositeSoundPayloadVersion);
    sqlite3_bind_blob(
        insert_composite, 2, payload.data(), static_cast<int>(payload.size()),
        SQLITE_TRANSIENT);
    REQUIRE_EQ(sqlite3_step(insert_composite), SQLITE_DONE);
    sqlite3_finalize(insert_composite);
    sqlite3_close(raw);

    const auto original = std::filesystem::file_size(db_path);
    std::vector<char> blocked_bytes(original);
    {
        std::ifstream input(db_path, std::ios::binary);
        input.read(blocked_bytes.data(), static_cast<std::streamsize>(original));
    }
    auto occupy = [&](std::time_t when) {
        std::tm utc{};
#ifdef _WIN32
        gmtime_s(&utc, &when);
#else
        gmtime_r(&when, &utc);
#endif
        std::ostringstream stamp;
        stamp << std::put_time(&utc, "%Y%m%d%H%M%S");
        for (int index = 0; index < 50; ++index) {
            std::string name = db_path.stem().string() + ".v1-backup-" + stamp.str();
            if (index > 0) {
                name += "-" + std::to_string(index);
            }
            name += ".sqlite";
            std::ofstream file(directory / name, std::ios::binary);
        }
    };
    const auto now = std::time(nullptr);
    std::ofstream preferred(
        directory / (db_path.stem().string() + ".v1-backup.sqlite"),
        std::ios::binary);
    preferred << "keep";
    preferred.close();
    for (int delta = -1; delta <= 2; ++delta) {
        occupy(now + delta);
    }
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8, &error), false);
    }
    REQUIRE_EQ(std::filesystem::file_size(db_path), original);
    sqlite3* blocked = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8.c_str(), &blocked), SQLITE_OK);
    sqlite3_stmt* version = nullptr;
    REQUIRE_EQ(
        sqlite3_prepare_v2(blocked, "PRAGMA user_version;", -1, &version, nullptr),
        SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(version), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(version, 0), 1);
    sqlite3_finalize(version);
    sqlite3_close(blocked);
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename() != "tone_library.sqlite") {
            std::filesystem::remove(entry.path());
        }
    }

    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8, &error), true);
        REQUIRE_EQ(database.userVersion(), ToneLibraryDatabase::kSchemaVersion);
        TimbreLibrary timbres;
        CompositeTimbreLibrary composites;
        REQUIRE_EQ(database.load(timbres, composites, &error), true);
        REQUIRE_EQ(timbres.entries().size(), static_cast<std::size_t>(2));
        REQUIRE_EQ(timbres.find(1)->name, std::string("Low OPLL"));
        REQUIRE_EQ(timbres.find(1)->memo, std::string("memo"));
        REQUIRE_EQ(timbres.find(1)->favorite, true);
        REQUIRE_EQ(timbres.find(1)->use_count, static_cast<std::uint32_t>(3));
        REQUIRE_EQ(timbres.find(1)->tags, std::vector<std::string>{"bright"});
        REQUIRE_EQ(timbres.find(2)->name, std::string("High SCC"));
        REQUIRE_EQ(composites.find(9)->timbre.name, std::string("Kept Composite"));
        REQUIRE_EQ(composites.find(9)->timbre.memo, std::string("composite memo"));
        std::vector<ToneSetRecord> sets;
        std::vector<ToneSetMemberRecord> members;
        REQUIRE_EQ(database.loadToneSets(sets, members, &error), true);
        REQUIRE_EQ(sets.empty(), true);
        REQUIRE_EQ(members.empty(), true);
        ToneSetRecord set;
        set.id = 4;
        set.name = "Leads";
        set.memo = "set memo";
        set.created_unix_seconds = 30;
        set.updated_unix_seconds = 31;
        set.revision = 2;
        ToneSetRecord empty_set = set;
        empty_set.id = 5;
        empty_set.name = "Empty";
        empty_set.memo = "";
        members.push_back({.set_id = 4, .timbre_id = 1, .position = 1});
        members.push_back({.set_id = 4, .timbre_id = 2, .position = 0});
        members.push_back({.set_id = 4, .composite_id = 9, .position = 2});
        REQUIRE_EQ(
            database.replaceToneSets({set, empty_set}, members, &error),
            true);
        auto edited = *timbres.find(1);
        edited.memo = "edited";
        REQUIRE_EQ(timbres.update(1, edited, 40), true);
        REQUIRE_EQ(database.replaceTimbres(timbres, &error), true);
        REQUIRE_EQ(database.replaceComposites(composites, &error), true);
        REQUIRE_EQ(database.replaceAll(timbres, composites, &error), true);
        REQUIRE_EQ(database.loadToneSets(sets, members, &error), true);
        REQUIRE_EQ(sets.size(), static_cast<std::size_t>(2));
        REQUIRE_EQ(members.size(), static_cast<std::size_t>(3));
        REQUIRE_EQ(members[0].timbre_id, static_cast<std::uint64_t>(2));
        REQUIRE_EQ(members[0].position, 0);
        timbres.erase(2);
        REQUIRE_EQ(database.replaceTimbres(timbres, &error), true);
        REQUIRE_EQ(database.loadToneSets(sets, members, &error), true);
        REQUIRE_EQ(members.size(), static_cast<std::size_t>(2));
        TimbreLibrary reloaded;
        CompositeTimbreLibrary ignored;
        REQUIRE_EQ(database.load(reloaded, ignored, &error), true);
        TimbreLibraryEntry reused;
        reused.category = TimbreCategory::Scc;
        reused.name = "Reused SCC";
        const auto reused_id = reloaded.add(reused, 50);
        REQUIRE_EQ(reused_id, static_cast<std::uint64_t>(2));
        REQUIRE_EQ(database.replaceTimbres(reloaded, &error), true);
        REQUIRE_EQ(database.loadToneSets(sets, members, &error), true);
        for (const auto& member : members) {
            REQUIRE_EQ(member.timbre_id == 2, false);
        }
        REQUIRE_EQ(database.replaceToneSets({}, {}, &error), true);
        REQUIRE_EQ(database.load(reloaded, ignored, &error), true);
        REQUIRE_EQ(reloaded.find(1) != nullptr, true);
        REQUIRE_EQ(reloaded.find(2) != nullptr, true);
        REQUIRE_EQ(ignored.find(9) != nullptr, true);
    }
    REQUIRE_EQ(
        std::filesystem::exists(
            directory / (db_path.stem().string() + ".v1-backup.sqlite")),
        true);
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8, &error), true);
    }
    int backups = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().string().find(".v1-backup") != std::string::npos) {
            ++backups;
        }
    }
    REQUIRE_EQ(backups, 1);
    sqlite3* broken = nullptr;
    REQUIRE_EQ(sqlite3_open(utf8.c_str(), &broken), SQLITE_OK);
    REQUIRE_EQ(
        sqlite3_exec(broken, "DROP TABLE tone_sets;", nullptr, nullptr, nullptr),
        SQLITE_OK);
    sqlite3_close(broken);
    {
        ToneLibraryDatabase database;
        std::string error;
        REQUIRE_EQ(database.open(utf8, &error), true);
        TimbreLibrary recovered;
        CompositeTimbreLibrary recovered_composites;
        REQUIRE_EQ(
            database.loadAvailable(recovered, recovered_composites, &error),
            false);
        REQUIRE_EQ(recovered.find(1) != nullptr, true);
        REQUIRE_EQ(recovered_composites.find(9) != nullptr, true);
        REQUIRE_EQ(database.load(recovered, recovered_composites, &error), false);
    }
    std::filesystem::remove_all(directory);
}

void testScopePlaybackPositionObservesCommandsAndLoop() {
    const std::vector<std::uint8_t> code{0x0f, 0x0e, 0x0d, 0x40,
        0x11, 2, 7, 0x0c, 0x0b, 0x0a, 0x09, 0x60};
    SequenceEnvelopeRuntime observed(code, true, {0, 1, 2, 3, 4, 5, 6});
    SequenceEnvelopeRuntime control(code);
    observed.resetForKeyOn(); control.resetForKeyOn();
    REQUIRE_EQ(observed.playbackPosition().active, false);
    EventBuffer a(32), b(32);
    for (std::uint32_t tick = 0; tick < 103; ++tick) {
        a.clear(); b.clear();
        REQUIRE_EQ(observed.processTick(a), SequenceError::None);
        REQUIRE_EQ(control.processTick(b), SequenceError::None);
        REQUIRE_EQ(std::equal(a.events().begin(), a.events().end(), b.events().begin(), b.events().end()), true);
        const auto expected = tick < 3 ? tick : 3 + (tick - 3) % 4;
        REQUIRE_EQ(observed.playbackPosition().active, true);
        REQUIRE_EQ(observed.playbackPosition().count, expected);
    }
    observed.resetForKeyOn();
    REQUIRE_EQ(observed.playbackPosition().active, false);
    a.clear(); REQUIRE_EQ(observed.processTick(a), SequenceError::None);
    REQUIRE_EQ(observed.playbackPosition().count, 0U);
    SequenceEnvelopeRuntime finite({0x0f, 0x0e});
    finite.resetForKeyOn();
    for (int tick = 0; tick < 3; ++tick) {
        a.clear(); REQUIRE_EQ(finite.processTick(a), SequenceError::None);
        REQUIRE_EQ(finite.playbackPosition().active, tick < 2);
    }
}

void testScopeAuthoredRampCountMapping() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 0, .count = 100, .automatic = true}};
    layer.envelope_timeline.length_counts = 100;
    layer.envelope_timeline.loop_start_count.reset();
    layer.envelope_timeline.loop_end_count.reset();
    const auto formatted = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.bytecode, (std::vector<std::uint8_t>{0x0f, 0x20, 100, 0x00}));
    REQUIRE_EQ(formatted.playback_counts.size(), std::size_t{102});
    SequenceEnvelopeRuntime observed(formatted.bytecode, true, formatted.playback_counts);
    SequenceEnvelopeRuntime control(formatted.bytecode);
    observed.resetForKeyOn(); control.resetForKeyOn();
    EventBuffer a(16), b(16);
    for (std::uint32_t tick = 0; tick < 103; ++tick) {
        a.clear(); b.clear();
        REQUIRE_EQ(observed.processTick(a), SequenceError::None);
        REQUIRE_EQ(control.processTick(b), SequenceError::None);
        REQUIRE_EQ(std::equal(a.events().begin(), a.events().end(), b.events().begin(), b.events().end()), true);
        if (tick < 102) {
            REQUIRE_EQ(observed.playbackPosition().active, true);
            REQUIRE_EQ(observed.playbackPosition().count, tick == 0 ? 0U : tick - 1);
        } else REQUIRE_EQ(observed.playbackPosition().active, false);
    }
}

void testScopeTerminalHoldReachesAuthoredEnd() {
    using namespace mgstc::engine;
    for (const std::uint32_t end : {0U, 1U, 32U, 128U, 512U}) {
        auto model = defaultCompositeTimbre();
        model.layers.resize(1);
        auto& layer = model.layers.front();
        layer.volume_envelope.kind = EnvelopeKind::Sequence;
        layer.volume_envelope.events = {
            {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
        layer.envelope_timeline = {.length_counts = end};
        const auto formatted = formatMgsCompositeEnvelope(layer, 0);
        REQUIRE_EQ(formatted.valid(), true);
        // Export and sound still use the original compact terminal hold.
        REQUIRE_EQ(formatted.bytecode, (std::vector<std::uint8_t>{15}));
        REQUIRE_EQ(formatted.playback_counts.size(), static_cast<std::size_t>(end + 1));
        SequenceEnvelopeRuntime observed(formatted.bytecode, true, formatted.playback_counts);
        SequenceEnvelopeRuntime control(formatted.bytecode);
        observed.resetForKeyOn(); control.resetForKeyOn();
        EventBuffer a(16), b(16);
        for (std::uint32_t tick = 0; tick < end + 3; ++tick) {
            a.clear(); b.clear();
            REQUIRE_EQ(observed.processTick(a), SequenceError::None);
            REQUIRE_EQ(control.processTick(b), SequenceError::None);
            REQUIRE_EQ(std::equal(a.events().begin(), a.events().end(), b.events().begin(), b.events().end()), true);
            REQUIRE_EQ(observed.playbackPosition().active, tick <= end);
            if (tick <= end) REQUIRE_EQ(observed.playbackPosition().count, tick);
        }

        auto core = std::make_unique<EngineCore>();
        REQUIRE_EQ(compileCompositeProgram(*core, model, {}), true);
        REQUIRE_EQ(core->session().queueNoteOn(0, 60), true);
        std::array<float, 1600> samples{};
        for (std::uint32_t tick = 0; tick <= end + 1; ++tick) {
            REQUIRE_EQ(core->render(samples).ok(), true);
            const auto position = core->session().playbackPosition(0);
            REQUIRE_EQ(position.active, tick <= end);
            if (tick <= end) REQUIRE_EQ(position.count, tick);
        }
        REQUIRE_EQ(core->session().queueNoteOn(0, 67), true);
        REQUIRE_EQ(core->render(samples).ok(), true);
        REQUIRE_EQ(core->session().playbackPosition(0).active, true);
        REQUIRE_EQ(core->session().playbackPosition(0).count, 0U);
        REQUIRE_EQ(core->session().queueKeyOff(0), true);
        REQUIRE_EQ(core->render(samples).ok(), true);
        REQUIRE_EQ(core->session().playbackPosition(0).active, false);
    }
}

void testScopeTerminalHoldStopsAtBudgetPrefix() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.envelope_timeline = {.length_counts = 32};
    layer.volume_envelope.events.clear();
    for (std::uint32_t count = 0; count < 32; ++count)
        layer.volume_envelope.events.push_back({.kind = EnvelopeEventKind::Volume,
            .value = count % 2 ? 14 : 15, .count = count});
    const auto formatted = formatMgsCompositeEnvelope(layer, 0, 8);
    REQUIRE_EQ(formatted.valid(), true);
    REQUIRE_EQ(formatted.output_cutoff_count.has_value(), true);
    REQUIRE_EQ(*formatted.output_cutoff_count, 8U);
    REQUIRE_EQ(formatted.playback_counts.size(), std::size_t{8});
    SequenceEnvelopeRuntime observed(formatted.bytecode, true, formatted.playback_counts);
    SequenceEnvelopeRuntime control(formatted.bytecode);
    observed.resetForKeyOn(); control.resetForKeyOn();
    EventBuffer a(16), b(16);
    for (std::uint32_t tick = 0; tick < 35; ++tick) {
        a.clear(); b.clear();
        REQUIRE_EQ(observed.processTick(a), SequenceError::None);
        REQUIRE_EQ(control.processTick(b), SequenceError::None);
        REQUIRE_EQ(std::equal(a.events().begin(), a.events().end(), b.events().begin(), b.events().end()), true);
        REQUIRE_EQ(observed.playbackPosition().active, tick < 8);
        if (tick < 8) REQUIRE_EQ(observed.playbackPosition().count, tick);
    }
}

void testScopeShortSplitAndImportedRampPositions() {
    using namespace mgstc::engine;
    auto layer = defaultCompositeTimbre().layers.front();
    layer.volume_envelope.kind = EnvelopeKind::Sequence;
    layer.envelope_timeline = {.length_counts = 1};
    layer.volume_envelope.events = {
        {.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0},
        {.kind = EnvelopeEventKind::Volume, .value = 10, .count = 1, .automatic = true}};
    const auto direct = formatMgsCompositeEnvelope(layer, 0);
    REQUIRE_EQ(direct.valid(), true);
    REQUIRE_EQ(direct.bytecode, (std::vector<std::uint8_t>{15, 10}));
    std::cout << "scope_short_map";
    for (const auto count : direct.playback_counts) std::cout << ' ' << count;
    std::cout << '\n';
    SequenceEnvelopeRuntime short_runtime(direct.bytecode, true, direct.playback_counts);
    short_runtime.resetForKeyOn();
    EventBuffer short_events(16);
    for (std::uint32_t tick = 0; tick < 3; ++tick) {
        short_events.clear();
        REQUIRE_EQ(short_runtime.processTick(short_events), SequenceError::None);
        REQUIRE_EQ(short_runtime.playbackPosition().active, tick < 2);
        if (tick < 2) REQUIRE_EQ(short_runtime.playbackPosition().count, tick);
    }

    const auto check = [](const CompositeLayer& source, std::uint32_t ticks,
                          bool duplicated_origin, std::uint32_t command_count) {
        const auto formatted = formatMgsCompositeEnvelope(source, 0);
        REQUIRE_EQ(formatted.valid(), true);
        SequenceEnvelopeRuntime observed(formatted.bytecode, true, formatted.playback_counts);
        SequenceEnvelopeRuntime control(formatted.bytecode);
        observed.resetForKeyOn(); control.resetForKeyOn();
        EventBuffer a(32), b(32);
        bool saw_command = false;
        for (std::uint32_t tick = 0; tick < ticks; ++tick) {
            a.clear(); b.clear();
            REQUIRE_EQ(observed.processTick(a), SequenceError::None);
            REQUIRE_EQ(control.processTick(b), SequenceError::None);
            REQUIRE_EQ(std::equal(a.events().begin(), a.events().end(), b.events().begin(), b.events().end()), true);
            REQUIRE_EQ(observed.playbackPosition().active, true);
            REQUIRE_EQ(observed.playbackPosition().count,
                duplicated_origin && tick != 0 ? tick - 1 : tick);
            for (const auto& event : a.events()) {
                if (event.kind == MeaningEventKind::FrequencyDelta) {
                    REQUIRE_EQ(observed.playbackPosition().count, command_count);
                    saw_command = true;
                }
            }
        }
        REQUIRE_EQ(saw_command, true);
    };
    layer.envelope_timeline.length_counts = 10;
    layer.volume_envelope.events.back().count = 10;
    layer.volume_envelope.events.back().value = 0;
    layer.pitch_envelope.events = {{.kind = EnvelopeEventKind::Pitch, .value = 20, .count = 5}};
    check(layer, 12, true, 5);

    layer.envelope_timeline.length_counts = 15;
    layer.volume_envelope.events.back().count = 15;
    layer.volume_envelope.events.back().secondary = 6; // Imported ramp starts at author count5.
    layer.volume_envelope.events.back().precise = true;
    layer.pitch_envelope.events.front().count = 8;
    check(layer, 16, false, 8);
}

void testScopeOpllPolyMixAndReleaseMatchesAudibleBus() {
    using namespace mgstc::engine;
    auto model = defaultCompositeTimbre();
    std::erase_if(model.layers, [](const auto& layer) { return layer.source != TimbreSource::Opll; });
    auto patch = defaultOpllPatch();
    patch.carrier.release_rate = 1;
    SavedTimbreReference reference;
    reference.library_id = 100;
    reference.revision = 1;
    reference.source = TimbreSource::Opll;
    reference.opll_registers = encodeOpllPatch(patch);
    model.layers.front().base_timbre = reference;
    model.layers.front().base_opll_rom.reset();
    auto core = std::make_unique<EngineCore>();
    CompositePlaybackPlan plan;
    REQUIRE_EQ(compileCompositeProgram(*core, model, {.polyphonic = true}, &plan), true);
    REQUIRE_EQ(core->setGains({.master = 1.0F, .psg = 0.0F, .scc = 0.0F, .opll = 1.0F}), true);
    core->setScopeSelection((1U << 8) | (1U << 9), 1);
    REQUIRE_EQ(core->session().queueNoteOn(8, 60), true);
    DcBlocker dc(48'000.0F, 3.4F);
    std::array<float, 1600> output{};
    auto frame = std::make_unique<OpllScopeFrame>();
    bool poly_first = false, poly_second = false, release_tail = false;
    const auto nonzero = [](const auto& samples) {
        return std::any_of(samples.begin(), samples.end(), [](float sample) { return std::abs(sample) > 1e-5F; });
    };
    for (int tick = 0; tick < 32; ++tick) {
        if (tick == 8) REQUIRE_EQ(core->session().queueNoteOn(9, 67), true);
        if (tick == 16) REQUIRE_EQ(core->session().queueKeyOff(9), true);
        if (tick == 24) REQUIRE_EQ(core->session().queueKeyOff(8), true);
        REQUIRE_EQ(core->render(output).ok(), true);
        REQUIRE_EQ(core->takeOpllScopeFrame(*frame), true);
        for (std::size_t sample = 0; sample < frame->kSampleCount; ++sample) {
            const auto expected = std::clamp(dc.process(frame->samples[sample]), -1.0F, 1.0F);
            REQUIRE_EQ(expected, output[sample * 2]);
            REQUIRE_EQ(expected, frame->mixed_samples[sample]);
        }
        if (tick >= 8 && tick < 16) {
            poly_first |= nonzero(frame->physical_samples[8]);
            poly_second |= nonzero(frame->physical_samples[9]);
        }
        if (tick >= 16 && tick < 24) release_tail |= nonzero(frame->physical_samples[9]);
    }
    REQUIRE_EQ(poly_first && poly_second && release_tail, true);
    core->hardReset();
    REQUIRE_EQ(core->render(output).ok(), true);
    REQUIRE_EQ(core->takeOpllScopeFrame(*frame), true);
    REQUIRE_EQ(nonzero(frame->samples), false);
}

mgstc::engine::CompositeTimbre scopeCaptureFixture() {
    using namespace mgstc::engine;
    auto model = defaultCompositeTimbre();
    for (auto& layer : model.layers) seedDefaultLayerTimbre(layer);
    const auto originals = model.layers;
    for (auto layer : originals) {
        layer.channel = 1;
        layer.name += " 2";
        model.layers.push_back(std::move(layer));
    }
    for (auto& layer : model.layers) {
        layer.volume_envelope.kind = EnvelopeKind::Sequence;
        layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
        layer.envelope_timeline.length_counts = 32;
        layer.envelope_timeline.loop_start_count = 0;
        layer.envelope_timeline.loop_end_count = 32;
        layer.key_off_hang = 2;
    }
    return model;
}

void testScopeSelectedChannelsPreserveMixAndIndependentOutputs() {
    using namespace mgstc::engine;
    const auto model = scopeCaptureFixture();
    auto selected = std::make_unique<EngineCore>();
    auto mixed = std::make_unique<EngineCore>();
    auto full = std::make_unique<EngineCore>();
    CompositePlaybackPlan plan;
    for (auto* core : {selected.get(), mixed.get(), full.get()}) {
        REQUIRE_EQ(compileCompositeProgram(*core, model, {}, &plan), true);
        for (const auto& binding : plan.audible_layers)
            REQUIRE_EQ(core->session().queueNoteOn(plan.physicalTrack(binding, 0),
                static_cast<std::uint8_t>(binding.layer_index < 3 ? 60 : 67)), true);
    }
    constexpr std::uint32_t selected_mask = (1U << 0) | (1U << 3) | (1U << 8);
    selected->setScopeSelection(selected_mask, 7);
    full->setScopeSelection((1U << 17) - 1, 7);
    std::array<float, 1600> a{}, b{}, c{};
    auto first = std::make_unique<OpllScopeFrame>();
    auto all = std::make_unique<OpllScopeFrame>();
    std::array<bool, 3> channel_diff{};
    std::array<bool, 3> channel_nonzero{};
    for (int tick = 0; tick < 36; ++tick) {
        if (tick == 12) {
            for (auto* core : {selected.get(), mixed.get(), full.get()})
                REQUIRE_EQ(core->setGains({0.7F, 0.5F, 1.2F, 0.8F}), true);
        }
        if (tick == 24) {
            for (auto* core : {selected.get(), mixed.get(), full.get()})
                for (const auto& binding : plan.audible_layers)
                    REQUIRE_EQ(core->session().queueKeyOff(plan.physicalTrack(binding, 0)), true);
        }
        REQUIRE_EQ(selected->render(a).ok(), true);
        REQUIRE_EQ(mixed->render(b).ok(), true);
        REQUIRE_EQ(full->render(c).ok(), true);
        REQUIRE_EQ(a, b); REQUIRE_EQ(a, c);
        const auto wa = selected->session().writes();
        const auto wb = mixed->session().writes();
        REQUIRE_EQ(std::equal(wa.begin(), wa.end(), wb.begin(), wb.end()), true);
        REQUIRE_EQ(selected->takeOpllScopeFrame(*first), true);
        REQUIRE_EQ(full->takeOpllScopeFrame(*all), true);
        REQUIRE_EQ(first->captured_track_mask, selected_mask);
        REQUIRE_EQ(first->samples, all->samples);
        REQUIRE_EQ(first->mixed_samples, all->mixed_samples);
        for (const auto gain : first->mixer_gains) {
            REQUIRE_EQ(gain.master, tick < 12 ? 3.0F : 0.7F);
            REQUIRE_EQ(gain.psg, tick < 12 ? 1.0F : 0.5F);
            REQUIRE_EQ(gain.scc, tick < 12 ? 1.0F : 1.2F);
            REQUIRE_EQ(gain.opll, tick < 12 ? 1.0F : 0.8F);
        }
        for (std::size_t chip = 0; chip < 3; ++chip) {
            const auto track = std::array<std::size_t, 3>{0, 3, 8}[chip];
            REQUIRE_EQ(first->physical_samples[track], all->physical_samples[track]);
            channel_diff[chip] = channel_diff[chip]
                || all->physical_samples[track] != all->physical_samples[track + 1];
            channel_nonzero[chip] = channel_nonzero[chip]
                || std::any_of(first->physical_samples[track].begin(), first->physical_samples[track].end(),
                    [](float value) { return std::abs(value) > 1e-5F; });
        }
    }
    REQUIRE_EQ(std::all_of(channel_diff.begin(), channel_diff.end(), [](bool value) { return value; }), true);
    REQUIRE_EQ(std::all_of(channel_nonzero.begin(), channel_nonzero.end(), [](bool value) { return value; }), true);
}

void testScopeSelectionWaitsForActualNoteAndRetainsRelease() {
    using namespace mgstc::engine;
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(0, {0x40, 0xef, 8, 0x60}), true);
    REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(3, {0x40, 0xef, 5, 0x60}), true);
    REQUIRE_EQ(host.submitProgram(edit), true);
    std::array<float, 1600> output{};
    REQUIRE_EQ(host.render(output).ok(), true);
    auto frame = std::make_unique<OpllScopeFrame>();
    while (host.pollOpllScope(*frame)) {}
    REQUIRE_EQ(host.setScopeSelection((1U << 0) | (1U << 3), 19), true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 60)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->selection_context, 19ULL);
    REQUIRE_EQ(frame->captured_track_mask, 1U);
    REQUIRE_EQ(frame->playback_positions[0].count, 0U);
    const auto first_generation = frame->track_note_generation[0];
    REQUIRE_EQ(first_generation != 0, true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->captured_track_mask, 1U);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(3, 67)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->captured_track_mask, 9U);
    REQUIRE_EQ(frame->playback_positions[0].count, 2U);
    REQUIRE_EQ(frame->playback_positions[3].count, 0U);
    for (unsigned tick = 3; tick < 31; ++tick) {
        REQUIRE_EQ(host.render(output).ok(), true);
        REQUIRE_EQ(host.pollOpllScope(*frame), true);
        REQUIRE_EQ(frame->playback_positions[0].count, tick % 8);
        REQUIRE_EQ(frame->playback_positions[3].count, (tick - 2) % 5);
    }
    REQUIRE_EQ(host.submit(EngineCommand::noteOff(0)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->captured_track_mask, 9U);
    REQUIRE_EQ(frame->track_note_generation[0], first_generation);
    REQUIRE_EQ(frame->playback_positions[0].active, false);
    REQUIRE_EQ(host.setScopeSelection(1U, 20), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->captured_track_mask, 0U);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 72)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->track_note_generation[0] > first_generation, true);
    REQUIRE_EQ(frame->playback_positions[0].count, 0U);
    for (std::size_t tick = 0; tick < RealtimeEngineHost::kOpllScopeCapacity + 2; ++tick)
        REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.scopeDroppedFrames(), 2ULL);
}

void testScopeProgramEpochAcrossSlotReuseAndReset() {
    RealtimeEngineHost host;
    std::array<float, 1600> output{};
    auto frame = std::make_unique<OpllScopeFrame>();
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    auto epoch = frame->program_generation;
    std::array<bool, RealtimeEngineHost::kProgramSlotCount> used{};
    bool reused = false;
    for (int program = 0; program < 12; ++program) {
        auto edit = host.beginProgramEdit();
        REQUIRE_EQ(edit.valid(), true);
        reused = reused || used[edit.slot];
        used[edit.slot] = true;
        REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(0, {0x40, 0xef, 8, 0x60}), true);
        REQUIRE_EQ(host.submitProgram(edit), true);
        REQUIRE_EQ(host.render(output).ok(), true);
        REQUIRE_EQ(host.pollOpllScope(*frame), true);
        REQUIRE_EQ(frame->program_generation > epoch, true);
        epoch = frame->program_generation;
    }
    REQUIRE_EQ(reused, true);
    REQUIRE_EQ(host.submit(EngineCommand::hardReset()), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->program_generation > epoch, true);
    epoch = frame->program_generation;
    host.realtimeStop();
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->program_generation > epoch, true);
}

void testScopeRetriggerMidTickExcludesPreviousPhysicalVoice() {
    RealtimeEngineHost host;
    auto edit = host.beginProgramEdit();
    REQUIRE_EQ(edit.valid(), true);
    REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(0, {0x40, 0xef, 8, 0x60}), true);
    REQUIRE_EQ(host.submitProgram(edit), true);
    std::array<float, 1600> output{};
    auto frame = std::make_unique<OpllScopeFrame>();
    REQUIRE_EQ(host.render(output).ok(), true);
    while (host.pollOpllScope(*frame)) {}
    REQUIRE_EQ(host.setScopeSelection(1, 1), true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 60)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    const auto old_generation = frame->track_note_generation[0];
    std::array<float, 1598> partial{};
    std::array<float, 2> one_sample{};
    REQUIRE_EQ(host.render(partial).ok(), true); // 799 samples into the tick.
    REQUIRE_EQ(host.pollOpllScope(*frame), false);
    REQUIRE_EQ(host.setScopeSelection(1, 2), true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 72)), true);
    REQUIRE_EQ(host.render(one_sample).ok(), true); // Runtime NoteOn has not run.
    REQUIRE_EQ(host.pollOpllScope(*frame), false);
    REQUIRE_EQ(host.render(partial).ok(), true); // 799 samples of the new voice.
    REQUIRE_EQ(host.pollOpllScope(*frame), false);
    REQUIRE_EQ(host.render(one_sample).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->selection_context, 2ULL);
    REQUIRE_EQ(frame->captured_track_mask, 1U);
    REQUIRE_EQ(frame->track_note_generation[0] > old_generation, true);
    REQUIRE_EQ(frame->playback_positions[0].count, 0U);
    REQUIRE_EQ(frame->sample_end, 3200ULL);

    // An accepted NoteOn superseded by keyoff before execution must never
    // publish the preceding physical channel as a newly started voice.
    REQUIRE_EQ(host.setScopeSelection(1, 3), true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOn(0, 67)), true);
    REQUIRE_EQ(host.submit(EngineCommand::noteOff(0)), true);
    REQUIRE_EQ(host.render(output).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->captured_track_mask, 0U);
}

void testScopeCaptureRestartDiscardsPartialWindow() {
    RealtimeEngineHost host;
    auto frame = std::make_unique<OpllScopeFrame>();
    std::array<float, 512> initial{};
    std::array<float, 1600> gap{};
    std::array<float, 1598> partial{};
    std::array<float, 2> final_sample{};
    REQUIRE_EQ(host.render(initial).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), false);
    host.setOpllScopeEnabled(false);
    REQUIRE_EQ(host.render(gap).ok(), true);
    host.setOpllScopeEnabled(true);
    REQUIRE_EQ(host.render(partial).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), false);
    REQUIRE_EQ(host.render(final_sample).ok(), true);
    REQUIRE_EQ(host.pollOpllScope(*frame), true);
    REQUIRE_EQ(frame->sample_end, 1856ULL);
}

void testScopeLongCallbacksPreservePcmAndEveryWindow() {
    using namespace mgstc::engine;
    RealtimeEngineHost observed, control;
    control.setOpllScopeEnabled(false);
    const auto configure = [](RealtimeEngineHost& host, bool fault) {
        auto edit = host.beginProgramEdit();
        REQUIRE_EQ(edit.valid(), true);
        if (fault) {
            REQUIRE_EQ(edit.engine->session().setSequenceEnvelope(0, {0xef, 2, 0x7f}), true);
        } else {
            REQUIRE_EQ(compileCompositeProgram(*edit.engine, scopeCaptureFixture(), {}), true);
        }
        REQUIRE_EQ(host.submitProgram(edit), true);
        for (const auto track : fault ? std::vector<std::uint8_t>{0} : std::vector<std::uint8_t>{0, 1, 3, 4, 8, 9})
            REQUIRE_EQ(host.submit(EngineCommand::noteOn(track, 24)), true);
    };
    configure(observed, false); configure(control, false);
    std::uint64_t previous_end = 0;
    auto captured = std::make_unique<OpllScopeFrame>();
    const auto compare = [](const RenderResult& a, const RenderResult& b) {
        REQUIRE_EQ(a.frames, b.frames); REQUIRE_EQ(a.error, b.error);
        REQUIRE_EQ(a.clipped, b.clipped); REQUIRE_EQ(a.tick_result.tick, b.tick_result.tick);
        REQUIRE_EQ(a.tick_result.track, b.tick_result.track);
        REQUIRE_EQ(a.tick_result.sequence_error, b.tick_result.sequence_error);
        REQUIRE_EQ(a.tick_result.map_error, b.tick_result.map_error);
    };
    for (const auto frames : {256, 2048, 801, 1600, 1, 513, 4096}) {
        std::vector<float> a(static_cast<std::size_t>(frames) * 2), b(a.size());
        compare(observed.render(a), control.render(b));
        REQUIRE_EQ(a, b);
        while (observed.pollOpllScope(*captured)) {
            REQUIRE_EQ(captured->sample_end, previous_end + captured->kSampleCount);
            previous_end = captured->sample_end;
        }
    }
    REQUIRE_EQ(previous_end > 8000, true);
    std::array<float, 1601> odd_a{}, odd_b{};
    const auto odd_result = observed.render(odd_a);
    compare(odd_result, control.render(odd_b));
    REQUIRE_EQ(odd_result.error, RenderError::InvalidBuffer);
    REQUIRE_EQ(odd_result.frames, std::size_t{0});
    REQUIRE_EQ(odd_a, odd_b);
    compare(observed.render({}), control.render({}));
    std::array<float, 1600> tail_a{}, tail_b{};
    compare(observed.render(tail_a), control.render(tail_b));
    REQUIRE_EQ(tail_a, tail_b);
    while (observed.pollOpllScope(*captured)) {
        REQUIRE_EQ(captured->sample_end, previous_end + captured->kSampleCount);
        previous_end = captured->sample_end;
    }
    REQUIRE_EQ(observed.scopeDroppedFrames(), 0ULL);
    RealtimeEngineHost faulty, faulty_control;
    faulty_control.setOpllScopeEnabled(false);
    configure(faulty, true); configure(faulty_control, true);
    std::array<float, 8192> a{}, b{};
    a.fill(0.5F); b.fill(0.5F);
    const auto failed = faulty.render(a);
    compare(failed, faulty_control.render(b));
    REQUIRE_EQ(failed.error, RenderError::Runtime);
    REQUIRE_EQ(failed.frames, std::size_t{1600});
    REQUIRE_EQ(a, b);
    REQUIRE_EQ(std::all_of(a.begin() + 3200, a.end(), [](float value) { return value == 0; }), true);
}

void testScopeCaptureControlledCostBenchmark() {
    using namespace mgstc::engine;
    // Time a bounded, already configured callback workload. This measures CPU
    // cost only, not key-to-speaker latency or real device dropouts.
    const auto model = scopeCaptureFixture();
    auto setup_core = std::make_unique<EngineCore>();
    CompositePlaybackPlan plan;
    REQUIRE_EQ(compileCompositeProgram(*setup_core, model, {}, &plan), true);
    for (const auto& binding : plan.audible_layers)
        REQUIRE_EQ(setup_core->session().queueNoteOn(plan.physicalTrack(binding, 0),
            static_cast<std::uint8_t>(binding.layer_index < 3 ? 60 : 67)), true);
    REQUIRE_EQ(setup_core->session().processTick().ok(), true);
    const auto writes = setup_core->session().writes();
    constexpr std::array<std::uint32_t, 3> masks{0U, (1U << 0) | (1U << 3) | (1U << 8), 0x3fffffU};
    for (const auto mask : masks) {
        ChipRack rack;
        REQUIRE_EQ(rack.apply(writes), true);
        for (int sample = 0; sample < 4096; ++sample) static_cast<void>(rack.renderSampleMask(mask));
        std::vector<double> durations;
        double checksum{};
        for (int block = 0; block < 80; ++block) {
            const auto start = std::chrono::steady_clock::now();
            for (int sample = 0; sample < 256; ++sample) {
                const auto value = rack.renderSampleMask(mask);
                checksum += value.opll + value.scc + value.psg + value.channels[0];
            }
            durations.push_back(std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - start).count());
        }
        std::sort(durations.begin(), durations.end());
        const auto total = std::accumulate(durations.begin(), durations.end(), 0.0);
        std::cout << "scope_capture_benchmark mask=" << mask << " frames=256 mean_us=" << total / durations.size()
            << " p95_us=" << durations[75] << " p99_us=" << durations[79] << " checksum=" << checksum << '\n';
    }
    for (const bool enabled : {false, true}) {
        auto core = std::make_unique<EngineCore>();
        REQUIRE_EQ(compileCompositeProgram(*core, model, {}, &plan), true);
        core->setOpllScopeEnabled(enabled);
        for (const auto& binding : plan.audible_layers)
            REQUIRE_EQ(core->session().queueNoteOn(plan.physicalTrack(binding, 0), 60), true);
        std::array<float, 512> output{};
        const auto start = std::chrono::steady_clock::now();
        for (int block = 0; block < 80; ++block) REQUIRE_EQ(core->render(output).ok(), true);
        const double elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        std::cout << "scope_mix_capture_benchmark enabled=" << enabled << " frames=256 mean_us=" << elapsed / 80 << '\n';
    }

    for (const unsigned scenario_kind : {0U, 1U, 2U, 3U, 4U}) {
        for (const bool polyphonic : {false, true}) {
            auto scenario = defaultCompositeTimbre();
            if (scenario_kind == 0) {
                const auto opll = scenario.layers.back();
                scenario.layers = {opll};
            }
            for (auto& layer : scenario.layers) {
                seedDefaultLayerTimbre(scenario, layer);
                layer.volume_envelope.kind = EnvelopeKind::Sequence;
                layer.volume_envelope.events = {{.kind = EnvelopeEventKind::Volume, .value = 15, .count = 0}};
                layer.envelope_timeline.length_counts = 32;
                layer.envelope_timeline.loop_start_count = 0;
                layer.envelope_timeline.loop_end_count = 32;
            }
            if (scenario_kind == 2) {
                auto& layer = scenario.layers.back();
                layer.timbre_automation = {
                    {.kind = EnvelopeEventKind::Timbre, .value = 1, .count = 8, .timbre_pick = TimbrePick::OpllRom},
                    {.kind = EnvelopeEventKind::Timbre, .value = 4, .count = 16, .timbre_pick = TimbrePick::OpllRom}};
                REQUIRE_EQ(layerEnvelopeHasPatchSlide(layer), true);
            }
            if (scenario_kind == 3) {
                auto& layer = scenario.layers[1];
                auto destination = *layer.base_timbre;
                destination.library_id = allocateCompositeOwnedTimbreId(scenario);
                for (std::size_t i = 0; i < destination.scc_waveform.size(); ++i)
                    destination.scc_waveform[i] = static_cast<std::uint8_t>(i < 16 ? 100 : -100);
                scenario.embedded_timbres.push_back(destination);
                layer.timbre_automation = {{.kind = EnvelopeEventKind::Timbre, .count = 16,
                    .target_library_id = destination.library_id,
                    .scc_morph = {.enabled = true, .intermediate_count = 2,
                        .distribution_mode = SccMorphDistributionMode::TimeDistribution}}};
            }
            for (unsigned mode = 0; mode < 3; ++mode) {
                RealtimeEngineHost host;
                host.setOpllScopeEnabled(mode != 0);
                auto edit = host.beginProgramEdit();
                REQUIRE_EQ(edit.valid(), true);
                REQUIRE_EQ(compileCompositeProgram(*edit.engine, scenario, {.polyphonic = polyphonic}, &plan), true);
                REQUIRE_EQ(host.submitProgram(edit), true);
                std::array<float, 512> output{};
                REQUIRE_EQ(host.render(output).ok(), true);
                auto captured = std::make_unique<OpllScopeFrame>();
                while (host.pollOpllScope(*captured)) {}
                const auto voices = polyphonic ? 2U : 1U;
                for (unsigned voice = 0; voice < voices; ++voice) {
                    if (mode == 2 && voice + 1 == voices) {
                        std::uint32_t mask{};
                        for (const auto& binding : plan.audible_layers)
                            mask |= 1U << plan.physicalTrack(binding, static_cast<std::uint8_t>(voice));
                        REQUIRE_EQ(host.setScopeSelection(mask, 1), true);
                    }
                    for (const auto& binding : plan.audible_layers)
                        REQUIRE_EQ(host.submit(EngineCommand::noteOn(plan.physicalTrack(binding, static_cast<std::uint8_t>(voice)),
                            static_cast<std::uint8_t>(voice == 0 ? 60 : 67))), true);
                }
                for (int block = 0; block < 8; ++block) {
                    REQUIRE_EQ(host.render(output).ok(), true);
                    while (host.pollOpllScope(*captured)) {}
                }
                std::vector<double> render_times;
                std::vector<double> transfer_times;
                render_times.reserve(128); transfer_times.reserve(128);
                std::uint32_t transfers{};
                const int blocks = scenario_kind == 4 ? 200 : 128;
                render_times.reserve(blocks); transfer_times.reserve(blocks);
                for (int block = 0; block < blocks; ++block) {
                    if (scenario_kind == 4 && block == 180) {
                        for (unsigned voice = 0; voice < voices; ++voice)
                            for (const auto& binding : plan.audible_layers)
                                REQUIRE_EQ(host.submit(EngineCommand::noteOff(
                                    plan.physicalTrack(binding, static_cast<std::uint8_t>(voice)))), true);
                    }
                    const auto start = std::chrono::steady_clock::now();
                    const auto result = host.render(output);
                    const auto rendered = std::chrono::steady_clock::now();
                    while (host.pollOpllScope(*captured)) ++transfers;
                    const auto copied = std::chrono::steady_clock::now();
                    REQUIRE_EQ(result.ok(), true);
                    render_times.push_back(std::chrono::duration<double, std::micro>(rendered - start).count());
                    transfer_times.push_back(std::chrono::duration<double, std::micro>(copied - rendered).count());
                }
                const auto transfer_total = std::accumulate(transfer_times.begin(), transfer_times.end(), 0.0);
                const auto render_total = std::accumulate(render_times.begin(), render_times.end(), 0.0);
                std::sort(render_times.begin(), render_times.end());
                const auto scenario_name = std::array{"opll", "composite", "rom_patchslide", "scc_morph", "one_second_preview"}[scenario_kind];
                std::cout << "scope_host_benchmark scenario=" << scenario_name
                    << " voices=" << voices << " mode=" << mode << " frames=256 blocks=" << blocks
                    << " render_mean_us=" << render_total / blocks
                    << " render_p95_us=" << render_times[(blocks * 95 + 99) / 100 - 1]
                    << " render_p99_us=" << render_times[(blocks * 99 + 99) / 100 - 1]
                    << " poll_mean_us=" << transfer_total / blocks << " transferred=" << transfers
                    << " queue_drops=" << host.scopeDroppedFrames() << '\n';
                REQUIRE_EQ(host.scopeDroppedFrames(), 0ULL);
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--mamidi-lease-probe") {
        mgstc::engine::RealtimeEngineHost host;
        host.setMAmidiSettings({.host = "127.0.0.1",
            .port = static_cast<std::uint16_t>(std::stoi(argv[2]))});
        const bool acquired = host.setSoundOutputKind(mgstc::engine::SoundOutputKind::MAmidiMemo);
        return !acquired && !host.ownsHardwareOutput()
            && host.soundOutputKind() == mgstc::engine::SoundOutputKind::Emulator
            && host.soundOutputLastError().find("another MGSTC process") != std::string::npos
            ? 0 : 1;
    }
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"ScopePlaybackPositionObservesCommandsAndLoop", testScopePlaybackPositionObservesCommandsAndLoop},
        {"ScopeAuthoredRampCountMapping", testScopeAuthoredRampCountMapping},
        {"ScopeTerminalHoldReachesAuthoredEnd", testScopeTerminalHoldReachesAuthoredEnd},
        {"ScopeTerminalHoldStopsAtBudgetPrefix", testScopeTerminalHoldStopsAtBudgetPrefix},
        {"ScopeShortSplitAndImportedRampPositions", testScopeShortSplitAndImportedRampPositions},
        {"ScopeOpllPolyMixAndReleaseMatchesAudibleBus", testScopeOpllPolyMixAndReleaseMatchesAudibleBus},
        {"ScopeSelectedChannelsPreserveMixAndIndependentOutputs", testScopeSelectedChannelsPreserveMixAndIndependentOutputs},
        {"ScopeSelectionWaitsForActualNoteAndRetainsRelease", testScopeSelectionWaitsForActualNoteAndRetainsRelease},
        {"ScopeProgramEpochAcrossSlotReuseAndReset", testScopeProgramEpochAcrossSlotReuseAndReset},
        {"ScopeRetriggerMidTickExcludesPreviousPhysicalVoice", testScopeRetriggerMidTickExcludesPreviousPhysicalVoice},
        {"ScopeCaptureRestartDiscardsPartialWindow", testScopeCaptureRestartDiscardsPartialWindow},
        {"ScopeLongCallbacksPreservePcmAndEveryWindow", testScopeLongCallbacksPreservePcmAndEveryWindow},
        {"ScopeCaptureControlledCostBenchmark", testScopeCaptureControlledCostBenchmark},
        {"TickClockSplitsVariableCallbacks", testTickClockSplitsVariableCallbacks},
        {"AdjacentVolumesAreOneTickApart", testAdjacentVolumesAreOneTickApart},
        {"FourCountHoldsCompat", testFourCountHoldsCompat},
        {"PatchAndRegisterWriteAreZeroTime", testPatchAndRegisterWriteAreZeroTime},
        {"RampUsesIntegerRemainderDistribution", testRampUsesIntegerRemainderDistribution},
        {"AutomaticVolumeOpcode", testAutomaticVolumeOpcode},
        {"FToZeroOver100MatchesObservedDriverTicks", testFToZeroOver100MatchesObservedDriverTicks},
        {"Count255RampReachesTargetWithoutWrap", testCount255RampReachesTargetWithoutWrap},
        {"ZeroCountRampConsumesItsExecutionTick", testZeroCountRampConsumesItsExecutionTick},
        {"ObservedDuration50And5RampTicks", testObservedDuration50And5RampTicks},
        {"RampStepWidthsFollowIntegerRemainderPattern", testRampStepWidthsFollowIntegerRemainderPattern},
        {"FrequencyDeltasAreSignedAndCumulativeEvents", testFrequencyDeltasAreSignedAndCumulativeEvents},
        {"NoWaitLoopHitsInstructionBudget", testNoWaitLoopHitsInstructionBudget},
        {"OneCountVolumeLoopHoldsWithoutBudgetFault",
         testOneCountVolumeLoopHoldsWithoutBudgetFault},
        {"EmptyEnvelopeLoopMutesTrackVolume",
         testEmptyEnvelopeLoopMutesTrackVolume},
        {"RuntimeSequenceFaultLatchesOnlyFailedTrack", testRuntimeSequenceFaultLatchesOnlyFailedTrack},
        {"RuntimeSequenceFaultRetriesMuteAfterBufferOverflow", testRuntimeSequenceFaultRetriesMuteAfterBufferOverflow},
        {"RuntimeSequenceFaultMutesAfterSharedRegisterWrites", testRuntimeSequenceFaultMutesAfterSharedRegisterWrites},
        {"DirectShortNoteTickBoundaries", testDirectShortNoteTickBoundaries},
        {"DirectShortNoteCancellationAndRetrigger", testDirectShortNoteCancellationAndRetrigger},
        {"DirectRateShortNoteRequiresPositiveLength", testDirectRateShortNoteRequiresPositiveLength},
        {"EngineCoreRetriesSequenceFaultMuteAfterChipWriteError", testEngineCoreRetriesSequenceFaultMuteAfterChipWriteError},
        {"OneCountSustainLoopFormatsHoldInsideBrackets",
         testOneCountSustainLoopFormatsHoldInsideBrackets},
        {"CompositeSequenceLanesLoopIndependently", testCompositeSequenceLanesLoopIndependently},
        {"CompositeAutomaticVolumeRoundTripsThroughMgsc", testCompositeAutomaticVolumeRoundTripsThroughMgsc},
        {"SingleCountAutomaticVolumeIsImmediate", testSingleCountAutomaticVolumeIsImmediate},
        {"TrackSetupRejectsOutOfRangeEnvelopeNumber", testTrackSetupRejectsOutOfRangeEnvelopeNumber},
        {"ImportedZeroCountRampNormalizesOneTickVolume", testImportedZeroCountRampNormalizesOneTickVolume},
        {"ImportedZeroCountRampKeepsLoopAndBoundaries", testImportedZeroCountRampKeepsLoopAndBoundaries},
        {"LegacyImportedZeroSpanPreservesAuthoringAndStopsOutput", testLegacyImportedZeroSpanPreservesAuthoringAndStopsOutput},
        {"MgsRestrictedCommandConflictsKeepCountTypeAndZone", testMgsRestrictedCommandConflictsKeepCountTypeAndZone},
        {"MgsRestrictedCommandZonesAndCapacityProbe", testMgsRestrictedCommandZonesAndCapacityProbe},
        {"MgsImplicitBaseCommandConflictStopsOutput", testMgsImplicitBaseCommandConflictStopsOutput},
        {"MgsCommandConflictsReachExportCompileAndSaveWithoutChangingRawState", testMgsCommandConflictsReachExportCompileAndSaveWithoutChangingRawState},
        {"MgsCommandConflictClassificationRequiresResolvedSnapshots", testMgsCommandConflictClassificationRequiresResolvedSnapshots},
        {"LegacyImportedTimingStateClassification", testLegacyImportedTimingStateClassification},
        {"ImportedAutomaticRampKeepsOriginalExecutionTiming",
         testImportedAutomaticRampKeepsOriginalExecutionTiming},
        {"OversizedPitchModulationEnvelopeExportsAndAuditionsPlayablePrefix",
         testOversizedPitchModulationEnvelopeExportsAndAuditionsPlayablePrefix},
        {"OverLimitEnvelopeUsesSameOrderedPrefixForExportAndCompile",
         testOverLimitEnvelopeUsesSameOrderedPrefixForExportAndCompile},
        {"OverLimitAuthoredLoopIsExportedAsSafeFinitePrefix",
         testOverLimitAuthoredLoopIsExportedAsSafeFinitePrefix},
        {"OverLimitPrefixKeepsAutomaticVolumeRampWhole",
         testOverLimitPrefixKeepsAutomaticVolumeRampWhole},
        {"DefaultWaitDoesNotBlockAutomaticOscillateLoopOptimization",
         testDefaultWaitDoesNotBlockAutomaticOscillateLoopOptimization},
        {"MgscEnvelope253ByteBoundary", testMgscEnvelope253ByteBoundary},
        {"PreciseAutomaticKeepsUnsplitRampVolumes", testPreciseAutomaticKeepsUnsplitRampVolumes},
        {"CompositeAutomaticVolumeRejectsMgscCount240", testCompositeAutomaticVolumeRejectsMgscCount240},
        {"CompositeSequenceEnvelopeHeaderModeNoise",
         testCompositeSequenceEnvelopeHeaderModeNoise},
        {"PsgModeNoiseBothSidesOfSameLoopCount", testPsgModeNoiseBothSidesOfSameLoopCount},
        {"RateEnvelopeNativePhases", testRateEnvelopeNativePhases},
        {"RateEnvelopeTestRateQuantizedKeyOff", testRateEnvelopeTestRateQuantizedKeyOff},
        {"TraceRateEnvelopePreviewKeyOff", testTraceRateEnvelopePreviewKeyOff},
        {"RateEnvelopeHandleDragUpdatesCoupledParams", testRateEnvelopeHandleDragUpdatesCoupledParams},
        {"SeedDefaultLayerTimbreOpllViolinAndSccTriangle", testSeedDefaultLayerTimbreOpllViolinAndSccTriangle},
        {"RateEnvelopeMgscModeNoiseRoundTrip", testRateEnvelopeMgscModeNoiseRoundTrip},
        {"CompositeRateEnvelopeFormat18RoundTrip", testCompositeRateEnvelopeFormat18RoundTrip},
        {"OpllKeyOffDoesNotStartSoftwareRelease", testOpllKeyOffDoesNotStartSoftwareRelease},
        {"VolumeCombination", testVolumeCombination},
        {"ChipVolumeLaneAmplitude", testChipVolumeLaneAmplitude},
        {"ChipSpecificVolumeMapping", testChipSpecificVolumeMapping},
        {"MgsdrvNoteTables", testMgsdrvNoteTables},
        {"SccAdapterPlaysLabeledC4Near261Hz", testSccAdapterPlaysLabeledC4Near261Hz},
        {"RuntimePsgNoteOnOrderMatchesObservedBoundary", testRuntimePsgNoteOnOrderMatchesObservedBoundary},
        {"RuntimeTrackMicroDetuneMatchesObservedVgm", testRuntimeTrackMicroDetuneMatchesObservedVgm},
#if MGSTC_HAS_PRIVATE_MGSDRV_FIXTURE
        {"RuntimeBoundaryWritesMatchVgmFixture", testRuntimeBoundaryWritesMatchVgmFixture},
#endif
        {"RuntimeSccKeyMaskPreservesOtherChannels", testRuntimeSccKeyMaskPreservesOtherChannels},
        {"RuntimeSccRateEnvelopeKeepsGateDuringRelease", testRuntimeSccRateEnvelopeKeepsGateDuringRelease},
        {"RuntimeRateReleaseQuiescesGatedTracks", testRuntimeRateReleaseQuiescesGatedTracks},
        {"RuntimeRateReleaseSharedPsgWrites", testRuntimeRateReleaseSharedPsgWrites},
        {"RuntimeRateReleaseRetriesDiscardedTick", testRuntimeRateReleaseRetriesDiscardedTick},
        {"RuntimeRateReleaseWaitsForPhaseAndInternalZero", testRuntimeRateReleaseWaitsForPhaseAndInternalZero},
        {"RuntimeRateReleasePreservesOtherSccChannels", testRuntimeRateReleasePreservesOtherSccChannels},
        {"RuntimeRateReleaseKeepsPsgHardwareEnvelopeBusy", testRuntimeRateReleaseKeepsPsgHardwareEnvelopeBusy},
        {"RuntimePsgSequenceKeyOffStaysSilent", testRuntimePsgSequenceKeyOffStaysSilent},
        {"AuditionGateSuppressesEnvelopeUntilNoteOn", testAuditionGateSuppressesEnvelopeUntilNoteOn},
        {"RuntimeOpllKeyOnAndOffRegisters", testRuntimeOpllKeyOnAndOffRegisters},
        {"CompositeAutomaticRampAuditionMatchesOpllMmlPitchTicks",
         testCompositeAutomaticRampAuditionMatchesOpllMmlPitchTicks},
        {"RuntimeOpllKeyOffKeepsFrequencyDetune",
         testRuntimeOpllKeyOffKeepsFrequencyDetune},
        {"ChipRackRendersAllThreeChips", testChipRackRendersAllThreeChips},
        {"EmulatorSoundOutputMirrorsChipRack", testEmulatorSoundOutputMirrorsChipRack},
        {"MAmidiChipRegisterMap", testMAmidiChipRegisterMap},
        {"MAmidiMemoSoundOutputOpenFailsWithoutServer", testMAmidiMemoSoundOutputOpenFailsWithoutServer},
        {"MAmidiRpcClientConnectsToMockChipServer", testMAmidiRpcClientConnectsToMockChipServer},
        {"EngineCoreRemoteBackendSilencesLocalMix", testEngineCoreRemoteBackendSilencesLocalMix},
        {"EngineCoreOfflineMirrorsWithoutRemoteWrites", testEngineCoreOfflineMirrorsWithoutRemoteWrites},
        {"MAmidiIdleWaitsForServerAcknowledgement", testMAmidiIdleWaitsForServerAcknowledgement},
        {"MAmidiCongestionContinuesMirrorAndRecoversFreshNotes", testMAmidiCongestionContinuesMirrorAndRecoversFreshNotes},
        {"MAmidiCongestionFailureClassification", testMAmidiCongestionFailureClassification},
        {"MAmidiRecoveryRestoresLevelsWithoutRetriggering", testMAmidiRecoveryRestoresLevelsWithoutRetriggering},
        {"MAmidiRecoveryPreservesFreshManualWrites", testMAmidiRecoveryPreservesFreshManualWrites},
        {"MAmidiHostCongestionMaintainsSelection", testMAmidiHostCongestionMaintainsSelection},
        {"MAmidiHostManualHandoffAndOffline", testMAmidiHostManualHandoffAndOffline},
        {"MAmidiTransitionTimeoutPreservesOwnerAndRetries", testMAmidiTransitionTimeoutPreservesOwnerAndRetries},
        {"MAmidiSharedLeaseTimeoutPreservesOtherHost", testMAmidiSharedLeaseTimeoutPreservesOtherHost},
#ifdef _WIN32
        {"HardwareControlSingleFlightOwnsResultAndStorageFailure", testHardwareControlSingleFlightOwnsResultAndStorageFailure},
        {"HardwareControlKeepsAcceptedSettingsOnConnectionFailureAndCloseWarning", testHardwareControlKeepsAcceptedSettingsOnConnectionFailureAndCloseWarning},
#endif
        {"MAmidiStopSurvivesFullQueueAndOfflineCancelsBlockedBatch", testMAmidiStopSurvivesFullQueueAndOfflineCancelsBlockedBatch},
        {"EngineCoreWaveformMonitorKeepsScopeWithSilentMix", testEngineCoreWaveformMonitorKeepsScopeWithSilentMix},
        {"EngineCoreSplitsAtEightHundredFrameBoundary", testEngineCoreSplitsAtEightHundredFrameBoundary},
        {"EngineCoreValidatesAndClampsOutput", testEngineCoreValidatesAndClampsOutput},
        {"EngineCorePublishesOneSixtiethOpllScope", testEngineCorePublishesOneSixtiethOpllScope},
        {"SccPresetGenerationIncludesDocumentedHarmonics", testSccPresetGenerationIncludesDocumentedHarmonics},
        {"SccAverageUsesCircularThreeSampleWindow", testSccAverageUsesCircularThreeSampleWindow},
        {"SccMergeFindsCircularPhaseAndPreservesLevel", testSccMergeFindsCircularPhaseAndPreservesLevel},
        {"SccRandomPresetRecipesAreDeterministicAndCoverOptions", testSccRandomPresetRecipesAreDeterministicAndCoverOptions},
        {"SccWaveformUtilityTransforms", testSccWaveformUtilityTransforms},
        {"RuntimeUsesMgsTrackOrder", testRuntimeUsesMgsTrackOrder},
        {"PsgToneNoiseAndFrequencyMapping", testPsgToneNoiseAndFrequencyMapping},
        {"SccWaveUsesSharedChannelFourFiveRam", testSccWaveUsesSharedChannelFourFiveRam},
        {"OpllOriginalPatchThenYThenVolume", testOpllOriginalPatchThenYThenVolume},
        {"SccFrequencyDeltaAndIgnoredY", testSccFrequencyDeltaAndIgnoredY},
        {"OpllFrequencyDeltaKeepsMgsdrvOctaveWindow", testOpllFrequencyDeltaKeepsMgsdrvOctaveWindow},
        {"PsgAndSccFrequencyDeltaWraps16Bit", testPsgAndSccFrequencyDeltaWraps16Bit},
        {"OpllFrequencyDeltaPackedOverflowsBlock", testOpllFrequencyDeltaPackedOverflowsBlock},
        {"RegisterWriteBufferPreservesDuplicatesAndStopsAtCapacity", testRegisterWriteBufferPreservesDuplicatesAndStopsAtCapacity},
        {"PsgHardwareEnvelopeSharedState", testPsgHardwareEnvelopeSharedState},
        {"PsgHardwareShapeRestartSuppression", testPsgHardwareShapeRestartSuppression},
        {"NineVoiceRhythmSharedRegisters", testNineVoiceRhythmSharedRegisters},
        {"NineVoiceRhythmRetriggerWritesOffThenOn", testNineVoiceRhythmRetriggerWritesOffThenOn},
        {"RuntimeAppliesTrackAndCommonAttenuation", testRuntimeAppliesTrackAndCommonAttenuation},
        {"RuntimeRetriggerRestartsSequenceOnSameTick", testRuntimeRetriggerRestartsSequenceOnSameTick},
        {"RuntimePsgHardwareEnvelopeOverridesSoftwareVolume", testRuntimePsgHardwareEnvelopeOverridesSoftwareVolume},
        {"SpscQueuePreservesFifoAcrossWrap", testSpscQueuePreservesFifoAcrossWrap},
        {"SpscQueueTransfersConcurrently", testSpscQueueTransfersConcurrently},
        {"RealtimeHostDrainsCommandsAndReportsRejections", testRealtimeHostDrainsCommandsAndReportsRejections},
        {"RealtimeHostCommandQueueHasFixedCapacity", testRealtimeHostCommandQueueHasFixedCapacity},
        {"RealtimeHostDrainsPendingProgramLoads",
         testRealtimeHostDrainsPendingProgramLoads},
        {"ProgramPoolLimitsEditingAndReusesReleasedSlot", testProgramPoolLimitsEditingAndReusesReleasedSlot},
        {"ProgramSnapshotActivatesAndRetriggersWithoutAudioAllocation", testProgramSnapshotActivatesAndRetriggersWithoutAudioAllocation},
        {"RealtimeHostPublishesOpllScopeToUiQueue", testRealtimeHostPublishesOpllScopeToUiQueue},
        {"RealtimeHostPollLatestOpllScopeIsBoundedAndCoalesces",
         testRealtimeHostPollLatestOpllScopeIsBoundedAndCoalesces},
        {"RealtimeHostSpectrogramCaptureIsOptInAndKeepsLastNote", testRealtimeHostSpectrogramCaptureIsOptInAndKeepsLastNote},
        {"InvalidAuditionKeepsProgramEditable", testInvalidAuditionKeepsProgramEditable},
        {"OpllPatchSemanticRoundTrip", testOpllPatchSemanticRoundTrip},
        {"Ym2413RomPatchesComeFromEmu2413Table", testYm2413RomPatchesComeFromEmu2413Table},
        {"OpllEnvelopeTraceUsesEmu2413EgAndKeyOff", testOpllEnvelopeTraceUsesEmu2413EgAndKeyOff},
        {"MgsOpllDefinitionImportExportRoundTrip", testMgsOpllDefinitionImportExportRoundTrip},
        {"MgsSccDefinitionImportExportRoundTrip", testMgsSccDefinitionImportExportRoundTrip},
        {"TimbreLibraryCrudAndVersionedRoundTrip", testTimbreLibraryCrudAndVersionedRoundTrip},
        {"TimbreTagsNormalizeMatchAndCollectUsage", testTimbreTagsNormalizeMatchAndCollectUsage},
        {"TimbreLibrarySelectedExportAndNonDestructiveImport", testTimbreLibrarySelectedExportAndNonDestructiveImport},
        {"MissingOpllAuthoringCopy", testMissingOpllAuthoringCopy},
        {"ToneLibrarySqliteV1RoundTripAndPortableFormat", testToneLibrarySqliteV1RoundTripAndPortableFormat},
        {"ToneLibrarySchemaV2PreservesMembers", testToneLibrarySchemaV2PreservesMembers},
        {"FurnaceWavetableAndInstrumentExchange", testFurnaceWavetableAndInstrumentExchange},
        {"FurnaceWaveListByteCountBoundaries", testFurnaceWaveListByteCountBoundaries},
        {"MgstcToneSetFileRoundTripAndFailedWrite", testMgstcToneSetFileRoundTripAndFailedWrite},
        {"EditorSetFilterAndMembershipAppend", testEditorSetFilterAndMembershipAppend},
        {"ToneLibraryStartupRecovery", testToneLibraryStartupRecovery},
        {"SccMorphDistributionPersistence", testSccMorphDistributionPersistence},
        {"PreviousCompositeLibraryPayloadLoadsAndUpgradesOnSave", testPreviousCompositeLibraryPayloadLoadsAndUpgradesOnSave},
        {"WavePcmCycleConvertsToScc", testWavePcmCycleConvertsToScc},
        {"WaveCycleProducesValidOpllApproximation", testWaveCycleProducesValidOpllApproximation},
        {"SccApproximationMatchesSameRuntimeMidiPitch", testSccApproximationMatchesSameRuntimeMidiPitch},
        {"SineReferencePeriodIsNotOctaveDoubled", testSineReferencePeriodIsNotOctaveDoubled},
        {"OpllToSccReferenceCapturePitchAndCycle", testOpllToSccReferenceCapturePitchAndCycle},
        {"WavePcmProducesDeterministicTimedOpllApproximation", testWavePcmProducesDeterministicTimedOpllApproximation},
        {"OpllThoroughCompactProgressAndWorkerDeterminism", testOpllThoroughCompactProgressAndWorkerDeterminism},
        {"OpllControlledCancellationDiscardsCandidates", testOpllControlledCancellationDiscardsCandidates},
        {"DefaultCompositeTimbreHasThreeAudibleSources", testDefaultCompositeTimbreHasThreeAudibleSources},
        {"OpllContinuousTimeoutNeverPublishesPartialCandidates", testOpllContinuousTimeoutNeverPublishesPartialCandidates},
        {"MgsCompositeSourceRoundTrip", testMgsCompositeSourceRoundTrip},
        {"MgsCompositeMissingOpllBase", testMgsCompositeMissingOpllBase},
        {"CompositeLayerRemovalReusesFreedChannel", testCompositeLayerRemovalReusesFreedChannel},
        {"CompositeLayerDuplicateUsesLowestFreeSameSourceChannel",
         testCompositeLayerDuplicateUsesLowestFreeSameSourceChannel},
        {"EnvelopeTimelineInspectorRangeNormalization", testEnvelopeTimelineInspectorRangeNormalization},
        {"OpllRegisterAutoRiseExpandsToYInMgsc", testOpllRegisterAutoRiseExpandsToYInMgsc},
        {"LeadingBaseAtRestoresOriginalToneForYAndTlFbAuto",
         testLeadingBaseAtRestoresOriginalToneForYAndTlFbAuto},
        {"OpllRegisterAutoExclusivityAndExpandFlags",
         testOpllRegisterAutoExclusivityAndExpandFlags},
        {"StartDelayMillisecondsFollowsMgscTempoForRAndRPercent",
         testStartDelayMillisecondsFollowsMgscTempoForRAndRPercent},
        {"OpllRegisterAutoPacksFromActiveOriginalAndSkipsRom",
         testOpllRegisterAutoPacksFromActiveOriginalAndSkipsRom},
        {"OpllOriginalRegisterImageAtAppliesPriorYAndExcludesSameCount",
         testOpllOriginalRegisterImageAtAppliesPriorYAndExcludesSameCount},
        {"OpllOriginalRegisterImageIncludesRegisterAuto",
         testOpllOriginalRegisterImageIncludesRegisterAuto},
        {"CompositeEnvelopeFormatsOneSharedMgscLoop", testCompositeEnvelopeFormatsOneSharedMgscLoop},
        {"CompositeEnvelopeLoopPrefixAndBodyPitchSemantics", testCompositeEnvelopeLoopPrefixAndBodyPitchSemantics},
        {"CompositeEnvelopeMgscOutputRules", testCompositeEnvelopeMgscOutputRules},
        {"CompositeSoloPitchAndChannelValidation", testCompositeSoloPitchAndChannelValidation},
        {"CompositeSavedTimbreRevisionAndNumberAssignment", testCompositeSavedTimbreRevisionAndNumberAssignment},
        {"OriginalTimbreSessionAllocationStarts", testOriginalTimbreSessionAllocationStarts},
        {"ReconcileLayerTimbreIdentitySharesAndSplits", testReconcileLayerTimbreIdentitySharesAndSplits},
        {"CompositeLoopEditingPreservesEveryCommandAndZone", testCompositeLoopEditingPreservesEveryCommandAndZone},
        {"CompositeLoopProfileRoundTripAndLegacyPayload", testCompositeLoopProfileRoundTripAndLegacyPayload},
        {"CompositeLoopProfilesPreserveRegisterPackingAndIntermediateWrites", testCompositeLoopProfilesPreserveRegisterPackingAndIntermediateWrites},
        {"CompositeLoopPitchProfilesUseAbsoluteCountsAndRepeatDrift", testCompositeLoopPitchProfilesUseAbsoluteCountsAndRepeatDrift},
        {"CompositeZeroTimeDefaultOrderAndExplicitOrder", testCompositeZeroTimeDefaultOrderAndExplicitOrder},
        {"CompositeLoopFlattenRetainsMixedCommandExecutionOrder", testCompositeLoopFlattenRetainsMixedCommandExecutionOrder},
        {"CompositeLoopEndRetainsMixedCommandExecutionOrder", testCompositeLoopEndRetainsMixedCommandExecutionOrder},
        {"CompositeLoopRangeMovesEndCommandsInsideAndPreservesOrder", testCompositeLoopRangeMovesEndCommandsInsideAndPreservesOrder},
        {"CompositePitchProfileLoopChecksGeneratedBodyDelta", testCompositePitchProfileLoopChecksGeneratedBodyDelta},
        {"CompositeLoopEndOutsideWritesDoNotPackInsideAutos", testCompositeLoopEndOutsideWritesDoNotPackInsideAutos},
        {"CompositeTimbreDependencyUpdatePreservesAssignment", testCompositeTimbreDependencyUpdatePreservesAssignment},
        {"SoftwareLfoTriangleDelayAndRoughness", testSoftwareLfoTriangleDelayAndRoughness},
        {"SoftwareLfoTrackSetupAndLibraryRoundTrip", testSoftwareLfoTrackSetupAndLibraryRoundTrip},
        {"SoftwareLfoStatefulUpdatesAndReset", testSoftwareLfoStatefulUpdatesAndReset},
        {"CompositeModulationStepModesRespectDelayAndDirection", testCompositeModulationStepModesRespectDelayAndDirection},
        {"CompositeModulationClampsStoredRangeBoundaries", testCompositeModulationClampsStoredRangeBoundaries},
        {"CompositeModulationOscillateIsBoundedAndRepeats", testCompositeModulationOscillateIsBoundedAndRepeats},
        {"AutomaticOscillateLoopsSaveCompiledBytesAndPreserveRuntimeStream",
         testAutomaticOscillateLoopsSaveCompiledBytesAndPreserveRuntimeStream},
        {"EqualPeriodModulationsShareLoopDespiteDifferentDelays",
         testEqualPeriodModulationsShareLoopDespiteDifferentDelays},
        {"AutomaticStepLoopsPreserveDelayedSignedTransitions",
         testAutomaticStepLoopsPreserveDelayedSignedTransitions},
        {"AutomaticLoopFallsBackForShortCyclesAndLaterBarriers",
         testAutomaticLoopFallsBackForShortCyclesAndLaterBarriers},
        {"AbsoluteStepModulationDoesNotRepeatWritesAfterClamp",
         testAbsoluteStepModulationDoesNotRepeatWritesAfterClamp},
        {"OscillatingPitchLoopHasZeroNetDelta", testOscillatingPitchLoopHasZeroNetDelta},
        {"PitchLoopOptimizerHonorsBarriers", testPitchLoopOptimizerHonorsBarriers},
        {"OpllModulationLoopBoundaryWriteRepeats", testOpllModulationLoopBoundaryWriteRepeats},
        {"CompositeModulationAllTargetsRoundTripThroughLibrary", testCompositeModulationAllTargetsRoundTripThroughLibrary},
        {"PsgTrackAndEnvelopeMixerAreIndependent", testPsgTrackAndEnvelopeMixerAreIndependent},
        {"PsgNoiseAutomationUsesNoiseRangeAndMixerInitialValue", testPsgNoiseAutomationUsesNoiseRangeAndMixerInitialValue},
        {"PsgNoiseAutomationCountsAndOffRestore", testPsgNoiseAutomationCountsAndOffRestore},
        {"AuthoredModulationLoopRepeatsFirstBodyAndInheritsState", testAuthoredModulationLoopRepeatsFirstBodyAndInheritsState},
        {"AuthoredLoopRegisterStateAndFirstPassWaveformClassification", testAuthoredLoopRegisterStateAndFirstPassWaveformClassification},
        {"AllCompositeModulationOffPreservesBaseEnvelopeOutput", testAllCompositeModulationOffPreservesBaseEnvelopeOutput},
        {"RuntimeSoftwareLfoWritesFrequencyDeltas", testRuntimeSoftwareLfoWritesFrequencyDeltas},
        {"RuntimeWideLfoReplacesEnvelopePitch", testRuntimeWideLfoReplacesEnvelopePitch},
        {"RuntimeWideLfoPreservesRawPeriodAndZeroN4", testRuntimeWideLfoPreservesRawPeriodAndZeroN4},
        {"UnusedSequenceEnvelopeIsOmittedWithoutReservingNumber",
         testUnusedSequenceEnvelopeIsOmittedWithoutReservingNumber},
        {"TrackSetupEnvelopeNumberAndPreKeyOnCommands",
         testTrackSetupEnvelopeNumberAndPreKeyOnCommands},
        {"CompositeTrackPreviewChannelLabels",
         testCompositeTrackPreviewChannelLabels},
        {"RuntimePitchSweepAndKeyOffHangAndOpllSustain",
         testRuntimePitchSweepAndKeyOffHangAndOpllSustain},
        {"CompositeTimbreLibraryRoundTripAndRevision", testCompositeTimbreLibraryRoundTripAndRevision},
        {"CompositeLibraryDependencyIndexAndPropagation", testCompositeLibraryDependencyIndexAndPropagation},
        {"AdoptLibraryTimbreCopiesAndBreaksLink", testAdoptLibraryTimbreCopiesAndBreaksLink},
        {"PcKeyboardPhysicalLayoutAndOctaveSlide", testPcKeyboardPhysicalLayoutAndOctaveSlide},
        {"SequentialVoiceAllocatorPolyMonoAndStealing", testSequentialVoiceAllocatorPolyMonoAndStealing},
        {"GzipStoredRoundTrip", testGzipStoredRoundTrip},
        {"GzipOutputLimitStoredAndMalformed", testGzipOutputLimitStoredAndMalformed},
        {"GzipOutputLimitHuffmanGrowth", testGzipOutputLimitHuffmanGrowth},
        {"GzipOutputLimitLiteral", testGzipOutputLimitLiteral},
        {"ToneImportReportsGzipFailureWithoutExtension", testToneImportReportsGzipFailureWithoutExtension},
        {"ToneImportRejectsEmptyAndUnknown", testToneImportRejectsEmptyAndUnknown},
        {"ToneImportRejectsCompressedMgs", testToneImportRejectsCompressedMgs},
        {"ToneImportRejectsCompressedMgsAfterEofMarker",
         testToneImportRejectsCompressedMgsAfterEofMarker},
        {"ToneImportVgmCompleteOpllAndDuplicates",
         testToneImportVgmCompleteOpllAndDuplicates},
        {"ToneImportVgmDataBlockBounds", testToneImportVgmDataBlockBounds},
        {"ToneImportVgmRejectsPartialAndLongWait",
         testToneImportVgmRejectsPartialAndLongWait},
        {"ToneImportVgmSccCompleteReorderAndPartial",
         testToneImportVgmSccCompleteReorderAndPartial},
        {"ToneImportVgzMatchesVgm", testToneImportVgzMatchesVgm},
        {"ToneImportMmlTonesAndSelfContainedEnvelope",
         testToneImportMmlTonesAndSelfContainedEnvelope},
        {"ToneImportMmlStripsPsgModeNoise", testToneImportMmlStripsPsgModeNoise},
        {"ToneImportMmlSccTrackEmbedsWaveWithoutEnvelopePatch",
         testToneImportMmlSccTrackEmbedsWaveWithoutEnvelopePatch},
        {"ToneImportMmlSccTrackEmbedsEveryTrackPatch",
         testToneImportMmlSccTrackEmbedsEveryTrackPatch},
        {"ToneImportDropsZeroTimeEnvelopeLoop",
         testToneImportDropsZeroTimeEnvelopeLoop},
        {"ToneImportMgsBinarySccTrackUsesSccLayer",
         testToneImportMgsBinarySccTrackUsesSccLayer},
        {"ToneImportMgsBinaryOpllSccAndEnvelope",
         testToneImportMgsBinaryOpllSccAndEnvelope},
        {"ToneImportMgsVoiceTrackDoesNotWalkIntoMusic",
         testToneImportMgsVoiceTrackDoesNotWalkIntoMusic},
        {"ToneImportMgsEnvelopeHoldWaitIsLiteral",
         testToneImportMgsEnvelopeHoldWaitIsLiteral},
        {"ToneImportMgsLoopEndingInAutomaticRamp",
         testToneImportMgsLoopEndingInAutomaticRamp},
        {"ToneImportMusicaVcdNamesAndSccEnvelope",
         testToneImportMusicaVcdNamesAndSccEnvelope},
        {"ToneImportSngWaveAndName", testToneImportSngWaveAndName},
        {"ToneImportUnusedEnvelopeAsPsg", testToneImportUnusedEnvelopeAsPsg},
        {"ToneImportLooptestMgsEnvelope", testToneImportLooptestMgsEnvelope},
        {"ToneImportLooptest1MgsEnvelope", testToneImportLooptest1MgsEnvelope},
        {"ToneImportLoopEndPitchBeforeBracket",
         testToneImportLoopEndPitchBeforeBracket},
        {"ToneImportSkipsOpllRhythmChannelEnvelope",
         testToneImportSkipsOpllRhythmChannelEnvelope},
        {"ToneImportMmlTimedRhythmUse", testToneImportMmlTimedRhythmUse},
        {"ToneImportMmlFiniteRepeatTiming", testToneImportMmlFiniteRepeatTiming},
        {"ToneImportMmlPatchSourceOrder", testToneImportMmlPatchSourceOrder},
        {"ToneImportMmlUnsupportedTimingWarnings", testToneImportMmlUnsupportedTimingWarnings},
        {"ToneImportMmlIntegerOverflowWarnings", testToneImportMmlIntegerOverflowWarnings},
        {"ToneImportMgsVoiceWarningsPreserveCompleteCandidates", testToneImportMgsVoiceWarningsPreserveCompleteCandidates},
        {"ToneImportMgsBrokenEnvelopeSkipsOnlyItsDefinition", testToneImportMgsBrokenEnvelopeSkipsOnlyItsDefinition},
        {"ToneImportSccSourceRejectsOversizedWaveDefinitions", testToneImportSccSourceRejectsOversizedWaveDefinitions},
        {"ToneImportRhythmHeaderAndMelodyTrack",
         testToneImportRhythmHeaderAndMelodyTrack},
        {"ToneImportUsedEnvelopeWithoutPatchUsesDefault",
         testToneImportUsedEnvelopeWithoutPatchUsesDefault},
        {"ToneImportDefaultCandidateNames",
         testToneImportDefaultCandidateNames},
        {"ToneImportWidensHalfwidthKanaAndCircledNumbers",
         testToneImportWidensHalfwidthKanaAndCircledNumbers},
        {"ToneImportMmlSequenceHeaderMixer",
         testToneImportMmlSequenceHeaderMixer},
        {"ToneImportMgsBytecodeLoopAfterStart",
         testToneImportMgsBytecodeLoopAfterStart},
        {"ImportedLibraryEntryKeepsEmptyName",
         testImportedLibraryEntryKeepsEmptyName},
#ifdef _WIN32
        {"WasapiSinkConstructsWithoutOpeningDevice", testWasapiSinkConstructsWithoutOpeningDevice},
#endif
    };

    const std::string filter = (argc > 1 && argv[1] != nullptr) ? argv[1] : "";
    int failures = 0;
    int ran = 0;
    for (const auto& [name, body] : tests) {
        if (!filter.empty() && name.find(filter) == std::string::npos) {
            continue;
        }
        ++ran;
        try {
            body();
            std::cout << "[PASS] " << name << std::endl;
        } catch (const std::exception& error) {
            ++failures;
            std::cerr << "[FAIL] " << name << ": " << error.what()
                      << std::endl;
        }
    }
    if (ran == 0) {
        std::cerr << "No tests matched filter: " << filter << std::endl;
        return 1;
    }
    std::cout << (ran - failures) << '/' << ran << " tests passed\n";
    return failures == 0 ? 0 : 1;
}
