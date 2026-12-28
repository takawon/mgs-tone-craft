#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "mgstc/engine/composite_timbre.hpp"
#include "mgstc/engine/mgs_envelope_io.hpp"
#include "mgstc/engine/timbre_library.hpp"

namespace mgstc::engine {

struct MgsCompositeIoResult {
    std::string source;
    std::vector<std::string> issues;

    [[nodiscard]] bool valid() const noexcept {
        return issues.empty();
    }
};

struct ParsedMgsComposite {
    CompositeTimbre timbre;
    std::vector<std::string> issues;
    bool completed_missing_opll_base{};

    [[nodiscard]] bool valid() const noexcept {
        return issues.empty();
    }
};

// Produces a complete, standalone MGSC source.  The optional library is used
// only to resolve envelope timbre-change IDs that are not present in a layer's
// SavedTimbreReference snapshot.
[[nodiscard]] MgsCompositeIoResult formatMgsComposite(
    const CompositeTimbre& timbre,
    const TimbreLibrary* library = nullptr);

// Uses global number assignments, but emits only this layer's original tones.
[[nodiscard]] MgsCompositeIoResult formatMgsCompositeLayerTimbres(
    const CompositeTimbre& timbre,
    std::size_t layer_index,
    const TimbreLibrary* library = nullptr);

// Reads the source emitted above and ordinary MGSC sources containing the same
// @s/@v/@e/@r definitions and numbered track setup lines.
[[nodiscard]] ParsedMgsComposite parseMgsComposite(
    std::string_view source);

[[nodiscard]] std::string formatMgsRateDefinition(
    const CompositeLayer& layer,
    unsigned number);

struct MgsSourceDefinition {
    char kind{};
    unsigned number{};
    std::string body;
};

[[nodiscard]] std::vector<MgsSourceDefinition> extractMgsSourceDefinitions(
    std::string_view source,
    char kind);

[[nodiscard]] bool parseMgsSequenceBody(
    std::string_view body,
    CompositeLayer& layer,
    std::vector<std::string>& issues);

[[nodiscard]] bool parseMgsRateBody(
    std::string_view body,
    RateEnvelope& rate);

}  // namespace mgstc::engine
