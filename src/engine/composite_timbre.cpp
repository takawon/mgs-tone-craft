#include "mgstc/engine/composite_timbre.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#include "mgstc/engine/scc_waveform.hpp"
#include "mgstc/engine/composite_modulation.hpp"

namespace mgstc::engine {
namespace {

SoftwareEnvelope defaultEnvelope() {
    SoftwareEnvelope envelope;
    envelope.events = {
        {
            .kind = EnvelopeEventKind::Volume,
            .value = 15,
        },
        {
            .kind = EnvelopeEventKind::Wait,
            .count = 60,
        },
    };
    return envelope;
}

CompositeLayer makeLayer(
    std::string name,
    TimbreSource source,
    std::uint8_t channel) {
    CompositeLayer layer;
    layer.name = std::move(name);
    layer.source = source;
    layer.channel = channel;
    if (source == TimbreSource::Scc)
        layer.scc_output_allocation = SccOutputAllocationMode::Contiguous;
    layer.volume_envelope = defaultEnvelope();
    return layer;
}

std::size_t sourceIndex(TimbreSource source) noexcept {
    return static_cast<std::size_t>(source);
}

const char* sourceName(TimbreSource source) noexcept {
    switch (source) {
    case TimbreSource::Psg:
        return "PSG";
    case TimbreSource::Scc:
        return "SCC";
    case TimbreSource::Opll:
        return "OPLL";
    }
    return "Unknown";
}

}  // namespace

bool layerUsesSequenceEnvelope(const CompositeLayer& layer) noexcept {
    if (layer.volume_envelope.kind != EnvelopeKind::Sequence) {
        return false;
    }
    if (!layer.modulation_profiles.empty() || !layer.register_auto_profiles.empty()
        || layer.volume_modulation.enabled || layer.pitch_modulation.enabled
        || layer.opll_tl_modulation.enabled || layer.opll_fb_modulation.enabled
        || layer.opll_tl_auto.active() || layer.opll_fb_auto.active()
        || layer.psg_noise_auto.active() || layer.psg_noise_modulation.enabled) {
        return true;
    }
    const auto& timeline = layer.envelope_timeline;
    if (timeline.loop_start_count.has_value()
            != timeline.loop_end_count.has_value()
        || (timeline.loop_start_count
            && (*timeline.loop_start_count >= *timeline.loop_end_count
                || *timeline.loop_end_count > timeline.length_counts))) {
        return true; // Keep malformed authoring data visible to validation.
    }
    if (layer.source == TimbreSource::Psg) {
        if (hasPsgEnvelopeMixer(layer)) {
            return true;
        }
    }
    bool initial_full_volume = false;
    for (const auto& event : layer.volume_envelope.events) {
        if (event.kind == EnvelopeEventKind::Volume) {
            if (event.value != 15 || event.automatic) {
                return true;
            }
            initial_full_volume = initial_full_volume || event.count == 0;
        }
    }
    // The serializer seeds an absent initial volume with track v. Preserve
    // that existing non-identity behavior for authored sparse sequences.
    if (!initial_full_volume && layer.volume != 15) {
        return true;
    }
    const auto has_commands = [](const auto& events) {
        return std::any_of(events.begin(), events.end(), [](const auto& event) {
            return event.kind != EnvelopeEventKind::Wait;
        });
    };
    return has_commands(layer.pitch_envelope.events)
        || has_commands(layer.timbre_automation);
}

CompositeTimbre defaultCompositeTimbre() {
    CompositeTimbre timbre;
    timbre.format_version = CompositeTimbre::kFormatVersion;
    timbre.name = "New Composite Timbre";
    timbre.layers = {
        makeLayer("PSG Layer", TimbreSource::Psg, 0),
        makeLayer("SCC Layer", TimbreSource::Scc, 0),
        makeLayer("OPLL Layer", TimbreSource::Opll, 0),
    };
    for (std::size_t index = 0; index < timbre.layers.size(); ++index) {
        timbre.layers[index].envelope_number =
            static_cast<std::uint8_t>(std::min<std::size_t>(index, 31));
    }
    return timbre;
}

CompositeTimbre makePluginDefaultComposite() {
    CompositeTimbre timbre;
    timbre.format_version = CompositeTimbre::kFormatVersion;
    timbre.name = "New Composite Timbre";
    timbre.layers = {
        makeLayer("PSG Layer", TimbreSource::Psg, 0),
    };
    timbre.layers.front().envelope_number = 0;
    return timbre;
}

void seedDefaultLayerTimbre(CompositeLayer& layer) noexcept {
    if (layer.source == TimbreSource::Opll) {
        layer.base_timbre.reset();
        layer.base_opll_rom = 0;
        return;
    }
    if (layer.source != TimbreSource::Scc) {
        return;
    }
    const auto waveform = generateSccPreset(
        SccWavePreset::Triangle, SccHarmonic::One);
    SavedTimbreReference reference;
    reference.library_id = kSccTrianglePresetLibraryId;
    reference.revision = 1;
    reference.name = "Triangle";
    reference.source = TimbreSource::Scc;
    for (std::size_t index = 0; index < waveform.size(); ++index) {
        reference.scc_waveform[index] =
            static_cast<std::uint8_t>(waveform[index]);
    }
    layer.base_opll_rom.reset();
    layer.base_timbre = std::move(reference);
}

void seedDefaultLayerTimbre(
    CompositeTimbre& dest, CompositeLayer& layer) noexcept {
    seedDefaultLayerTimbre(layer);
    if (layer.source == TimbreSource::Scc && layer.base_timbre) {
        layer.scc_output_allocation = SccOutputAllocationMode::Contiguous;
        layer.base_timbre->library_id =
            allocateCompositeOwnedTimbreId(dest);
    }
}

bool replaceOwnedTimbreSnapshot(
    CompositeTimbre& dest, const SavedTimbreReference& snapshot) {
    if (snapshot.library_id == 0) {
        return false;
    }
    bool found = false;
    const auto apply = [&](SavedTimbreReference& current) {
        if (current.library_id != snapshot.library_id) {
            return;
        }
        const auto number_mode = current.number_mode;
        const auto manual_number = current.manual_number;
        current = snapshot;
        current.number_mode = number_mode;
        current.manual_number = manual_number;
        found = true;
    };
    for (auto& layer : dest.layers) {
        if (layer.base_timbre) {
            apply(*layer.base_timbre);
        }
    }
    for (auto& reference : dest.embedded_timbres) {
        apply(reference);
    }
    return found;
}

bool layerIsAudible(
    const CompositeTimbre& timbre,
    std::size_t layer_index) noexcept {
    if (layer_index >= timbre.layers.size()) {
        return false;
    }
    const auto& layer = timbre.layers[layer_index];
    if (!layer.enabled || layer.muted) {
        return false;
    }
    bool any_solo = false;
    for (const auto& candidate : timbre.layers) {
        any_solo = any_solo || (candidate.enabled && candidate.solo);
    }
    return !any_solo || layer.solo;
}

std::optional<std::uint8_t> layerMidiNote(
    const CompositeLayer& layer,
    std::uint8_t root_midi_note) noexcept {
    return transposedMidiNote(root_midi_note, layer.relative_semitones);
}

std::optional<std::uint8_t> firstAvailableChannel(
    const CompositeTimbre& timbre,
    TimbreSource source) noexcept {
    constexpr std::array<std::uint8_t, 3> capacities{3, 5, 9};
    const auto capacity = capacities[sourceIndex(source)];
    std::array<bool, 9> used_channels{};
    for (const auto& layer : timbre.layers) {
        if (layer.source == source && layer.channel < capacity) {
            used_channels[layer.channel] = true;
        }
    }
    const auto available = std::find(
        used_channels.begin(),
        used_channels.begin() + capacity,
        false);
    if (available == used_channels.begin() + capacity) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(
        std::distance(used_channels.begin(), available));
}

std::uint8_t nextFreeEnvelopeNumber(const CompositeTimbre& timbre) noexcept {
    std::array<bool, 32> used{};
    for (const auto& layer : timbre.layers) {
        if (layer.volume_envelope.kind != EnvelopeKind::Rate
            && !layerUsesSequenceEnvelope(layer)) {
            continue;
        }
        if (layer.envelope_number < used.size()) {
            used[layer.envelope_number] = true;
        }
    }
    const auto free = std::find(used.begin(), used.end(), false);
    if (free == used.end()) {
        return 0;
    }
    return static_cast<std::uint8_t>(std::distance(used.begin(), free));
}

bool removeCompositeLayer(
    CompositeTimbre& timbre,
    std::size_t layer_index) noexcept {
    if (layer_index >= timbre.layers.size()) {
        return false;
    }
    if (timbre.editor_layer_ids && layer_index < timbre.editor_layer_ids->size())
        timbre.editor_layer_ids->erase(timbre.editor_layer_ids->begin()
            + static_cast<std::ptrdiff_t>(layer_index));
    timbre.layers.erase(
        timbre.layers.begin() + static_cast<std::ptrdiff_t>(layer_index));
    return true;
}

std::optional<std::size_t> duplicateCompositeLayer(
    CompositeTimbre& timbre,
    std::size_t layer_index) {
    if (layer_index >= timbre.layers.size()) {
        return std::nullopt;
    }
    const auto source = timbre.layers[layer_index].source;
    const auto free_channel = firstAvailableChannel(timbre, source);
    if (!free_channel) {
        return std::nullopt;
    }
    auto layer = timbre.layers[layer_index];
    layer.channel = *free_channel;
    layer.name = std::string(sourceName(source)) + " Ch."
        + std::to_string(static_cast<int>(layer.channel) + 1);
    // TL/FB auto is chip-wide exclusive; the original keeps ownership.
    layer.opll_tl_auto = {};
    layer.opll_fb_auto = {};
    std::erase_if(layer.register_auto_profiles, [](const auto& profile) {
        return profile.target != OpllRegisterAutoTarget::Noise;
    });
    disableCompositeModulation(layer, CompositeModulationTarget::TotalLevel);
    disableCompositeModulation(layer, CompositeModulationTarget::Feedback);
    layer.envelope_number = layer.volume_envelope.kind == EnvelopeKind::Rate
            || layerUsesSequenceEnvelope(layer)
        ? nextFreeEnvelopeNumber(timbre) : 0;
    timbre.layers.push_back(std::move(layer));
    return timbre.layers.size() - 1;
}

void setEnvelopeTimelineRange(
    EnvelopeTimeline& timeline,
    std::uint32_t length_counts,
    std::optional<std::uint32_t> loop_start_count,
    std::optional<std::uint32_t> loop_end_count) noexcept {
    timeline.length_counts = std::clamp(
        length_counts,
        std::uint32_t{1},
        EnvelopeTimeline::kMaximumLengthCounts);
    const auto clamp_marker = [&timeline](
        std::optional<std::uint32_t> marker) {
        if (marker) {
            *marker = std::min(*marker, timeline.length_counts);
        }
        return marker;
    };
    timeline.loop_start_count = clamp_marker(loop_start_count);
    timeline.loop_end_count = clamp_marker(loop_end_count);
    if (timeline.loop_start_count
        && timeline.loop_end_count
        && *timeline.loop_start_count > *timeline.loop_end_count) {
        std::swap(
            timeline.loop_start_count,
            timeline.loop_end_count);
    }
}

CompositeValidation validateCompositeTimbre(
    const CompositeTimbre& timbre) {
    CompositeValidation result;
    std::array<std::array<bool, 16>, 3> used{};
    constexpr std::array<std::uint8_t, 3> capacities{3, 5, 9};
    for (const auto& layer : timbre.layers) {
        if ((layer.psg_tone_mode && *layer.psg_tone_mode > 3)
            || (layer.psg_noise && *layer.psg_noise > 31)) {
            result.warnings.emplace_back("PSG track mode or noise is outside its supported range");
        }
        if (!layer.enabled) {
            continue;
        }
        switch (layer.source) {
        case TimbreSource::Psg:
            ++result.psg_channels;
            break;
        case TimbreSource::Scc:
            ++result.scc_channels;
            break;
        case TimbreSource::Opll:
            ++result.opll_channels;
            break;
        }
        const auto source = sourceIndex(layer.source);
        if (layer.channel >= capacities[source]) {
            result.warnings.push_back(
                std::string(sourceName(layer.source))
                + " layer uses an unsupported channel");
            continue;
        }
        if (used[source][layer.channel]) {
            result.warnings.push_back(
                std::string(sourceName(layer.source))
                + " channel "
                + std::to_string(
                    static_cast<unsigned int>(layer.channel) + 1)
                + " is assigned more than once");
        }
        used[source][layer.channel] = true;
    }
    std::array<int, 32> envelope_users{};
    for (const auto& layer : timbre.layers) {
        if (layer.volume_envelope.kind != EnvelopeKind::Rate
            && !layerUsesSequenceEnvelope(layer)) {
            continue;
        }
        if (layer.envelope_number > 31) {
            result.warnings.push_back(
                "Envelope number is outside 0-31");
            continue;
        }
        ++envelope_users[layer.envelope_number];
    }
    for (std::size_t number = 0; number < envelope_users.size(); ++number) {
        if (envelope_users[number] > 1) {
            const auto digits = number < 10
                ? std::string("0") + std::to_string(number)
                : std::to_string(number);
            result.warnings.push_back(
                "@e" + digits
                + " is used by more than one layer");
        }
    }
    if (timbre.layers.empty()) {
        result.warnings.emplace_back(
            "Composite timbre has no layers");
    }
    return result;
}

SavedTimbreReference makeSavedTimbreReference(
    const TimbreLibraryEntry& entry) {
    SavedTimbreReference reference;
    reference.library_id = entry.id;
    reference.revision = entry.revision;
    reference.name = entry.name;
    reference.source =
        entry.category == TimbreCategory::Scc
        ? TimbreSource::Scc
        : TimbreSource::Opll;
    reference.opll_registers = entry.opll_registers;
    reference.scc_waveform = entry.scc_waveform;
    return reference;
}

std::uint64_t allocateCompositeOwnedTimbreId(
    const CompositeTimbre& timbre) noexcept {
    std::uint64_t next = kCompositeOwnedTimbreIdBase;
    const auto consider = [&](std::uint64_t id) {
        if (id >= kCompositeOwnedTimbreIdBase && id >= next) {
            next = id + 1;
        }
    };
    for (const auto& layer : timbre.layers) {
        if (layer.base_timbre) {
            consider(layer.base_timbre->library_id);
        }
        for (const auto& event : layer.timbre_automation) {
            consider(event.target_library_id);
        }
    }
    for (const auto& reference : timbre.embedded_timbres) {
        consider(reference.library_id);
    }
    return next;
}

SavedTimbreReference adoptLibraryTimbre(
    const CompositeTimbre& dest,
    const TimbreLibraryEntry& entry) {
    auto reference = makeSavedTimbreReference(entry);
    reference.library_id = allocateCompositeOwnedTimbreId(dest);
    reference.revision = 1;
    return reference;
}

const SavedTimbreReference* findEmbeddedTimbreSnapshot(
    const CompositeTimbre& timbre,
    std::uint64_t library_id) noexcept {
    if (library_id == 0) {
        return nullptr;
    }
    for (const auto& layer : timbre.layers) {
        if (layer.base_timbre
            && layer.base_timbre->library_id == library_id) {
            return &*layer.base_timbre;
        }
    }
    for (const auto& reference : timbre.embedded_timbres) {
        if (reference.library_id == library_id) {
            return &reference;
        }
    }
    return nullptr;
}

namespace {

TimbreNumberResolution resolveTimbreNumbersImpl(
    const CompositeTimbre& timbre,
    std::uint8_t minimum_number,
    std::uint8_t maximum_number,
    bool use_session_starts) {
    TimbreNumberResolution result;
    if (minimum_number > maximum_number) {
        result.warnings.emplace_back(
            "Timbre number range is invalid");
        return result;
    }
    const auto starts = use_session_starts
        ? timbre.original_timbre_allocation_starts
        : std::optional<OriginalTimbreAllocationStarts>{};
    if (starts && (starts->scc > 31 || starts->opll < 16 || starts->opll > 31)) {
        result.warnings.emplace_back(
            "Original timbre allocation starts must be SCC @0..@31 and OPLL @16..@31");
        return result;
    }
    const auto automatic_minimum = [&](TimbreSource source) {
        if (starts) {
            if (source == TimbreSource::Scc) return starts->scc;
            if (source == TimbreSource::Opll) return starts->opll;
        }
        return minimum_number;
    };

    using TimbreKey = std::pair<TimbreSource, std::uint64_t>;
    std::map<TimbreKey, std::uint8_t> assigned;
    std::array<std::map<std::uint8_t, std::uint64_t>, 3> occupied;
    std::map<std::array<std::uint8_t, 32>, std::uint8_t> scc_wave_numbers;

    const auto in_range = [&](TimbreSource source, std::uint8_t number) {
        return number <= maximum_number
            && (number >= minimum_number
                || (source == TimbreSource::Scc
                    && minimum_number == 15 && maximum_number == 31));
    };

    const auto assign = [&](std::size_t layer_index,
                            const SavedTimbreReference& reference,
                            std::uint8_t number,
                            bool manual) {
        const TimbreKey key{reference.source, reference.library_id};
        assigned[key] = number;
        occupied[sourceIndex(reference.source)][number] =
            reference.library_id;
        result.assignments.push_back(
            {
                .layer_index = layer_index,
                .library_id = reference.library_id,
                .number = number,
                .manually_assigned = manual,
            });
        if (starts && reference.source == TimbreSource::Scc)
            scc_wave_numbers.try_emplace(reference.scc_waveform, number);
    };

    for (std::size_t index = 0;
         index < timbre.layers.size();
         ++index) {
        const auto& layer = timbre.layers[index];
        if (!layer.base_timbre
            || layer.base_timbre->number_mode
                != TimbreNumberMode::Manual) {
            continue;
        }
        const auto& reference = *layer.base_timbre;
        if (reference.source != layer.source) {
            result.warnings.push_back(
                layer.name + " references a different sound source");
            continue;
        }
        if (!reference.manual_number) {
            result.warnings.push_back(
                layer.name + " has no manual timbre number");
            continue;
        }
        const auto number = *reference.manual_number;
        if (!in_range(reference.source, number)) {
            result.warnings.push_back(
                layer.name + " uses an out-of-range timbre number");
            continue;
        }
        const TimbreKey key{
            reference.source, reference.library_id};
        if (const auto existing = assigned.find(key);
            existing != assigned.end()) {
            if (existing->second != number) {
                result.warnings.push_back(
                    layer.name
                    + " assigns two numbers to the same timbre");
            } else {
                result.assignments.push_back(
                    {
                        .layer_index = index,
                        .library_id = reference.library_id,
                        .number = number,
                        .manually_assigned = true,
                    });
            }
            continue;
        }
        const auto source = sourceIndex(reference.source);
        if (const auto collision = occupied[source].find(number);
            collision != occupied[source].end()
            && collision->second != reference.library_id) {
            result.warnings.push_back(
                layer.name + " duplicates timbre number "
                + std::to_string(number));
            continue;
        }
        assign(index, reference, number, true);
    }

    // Reserve owned event-only definitions before automatic allocation.
    // SCC can declare any native 0..31 slot; OPLL retains its custom-patch
    // range. Imported aliases must not overwrite another assigned waveform.
    {
        for (std::size_t index = 0; index < timbre.layers.size(); ++index) {
            const auto& layer = timbre.layers[index];
            if (layer.source == TimbreSource::Psg
                || layer.volume_envelope.kind == EnvelopeKind::Rate) {
                continue;
            }
            for (const auto& event : layer.timbre_automation) {
                if (event.kind != EnvelopeEventKind::Timbre
                    || event.timbre_pick != TimbrePick::Library
                    || event.target_library_id == 0
                    || assigned.contains({layer.source, event.target_library_id})) {
                    continue;
                }
                const auto* reference = findEmbeddedTimbreSnapshot(
                    timbre, event.target_library_id);
                if (!reference || reference->source != layer.source
                    || reference->number_mode != TimbreNumberMode::Manual
                    || !reference->manual_number) {
                    continue;
                }
                const auto number = *reference->manual_number;
                if (!in_range(reference->source, number)) {
                    result.warnings.emplace_back(
                        std::string(sourceName(reference->source))
                        + " timbre number is out of range");
                    continue;
                }
                const auto source = sourceIndex(reference->source);
                if (occupied[source].contains(number)) {
                    result.warnings.emplace_back(
                        std::string(sourceName(reference->source))
                        + " timbre number is occupied");
                    continue;
                }
                assign(index, *reference, number, true);
            }
        }
    }

    // Report the same allocator's demand and initial free pool, including
    // failed attempts. Shared references require only one automatic slot.
    for (const auto source : {TimbreSource::Scc, TimbreSource::Opll}) {
        TimbreAutomaticAllocationCapacity capacity;
        capacity.source = source;
        capacity.start = automatic_minimum(source);
        for (unsigned int number = capacity.start; number <= maximum_number; ++number)
            if (!occupied[sourceIndex(source)].contains(static_cast<std::uint8_t>(number)))
                ++capacity.available;
        result.automatic_allocations.push_back(capacity);
    }
    std::map<TimbreKey, bool> automatic_demand;
    std::map<std::array<std::uint8_t, 32>, bool> scc_wave_demand;
    const auto require_automatic_slot = [&](const TimbreKey& key, const SavedTimbreReference* reference) {
        if (!automatic_demand.emplace(key, true).second) return;
        if (starts && reference && reference->source == TimbreSource::Scc
            && !scc_wave_demand.emplace(reference->scc_waveform, true).second) return;
        for (auto& capacity : result.automatic_allocations)
            if (capacity.source == key.first) ++capacity.required;
    };

    for (std::size_t index = 0;
         index < timbre.layers.size();
         ++index) {
        const auto& layer = timbre.layers[index];
        if (!layer.base_timbre) {
            continue;
        }
        const auto& reference = *layer.base_timbre;
        if (reference.source != layer.source) {
            if (reference.number_mode
                == TimbreNumberMode::Automatic) {
                result.warnings.push_back(
                    layer.name
                    + " references a different sound source");
            }
            continue;
        }
        const TimbreKey key{
            reference.source, reference.library_id};
        if (const auto existing = assigned.find(key);
            existing != assigned.end()) {
            if (std::none_of(
                    result.assignments.begin(),
                    result.assignments.end(),
                    [index](const auto& item) {
                        return item.layer_index == index;
                    })) {
                result.assignments.push_back(
                    {
                        .layer_index = index,
                        .library_id = reference.library_id,
                        .number = existing->second,
                        .manually_assigned =
                            reference.number_mode
                            == TimbreNumberMode::Manual,
                    });
            }
            continue;
        }
        if (starts && reference.source == TimbreSource::Scc) {
            const auto shared = scc_wave_numbers.find(reference.scc_waveform);
            if (shared != scc_wave_numbers.end()) {
                assign(index, reference, shared->second, false);
                continue;
            }
        }
        require_automatic_slot(key, &reference);
        const auto source = sourceIndex(reference.source);
        std::optional<std::uint8_t> available;
        for (unsigned int candidate = automatic_minimum(reference.source);
             candidate <= maximum_number;
             ++candidate) {
            const auto number =
                static_cast<std::uint8_t>(candidate);
            if (!occupied[source].contains(number)) {
                available = number;
                break;
            }
        }
        if (!available) {
            result.warnings.push_back(
                std::string(sourceName(reference.source))
                + " has no free timbre numbers");
            continue;
        }
        assign(index, reference, *available, false);
    }

    for (std::size_t index = 0;
         index < timbre.layers.size();
         ++index) {
        const auto& layer = timbre.layers[index];
        if (layer.source == TimbreSource::Psg
            || layer.volume_envelope.kind == EnvelopeKind::Rate) {
            continue;
        }
        for (const auto& event : layer.timbre_automation) {
            if (event.kind != EnvelopeEventKind::Timbre
                || event.timbre_pick != TimbrePick::Library
                || event.target_library_id == 0) {
                continue;
            }
            const TimbreKey key{
                layer.source, event.target_library_id};
            if (assigned.contains(key)) {
                continue;
            }
            const auto* snapshot = findEmbeddedTimbreSnapshot(timbre, event.target_library_id);
            if (starts && layer.source == TimbreSource::Scc && snapshot && snapshot->source == layer.source) {
                const auto shared = scc_wave_numbers.find(snapshot->scc_waveform);
                if (shared != scc_wave_numbers.end()) {
                    assign(index, *snapshot, shared->second, false);
                    continue;
                }
            }
            require_automatic_slot(key, snapshot);
            const auto source = sourceIndex(layer.source);
            std::optional<std::uint8_t> available;
            for (unsigned int candidate = automatic_minimum(layer.source);
                 candidate <= maximum_number;
                 ++candidate) {
                const auto number =
                    static_cast<std::uint8_t>(candidate);
                if (!occupied[source].contains(number)) {
                    available = number;
                    break;
                }
            }
            if (!available) {
                result.warnings.push_back(
                    std::string(sourceName(layer.source))
                    + " has no free timbre numbers");
                continue;
            }
            SavedTimbreReference reference;
            reference.library_id = event.target_library_id;
            reference.source = layer.source;
            if (snapshot && snapshot->source == layer.source) reference.scc_waveform = snapshot->scc_waveform;
            assign(index, reference, *available, false);
        }
    }

    std::sort(
        result.assignments.begin(),
        result.assignments.end(),
        [](const auto& left, const auto& right) {
            return left.layer_index < right.layer_index;
        });
    return result;
}

} // namespace

TimbreNumberResolution resolveTimbreNumbers(const CompositeTimbre& timbre) {
    return resolveTimbreNumbersImpl(timbre, 15, 31, true);
}

TimbreNumberResolution resolveTimbreNumbers(const CompositeTimbre& timbre,
    std::uint8_t minimum_number, std::uint8_t maximum_number) {
    return resolveTimbreNumbersImpl(timbre, minimum_number, maximum_number, false);
}

bool reconcileLayerTimbreIdentity(
    CompositeTimbre& timbre,
    std::size_t edited_index) {
    if (edited_index >= timbre.layers.size()) {
        return false;
    }
    auto& layer = timbre.layers[edited_index];
    if (!layer.base_timbre
        || layerUsesOpllRomBase(layer)
        || layer.base_timbre->source != layer.source
        || layer.base_timbre->number_mode != TimbreNumberMode::Manual
        || !layer.base_timbre->manual_number) {
        return false;
    }
    const auto number = *layer.base_timbre->manual_number;
    if (number < 15 || number > 31) {
        return false;
    }
    const auto own_id = layer.base_timbre->library_id;

    auto probe = timbre;
    probe.layers[edited_index].base_timbre.reset();
    const auto numbers = resolveTimbreNumbers(probe);
    std::optional<std::uint64_t> owner_id;
    for (const auto& assignment : numbers.assignments) {
        if (assignment.number != number
            || assignment.layer_index >= probe.layers.size()) {
            continue;
        }
        if (probe.layers[assignment.layer_index].source != layer.source) {
            continue;
        }
        owner_id = assignment.library_id;
        break;
    }

    if (owner_id && *owner_id != 0 && *owner_id != own_id) {
        const auto* owner = findEmbeddedTimbreSnapshot(probe, *owner_id);
        if (owner == nullptr) {
            return false;
        }
        auto joined = *owner;
        joined.number_mode = TimbreNumberMode::Manual;
        joined.manual_number = number;
        layer.base_timbre = std::move(joined);
        return true;
    }
    if (owner_id && *owner_id == own_id) {
        return false;
    }

    bool shared = false;
    for (std::size_t index = 0; index < timbre.layers.size(); ++index) {
        if (index == edited_index) {
            continue;
        }
        const auto& other = timbre.layers[index];
        if (other.source == layer.source
            && other.base_timbre
            && other.base_timbre->library_id == own_id) {
            shared = true;
            break;
        }
    }
    if (!shared || own_id == 0) {
        return false;
    }
    auto copy = *layer.base_timbre;
    copy.library_id = allocateCompositeOwnedTimbreId(timbre);
    copy.revision = 1;
    layer.base_timbre = std::move(copy);
    return true;
}

std::optional<std::uint8_t> assignedNumberForLibraryId(
    const TimbreNumberResolution& numbers,
    std::uint64_t library_id) noexcept {
    if (library_id == 0) {
        return std::nullopt;
    }
    for (const auto& assignment : numbers.assignments) {
        if (assignment.library_id == library_id) {
            return assignment.number;
        }
    }
    return std::nullopt;
}

std::optional<std::uint8_t> envelopeEventTimbreNumber(
    const EnvelopeEvent& event,
    const TimbreNumberResolution* numbers) noexcept {
    if (event.kind != EnvelopeEventKind::Timbre) {
        return std::nullopt;
    }
    if (event.timbre_pick == TimbrePick::OpllRom) {
        if (event.value < 0 || event.value > 14) {
            return std::nullopt;
        }
        return static_cast<std::uint8_t>(event.value);
    }
    if (numbers != nullptr && event.target_library_id != 0) {
        if (const auto assigned = assignedNumberForLibraryId(
                *numbers, event.target_library_id)) {
            return assigned;
        }
    }
    if (event.value < 0 || event.value > 31) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(event.value);
}

std::optional<std::uint8_t> layerBasePatchNumber(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers) noexcept {
    if (layerUsesOpllRomBase(layer)) {
        return *layer.base_opll_rom;
    }
    if (!layer.base_timbre) {
        return std::nullopt;
    }
    if (numbers != nullptr) {
        if (const auto assigned = assignedNumberForLibraryId(
                *numbers, layer.base_timbre->library_id)) {
            return assigned;
        }
    }
    if (layer.base_timbre->manual_number) {
        return layer.base_timbre->manual_number;
    }
    return std::nullopt;
}

bool layerEnvelopeHasPatchSlide(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers) noexcept {
    if (layer.source == TimbreSource::Psg) {
        return false;
    }
    const auto base = layerBasePatchNumber(layer, numbers);
    for (const auto& event : layer.timbre_automation) {
        if (event.kind != EnvelopeEventKind::Timbre) {
            continue;
        }
        const auto number = envelopeEventTimbreNumber(event, numbers);
        if (!number) {
            continue;
        }
        if (!base || *number != *base) {
            return true;
        }
        // Same number but different pick kind still counts as a slide.
        if (layerUsesOpllRomBase(layer)) {
            if (event.timbre_pick != TimbrePick::OpllRom) {
                return true;
            }
        } else if (layer.base_timbre
                   && event.timbre_pick == TimbrePick::OpllRom) {
            return true;
        } else if (layer.base_timbre
                   && event.timbre_pick == TimbrePick::Library
                   && event.target_library_id != 0
                   && event.target_library_id
                       != layer.base_timbre->library_id) {
            return true;
        }
    }
    return false;
}

bool layerEnvelopeNeedsOriginalToneRestore(
    const CompositeLayer& layer) noexcept {
    if (layer.source != TimbreSource::Opll) {
        return false;
    }
    // ROM `@n` selects an instrument number; it does not reload original
    // timbre registers 0–7. TL/FB auto / original y are already restricted
    // on ROM-base layers for this channel's sound.
    if (layerUsesOpllRomBase(layer) || !layer.base_timbre) {
        return false;
    }
    if (compositeHasRegisterAuto(layer, OpllRegisterAutoTarget::TotalLevel)
        || compositeHasRegisterAuto(layer, OpllRegisterAutoTarget::Feedback)
        || compositeHasModulation(layer, CompositeModulationTarget::TotalLevel)
        || compositeHasModulation(layer, CompositeModulationTarget::Feedback)) {
        return true;
    }
    for (const auto& event : layer.timbre_automation) {
        if (event.kind == EnvelopeEventKind::RegisterWrite
            && event.value >= 0
            && event.value <= 7) {
            return true;
        }
    }
    return false;
}

bool layerEnvelopeNeedsLeadingBasePatch(
    const CompositeLayer& layer,
    const TimbreNumberResolution* numbers) noexcept {
    return layerEnvelopeHasPatchSlide(layer, numbers)
        || layerEnvelopeNeedsOriginalToneRestore(layer);
}

bool envelopeEventReferencesLibrary(
    const EnvelopeEvent& event,
    std::uint64_t library_id) noexcept {
    return event.kind == EnvelopeEventKind::Timbre
        && event.timbre_pick == TimbrePick::Library
        && event.target_library_id != 0
        && event.target_library_id == library_id;
}

std::vector<TimbreUse> findTimbreUses(
    std::span<const CompositeTimbre> composites,
    std::uint64_t library_id) {
    std::vector<TimbreUse> uses;
    for (std::size_t composite_index = 0;
         composite_index < composites.size();
         ++composite_index) {
        const auto& composite = composites[composite_index];
        for (std::size_t layer_index = 0;
             layer_index < composite.layers.size();
             ++layer_index) {
            const auto& layer = composite.layers[layer_index];
            const bool base_match = layer.base_timbre
                && layer.base_timbre->library_id == library_id;
            const bool envelope_match = std::any_of(
                layer.timbre_automation.begin(),
                layer.timbre_automation.end(),
                [library_id](const EnvelopeEvent& event) {
                    return envelopeEventReferencesLibrary(
                        event, library_id);
                });
            if (!base_match && !envelope_match) {
                continue;
            }
            uses.push_back(
                {
                    .composite_index = composite_index,
                    .layer_index = layer_index,
                    .composite_name = composite.name,
                    .layer_name = layer.name,
                });
        }
    }
    return uses;
}

std::size_t updateTimbreReferences(
    std::span<CompositeTimbre> composites,
    const TimbreLibraryEntry& entry) {
    const auto replacement = makeSavedTimbreReference(entry);
    std::size_t updated{};
    for (auto& composite : composites) {
        for (auto& layer : composite.layers) {
            if (layer.base_timbre
                && layer.base_timbre->library_id == entry.id
                && layer.source == replacement.source) {
                const auto number_mode =
                    layer.base_timbre->number_mode;
                const auto manual_number =
                    layer.base_timbre->manual_number;
                layer.base_timbre = replacement;
                layer.base_timbre->number_mode = number_mode;
                layer.base_timbre->manual_number = manual_number;
                ++updated;
            }
            for (const auto& event : layer.timbre_automation) {
                if (envelopeEventReferencesLibrary(event, entry.id)) {
                    ++updated;
                    break;
                }
            }
        }
    }
    return updated;
}

}  // namespace mgstc::engine
