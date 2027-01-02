#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "mgstc/engine/envelope_rate.hpp"
#include "mgstc/engine/envelope_sequence.hpp"
#include "mgstc/engine/pitch_sweep.hpp"
#include "mgstc/engine/software_lfo.hpp"
#include "mgstc/engine/register_mapper.hpp"
#include "mgstc/engine/shared_state.hpp"
#include "mgstc/engine/track_runtime.hpp"

namespace mgstc::engine {

struct TickResult {
    Tick tick{};
    std::uint8_t track{};
    SequenceError sequence_error{SequenceError::None};
    MapError map_error{MapError::None};

    [[nodiscard]] bool ok() const noexcept {
        return sequence_error == SequenceError::None
            && map_error == MapError::None;
    }
};

class RuntimeSession {
public:
    static constexpr std::size_t kTrackCount = 17;
    static constexpr std::size_t kDefaultMaxMeaningEvents = 8'192;
    static constexpr std::size_t kDefaultMaxRegisterWrites = 8'192;

    explicit RuntimeSession(
        std::size_t max_meaning_events = kDefaultMaxMeaningEvents,
        std::size_t max_register_writes = kDefaultMaxRegisterWrites);

    [[nodiscard]] bool setSequenceEnvelope(
        std::uint8_t track,
        std::vector<std::uint8_t> bytecode);
    [[nodiscard]] bool setCompositeSequenceEnvelopes(
        std::uint8_t track,
        std::vector<std::uint8_t> volume_bytecode,
        std::vector<std::uint8_t> pitch_bytecode,
        std::vector<std::uint8_t> timbre_bytecode,
        std::vector<std::uint32_t> display_counts = {});
    [[nodiscard]] bool setRateEnvelope(
        std::uint8_t track,
        RateEnvelopeDefinition definition,
        std::uint8_t track_volume = 15);
    [[nodiscard]] bool clearTrack(std::uint8_t track) noexcept;

    [[nodiscard]] bool setTrackVolume(
        std::uint8_t track,
        std::uint8_t volume) noexcept;
    // Track MML `\` and `@\` (applied at key-on before @e `\`).
    [[nodiscard]] bool setTrackDetune(
        std::uint8_t track,
        std::int16_t detune,
        std::int32_t micro_detune) noexcept;
    // Track-side required `@n` / ROM patch (applied at key-on).
    [[nodiscard]] bool setTrackPatch(
        std::uint8_t track,
        std::optional<std::uint8_t> patch) noexcept;
    // MGSDRV software LFO (`h` / `@p`). `@p` is 16-bit 粗さ on PSG/SCC only.
    [[nodiscard]] bool setTrackSoftwareLfo(
        std::uint8_t track,
        SoftwareLfoSettings settings) noexcept;
    // Track MML `p` (PSG/SCC). Ignored on OPLL. Mutually exclusive with LFO.
    [[nodiscard]] bool setTrackPitchSweep(
        std::uint8_t track,
        PitchSweepSettings settings) noexcept;
    // Track MML `k` (PSG/SCC). Ticks per 1-volume decay after `@e` key-off.
    [[nodiscard]] bool setTrackKeyOffHang(
        std::uint8_t track,
        std::uint8_t hang_ticks) noexcept;
    // Track MML `so` (OPLL sustain). Unspecified / `sf` when false.
    [[nodiscard]] bool setTrackOpllSustain(
        std::uint8_t track,
        bool sustain) noexcept;
    [[nodiscard]] bool setTrackAttenuation(
        std::uint8_t track,
        std::uint8_t attenuation) noexcept;
    [[nodiscard]] bool setMasterAttenuation(
        std::uint8_t attenuation) noexcept;

    [[nodiscard]] bool selectPsgHardwareEnvelope(
        std::uint8_t track,
        std::uint8_t shape) noexcept;
    [[nodiscard]] bool setPsgFixedVolume(
        std::uint8_t track,
        std::uint8_t volume) noexcept;
    [[nodiscard]] bool queuePsgHardwareEnvelopePeriod(
        std::uint8_t source_track,
        std::uint16_t period) noexcept;
    [[nodiscard]] bool setPsgToneNoise(
        std::uint8_t track,
        std::uint8_t mode,
        std::uint8_t noise) noexcept;
    [[nodiscard]] bool queueNoteOn(
        std::uint8_t track,
        std::uint8_t midi_note, bool immediate = false) noexcept;
    [[nodiscard]] bool queueKeyOn(std::uint8_t track) noexcept;
    // Only direct MIDI has effective frame times to prove positive duration.
    [[nodiscard]] bool queueKeyOff(
        std::uint8_t track, bool preserve_pending_on = false) noexcept;
    [[nodiscard]] bool keyOffPending(std::uint8_t track) const noexcept {
        return track < kTrackCount && (pending_keys_[track] == PendingKey::Off || pendingShortNote(track));
    }
    [[nodiscard]] bool pendingShortNote(std::uint8_t track) const noexcept {
        return track < kTrackCount && pending_keys_[track] == PendingKey::OnThenOff;
    }
    std::uint32_t cancelPendingShortNotes(std::uint32_t track_mask) noexcept;
    // Force the track silent (e.g. OPLL RR=0, or editor stop).
    [[nodiscard]] bool forceMuteTrack(std::uint8_t track) noexcept;

    // Program snapshots are prepared before they are auditioned.  Gating
    // prevents their envelopes from producing writes until NoteOn arrives.
    void gateUntilNoteOn() noexcept;
    void resetForKeyOn() noexcept;
    [[nodiscard]] TickResult processTick();
    // Called only when the output rejected the current register batch.
    void retryFailedFaultMutes() noexcept;

    // Software envelopes, pending keys, and key-off decay. Does not include
    // chip-hardware release tails after the session has already keyed off.
    [[nodiscard]] bool hasRealtimeWork() const noexcept;
    [[nodiscard]] bool sequenceFaulted(std::uint8_t track) const noexcept {
        return track < kTrackCount && (sequence_fault_mask_ & (1U << track)) != 0;
    }
    [[nodiscard]] std::uint32_t sequenceFaultMask() const noexcept {
        return sequence_fault_mask_;
    }
    [[nodiscard]] EnvelopePlaybackPosition playbackPosition(std::uint8_t track) const noexcept;
    [[nodiscard]] std::uint64_t noteStartGeneration(std::uint8_t track) const noexcept {
        return track < kTrackCount ? note_start_generations_[track] : 0;
    }

    [[nodiscard]] Tick tick() const noexcept {
        return tick_;
    }

    [[nodiscard]] std::span<const RegisterWrite> writes() const noexcept {
        return writes_.writes();
    }

    [[nodiscard]] RegisterMapper& mapper() noexcept {
        return mapper_;
    }

    [[nodiscard]] const RegisterMapper& mapper() const noexcept {
        return mapper_;
    }

private:
    enum class PendingKey : std::uint8_t {
        None,
        On,
        ImmediateOn,
        OnThenOff,
        Off,
    };

    Tick tick_{};
    std::array<TrackRuntime, kTrackCount> tracks_{};
    std::array<std::uint8_t, kTrackCount> track_attenuation_{};
    std::array<std::int16_t, kTrackCount> track_detune_{};
    std::array<std::int32_t, kTrackCount> track_micro_detune_{};
    std::array<std::optional<std::uint8_t>, kTrackCount> track_patch_{};
    std::array<SoftwareLfoRuntime, kTrackCount> track_lfo_{};
    std::array<PitchSweepRuntime, kTrackCount> track_pitch_sweep_{};
    std::array<std::uint8_t, kTrackCount> track_key_off_hang_{};
    std::array<bool, kTrackCount> key_off_decay_active_{};
    std::array<std::uint8_t, kTrackCount> key_off_decay_progress_{};
    std::array<std::uint8_t, kTrackCount> key_off_decay_volume_{};
    std::array<bool, kTrackCount> track_opll_sustain_{};
    std::array<PendingKey, kTrackCount> pending_keys_{};
    std::array<bool, kTrackCount> audition_track_running_{};
    std::array<bool, 3> retired_psg_rate_{};
    std::array<bool, kTrackCount> force_mute_pending_{};
    static_assert(kTrackCount <= 32);
    std::uint32_t sequence_fault_mask_{};
    std::uint32_t fault_mute_pending_{};
    [[nodiscard]] MapError mapFaultMute(std::uint8_t track);
    std::array<bool, kTrackCount> sequence_key_off_{};
    std::array<std::uint64_t, kTrackCount> note_start_generations_{};
    std::array<std::uint8_t, kTrackCount> current_notes_{};
    std::array<std::uint8_t, 3> psg_tone_noise_modes_{};
    std::array<std::uint8_t, 3> psg_noise_periods_{};
    std::array<PsgTrackEnvelopeMode, 3> psg_modes_{};
    PsgHardwareEnvelopeState psg_hardware_{};
    std::uint8_t master_attenuation_{};
    bool psg_period_pending_{};
    std::uint8_t psg_period_source_track_{};
    std::uint16_t pending_psg_period_{1};
    bool audition_gated_{};
    EventBuffer meaning_events_;
    RegisterWriteBuffer writes_;
    RegisterMapper mapper_;

    [[nodiscard]] MapError applyTrackDetunes(std::uint8_t track);
    [[nodiscard]] MapError applyTrackPatch(std::uint8_t track);
    [[nodiscard]] MapError applyTrackLfo(std::uint8_t track);
    [[nodiscard]] MapError applyTrackPitchSweep(std::uint8_t track);
    [[nodiscard]] MapError applyLogicalVolume(
        std::uint8_t track,
        std::uint8_t logical_volume);
    [[nodiscard]] bool sequenceKeyOffDecayApplies(
        std::uint8_t track) const noexcept;
};

}  // namespace mgstc::engine
