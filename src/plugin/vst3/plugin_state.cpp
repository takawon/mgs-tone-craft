// SPDX-License-Identifier: AGPL-3.0-only

#include "plugin_state.hpp"

#include <bit>
#include <cstring>
#include <new>
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_map>

#include "mgstc/engine/composite_timbre_library.hpp"
#include "mgstc/engine/scc_morph.hpp"

namespace mgstc::plugin {
namespace {

constexpr std::uint32_t kFlagSelectedLayer = 1U << 0U;
constexpr std::uint32_t kFlagFavorite = 1U << 1U;
constexpr std::size_t kProbeDecodeAllocation = 128U * 1024U * 1024U;

class ByteWriter {
public:
    void u8(std::uint8_t value) { bytes_.push_back(value); }

    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8U));
    }

    void patchU32(std::size_t position, std::uint32_t value) {
        for (std::size_t i = 0; i < 4; ++i) {
            bytes_[position + i] = static_cast<std::uint8_t>(value >> (i * 8U));
        }
    }

    void u32(std::uint32_t value) {
        u8(static_cast<std::uint8_t>(value & 0xFFU));
        u8(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
        u8(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
        u8(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
    }

    void u64(std::uint64_t value) {
        u32(static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
        u32(static_cast<std::uint32_t>(value >> 32U));
    }

    void bytes(std::string_view value) {
        bytes_.insert(bytes_.end(), value.begin(), value.end());
    }

    void text(std::string_view value) {
        u32(static_cast<std::uint32_t>(value.size()));
        bytes(value);
    }

    [[nodiscard]] std::vector<std::uint8_t>& data() noexcept { return bytes_; }

private:
    std::vector<std::uint8_t> bytes_;
};

class ByteReader {
public:
    ByteReader(const std::uint8_t* data, std::size_t size)
        : data_(data), size_(size) {}

    bool truncated{false};

    [[nodiscard]] bool need(std::size_t count) {
        if (count > size_ - pos_) {
            truncated = true;
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<std::uint8_t> u8() {
        if (!need(1)) {
            return std::nullopt;
        }
        return data_[pos_++];
    }

    [[nodiscard]] std::optional<std::uint16_t> u16() {
        const auto low = u8();
        const auto high = u8();
        if (!low || !high) return std::nullopt;
        return static_cast<std::uint16_t>(*low | (static_cast<std::uint16_t>(*high) << 8U));
    }

    [[nodiscard]] std::optional<std::string_view> take(std::size_t count) {
        if (!need(count)) return std::nullopt;
        const std::string_view value(reinterpret_cast<const char*>(data_ + pos_), count);
        pos_ += count;
        return value;
    }

    [[nodiscard]] std::optional<std::uint32_t> u32() {
        if (!need(4)) {
            return std::nullopt;
        }
        const auto value = static_cast<std::uint32_t>(data_[pos_])
            | (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8U)
            | (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16U)
            | (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24U);
        pos_ += 4;
        return value;
    }

    [[nodiscard]] std::optional<std::uint64_t> u64() {
        const auto low = u32();
        const auto high = u32();
        if (!low || !high) {
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(*low)
            | (static_cast<std::uint64_t>(*high) << 32U);
    }

    [[nodiscard]] std::optional<std::string> text(std::size_t max_bytes) {
        const auto size = u32();
        if (!size) {
            return std::nullopt;
        }
        if (*size > max_bytes) {
            overflow_ = true;
            return std::nullopt;
        }
        if (!need(*size)) {
            return std::nullopt;
        }
        std::string value(
            reinterpret_cast<const char*>(data_ + pos_),
            *size);
        pos_ += *size;
        return value;
    }

    [[nodiscard]] bool overflow() const noexcept { return overflow_; }
    [[nodiscard]] bool finished() const noexcept { return pos_ == size_; }
    [[nodiscard]] std::size_t position() const noexcept { return pos_; }

private:
    const std::uint8_t* data_{};
    std::size_t size_{};
    std::size_t pos_{};
    bool overflow_{false};
};

[[nodiscard]] PluginStateParseResult fail(PluginStateStatus status) {
    PluginStateParseResult result;
    result.status = status;
    return result;
}

[[nodiscard]] bool metadataFits(const mgstc::engine::CompositeTimbre& timbre) {
    if (timbre.name.size() > kMaxPluginStateNameBytes
        || timbre.memo.size() > kMaxPluginStateMemoBytes
        || timbre.tags.size() > kMaxPluginStateTagCount) {
        return false;
    }
    for (const auto& tag : timbre.tags) {
        if (tag.size() > kMaxPluginStateTagBytes) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::uint8_t channelCapacity(
    mgstc::engine::TimbreSource source) noexcept {
    switch (source) {
    case mgstc::engine::TimbreSource::Psg:
        return 3;
    case mgstc::engine::TimbreSource::Scc:
        return 5;
    case mgstc::engine::TimbreSource::Opll:
        return 9;
    default:
        return 0;
    }
}

}  // namespace

bool validatePluginSoundSnapshot(const mgstc::engine::CompositeTimbre& timbre) {
    if (!metadataFits(timbre) || timbre.layers.size() > kMaxPluginStateLayers
        || timbre.embedded_timbres.size() > 64
        || timbre.scc_morph_bank_base > 31
        || !mgstc::engine::isSupportedSccMorphAlgorithmVersion(
            timbre.scc_morph_algorithm_version)) {
        return false;
    }
    for (const auto& layer : timbre.layers) {
        if ((layer.scc_output_allocation != mgstc::engine::SccOutputAllocationMode::LegacyBank
                && layer.scc_output_allocation != mgstc::engine::SccOutputAllocationMode::Contiguous)
            || (layer.scc_output_start && *layer.scc_output_start > 31)) return false;
        const auto capacity = channelCapacity(layer.source);
        if (capacity == 0 || layer.channel >= capacity) {
            return false;
        }
        if (layer.start_delay_form != mgstc::engine::StartDelayForm::NoteLength
            && layer.start_delay_form
                != mgstc::engine::StartDelayForm::AbsoluteTicks) {
            return false;
        }
        if (layer.base_opll_rom && *layer.base_opll_rom > 14) {
            return false;
        }
        const std::vector<mgstc::engine::EnvelopeEvent>* event_lanes[] = {
            &layer.volume_envelope.events, &layer.pitch_envelope.events,
            &layer.timbre_automation};
        for (const auto* events : event_lanes) {
            for (const auto& event : *events) {
                const auto& morph = event.scc_morph;
                if (!mgstc::engine::isValidSccMorphDistributionMode(morph.distribution_mode)
                    || (morph.explicit_plan
                        && !mgstc::engine::isValidSccMorphPlan(*morph.explicit_plan, morph.intermediate_count))
                    || !std::isfinite(morph.curve) || morph.curve < mgstc::engine::kSccMorphGammaMin
                    || morph.curve > mgstc::engine::kSccMorphGammaMax
                    || (morph.enabled
                        && (events != &layer.timbre_automation
                            || layer.source != mgstc::engine::TimbreSource::Scc
                            || event.kind != mgstc::engine::EnvelopeEventKind::Timbre))) {
                    return false;
                }
            }
        }
    }
    return true;
}

std::vector<std::uint8_t> serializePluginState(
    const PluginStateDocument& document) {
    if (!validatePluginSoundSnapshot(document.sound)
        || document.master_volume_percent > 100) {
        return {};
    }
    const auto payload = mgstc::engine::serializeCompositeSoundPayload(
        document.sound);
    if (payload.size() > kMaxPluginSoundPayloadBytes) {
        return {};
    }

    ByteWriter writer;
    writer.bytes(std::string_view(kPluginStateMagic, 8));
    writer.u32(kPluginStateSchemaVersion);
    std::uint32_t flags = 0;
    if (document.editor.has_selected_layer) {
        flags |= kFlagSelectedLayer;
    }
    if (document.sound.favorite) {
        flags |= kFlagFavorite;
    }
    writer.u32(flags);
    writer.u32(document.editor.selected_layer);
    writer.u32(document.editor.editor_tab);
    writer.u64(document.library_id);
    writer.u32(document.master_volume_percent);
    writer.text(document.sound.name);
    writer.text(document.sound.memo);
    writer.u32(static_cast<std::uint32_t>(document.sound.tags.size()));
    for (const auto& tag : document.sound.tags) {
        writer.text(tag);
    }
    writer.u32(mgstc::engine::kCompositeSoundPayloadVersion);
    writer.u32(static_cast<std::uint32_t>(payload.size()));
    writer.bytes(payload);
    return std::move(writer.data());
}

PluginStateParseResult parsePluginState(const void* data, std::size_t size) {
    if (data == nullptr || size == 0) {
        return fail(PluginStateStatus::Empty);
    }
    if (size > kMaxPluginStateBytes) {
        return fail(PluginStateStatus::InvalidContent);
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    if (size < 8) {
        return fail(PluginStateStatus::Truncated);
    }
    if (std::memcmp(bytes, kPluginStateMagic, 8) != 0) {
        return fail(PluginStateStatus::BadMagic);
    }
    ByteReader body(bytes + 8, size - 8);
    const auto version = body.u32();
    if (!version) {
        return fail(PluginStateStatus::Truncated);
    }
    if (*version != kPluginStateSchemaVersion
        && *version != kPluginStateSchemaVersionV1) {
        return fail(PluginStateStatus::UnsupportedVersion);
    }

    const auto flags = body.u32();
    const auto selected_layer = body.u32();
    const auto editor_tab = body.u32();
    const auto library_id = body.u64();
    if (!flags || !selected_layer || !editor_tab || !library_id) {
        return fail(
            body.overflow() ? PluginStateStatus::InvalidContent
                            : PluginStateStatus::Truncated);
    }

    std::uint32_t master_volume_percent = 100;
    if (*version >= kPluginStateSchemaVersion) {
        const auto master = body.u32();
        if (!master) {
            return fail(
                body.overflow() ? PluginStateStatus::InvalidContent
                                : PluginStateStatus::Truncated);
        }
        if (*master > 100) {
            return fail(PluginStateStatus::InvalidContent);
        }
        master_volume_percent = *master;
    }

    auto name = body.text(kMaxPluginStateNameBytes);
    auto memo = body.text(kMaxPluginStateMemoBytes);
    if (!name || !memo) {
        return fail(
            body.overflow() ? PluginStateStatus::InvalidContent
                            : PluginStateStatus::Truncated);
    }
    const auto tag_count = body.u32();
    if (!tag_count) {
        return fail(
            body.overflow() ? PluginStateStatus::InvalidContent
                            : PluginStateStatus::Truncated);
    }
    if (*tag_count > kMaxPluginStateTagCount) {
        return fail(PluginStateStatus::InvalidContent);
    }
    std::vector<std::string> tags;
    tags.reserve(*tag_count);
    for (std::uint32_t index = 0; index < *tag_count; ++index) {
        auto tag = body.text(kMaxPluginStateTagBytes);
        if (!tag) {
            return fail(
                body.overflow() ? PluginStateStatus::InvalidContent
                                : PluginStateStatus::Truncated);
        }
        tags.push_back(std::move(*tag));
    }

    const auto payload_version = body.u32();
    const auto payload_size = body.u32();
    if (!payload_version || !payload_size) {
        return fail(PluginStateStatus::Truncated);
    }
    if (*payload_version != 1 && *payload_version != 2 && *payload_version != 3
        && *payload_version != 4 && *payload_version != 5 && *payload_version != 6 && *payload_version != 7
        && *payload_version != mgstc::engine::kCompositeSoundPayloadVersion) {
        return fail(PluginStateStatus::UnsupportedVersion);
    }
    if (*payload_size > kMaxPluginSoundPayloadBytes) {
        return fail(PluginStateStatus::InvalidContent);
    }
    if (!body.need(*payload_size)) {
        return fail(PluginStateStatus::Truncated);
    }
    const auto payload_offset = body.position();
    std::string payload(
        reinterpret_cast<const char*>(bytes + 8 + payload_offset),
        *payload_size);
    // need() does not advance. Consume the payload then require no trailer.
    for (std::uint32_t index = 0; index < *payload_size; ++index) {
        static_cast<void>(body.u8());
    }
    if (body.truncated) {
        return fail(PluginStateStatus::Truncated);
    }
    if (!body.finished()) {
        return fail(PluginStateStatus::BrokenPayload);
    }

    auto allocation_budget = kProbeDecodeAllocation;
    auto sound = mgstc::engine::deserializeCompositeSoundPayload(
        payload,
        *payload_version,
        nullptr,
        &allocation_budget);
    if (!sound) {
        return fail(PluginStateStatus::BrokenPayload);
    }
    sound->name = std::move(*name);
    sound->memo = std::move(*memo);
    sound->tags = std::move(tags);
    sound->favorite = (*flags & kFlagFavorite) != 0;
    if (!validatePluginSoundSnapshot(*sound)) {
        return fail(PluginStateStatus::InvalidContent);
    }

    PluginStateParseResult result;
    result.status = PluginStateStatus::Ok;
    result.document.editor.has_selected_layer =
        (*flags & kFlagSelectedLayer) != 0;
    result.document.editor.selected_layer = *selected_layer;
    result.document.editor.editor_tab = *editor_tab;
    result.document.library_id = *library_id;
    result.document.master_volume_percent = master_volume_percent;
    result.document.sound = std::move(*sound);
    return result;
}

namespace {

using mgstc::engine::AutomationSlotKind;
using mgstc::engine::BankProgram;
using mgstc::engine::LayerId;
using mgstc::engine::kProbeAutomationSlots;
using mgstc::engine::kProgramBankSlots;

constexpr std::uint32_t kBankSoundPayloadVersion = 8;
static_assert(mgstc::engine::kCompositeSoundPayloadVersion == kBankSoundPayloadVersion);
constexpr std::size_t kBankHeaderBytes = 60;
constexpr std::size_t kBankBitmapBytes = kProgramBankSlots / 8;
constexpr std::uint8_t kBankSparseEncoding = 1;
constexpr std::uint8_t kProgramFavorite = 1;
constexpr std::uint8_t kLegacyMetadata = 2;
constexpr std::size_t kAutomationBytes = kProbeAutomationSlots * 9;

// Metadata in the legacy State is opaque. Keep it byte-for-byte on migration,
// while requiring Unicode scalar values and no embedded NUL for new metadata.
bool validMetadataText(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<std::uint8_t>(text[i++]);
        if (first == 0) return false;
        if (first <= 0x7f) continue;

        std::uint32_t code{};
        std::uint32_t minimum{};
        std::size_t continuation{};
        if (first >= 0xc2 && first <= 0xdf) {
            code = first & 0x1fU; minimum = 0x80; continuation = 1;
        } else if (first >= 0xe0 && first <= 0xef) {
            code = first & 0x0fU; minimum = 0x800; continuation = 2;
        } else if (first >= 0xf0 && first <= 0xf4) {
            code = first & 7U; minimum = 0x10000; continuation = 3;
        } else {
            return false;
        }
        if (continuation > text.size() - i) return false;
        for (std::size_t n = 0; n < continuation; ++n) {
            const auto byte = static_cast<std::uint8_t>(text[i++]);
            if ((byte & 0xc0U) != 0x80U) return false;
            code = (code << 6U) | (byte & 0x3fU);
        }
        if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            return false;
    }
    return true;
}

bool validProgramText(const BankProgram& program) {
    return validMetadataText(program.display_name) && validMetadataText(program.sound.name)
        && validMetadataText(program.sound.memo)
        && std::all_of(program.sound.tags.begin(), program.sound.tags.end(), validMetadataText);
}

bool validLayerMap(const BankProgram& program) {
    if (program.layer_ids.size() != program.sound.layers.size()) return false;
    auto ids = program.layer_ids;
    std::sort(ids.begin(), ids.end());
    if (!ids.empty() && (ids.front() == 0 || ids.back() > program.layer_id_high_water
            || std::adjacent_find(ids.begin(), ids.end()) != ids.end())) return false;
    std::array<LayerId, kProbeAutomationSlots> mapped{};
    std::size_t used = 0;
    for (const auto& slot : program.automation) {
        if (slot.kind == AutomationSlotKind::Virgin) {
            if (slot.layer != 0) return false;
            continue;
        }
        if (slot.layer == 0 || slot.layer > program.layer_id_high_water) return false;
        const bool present = std::binary_search(ids.begin(), ids.end(), slot.layer);
        switch (slot.kind) {
        case AutomationSlotKind::Live: if (!present) return false; break;
        case AutomationSlotKind::Tombstone: if (present) return false; break;
        default: return false;
        }
        mapped[used++] = slot.layer;
    }
    std::sort(mapped.begin(), mapped.begin() + used);
    return std::adjacent_find(mapped.begin(), mapped.begin() + used) == mapped.begin() + used;
}

bool fitsBankProgram(const BankProgram& program) {
    return program.display_name.size() <= kMaxPluginStateNameBytes
        && validatePluginSoundSnapshot(program.sound)
        && (program.legacy_metadata || validProgramText(program))
        && validLayerMap(program);
}

bool writeBankProgram(ByteWriter& out, std::uint8_t slot, const BankProgram& program) {
    if (!fitsBankProgram(program)) return false;
    const auto payload = mgstc::engine::serializeCompositeSoundPayload(program.sound);
    if (payload.empty() || payload.size() > kMaxPluginSoundPayloadBytes) return false;

    const auto start = out.data().size();
    out.u32(0);
    out.u8(slot);
    out.u8((program.sound.favorite ? kProgramFavorite : 0)
        | (program.legacy_metadata ? kLegacyMetadata : 0));
    out.u16(0);
    out.u64(program.layer_id_high_water);
    out.u64(program.provenance_library_id);
    out.text(program.display_name);
    out.text(program.sound.name);
    out.text(program.sound.memo);
    out.u32(static_cast<std::uint32_t>(program.sound.tags.size()));
    for (const auto& tag : program.sound.tags) out.text(tag);
    out.u32(kBankSoundPayloadVersion);
    out.u32(static_cast<std::uint32_t>(payload.size()));
    out.bytes(payload);
    out.u32(static_cast<std::uint32_t>(program.layer_ids.size()));
    for (const auto layer : program.layer_ids) out.u64(layer);
    for (const auto& mapping : program.automation) {
        out.u8(static_cast<std::uint8_t>(mapping.kind));
        out.u64(mapping.layer);
    }
    if (out.data().size() > kProbePluginBankStateBytes) return false;
    out.patchU32(start, static_cast<std::uint32_t>(out.data().size() - start));
    return true;
}

PluginStateStatus readBankProgram(
    ByteReader& entry, std::uint8_t expected_slot, BankProgram& program, std::size_t& allocation_budget) {
    const auto slot = entry.u8();
    const auto flags = entry.u8();
    const auto reserved = entry.u16();
    const auto high_water = entry.u64();
    const auto provenance = entry.u64();
    auto display_name = entry.text(kMaxPluginStateNameBytes);
    auto name = entry.text(kMaxPluginStateNameBytes);
    auto memo = entry.text(kMaxPluginStateMemoBytes);
    const auto tag_count = entry.u32();
    if (!slot || *slot != expected_slot || !flags || (*flags & ~(kProgramFavorite | kLegacyMetadata))
        || !reserved || *reserved != 0 || !high_water || !provenance || !display_name
        || !name || !memo || !tag_count || *tag_count > kMaxPluginStateTagCount
        || !entry.need(*tag_count * 4U)) return PluginStateStatus::InvalidContent;
    std::vector<std::string> tags;
    tags.reserve(*tag_count);
    for (std::uint32_t i = 0; i < *tag_count; ++i) {
        auto tag = entry.text(kMaxPluginStateTagBytes);
        if (!tag) return PluginStateStatus::InvalidContent;
        tags.push_back(std::move(*tag));
    }
    const auto version = entry.u32();
    const auto size = entry.u32();
    if (!version || !size || *size > kMaxPluginSoundPayloadBytes)
        return PluginStateStatus::InvalidContent;
    if (*version != kBankSoundPayloadVersion)
        return PluginStateStatus::UnsupportedVersion;
    const auto payload = entry.take(*size);
    const auto layers = entry.u32();
    if (!payload || !layers || *layers > kMaxPluginStateLayers
        || !entry.need(static_cast<std::size_t>(*layers) * 8 + kAutomationBytes))
        return PluginStateStatus::InvalidContent;

    program.layer_id_high_water = *high_water;
    program.provenance_library_id = *provenance;
    program.display_name = std::move(*display_name);
    program.legacy_metadata = (*flags & kLegacyMetadata) != 0;
    program.layer_ids.reserve(*layers);
    for (std::uint32_t i = 0; i < *layers; ++i) program.layer_ids.push_back(*entry.u64());
    for (auto& mapping : program.automation) {
        mapping.kind = static_cast<AutomationSlotKind>(*entry.u8());
        mapping.layer = *entry.u64();
    }
    if (!entry.finished()) return PluginStateStatus::BrokenPayload;
    auto sound = mgstc::engine::deserializeCompositeSoundPayload(
        *payload, *version, nullptr, &allocation_budget);
    if (!sound) return PluginStateStatus::BrokenPayload;
    sound->name = std::move(*name);
    sound->memo = std::move(*memo);
    sound->tags = std::move(tags);
    sound->favorite = (*flags & kProgramFavorite) != 0;
    program.sound = std::move(*sound);
    return fitsBankProgram(program) ? PluginStateStatus::Ok : PluginStateStatus::InvalidContent;
}

PluginBankStateParseResult bankFailure(PluginStateStatus status) {
    PluginBankStateParseResult result;
    result.status = status;
    return result;
}

bool hasLayerHint(const PluginBankStateDocument& document) {
    if (!document.bank.validSelection() || document.selected_layer_hint == 0) return false;
    const auto& editing = document.bank.entries[document.bank.editing];
    return editing
        && std::find(editing->layer_ids.begin(), editing->layer_ids.end(),
            document.selected_layer_hint) != editing->layer_ids.end();
}

PluginBankStateParseResult readBank(ByteReader& body, std::size_t size) {
    const auto length = body.u32();
    const auto flags = body.u32();
    const auto master = body.u32();
    const auto playing = body.u8();
    const auto editing = body.u8();
    const auto mapping_count = body.u16();
    const auto occupied = body.u16();
    const auto encoding = body.u8();
    const auto reserved = body.u8();
    const auto bitmap = body.take(kBankBitmapBytes);
    const auto hint = body.u64();
    const auto tab = body.u32();
    if (body.truncated) return bankFailure(PluginStateStatus::Truncated);
    if (*mapping_count != kProbeAutomationSlots || *encoding != kBankSparseEncoding)
        return bankFailure(PluginStateStatus::UnsupportedVersion);
    if (*length != size || (*flags & ~kFlagSelectedLayer) || *master > 100
        || *playing >= kProgramBankSlots || *editing >= kProgramBankSlots
        || *occupied > kProgramBankSlots || *reserved != 0
        || (!(*flags & kFlagSelectedLayer) && *hint != 0))
        return bankFailure(PluginStateStatus::InvalidContent);

    std::size_t count = 0;
    for (const unsigned char byte : *bitmap) count += std::popcount(byte);
    if (count != *occupied) return bankFailure(PluginStateStatus::InvalidContent);

    PluginBankStateParseResult result;
    auto& document = result.document;
    document.bank.playing = *playing;
    document.bank.editing = *editing;
    document.master_volume_percent = *master;
    auto allocation_budget = kProbeDecodeAllocation;
    for (std::uint8_t slot = 0; slot < kProgramBankSlots; ++slot) {
        if ((static_cast<std::uint8_t>((*bitmap)[slot / 8]) & (1U << (slot % 8))) == 0) continue;
        const auto bytes = body.u32();
        if (!bytes || *bytes < 4) return bankFailure(PluginStateStatus::BrokenPayload);
        const auto raw = body.take(*bytes - 4);
        if (!raw) return bankFailure(PluginStateStatus::Truncated);
        ByteReader entry(reinterpret_cast<const std::uint8_t*>(raw->data()), raw->size());
        const auto status = readBankProgram(
            entry, slot, document.bank.entries[slot].emplace(), allocation_budget);
        if (status != PluginStateStatus::Ok) return bankFailure(status);
    }
    if (!body.finished()) return bankFailure(PluginStateStatus::BrokenPayload);
    document.selected_layer_hint = *hint;
    if (!hasLayerHint(document)) document.selected_layer_hint = 0;
    document.editor_tab_hint = document.bank.entries[*editing] && *tab <= 3 ? *tab : 0;
    result.status = PluginStateStatus::Ok;
    return result;
}

}  // namespace

std::vector<std::uint8_t> serializePluginState(const PluginBankStateDocument& document) try {
    if (!document.bank.validSelection() || document.master_volume_percent > 100) return {};
    ByteWriter writer;
    writer.bytes(std::string_view(kPluginStateMagic, 8));
    writer.u32(kPluginBankStateSchemaVersion);
    writer.u32(0);
    const auto hint = hasLayerHint(document) ? document.selected_layer_hint : 0;
    writer.u32(hint ? kFlagSelectedLayer : 0);
    writer.u32(document.master_volume_percent);
    writer.u8(document.bank.playing);
    writer.u8(document.bank.editing);
    writer.u16(kProbeAutomationSlots);
    std::array<char, kBankBitmapBytes> bitmap{};
    std::uint16_t occupied{};
    for (std::size_t i = 0; i < document.bank.entries.size(); ++i) {
        if (!document.bank.entries[i]) continue;
        bitmap[i / 8] |= static_cast<char>(1U << (i % 8));
        ++occupied;
    }
    writer.u16(occupied);
    writer.u8(kBankSparseEncoding);
    writer.u8(0);
    writer.bytes({bitmap.data(), bitmap.size()});
    writer.u64(hint);
    writer.u32(document.bank.entries[document.bank.editing] && document.editor_tab_hint <= 3
        ? document.editor_tab_hint : 0);
    if (writer.data().size() != kBankHeaderBytes) return {};
    for (std::uint8_t i = 0; i < document.bank.entries.size(); ++i) {
        if (const auto& program = document.bank.entries[i]; program && !writeBankProgram(writer, i, *program))
            return {};
    }
    writer.patchU32(12, static_cast<std::uint32_t>(writer.data().size()));
    return std::move(writer.data());
} catch (const std::bad_alloc&) {
    return {};
}

BankSnapshotReferences inspectBankSnapshotReferences(const PluginBankStateDocument& document) {
    using namespace mgstc::engine;
    BankSnapshotReferences result;
    for (std::size_t address = 0; address < document.bank.entries.size(); ++address) {
        const auto& entry = document.bank.entries[address];
        if (!entry) continue;
        std::unordered_map<std::uint64_t, TimbreSource> sources;
        for (const auto& layer : entry->sound.layers) {
            if (!layer.base_timbre) continue;
            if (layer.base_timbre->source != layer.source) result.wrong_source = true;
            sources.try_emplace(layer.base_timbre->library_id, layer.base_timbre->source);
        }
        for (const auto& snapshot : entry->sound.embedded_timbres)
            sources.try_emplace(snapshot.library_id, snapshot.source);
        for (const auto& layer : entry->sound.layers) {
            if (layer.source == TimbreSource::Psg) continue;
            for (const auto& event : layer.timbre_automation) {
                if (event.kind != EnvelopeEventKind::Timbre || event.timbre_pick != TimbrePick::Library
                    || event.target_library_id == 0) continue;
                const auto source = sources.find(event.target_library_id);
                if (source == sources.end()) result.missing.set(address);
                else if (source->second != layer.source) result.wrong_source = true;
            }
        }
    }
    return result;
}

bool verifySavedPluginState(const PluginBankStateDocument& document,
                            const std::vector<std::uint8_t>& bytes) {
    if (!document.bank.validSelection()
        || bytes.size() < kBankHeaderBytes || bytes[8] != kPluginBankStateSchemaVersion
        || bytes[9] != 0 || bytes[10] != 0 || bytes[11] != 0) return false;
    const auto decoded = parsePluginBankState(bytes.data(), bytes.size());
    if (decoded.status != PluginStateStatus::Ok) return false;
    const auto& saved = decoded.document;
    const auto refs = inspectBankSnapshotReferences(saved);
    if (refs.wrong_source || refs.missing.any()
        || document.bank.playing != saved.bank.playing
        || document.bank.editing != saved.bank.editing
        || document.master_volume_percent != saved.master_volume_percent
        || (hasLayerHint(document) ? document.selected_layer_hint : 0) != saved.selected_layer_hint
        || (document.bank.entries[document.bank.editing] && document.editor_tab_hint <= 3
            ? document.editor_tab_hint : 0) != saved.editor_tab_hint) return false;
    for (std::size_t address = 0; address < document.bank.entries.size(); ++address) {
        const auto& before = document.bank.entries[address];
        const auto& after = saved.bank.entries[address];
        if (before.has_value() != after.has_value()) return false;
        if (!before) continue;
        if (before->display_name != after->display_name
            || before->provenance_library_id != after->provenance_library_id
            || before->legacy_metadata != after->legacy_metadata
            || before->layer_id_high_water != after->layer_id_high_water
            || before->layer_ids != after->layer_ids
            || before->sound.name != after->sound.name || before->sound.memo != after->sound.memo
            || before->sound.tags != after->sound.tags || before->sound.favorite != after->sound.favorite)
            return false;
        for (std::size_t slot = 0; slot < before->automation.size(); ++slot) {
            if (before->automation[slot].kind != after->automation[slot].kind
                || before->automation[slot].layer != after->automation[slot].layer) return false;
        }
        const auto lhs = mgstc::engine::serializeCompositeSoundPayload(before->sound);
        if (lhs.empty() || lhs != mgstc::engine::serializeCompositeSoundPayload(after->sound)) return false;
    }
    return true;
}

PluginStateDocument projectPluginBankState(const PluginBankStateDocument& document) {
    PluginStateDocument result;
    result.master_volume_percent = document.master_volume_percent;
    if (!document.bank.validSelection()) return result;
    const auto& program = document.bank.entries[document.bank.editing];
    if (!program) {
        result.sound.editor_layer_ids.emplace();
        result.sound.editor_empty_program = true;
        return result;
    }
    result.sound = program->sound;
    result.sound.editor_layer_ids = program->layer_ids;
    result.library_id = program->provenance_library_id;
    result.editor.editor_tab = document.editor_tab_hint;
    if (document.selected_layer_hint != 0) {
        const auto found = std::find(program->layer_ids.begin(), program->layer_ids.end(),
            document.selected_layer_hint);
        if (found != program->layer_ids.end()) {
            result.editor.has_selected_layer = true;
            result.editor.selected_layer = static_cast<std::uint32_t>(found - program->layer_ids.begin());
        }
    }
    return result;
}

PluginBankStateDocument migratePluginStateDocument(PluginStateDocument old) {
    PluginBankStateDocument document;
    document.master_volume_percent = old.master_volume_percent;
    auto program = BankProgram::fromSound(std::move(old.sound), old.library_id);
    program.legacy_metadata = !validProgramText(program);
    if (old.editor.has_selected_layer && old.editor.selected_layer < program.layer_ids.size())
        document.selected_layer_hint = program.layer_ids[old.editor.selected_layer];
    document.editor_tab_hint = old.editor.editor_tab <= 3 ? old.editor.editor_tab : 0;
    document.bank.entries[0] = std::move(program);
    return document;
}

PluginBankStateParseResult parsePluginBankState(const void* data, std::size_t size) try {
    if (!data || size == 0) return bankFailure(PluginStateStatus::Empty);
    if (size > kProbePluginBankStateBytes) return bankFailure(PluginStateStatus::InvalidContent);
    if (size < 8) return bankFailure(PluginStateStatus::Truncated);
    if (std::memcmp(data, kPluginStateMagic, 8) != 0) return bankFailure(PluginStateStatus::BadMagic);
    ByteReader body(static_cast<const std::uint8_t*>(data) + 8, size - 8);
    const auto version = body.u32();
    if (!version) return bankFailure(PluginStateStatus::Truncated);
    if (*version == kPluginBankStateSchemaVersion) return readBank(body, size);
    auto old = parsePluginState(data, size);
    if (old.status != PluginStateStatus::Ok) return bankFailure(old.status);

    PluginBankStateParseResult result;
    result.document = migratePluginStateDocument(std::move(old.document));
    result.status = PluginStateStatus::Ok;
    return result;
} catch (const std::bad_alloc&) {
    return bankFailure(PluginStateStatus::InvalidContent);
}

}  // namespace mgstc::plugin
