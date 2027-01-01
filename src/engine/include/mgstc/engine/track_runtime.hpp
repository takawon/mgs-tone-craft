#pragma once

#include <cstdint>
#include <variant>
#include <vector>

#include "mgstc/engine/envelope_rate.hpp"
#include "mgstc/engine/envelope_sequence.hpp"

namespace mgstc::engine {

class CompositeSequenceRuntime {
public:
    CompositeSequenceRuntime(
        std::vector<std::uint8_t> volume_bytecode,
        std::vector<std::uint8_t> pitch_bytecode,
        std::vector<std::uint8_t> timbre_bytecode,
        std::vector<std::uint32_t> display_counts = {});

    void resetForKeyOn() noexcept;
    [[nodiscard]] SequenceError processTick(EventBuffer& output);
    [[nodiscard]] EnvelopePlaybackPosition playbackPosition() const noexcept {
        return volume_.playbackPosition();
    }

private:
    SequenceEnvelopeRuntime timbre_;
    SequenceEnvelopeRuntime pitch_;
    SequenceEnvelopeRuntime volume_;
};

class TrackRuntime {
public:
    [[nodiscard]] bool setSequenceEnvelope(
        std::vector<std::uint8_t> bytecode);
    [[nodiscard]] bool setCompositeSequenceEnvelopes(
        std::vector<std::uint8_t> volume_bytecode,
        std::vector<std::uint8_t> pitch_bytecode,
        std::vector<std::uint8_t> timbre_bytecode,
        std::vector<std::uint32_t> display_counts = {});
    [[nodiscard]] bool setRateEnvelope(
        RateEnvelopeDefinition definition,
        std::uint8_t track_volume = 15);
    void clear() noexcept;

    void resetForKeyOn() noexcept;
    void keyOff(bool software_release) noexcept;
    void setTrackVolume(std::uint8_t track_volume) noexcept;

    [[nodiscard]] SequenceError processTick(EventBuffer& output);
    [[nodiscard]] EnvelopePlaybackPosition playbackPosition() const noexcept;

    [[nodiscard]] bool active() const noexcept {
        return !std::holds_alternative<std::monostate>(envelope_);
    }

    [[nodiscard]] bool rateReleaseComplete() const noexcept;

    [[nodiscard]] bool rateEnvelope() const noexcept {
        return std::holds_alternative<RateEnvelopeRuntime>(envelope_);
    }

    [[nodiscard]] std::uint8_t trackVolume() const noexcept {
        return track_volume_;
    }

private:
    using EnvelopeRuntime = std::variant<
        std::monostate,
        SequenceEnvelopeRuntime,
        CompositeSequenceRuntime,
        RateEnvelopeRuntime>;

    EnvelopeRuntime envelope_{};
    std::uint8_t track_volume_{15};
};

}  // namespace mgstc::engine
