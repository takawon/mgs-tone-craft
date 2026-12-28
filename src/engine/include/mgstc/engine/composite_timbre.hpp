#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "mgstc/engine/pitch_sweep.hpp"
#include "mgstc/engine/software_lfo.hpp"
#include "mgstc/engine/timbre_library.hpp"

namespace mgstc::engine {

enum class TimbreSource : std::uint8_t {
    Psg,
    Scc,
    Opll,
};

enum class EnvelopeKind : std::uint8_t {
    Sequence,
    Rate,
};

enum class EnvelopeEventKind : std::uint8_t {
    Volume,
    Wait,
    Pitch,
    Timbre,
    RegisterWrite,
    LoopStart,
    LoopEnd,
    Noise,
    ToneNoiseMode,
};

enum class TimbrePick : std::uint8_t {
    Library = 0,
    OpllRom = 1,
};

enum class TimbreNumberMode : std::uint8_t {
    Automatic,
    Manual,
};

enum class SccOutputAllocationMode : std::uint8_t {
    LegacyBank,
    Contiguous,
};

struct SavedTimbreReference {
    std::uint64_t library_id{};
    std::uint32_t revision{1};
    std::string name;
    TimbreSource source{TimbreSource::Psg};
    TimbreNumberMode number_mode{TimbreNumberMode::Automatic};
    std::optional<std::uint8_t> manual_number;
    std::array<std::uint8_t, 8> opll_registers{};
    std::array<std::uint8_t, 32> scc_waveform{};

    friend bool operator==(
        const SavedTimbreReference&,
        const SavedTimbreReference&) = default;
};

enum class SccMorphDistributionMode : std::uint8_t {
    AdaptiveDistribution,
    TimeDistribution,
    ToneDistribution,
};

struct SccMorphPoint {
    double morph_position{};
    std::uint32_t event_count{};

    friend bool operator==(const SccMorphPoint&, const SccMorphPoint&) = default;
};

// Relative counts include both source endpoints. A confirmed external plan may
// be authored here; ordinary plans are regenerated from settings and sources.
struct SccMorphPlan {
    std::vector<SccMorphPoint> points;

    friend bool operator==(const SccMorphPlan&, const SccMorphPlan&) = default;
};

[[nodiscard]] inline bool isValidSccMorphPlan(
    const SccMorphPlan& plan, std::uint8_t intermediate_count) noexcept {
    if (plan.points.size() != static_cast<std::size_t>(intermediate_count) + 2
        || plan.points.front().morph_position != 0.0
        || plan.points.front().event_count != 0
        || plan.points.back().morph_position != 1.0) return false;
    for (std::size_t i = 1; i < plan.points.size(); ++i) {
        if (!std::isfinite(plan.points[i].morph_position)
            || plan.points[i].morph_position <= plan.points[i - 1].morph_position
            || plan.points[i].event_count <= plan.points[i - 1].event_count) return false;
    }
    return true;
}

[[nodiscard]] inline bool isValidSccMorphDistributionMode(
    SccMorphDistributionMode mode) noexcept {
    return mode == SccMorphDistributionMode::AdaptiveDistribution
        || mode == SccMorphDistributionMode::TimeDistribution
        || mode == SccMorphDistributionMode::ToneDistribution;
}

// Incoming SCC transition, owned by its destination `@` event. Derived
// waveforms are compiled outside audio processing and are never saved here.
struct SccMorphTransition {
    bool enabled{};
    std::uint8_t intermediate_count{6};
    double curve{1.0};
    SccMorphDistributionMode distribution_mode{SccMorphDistributionMode::AdaptiveDistribution};
    std::optional<SccMorphPlan> explicit_plan;

    friend bool operator==(const SccMorphTransition&,
                           const SccMorphTransition&) = default;
};

struct EnvelopeEvent {
    EnvelopeEventKind kind{EnvelopeEventKind::Volume};
    std::int32_t value{};
    // RegisterWrite: data byte. Imported automatic Volume: MGSDRV ramp
    // start count + 1; zero retains the legacy authored ramp convention.
    // This field is already present in portable and SQLite sound payloads.
    std::int32_t secondary{};
    std::uint32_t count{};
    std::uint64_t target_library_id{};
    TimbrePick timbre_pick{TimbrePick::Library};
    // §6.2.3 bracket zone at the event's count:
    // L> — false = before `[` (first pass only), true = after `[` (each loop).
    // L< — true = before `]` (inside loop), false = after `]` (unreachable in
    // sustain loop; edit/save only, omitted from audition and MGSC output).
    bool after_loop_start{};
    // Volume-only authoring flag. When set, the sequence compiler emits a
    // 2n cc ramp command using the interval from the preceding volume spec.
    bool automatic{};
    // Volume-only. When set with automatic, mid-span zero-time commands keep
    // the unsplit remainder-ramp tick volumes (MGSC uses 1-count / `:` holds
    // instead of restarting `=`). Ignored when automatic is false.
    bool precise{};
    SccMorphTransition scc_morph;
    // Zero requests the default n, mode, pitch, timbre, register order.
    // A nonzero ordinal preserves explicit mixed-lane execution order.
    std::uint32_t command_order{};

    friend bool operator==(const EnvelopeEvent&, const EnvelopeEvent&)
        = default;
};

struct RateEnvelope {
    std::uint8_t tone_mode{};
    std::uint8_t noise{};
    std::uint8_t attack_level{};
    std::uint8_t attack_rate{};
    std::uint8_t decay_rate{};
    std::uint8_t sustain_level{};
    std::uint8_t sustain_rate{};
    std::uint8_t release_rate{};

    friend bool operator==(const RateEnvelope&, const RateEnvelope&)
        = default;
};

[[nodiscard]] inline bool rateEnvelopeIsUnset(
    const RateEnvelope& rate) noexcept {
    return rate.tone_mode == 0
        && rate.noise == 0
        && rate.attack_level == 0
        && rate.attack_rate == 0
        && rate.decay_rate == 0
        && rate.sustain_level == 0
        && rate.sustain_rate == 0
        && rate.release_rate == 0;
}

inline void seedDefaultRateEnvelope(
    RateEnvelope& rate,
    TimbreSource source) noexcept {
    const bool mixer_set = rate.tone_mode != 0 || rate.noise != 0;
    const auto keep_mode = rate.tone_mode;
    const auto keep_noise = rate.noise;
    if (rate.attack_level != 0
        || rate.attack_rate != 0
        || rate.decay_rate != 0
        || rate.sustain_level != 0
        || rate.sustain_rate != 0
        || rate.release_rate != 0) {
        return;
    }
    rate.attack_level = 0;
    rate.attack_rate = 64;
    rate.decay_rate = 32;
    rate.sustain_level = 128;
    rate.sustain_rate = 8;
    rate.release_rate = 16;
    if (mixer_set) {
        rate.tone_mode = keep_mode;
        rate.noise = keep_noise;
    } else {
        rate.tone_mode =
            source == TimbreSource::Psg ? std::uint8_t{1} : std::uint8_t{0};
        rate.noise = 0;
    }
}

[[nodiscard]] inline RateEnvelope clampRateEnvelope(
    RateEnvelope rate) noexcept {
    rate.tone_mode = std::min<std::uint8_t>(rate.tone_mode, 3);
    rate.noise = std::min<std::uint8_t>(rate.noise, 31);
    return rate;
}

// MGSC 1.11 `@e = { Mode,Noise,data }`. Omitted header is Mode=1, Noise=0.
inline constexpr std::uint8_t kMgscSequenceToneModeDefault = 1;
inline constexpr std::uint8_t kMgscSequenceNoiseDefault = 0;

[[nodiscard]] inline RateEnvelope sequenceEnvelopeMixer(
    const RateEnvelope& rate) noexcept {
    if (rateEnvelopeIsUnset(rate)) {
        RateEnvelope mixer{};
        mixer.tone_mode = kMgscSequenceToneModeDefault;
        mixer.noise = kMgscSequenceNoiseDefault;
        return mixer;
    }
    auto mixer = clampRateEnvelope(rate);
    mixer.attack_level = 0;
    mixer.attack_rate = 0;
    mixer.decay_rate = 0;
    mixer.sustain_level = 0;
    mixer.sustain_rate = 0;
    mixer.release_rate = 0;
    return mixer;
}

[[nodiscard]] inline std::string formatSequenceEnvelopeHeader(
    TimbreSource source,
    const RateEnvelope& rate) {
    if (source != TimbreSource::Psg) {
        return ",,";
    }
    if (rateEnvelopeIsUnset(rate)) {
        return ",,";
    }
    const auto mixer = sequenceEnvelopeMixer(rate);
    // MGSC treats an omitted header as Mode=1 / Noise=0 (byte-identical in
    // the compiled data), so the defaults are written as the omission form.
    if (mixer.tone_mode == kMgscSequenceToneModeDefault
        && mixer.noise == kMgscSequenceNoiseDefault) {
        return ",,";
    }
    return std::to_string(static_cast<unsigned>(mixer.tone_mode)) + ","
        + std::to_string(static_cast<unsigned>(mixer.noise)) + ",";
}

inline void assignSequenceEnvelopeMixer(
    RateEnvelope& rate,
    std::uint8_t mode,
    std::uint8_t noise) noexcept {
    mode = std::min<std::uint8_t>(mode, 3);
    noise = std::min<std::uint8_t>(noise, 31);
    rate.tone_mode = mode;
    rate.noise = noise;
}

struct EnvelopeTimeline {
    static constexpr std::uint32_t kDefaultLengthCounts = 120;
    static constexpr std::uint32_t kMaximumLengthCounts = 65'535;

    std::uint32_t length_counts{kDefaultLengthCounts};
    std::optional<std::uint32_t> loop_start_count;
    std::optional<std::uint32_t> loop_end_count;

    friend bool operator==(
        const EnvelopeTimeline&,
        const EnvelopeTimeline&) = default;
};

struct SoftwareEnvelope {
    EnvelopeKind kind{EnvelopeKind::Sequence};
    std::vector<EnvelopeEvent> events;
    RateEnvelope rate;

    friend bool operator==(
        const SoftwareEnvelope&,
        const SoftwareEnvelope&) = default;
};

enum class ModulationMode : std::uint8_t {
    Oscillate,
    StepUp,
    StepDown,
};

// ENV-side modulation. This is independent of track-side h / @p.
// Delay and speed use MGSDRV's public n1/n3 byte encoding for Oscillate.
// Step modes use speed as their update interval and |roughness| as the
// one-step change; depth is unused in those modes.
struct ModulationParameters {
    bool enabled{};
    ModulationMode mode{ModulationMode::Oscillate};
    std::uint8_t delay{};
    std::uint8_t depth{};
    std::uint8_t speed{};
    std::int8_t roughness{};

    friend bool operator==(const ModulationParameters&,
                           const ModulationParameters&) = default;
};

enum class OpllRegisterAutoMode : std::uint8_t {
    Off = 0,
    Rise = 1,
    Fall = 2,
    Lfo = 3,
    FreeCurve = 4,
};

enum class OpllRegisterAutoTarget : std::uint8_t {
    TotalLevel = 0,
    Feedback = 1,
    Noise = 2,
};

// Authoring model for OPLL MOD TL / FB time evolution. Distinct from the
// manual `y` lane (`timbre_automation` RegisterWrite). Product output and
// audition expand this to standard `yreg,data` (§6.2.4.5 / §7.5).
// Packing: reg2 = KSL|TL, reg3 = KSL|waves|FB — only the TL/FB field is
// replaced; other co-resident bits come from the active original image.
// Unavailable while the active `@` (or base) is an OPLL ROM timbre.
// The same bounded authoring shape is also used by PSG Noise (0..31),
// expanded to ordinary n commands without OPLL register packing.
struct OpllRegisterAutoLane {
    OpllRegisterAutoMode mode{OpllRegisterAutoMode::Off};
    std::uint32_t start_count{};
    std::uint8_t depth{};
    std::uint8_t change_speed{1};
    std::uint8_t coarseness{1};
    std::uint8_t stop_position{};
    std::vector<std::uint8_t> free_curve;

    [[nodiscard]] bool active() const noexcept {
        return mode != OpllRegisterAutoMode::Off;
    }

    friend bool operator==(
        const OpllRegisterAutoLane&,
        const OpllRegisterAutoLane&) = default;
};

enum class CompositeModulationTarget : std::uint8_t {
    Pitch, Volume, TotalLevel, Feedback, Noise,
};

// Ordered author settings, evaluated against the original key-on count.
// Changing a setting at `[` never restarts the LFO clock on loop traversal.
struct CompositeModulationProfile {
    CompositeModulationTarget target{CompositeModulationTarget::Pitch};
    std::uint32_t count{};
    bool after_loop_start{};
    ModulationParameters parameters;
    std::uint32_t command_order{};
    friend bool operator==(const CompositeModulationProfile&,
                           const CompositeModulationProfile&) = default;
};

struct OpllRegisterAutoProfile {
    OpllRegisterAutoTarget target{OpllRegisterAutoTarget::TotalLevel};
    std::uint32_t count{};
    bool after_loop_start{};
    OpllRegisterAutoLane lane;
    std::uint32_t command_order{};
    friend bool operator==(const OpllRegisterAutoProfile&,
                           const OpllRegisterAutoProfile&) = default;
};

// Sparse placement of an implicit generator update at an edited boundary.
// Values remain derived from author settings; this saves no generated bytes.
struct CompositeDerivedCommandPlacement {
    std::uint32_t count{};
    CompositeModulationTarget target{CompositeModulationTarget::Pitch};
    bool after_loop_start{};
    std::uint32_t command_order{};
    friend bool operator==(const CompositeDerivedCommandPlacement&,
                           const CompositeDerivedCommandPlacement&) = default;
};

[[nodiscard]] constexpr std::uint8_t opllRegisterAutoValueMax(
    OpllRegisterAutoTarget target) noexcept {
    return target == OpllRegisterAutoTarget::TotalLevel ? 63
        : target == OpllRegisterAutoTarget::Noise ? 31 : 7;
}

[[nodiscard]] constexpr std::uint8_t opllRegisterAutoRegisterNumber(
    OpllRegisterAutoTarget target) noexcept {
    return target == OpllRegisterAutoTarget::TotalLevel ? 2
        : target == OpllRegisterAutoTarget::Noise ? 6 : 3;
}

enum class StartDelayForm : std::uint8_t {
    // Track MML `r<n>` — note-length rest (tempo-dependent wall-clock).
    NoteLength = 0,
    // Track MML `r%<n>` — MGSC steps (48 steps per quarter note).
    // Keep the persisted enum value for existing composite files.
    AbsoluteTicks = 1,
};

// MGSC 1.11: `a4 = a%48` (quarter = 48 steps, whole = 192).
// `#tempo` 57～2047, default 120. Shortest playable note denom ≈
// floor(14400/tempo) (capped at 192) lasts one ≤1/60s interrupt.
constexpr int kMgscTempoMin = 57;
constexpr int kMgscTempoMax = 2047;
constexpr int kMgscDefaultTempo = 120;
constexpr int kMgscWholeSteps = 192;
constexpr int kMgscQuarterSteps = 48;
constexpr double kMgscInterruptHz = 60.0;

// Wall-clock delay before key-on (keyboard / PC / MIDI / 1s preview).
// `r%<n>`: n * quarter / 48, where quarter = 60000 / tempo ms.
// `r<n>`:  240000/(tempo*n) ms — quarter (n=4) = 60000/tempo ms
//         (= same 14400/tempo family as MGSC shortest-note note).
[[nodiscard]] inline double startDelayMilliseconds(
    StartDelayForm form,
    std::uint32_t value,
    int tempo_bpm) noexcept {
    if (value == 0) {
        return 0.0;
    }
    if (form == StartDelayForm::AbsoluteTicks) {
        const int tempo = std::clamp(
            tempo_bpm, kMgscTempoMin, kMgscTempoMax);
        return static_cast<double>(value) * 60000.0
            / (static_cast<double>(tempo) * kMgscQuarterSteps);
    }
    const int tempo = std::clamp(
        tempo_bpm, kMgscTempoMin, kMgscTempoMax);
    return 240000.0
        / (static_cast<double>(tempo) * static_cast<double>(value));
}

// Shared-timeline tint counts (≈1/60s), rounded from the tempo-based delay.
[[nodiscard]] inline std::uint32_t startDelayGridCounts(
    StartDelayForm form,
    std::uint32_t value,
    int tempo_bpm) noexcept {
    if (value == 0) {
        return 0;
    }
    const double ms =
        startDelayMilliseconds(form, value, tempo_bpm);
    return static_cast<std::uint32_t>(
        std::max(1LL, std::llround(ms * (kMgscInterruptHz / 1000.0))));
}

struct CompositeLayer {
    std::string name;
    TimbreSource source{TimbreSource::Psg};
    std::uint8_t channel{};
    // Rev.2 channel-owned contiguous output range. Null start means first-fit
    // automatic allocation; legacy files retain the original bank allocator.
    SccOutputAllocationMode scc_output_allocation{SccOutputAllocationMode::LegacyBank};
    std::optional<std::uint8_t> scc_output_start;
    // Library snapshot for SCC / OPLL original. Mutually exclusive with
    // `base_opll_rom` on OPLL layers.
    std::optional<SavedTimbreReference> base_timbre;
    // OPLL ROM patch `@0`–`@14` as the track-side base timbre.
    std::optional<std::uint8_t> base_opll_rom;
    std::int8_t relative_semitones{};
    std::int16_t detune{};
    // Track MML `@\` (stacks with `detune` / `\`). PSG/SCC signed; OPLL 0..255.
    std::int32_t micro_detune{};
    // Track-side rest before key-on (MML `r` / `r%`), not an @e wait.
    StartDelayForm start_delay_form{StartDelayForm::AbsoluteTicks};
    std::uint32_t start_delay_value{};
    std::uint8_t volume{15};
    // Optional track-side MML `/` and `n`; independent of definition headers.
    std::optional<std::uint8_t> psg_tone_mode;
    std::optional<std::uint8_t> psg_noise;
    // `@e` / `@r` definition number (0–31). Unused sequence layers do not
    // reserve this stored authoring value.
    std::uint8_t envelope_number{};
    // Track MML `k` (PSG/SCC). Ticks per 1-volume `@e` decay after key-off.
    std::uint8_t key_off_hang{};
    // Track MML `p` (PSG/SCC). Mutually exclusive with `software_lfo`.
    PitchSweepSettings pitch_sweep{};
    // Track MML `so` when true. Unspecified / `sf` when false (OPLL only).
    bool opll_sustain{};
    // MGSDRV software LFO (pre-key-on `h` / `@p`). Disabled ⇒ no `h`.
    SoftwareLfoSettings software_lfo{};
    SoftwareEnvelope volume_envelope;
    SoftwareEnvelope pitch_envelope;
    ModulationParameters pitch_modulation;
    ModulationParameters volume_modulation;
    std::vector<EnvelopeEvent> timbre_automation;
    EnvelopeTimeline envelope_timeline;
    OpllRegisterAutoLane opll_tl_auto;
    OpllRegisterAutoLane opll_fb_auto;
    ModulationParameters opll_tl_modulation;
    ModulationParameters opll_fb_modulation;
    OpllRegisterAutoLane psg_noise_auto;
    ModulationParameters psg_noise_modulation;
    std::vector<CompositeModulationProfile> modulation_profiles;
    std::vector<OpllRegisterAutoProfile> register_auto_profiles;
    std::vector<CompositeDerivedCommandPlacement> derived_command_placements;
    bool enabled{true};
    bool muted{};
    bool solo{};

    friend bool operator==(const CompositeLayer&, const CompositeLayer&)
        = default;
};

[[nodiscard]] inline bool hasPsgEnvelopeMixer(const CompositeLayer& layer) noexcept {
    return layer.volume_envelope.rate.tone_mode != 0 || layer.volume_envelope.rate.noise != 0;
}

[[nodiscard]] inline RateEnvelope psgInitialMixer(const CompositeLayer& layer) noexcept {
    RateEnvelope result{};
    result.tone_mode = std::min<std::uint8_t>(layer.psg_tone_mode.value_or(1), 3);
    result.noise = std::min<std::uint8_t>(layer.psg_noise.value_or(0), 31);
    const auto& authored = layer.volume_envelope.rate;
    const auto header = layer.volume_envelope.kind == EnvelopeKind::Rate
        || layer.psg_tone_mode || layer.psg_noise ? clampRateEnvelope(authored)
        : sequenceEnvelopeMixer(authored);
    // A definition header's Mode=0 preserves the track mixer; Mode=1 changes
    // only tone/noise selection. Noise is initialized by Mode=2 or 3.
    if (header.tone_mode != 0) result.tone_mode = header.tone_mode;
    if (header.tone_mode >= 2) result.noise = header.noise;
    return result;
}

[[nodiscard]] inline std::string formatSequenceEnvelopeHeader(const CompositeLayer& layer) {
    if (layer.source == TimbreSource::Psg && (layer.psg_tone_mode || layer.psg_noise)
        && !hasPsgEnvelopeMixer(layer)) return "0,0,";
    return formatSequenceEnvelopeHeader(layer.source, layer.volume_envelope.rate);
}

// Editor-session output numbering, never part of the authored sound or a save
// format. Legacy/non-editor callers omit it to retain their existing allocator.
struct OriginalTimbreAllocationStarts {
    std::uint8_t scc{};
    std::uint8_t opll{16};

    friend bool operator==(const OriginalTimbreAllocationStarts&,
        const OriginalTimbreAllocationStarts&) = default;
};

struct CompositeTimbre {
    // Portable .mgstc / clipboard layout (name, tags, memo, favorite, then
    // sound body). Independent of SQLite kCompositeSoundPayloadVersion.
    static constexpr std::uint32_t kFormatVersion = 26;
    static constexpr std::uint32_t kMinimumReadableFormatVersion = 5;

    std::uint32_t format_version{kFormatVersion};
    std::string name;
    std::vector<std::string> tags;
    std::string memo;
    bool favorite{};
    // MGSC #tempo for this composite (audition + library save). Not app-global.
    int playback_tempo{kMgscDefaultTempo};
    std::vector<CompositeLayer> layers;
    // Extra SCC / OPLL snapshots referenced by `@` events that are not the
    // layer base timbre. Import embeds linked `@s` / `@v` here so audition
    // and MGSC output work without a live library entry.
    std::vector<SavedTimbreReference> embedded_timbres;
    std::uint8_t scc_morph_bank_base{};
    // New authoring uses generation revision 3. Readers retain legacy revision
    // metadata; compilation upgrades only its transient derived snapshot.
    std::uint32_t scc_morph_algorithm_version{3};
    // Transient compilation marker, deliberately omitted from all save formats.
    bool scc_morph_materialized{};
    std::optional<OriginalTimbreAllocationStarts> original_timbre_allocation_starts;

    // VST3 editor transport only. Sound, database and clipboard payloads
    // omit this field. Zero denotes a newly inserted editor layer.
    std::optional<std::vector<std::uint64_t>> editor_layer_ids;
    bool editor_empty_program{};

private:
    auto soundFields() const {
        return std::tie(format_version, name, tags, memo, favorite, playback_tempo,
            layers, embedded_timbres, scc_morph_bank_base, scc_morph_algorithm_version,
            scc_morph_materialized, original_timbre_allocation_starts);
    }

    friend bool operator==(const CompositeTimbre& left, const CompositeTimbre& right) {
        return left.soundFields() == right.soundFields();
    }
};

struct CompositeValidation {
    std::uint8_t psg_channels{};
    std::uint8_t scc_channels{};
    std::uint8_t opll_channels{};
    std::vector<std::string> warnings;

    [[nodiscard]] bool valid() const noexcept {
        return warnings.empty();
    }
};

struct ResolvedTimbreNumber {
    std::size_t layer_index{};
    std::uint64_t library_id{};
    std::uint8_t number{};
    bool manually_assigned{};

    friend bool operator==(
        const ResolvedTimbreNumber&,
        const ResolvedTimbreNumber&) = default;
};

struct TimbreAutomaticAllocationCapacity {
    TimbreSource source{TimbreSource::Scc};
    std::uint8_t start{};
    // Distinct originals requiring automatic slots and the free pool after
    // manual reservations, before any automatic assignment consumes a slot.
    std::size_t required{};
    std::size_t available{};
};

struct TimbreNumberResolution {
    std::vector<ResolvedTimbreNumber> assignments;
    std::vector<std::string> warnings;
    std::vector<TimbreAutomaticAllocationCapacity> automatic_allocations;

    [[nodiscard]] bool valid() const noexcept {
        return warnings.empty();
    }
};

struct TimbreUse {
    std::size_t composite_index{};
    std::size_t layer_index{};
    std::string composite_name;
    std::string layer_name;
};

[[nodiscard]] CompositeTimbre defaultCompositeTimbre();

// Constant full-scale sequence volume is the identity for track `v`.
// Such a layer needs no exported @e unless it also carries sequence commands,
// modulation, or a PSG mixer header.
[[nodiscard]] bool layerUsesSequenceEnvelope(
    const CompositeLayer& layer) noexcept;

// Plugin 挿入直後の Current CompositeTimbre。Standalone「新規」（0 Layer）は使わない。
[[nodiscard]] CompositeTimbre makePluginDefaultComposite();

// Snapshot id for the Triangle waveform assigned when adding an SCC channel.
// Not a library entry; the dedicated SCC editor stays closed until a saved
// timbre is chosen.
inline constexpr std::uint64_t kSccTrianglePresetLibraryId =
    0x4D47534300010001ULL;

// Composite-owned original IDs. Standalone library IDs are small counters
// starting at 1; these high ids never collide, so assigning a library timbre
// copies waveform/registers into the composite and breaks the live link.
inline constexpr std::uint64_t kSpecialTimbreIdMin =
    0x4D47530000000000ULL;
inline constexpr std::uint64_t kCompositeOwnedTimbreIdBase =
    0x4D47535400030001ULL;

[[nodiscard]] inline bool isStandaloneLibraryTimbreId(
    std::uint64_t id) noexcept {
    return id != 0 && id < kSpecialTimbreIdMin;
}

[[nodiscard]] std::uint64_t allocateCompositeOwnedTimbreId(
    const CompositeTimbre& timbre) noexcept;

// Copy a standalone library entry into a composite-local snapshot (new id).
[[nodiscard]] SavedTimbreReference adoptLibraryTimbre(
    const CompositeTimbre& dest,
    const TimbreLibraryEntry& entry);

void seedDefaultLayerTimbre(CompositeLayer& layer) noexcept;

// Same as above, then give SCC Triangle a composite-owned id so it is editable.
void seedDefaultLayerTimbre(
    CompositeTimbre& dest, CompositeLayer& layer) noexcept;

// Replace every owned snapshot with this id. Preserves MGSC number assignment.
bool replaceOwnedTimbreSnapshot(
    CompositeTimbre& dest, const SavedTimbreReference& snapshot);

// Same source and the same manual @ number share one snapshot. Moving a
// shared layer onto a free number clones it. Returns true when the edited
// layer's library id changed.
[[nodiscard]] bool reconcileLayerTimbreIdentity(
    CompositeTimbre& timbre,
    std::size_t edited_index);

[[nodiscard]] bool layerIsAudible(
    const CompositeTimbre& timbre,
    std::size_t layer_index) noexcept;

[[nodiscard]] inline std::optional<std::uint8_t> transposedMidiNote(
    std::uint8_t root_midi_note,
    std::int8_t relative_semitones) noexcept {
    const int note = static_cast<int>(root_midi_note)
        + static_cast<int>(relative_semitones);
    if (note < 24 || note > 119) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(note);
}

[[nodiscard]] std::optional<std::uint8_t> layerMidiNote(
    const CompositeLayer& layer,
    std::uint8_t root_midi_note) noexcept;

[[nodiscard]] std::optional<std::uint8_t> firstAvailableChannel(
    const CompositeTimbre& timbre,
    TimbreSource source) noexcept;

[[nodiscard]] std::uint8_t nextFreeEnvelopeNumber(
    const CompositeTimbre& timbre) noexcept;

bool removeCompositeLayer(
    CompositeTimbre& timbre,
    std::size_t layer_index) noexcept;

// Copies a layer onto the lowest free channel of the same source.
// Cross-source copies (e.g. SCC → OPLL) are not performed. Returns the
// new layer index, or nullopt if the source has no free channel.
[[nodiscard]] std::optional<std::size_t> duplicateCompositeLayer(
    CompositeTimbre& timbre,
    std::size_t layer_index);

void setEnvelopeTimelineRange(
    EnvelopeTimeline& timeline,
    std::uint32_t length_counts,
    std::optional<std::uint32_t> loop_start_count,
    std::optional<std::uint32_t> loop_end_count) noexcept;

[[nodiscard]] CompositeValidation validateCompositeTimbre(
    const CompositeTimbre& timbre);

[[nodiscard]] SavedTimbreReference makeSavedTimbreReference(
    const TimbreLibraryEntry& entry);

[[nodiscard]] const SavedTimbreReference* findEmbeddedTimbreSnapshot(
    const CompositeTimbre& timbre,
    std::uint64_t library_id) noexcept;

[[nodiscard]] TimbreNumberResolution resolveTimbreNumbers(
    const CompositeTimbre& timbre);

// An explicitly supplied range overrides editor-session starts.
[[nodiscard]] TimbreNumberResolution resolveTimbreNumbers(
    const CompositeTimbre& timbre,
    std::uint8_t minimum_number,
    std::uint8_t maximum_number = 31);

[[nodiscard]] std::optional<std::uint8_t> assignedNumberForLibraryId(
    const TimbreNumberResolution& numbers,
    std::uint64_t library_id) noexcept;

[[nodiscard]] std::optional<std::uint8_t> envelopeEventTimbreNumber(
    const EnvelopeEvent& event,
    const TimbreNumberResolution* numbers = nullptr) noexcept;

// Apply to the authoring copy after decoding and reference resolution.
// Presence, even of an invalid value, must never mask a validation error.
inline bool completeMissingOpllBase(CompositeLayer& layer) noexcept {
    if (layer.source != TimbreSource::Opll || layer.base_timbre || layer.base_opll_rom) {
        return false;
    }
    layer.base_opll_rom = 2;  // Piano
    return true;
}

inline bool completeMissingOpllBase(CompositeTimbre& timbre) noexcept {
    bool changed = false;
    for (auto& layer : timbre.layers) {
        changed |= completeMissingOpllBase(layer);
    }
    return changed;
}

// Track-side / §6.5.1 helpers for the layer base patch (`@n` or ROM).
[[nodiscard]] inline bool layerUsesOpllRomBase(
    const CompositeLayer& layer) noexcept {
    return layer.source == TimbreSource::Opll
        && layer.base_opll_rom.has_value()
        && *layer.base_opll_rom <= 14;
}

[[nodiscard]] std::optional<std::uint8_t> layerBasePatchNumber(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers = nullptr) noexcept;

[[nodiscard]] bool layerEnvelopeHasPatchSlide(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers = nullptr) noexcept;

// True when the OPLL layer mutates original-tone regs 0–7 via manual `y`
// and/or active TL/FB auto, so `@e` must re-establish the base original at
// count 0 (§6.5.1). ROM-base layers are excluded (`@` ROM does not reload
// original regs). Requires a library `base_timbre` to restore against.
[[nodiscard]] bool layerEnvelopeNeedsOriginalToneRestore(
    const CompositeLayer& layer) noexcept;

// §6.5.1: patch slide and/or original-tone y / TL/FB auto → leading base `@`.
[[nodiscard]] bool layerEnvelopeNeedsLeadingBasePatch(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers = nullptr) noexcept;

[[nodiscard]] bool envelopeEventReferencesLibrary(
    const EnvelopeEvent& event,
    std::uint64_t library_id) noexcept;

[[nodiscard]] std::vector<TimbreUse> findTimbreUses(
    std::span<const CompositeTimbre> composites,
    std::uint64_t library_id);

std::size_t updateTimbreReferences(
    std::span<CompositeTimbre> composites,
    const TimbreLibraryEntry& entry);

}  // namespace mgstc::engine
