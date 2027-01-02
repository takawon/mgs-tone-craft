#include "mgstc/engine/runtime_session.hpp"

#include <utility>

#include "mgstc/engine/volume.hpp"

namespace mgstc::engine {
namespace {

[[nodiscard]] std::int32_t psgSccTrackMicroDetuneOffset(
    std::uint8_t midi_note,
    std::int32_t value) noexcept {
    NotePitch base{};
    std::uint16_t adjusted{};
    if (!notePitch(midi_note, base)
        || !psgSccPeriodWithMicroDetune(midi_note, value, adjusted)) {
        return 0;
    }
    return static_cast<std::int32_t>(adjusted)
        - static_cast<std::int32_t>(base.psg_scc_period);
}

}  // namespace

RuntimeSession::RuntimeSession(
    std::size_t max_meaning_events,
    std::size_t max_register_writes)
    : meaning_events_(max_meaning_events),
      writes_(max_register_writes) {
    current_notes_.fill(60);
    psg_tone_noise_modes_.fill(1);
    psg_noise_periods_.fill(0);
}

EnvelopePlaybackPosition RuntimeSession::playbackPosition(std::uint8_t track) const noexcept {
    if (track >= kTrackCount || sequenceFaulted(track)
        || (audition_gated_ && !audition_track_running_[track])) return {};
    // Sequence key-off freezes execution; a k decay may still be sounding,
    // but it must not animate steps that are no longer being executed.
    if (sequence_key_off_[track]) return {};
    return tracks_[track].playbackPosition();
}

bool RuntimeSession::setSequenceEnvelope(
    std::uint8_t track,
    std::vector<std::uint8_t> bytecode) {
    if (track >= kTrackCount) {
        return false;
    }
    if (track < 3) retired_psg_rate_[track] = false;
    return tracks_[track].setSequenceEnvelope(std::move(bytecode));
}

bool RuntimeSession::setCompositeSequenceEnvelopes(
    std::uint8_t track,
    std::vector<std::uint8_t> volume_bytecode,
    std::vector<std::uint8_t> pitch_bytecode,
    std::vector<std::uint8_t> timbre_bytecode,
    std::vector<std::uint32_t> display_counts) {
    if (track >= kTrackCount) {
        return false;
    }
    if (track < 3) retired_psg_rate_[track] = false;
    return tracks_[track].setCompositeSequenceEnvelopes(
        std::move(volume_bytecode),
        std::move(pitch_bytecode),
        std::move(timbre_bytecode),
        std::move(display_counts));
}

bool RuntimeSession::setRateEnvelope(
    std::uint8_t track,
    RateEnvelopeDefinition definition,
    std::uint8_t track_volume) {
    if (track >= kTrackCount) {
        return false;
    }
    if (track < 3) retired_psg_rate_[track] = false;
    return tracks_[track].setRateEnvelope(definition, track_volume);
}

bool RuntimeSession::clearTrack(std::uint8_t track) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    if (track < 3) retired_psg_rate_[track] = false;
    tracks_[track].clear();
    track_detune_[track] = 0;
    track_micro_detune_[track] = 0;
    track_patch_[track].reset();
    track_lfo_[track].clear();
    track_pitch_sweep_[track].clear();
    track_key_off_hang_[track] = 0;
    key_off_decay_active_[track] = false;
    key_off_decay_progress_[track] = 0;
    key_off_decay_volume_[track] = 0;
    sequence_key_off_[track] = false;
    track_opll_sustain_[track] = false;
    return true;
}

bool RuntimeSession::setTrackVolume(
    std::uint8_t track,
    std::uint8_t volume) noexcept {
    if (track >= kTrackCount || volume > 15) {
        return false;
    }
    tracks_[track].setTrackVolume(volume);
    if (track < 3) {
        psg_modes_[track].setFixedVolume(volume);
    }
    return true;
}

bool RuntimeSession::setTrackDetune(
    std::uint8_t track,
    std::int16_t detune,
    std::int32_t micro_detune) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    track_detune_[track] = detune;
    track_micro_detune_[track] = micro_detune;
    return true;
}

bool RuntimeSession::setTrackPatch(
    std::uint8_t track,
    std::optional<std::uint8_t> patch) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    if (patch && *patch > 31) {
        return false;
    }
    track_patch_[track] = patch;
    return true;
}

bool RuntimeSession::setTrackSoftwareLfo(
    std::uint8_t track,
    SoftwareLfoSettings settings) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    const bool extra_roughness = track < 8;
    track_lfo_[track].setSettings(
        clampSoftwareLfo(settings, extra_roughness), extra_roughness);
    if (track_lfo_[track].enabled()) {
        track_pitch_sweep_[track].clear();
    }
    return true;
}

bool RuntimeSession::setTrackPitchSweep(
    std::uint8_t track,
    PitchSweepSettings settings) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    if (track >= 8) {
        settings.enabled = false;
    }
    track_pitch_sweep_[track].setSettings(settings);
    if (track_pitch_sweep_[track].enabled()) {
        track_lfo_[track].clear();
    }
    return true;
}

bool RuntimeSession::setTrackKeyOffHang(
    std::uint8_t track,
    std::uint8_t hang_ticks) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    track_key_off_hang_[track] = track < 8 ? hang_ticks : 0;
    return true;
}

bool RuntimeSession::setTrackOpllSustain(
    std::uint8_t track,
    bool sustain) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    track_opll_sustain_[track] = track >= 8 && sustain;
    return true;
}

bool RuntimeSession::setTrackAttenuation(
    std::uint8_t track,
    std::uint8_t attenuation) noexcept {
    if (track >= kTrackCount || attenuation > 15) {
        return false;
    }
    track_attenuation_[track] = attenuation;
    return true;
}

bool RuntimeSession::setMasterAttenuation(
    std::uint8_t attenuation) noexcept {
    if (attenuation > 15) {
        return false;
    }
    master_attenuation_ = attenuation;
    return true;
}

bool RuntimeSession::selectPsgHardwareEnvelope(
    std::uint8_t track,
    std::uint8_t shape) noexcept {
    if (track >= 3) {
        return false;
    }
    if (!psg_modes_[track].selectHardware(psg_hardware_, shape)) {
        return false;
    }
    retired_psg_rate_[track] = false;
    tracks_[track].setTrackVolume(15);
    return true;
}

bool RuntimeSession::setPsgFixedVolume(
    std::uint8_t track,
    std::uint8_t volume) noexcept {
    if (track >= 3 || volume > 15) {
        return false;
    }
    psg_modes_[track].setFixedVolume(volume);
    tracks_[track].setTrackVolume(volume);
    return true;
}

bool RuntimeSession::queuePsgHardwareEnvelopePeriod(
    std::uint8_t source_track,
    std::uint16_t period) noexcept {
    if (source_track >= 3 || period == 0) {
        return false;
    }
    psg_period_source_track_ = source_track;
    pending_psg_period_ = period;
    psg_period_pending_ = true;
    return true;
}

bool RuntimeSession::setPsgToneNoise(
    std::uint8_t track,
    std::uint8_t mode,
    std::uint8_t noise) noexcept {
    if (track >= 3 || mode > 3 || noise > 31) {
        return false;
    }
    psg_tone_noise_modes_[track] = mode;
    psg_noise_periods_[track] = noise;
    return true;
}

bool RuntimeSession::queueNoteOn(
    std::uint8_t track,
    std::uint8_t midi_note, bool immediate) noexcept {
    NotePitch pitch{};
    if (track >= kTrackCount || sequenceFaulted(track) || !notePitch(midi_note, pitch)) {
        return false;
    }
    current_notes_[track] = midi_note;
    // A cancelled direct note on an idle track must not start a release.
    if (!immediate) audition_track_running_[track] = true;
    pending_keys_[track] = immediate ? PendingKey::ImmediateOn : PendingKey::On;
    return true;
}

bool RuntimeSession::queueKeyOn(std::uint8_t track) noexcept {
    if (track >= kTrackCount || sequenceFaulted(track)) {
        return false;
    }
    audition_track_running_[track] = true;
    pending_keys_[track] = PendingKey::On;
    return true;
}

bool RuntimeSession::queueKeyOff(
    std::uint8_t track, bool preserve_pending_on) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    if (sequenceFaulted(track)) {
        return true;  // Already isolated; any failed mute remains pending.
    }
    auto& key = pending_keys_[track];
    if (key == PendingKey::OnThenOff) return true;
    if (key == PendingKey::ImmediateOn) {
        if (preserve_pending_on && !force_mute_pending_[track]) {
            key = PendingKey::OnThenOff;
            return true;
        }
        if (!audition_track_running_[track]) {
            key = PendingKey::None;
            return true;
        }
    }
    key = PendingKey::Off;
    return true;
}

std::uint32_t RuntimeSession::cancelPendingShortNotes(std::uint32_t track_mask) noexcept {
    std::uint32_t cancelled = 0;
    for (std::uint8_t track = 0; track < kTrackCount; ++track) {
        const auto bit = 1U << track;
        if ((track_mask & bit) && pendingShortNote(track)) {
            pending_keys_[track] = audition_track_running_[track] ? PendingKey::Off : PendingKey::None;
            cancelled |= bit;
        }
    }
    return cancelled;
}

bool RuntimeSession::forceMuteTrack(std::uint8_t track) noexcept {
    if (track >= kTrackCount) {
        return false;
    }
    if (sequenceFaulted(track)) {
        return true;  // Already isolated; any failed mute remains pending.
    }
    force_mute_pending_[track] = true;
    return true;
}

void RuntimeSession::gateUntilNoteOn() noexcept {
    audition_gated_ = true;
    retired_psg_rate_.fill(false);
    audition_track_running_.fill(false);
    force_mute_pending_.fill(false);
    sequence_fault_mask_ = 0;
    fault_mute_pending_ = 0;
}

bool RuntimeSession::hasRealtimeWork() const noexcept {
    if (fault_mute_pending_ != 0) return true;
    for (std::uint8_t track = 0; track < kTrackCount; ++track) {
        if (pending_keys_[track] != PendingKey::None
            || audition_track_running_[track]
            || key_off_decay_active_[track]
            || force_mute_pending_[track]) {
            return true;
        }
    }
    return false;
}

void RuntimeSession::resetForKeyOn() noexcept {
    tick_ = 0;
    mapper_.reset();
    meaning_events_.clear();
    writes_.clear();
    for (auto& track : tracks_) {
        track.resetForKeyOn();
    }
    for (auto& lfo : track_lfo_) {
        lfo.resetForKeyOn();
    }
    for (auto& sweep : track_pitch_sweep_) {
        sweep.resetForKeyOn();
    }
    key_off_decay_active_.fill(false);
    key_off_decay_progress_.fill(0);
    key_off_decay_volume_.fill(0);
    pending_keys_.fill(PendingKey::None);
    retired_psg_rate_.fill(false);
    audition_track_running_.fill(false);
    force_mute_pending_.fill(false);
    sequence_fault_mask_ = 0;
    fault_mute_pending_ = 0;
    sequence_key_off_.fill(false);
    psg_period_pending_ = false;
}

void RuntimeSession::retryFailedFaultMutes() noexcept {
    if (!sequence_fault_mask_) return;
    for (const auto& write : writes()) {
        if (write.reason == WriteReason::Volume && sequenceFaulted(write.track)) {
            fault_mute_pending_ |= 1U << write.track;
        }
    }
}

MapError RuntimeSession::mapFaultMute(std::uint8_t track) {
    if (track >= 3 && track < 8) {
        const auto error = mapper_.writeSccKey(track, false, tick_, writes_);
        if (error != MapError::None) return error;
    } else if (track >= 8) {
        NotePitch pitch{};
        if (notePitch(current_notes_[track], pitch)) {
            const auto error = mapper_.writeOpllPitch(
                track, pitch.opll, false, tick_, writes_, track_opll_sustain_[track]);
            if (error != MapError::None) return error;
        }
    }
    return mapper_.mapMeaningEvent(
        track, MeaningEvent{tick_, MeaningEventKind::Volume, 0, 0}, tick_, writes_);
}

TickResult RuntimeSession::processTick() {
    writes_.clear();
    mapper_.beginTick();
    std::array<bool, 8> release_finished{};

    if (psg_period_pending_) {
        const auto map_error = psg_hardware_.setPeriod(
            psg_period_source_track_,
            pending_psg_period_,
            tick_,
            mapper_,
            writes_);
        if (map_error != MapError::None) {
            return {
                tick_,
                psg_period_source_track_,
                SequenceError::None,
                map_error,
            };
        }
        psg_period_pending_ = false;
    }

    for (std::uint8_t track = 0; track < kTrackCount; ++track) {
        auto& runtime = tracks_[track];
        if (sequenceFaulted(track)) {
            if (fault_mute_pending_ & (1U << track)) {
                // A later y command may have reassigned these channels to drums.
                // The final mirror check handles a return to melodic mode.
                if (track >= 14 && (mapper_.opllMirror()[0x0E] & 0x20)) continue;
                const auto error = mapFaultMute(track);
                if (error != MapError::None) {
                    return {tick_, track, SequenceError::InstructionBudgetExceeded, error};
                }
            }
            continue;
        }
        const bool short_note = pendingShortNote(track);
        const bool start = pending_keys_[track] == PendingKey::On
            || pending_keys_[track] == PendingKey::ImmediateOn || short_note;
        if (force_mute_pending_[track]) {
            force_mute_pending_[track] = false;
            if (track < 3) retired_psg_rate_[track] = false;
            key_off_decay_active_[track] = false;
            key_off_decay_progress_[track] = 0;
            if (track < 8) {
                sequence_key_off_[track] = true;
            }
            if (pending_keys_[track] == PendingKey::Off
                || start
                || audition_track_running_[track]) {
                pending_keys_[track] = PendingKey::Off;
            }
            if (pending_keys_[track] == PendingKey::Off
                && current_notes_[track] >= 24
                && current_notes_[track] <= 119) {
                NotePitch pitch{};
                if (notePitch(current_notes_[track], pitch)) {
                    if (track >= 3 && track < 8) {
                        static_cast<void>(mapper_.writeSccKey(
                            track, false, tick_, writes_));
                    } else if (track >= 8) {
                        static_cast<void>(mapper_.writeOpllPitch(
                            track,
                            pitch.opll,
                            false,
                            tick_,
                            writes_,
                            track_opll_sustain_[track]));
                    }
                }
            }
            const auto map_error = mapper_.mapMeaningEvent(
                track,
                MeaningEvent{
                    tick_,
                    MeaningEventKind::Volume,
                    0,
                    0,
                },
                tick_,
                writes_);
            if (map_error != MapError::None) {
                return {
                    tick_,
                    track,
                    SequenceError::None,
                    map_error,
                };
            }
            runtime.keyOff(track < 8);
            audition_track_running_[track] = false;
            pending_keys_[track] = PendingKey::None;
            continue;
        }
        if (track < 3 && retired_psg_rate_[track]) {
            if (start) {
                retired_psg_rate_[track] = false;
            } else if (!psg_modes_[track].hardwareEnabled()) {
                // A sibling's y write can reopen R8-R10. Restore only the
                // displaced zero at this track's original place in the tick.
                pending_keys_[track] = PendingKey::None;
                if (audition_track_running_[track] || (mapper_.psgMirror()[8 + track] & 0x1F)) {
                    audition_track_running_[track] = true;
                    const auto error = mapper_.mapMeaningEvent(
                        track, MeaningEvent{tick_, MeaningEventKind::RateVolume, 0, 0},
                        tick_, writes_);
                    if (error != MapError::None) {
                        return {tick_, track, SequenceError::None, error};
                    }
                    release_finished[track] = true;
                }
                continue;
            }
        }
        if (audition_gated_
            && !audition_track_running_[track]
            && pending_keys_[track] == PendingKey::None
            && !key_off_decay_active_[track]) {
            continue;
        }
        if (start) {
            audition_track_running_[track] = true;
            sequence_key_off_[track] = false;
            key_off_decay_active_[track] = false;
            key_off_decay_progress_[track] = 0;
            key_off_decay_volume_[track] = 0;
            NotePitch pitch{};
            if (!notePitch(current_notes_[track], pitch)) {
                return {
                    tick_,
                    track,
                    SequenceError::None,
                    MapError::InvalidValue,
                };
            }
            runtime.resetForKeyOn();
            PsgSccModulationBase modulation_base{};
            if (track < 8) {
                static_cast<void>(psgSccModulationBase(
                    current_notes_[track],
                    track_micro_detune_[track],
                    modulation_base));
            }
            track_lfo_[track].bindPitchBase(
                modulation_base, track_detune_[track]);
            track_pitch_sweep_[track].bindPitchBase(
                modulation_base, track_detune_[track]);
            track_lfo_[track].resetForKeyOn();
            track_pitch_sweep_[track].resetForKeyOn();
            if (track < 3) {
                auto map_error = mapper_.writePsgToneNoise(
                    track,
                    psg_tone_noise_modes_[track],
                    psg_noise_periods_[track],
                    tick_,
                    writes_);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = mapper_.writePsgPeriod(
                    track,
                    pitch.psg_scc_period,
                    tick_,
                    writes_);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackPatch(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackDetunes(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = psg_modes_[track].keyOn(
                    track,
                    psg_hardware_,
                    master_attenuation_,
                    track_attenuation_[track],
                    true,
                    tick_,
                    mapper_,
                    writes_);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
            } else if (track < 8) {
                auto map_error = mapper_.writeSccPeriod(
                    track,
                    pitch.psg_scc_period,
                    tick_,
                    writes_);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = mapper_.writeSccKey(
                    track,
                    true,
                    tick_,
                    writes_);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackPatch(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackDetunes(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
            } else {
                auto map_error = mapper_.writeOpllPitch(
                    track,
                    pitch.opll,
                    true,
                    tick_,
                    writes_,
                    track_opll_sustain_[track]);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackPatch(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
                map_error = applyTrackDetunes(track);
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
            }
            ++note_start_generations_[track];
        } else if (pending_keys_[track] == PendingKey::Off) {
            if (sequenceKeyOffDecayApplies(track)) {
                sequence_key_off_[track] = true;
                key_off_decay_active_[track] = true;
                key_off_decay_progress_[track] = 0;
            } else {
                NotePitch pitch{};
                if (!notePitch(current_notes_[track], pitch)) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        MapError::InvalidValue,
                    };
                }
                if (track < 3 && !runtime.rateEnvelope()) {
                    sequence_key_off_[track] = true;
                    const auto map_error = applyLogicalVolume(track, 0);
                    if (map_error != MapError::None) {
                        return {
                            tick_,
                            track,
                            SequenceError::None,
                            map_error,
                        };
                    }
                } else if (track >= 3 && track < 8) {
                    // SCC @r release is software volume, so keep the key
                    // gate on.  ForceMuteTrack remains the hard-stop path.
                    if (!runtime.rateEnvelope()) {
                        sequence_key_off_[track] = true;
                        const auto map_error = mapper_.writeSccKey(
                            track,
                            false,
                            tick_,
                            writes_);
                        if (map_error != MapError::None) {
                            return {
                                tick_,
                                track,
                                SequenceError::None,
                                map_error,
                            };
                        }
                    }
                } else if (track >= 8) {
                    const auto map_error = mapper_.writeOpllPitch(
                        track,
                        pitch.opll,
                        false,
                        tick_,
                        writes_,
                        track_opll_sustain_[track]);
                    if (map_error != MapError::None) {
                        return {
                            tick_,
                            track,
                            SequenceError::None,
                            map_error,
                        };
                    }
                }
                runtime.keyOff(track < 8);
                if (!runtime.rateEnvelope()) {
                    audition_track_running_[track] = false;
                }
            }
        }
        // A replacement On can still supersede this Off before the next tick.
        pending_keys_[track] = short_note ? PendingKey::Off : PendingKey::None;

        if (key_off_decay_active_[track]) {
            const auto write = stepSequenceKeyOffDecay(
                track_key_off_hang_[track],
                key_off_decay_progress_[track],
                key_off_decay_volume_[track]);
            if (write == KeyOffDecayWrite::Volume) {
                const auto map_error = applyLogicalVolume(
                    track,
                    applyCommonAttenuation(
                        key_off_decay_volume_[track],
                        master_attenuation_,
                        track_attenuation_[track]));
                if (map_error != MapError::None) {
                    return {
                        tick_,
                        track,
                        SequenceError::None,
                        map_error,
                    };
                }
            }
            if (key_off_decay_volume_[track] == 0) {
                key_off_decay_active_[track] = false;
                audition_track_running_[track] = false;
            }
        }

        // `@e` has no release phase.  Freeze the sequence so a looping hold
        // cannot restore volume while `k` decays, or after it has finished.
        if (sequence_key_off_[track]) {
            if (audition_track_running_[track]) {
                if (track_pitch_sweep_[track].enabled()) {
                    const auto sweep_error = applyTrackPitchSweep(track);
                    if (sweep_error != MapError::None) {
                        return {tick_, track, SequenceError::None, sweep_error};
                    }
                } else {
                    const auto lfo_error = applyTrackLfo(track);
                    if (lfo_error != MapError::None) {
                        return {tick_, track, SequenceError::None, lfo_error};
                    }
                }
            }
            continue;
        }

        meaning_events_.clear();
        const auto sequence_error = runtime.processTick(meaning_events_);
        if (sequence_error == SequenceError::InstructionBudgetExceeded) {
            sequence_fault_mask_ |= 1U << track;
            fault_mute_pending_ |= 1U << track;
            pending_keys_[track] = PendingKey::None;
            force_mute_pending_[track] = false;
            audition_track_running_[track] = false;
            key_off_decay_active_[track] = false;
            key_off_decay_progress_[track] = 0;
            key_off_decay_volume_[track] = 0;
            if (track < 8) sequence_key_off_[track] = true;
            runtime.keyOff(track < 8);
            const auto mute_error = mapFaultMute(track);
            if (mute_error != MapError::None) {
                return {tick_, track, sequence_error, mute_error};
            }
            continue;
        }
        if (sequence_error != SequenceError::None) {
            return {tick_, track, sequence_error, MapError::None};
        }
        for (const auto& event : meaning_events_.events()) {
            auto mapped_event = event;
            if (event.kind == MeaningEventKind::Volume) {
                if (track < 3
                    && psg_modes_[track].hardwareEnabled()) {
                    continue;
                }
                key_off_decay_volume_[track] = sequencePremasterVolume(
                    static_cast<std::uint8_t>(event.arg0),
                    runtime.trackVolume());
                mapped_event.arg0 = applyCommonAttenuation(
                    key_off_decay_volume_[track],
                    master_attenuation_,
                    track_attenuation_[track]);
            } else if (event.kind == MeaningEventKind::RateVolume) {
                if (track < 3
                    && psg_modes_[track].hardwareEnabled()) {
                    continue;
                }
                mapped_event.arg1 = applyCommonAttenuation(
                    static_cast<std::uint8_t>(event.arg1),
                    master_attenuation_,
                    track_attenuation_[track]);
            }
            const auto map_error = mapper_.mapMeaningEvent(
                track,
                mapped_event,
                tick_,
                writes_);
            if (map_error != MapError::None) {
                return {tick_, track, SequenceError::None, map_error};
            }
        }
        if (audition_track_running_[track]) {
            if (track_pitch_sweep_[track].enabled()) {
                const auto sweep_error = applyTrackPitchSweep(track);
                if (sweep_error != MapError::None) {
                    return {tick_, track, SequenceError::None, sweep_error};
                }
            } else {
                const auto lfo_error = applyTrackLfo(track);
                if (lfo_error != MapError::None) {
                    return {tick_, track, SequenceError::None, lfo_error};
                }
            }
            // Preserve the final tick's volume and pitch writes before retiring.
            // Hardware PSG envelopes ignore RateVolume, so zero cannot retire them.
            if (audition_gated_ && track < 8
                && (track >= 3 || !psg_modes_[track].hardwareEnabled())
                && runtime.rateReleaseComplete()) {
                release_finished[track] = true;
            }
        }
    }

    // Another track's y command can reopen a faulted channel. Keep the
    // authored write and restore silence before the next sample. In rhythm
    // mode the last three OPLL channels belong to the percussion instruments.
    if (sequence_fault_mask_) {
        const auto& opll = mapper_.opllMirror();
        for (std::uint8_t track = 0; track < kTrackCount; ++track) {
            if (!sequenceFaulted(track)) continue;
            if (track < 3) {
                if (!(mapper_.psgMirror()[8 + track] & 0x1F)) continue;
            } else if (track >= 8) {
                const auto channel = track - 8;
                if (channel >= 6 && (opll[0x0E] & 0x20)) continue;
                if (!(opll[0x20 + channel] & 0x10)
                    && (opll[0x30 + channel] & 0x0F) == 0x0F) continue;
            } else {
                continue;
            }
            fault_mute_pending_ |= 1U << track;
            const auto error = mapFaultMute(track);
            if (error != MapError::None) {
                return {tick_, track, SequenceError::InstructionBudgetExceeded, error};
            }
        }
    }

    // EngineCore discards the entire write batch on a later mapping error.
    // A later PSG y write takes precedence until the next tick.
    if (audition_gated_) {
        for (std::uint8_t track = 0; track < release_finished.size(); ++track) {
            if (release_finished[track]) {
                audition_track_running_[track] = false;
                if (track < 3) retired_psg_rate_[track] = true;
            }
            if (track < 3 && retired_psg_rate_[track] && (mapper_.psgMirror()[8 + track] & 0x1F)) {
                audition_track_running_[track] = true;
            }
        }
    }
    // A failed tick discards the whole batch. Retry only the mute, never the sequence.
    fault_mute_pending_ = 0;
    const TickResult result{tick_, 0, SequenceError::None, MapError::None};
    ++tick_;
    return result;
}

MapError RuntimeSession::applyTrackDetunes(std::uint8_t track) {
    const auto apply_delta = [this, track](std::int32_t delta) -> MapError {
        if (delta == 0) {
            return MapError::None;
        }
        return mapper_.mapMeaningEvent(
            track,
            MeaningEvent{
                tick_,
                MeaningEventKind::FrequencyDelta,
                delta,
                0,
            },
            tick_,
            writes_);
    };
    auto error = apply_delta(track_detune_[track]);
    if (error != MapError::None) {
        return error;
    }
    const auto micro_offset = track < 8
        ? psgSccTrackMicroDetuneOffset(
            current_notes_[track], track_micro_detune_[track])
        : opllMicroDetuneDelta(
            current_notes_[track], track_micro_detune_[track]);
    if (micro_offset != 0) {
        error = mapper_.mapMeaningEvent(
            track,
            MeaningEvent{
                tick_,
                MeaningEventKind::TrackMicroDetune,
                micro_offset,
                0,
            },
            tick_,
            writes_);
    }
    return error;
}

MapError RuntimeSession::applyTrackPatch(std::uint8_t track) {
    if (!track_patch_[track] || track < 3) {
        return MapError::None;
    }
    return mapper_.mapMeaningEvent(
        track,
        MeaningEvent{
            tick_,
            MeaningEventKind::Patch,
            *track_patch_[track],
            0,
        },
        tick_,
        writes_);
}

MapError RuntimeSession::applyTrackLfo(std::uint8_t track) {
    if (!track_lfo_[track].enabled()) {
        return MapError::None;
    }
    const auto delta = track_lfo_[track].advance();
    if (const auto period = track_lfo_[track].periodUpdate()) {
        return mapper_.writePsgSccModulationPeriod(track, *period, tick_, writes_);
    }
    if (delta == 0) {
        return MapError::None;
    }
    return mapper_.mapMeaningEvent(
        track,
        MeaningEvent{
            tick_,
            MeaningEventKind::FrequencyDelta,
            delta,
            0,
        },
        tick_,
        writes_);
}

MapError RuntimeSession::applyTrackPitchSweep(std::uint8_t track) {
    if (!track_pitch_sweep_[track].enabled()) {
        return MapError::None;
    }
    const auto delta = track_pitch_sweep_[track].advance();
    if (delta == 0) {
        return MapError::None;
    }
    return mapper_.mapMeaningEvent(
        track,
        MeaningEvent{
            tick_,
            MeaningEventKind::FrequencyDelta,
            delta,
            0,
        },
        tick_,
        writes_);
}

MapError RuntimeSession::applyLogicalVolume(
    std::uint8_t track,
    std::uint8_t logical_volume) {
    return mapper_.mapMeaningEvent(
        track,
        MeaningEvent{
            tick_,
            MeaningEventKind::Volume,
            logical_volume,
            0,
        },
        tick_,
        writes_);
}

bool RuntimeSession::sequenceKeyOffDecayApplies(
    std::uint8_t track) const noexcept {
    if (track >= 8) {
        return false;
    }
    if (tracks_[track].rateEnvelope()) {
        return false;
    }
    if (track < 3 && psg_modes_[track].hardwareEnabled()) {
        return false;
    }
    return true;
}

}  // namespace mgstc::engine
