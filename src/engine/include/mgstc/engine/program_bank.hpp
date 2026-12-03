// SPDX-License-Identifier: AGPL-3.0-only

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "mgstc/engine/composite_timbre.hpp"

namespace mgstc::engine {

inline constexpr std::size_t kProgramBankSlots = 128;
inline constexpr std::size_t kProbeAutomationSlots = 16;

using LayerId = std::uint64_t;

enum class AutomationSlotKind : std::uint8_t { Virgin, Live, Tombstone };

struct AutomationSlot {
    AutomationSlotKind kind{};
    LayerId layer{};
};

struct BankProgram {
    CompositeTimbre sound;
    std::string display_name;
    std::uint64_t provenance_library_id{};
    bool legacy_metadata{};
    LayerId layer_id_high_water{};
    std::vector<LayerId> layer_ids;
    std::array<AutomationSlot, kProbeAutomationSlots> automation{};

    // Initial allocation for a new program or migration of a single tone.
    static BankProgram fromSound(CompositeTimbre sound, std::uint64_t provenance = 0) {
        BankProgram program;
        program.display_name = sound.name;
        sound.editor_layer_ids.reset();
        sound.editor_empty_program = false;
        program.sound = std::move(sound);
        program.provenance_library_id = provenance;
        program.layer_id_high_water = program.sound.layers.size();
        program.layer_ids.reserve(program.sound.layers.size());
        for (std::size_t index = 0; index < program.sound.layers.size(); ++index) {
            const LayerId id = index + 1;
            program.layer_ids.push_back(id);
            if (index < program.automation.size()) {
                program.automation[index] = {AutomationSlotKind::Live, id};
            }
        }
        return program;
    }
};

// Vacant addresses have no author data to allocate. Copying a Bank makes
// an independent snapshot of each occupied address.
class BankEntry {
public:
    BankEntry() = default;
    BankEntry(const BankEntry& other)
        : program_(other ? std::make_unique<BankProgram>(*other) : nullptr) {}
    BankEntry(BankEntry&&) noexcept = default;
    BankEntry& operator=(BankEntry&&) noexcept = default;
    BankEntry& operator=(const BankEntry& other) {
        BankEntry copy(other);
        swap(copy);
        return *this;
    }
    BankEntry& operator=(BankProgram program) {
        program_ = std::make_unique<BankProgram>(std::move(program));
        return *this;
    }

    [[nodiscard]] bool has_value() const noexcept { return program_ != nullptr; }
    explicit operator bool() const noexcept { return has_value(); }
    BankProgram& operator*() noexcept { return *program_; }
    const BankProgram& operator*() const noexcept { return *program_; }
    BankProgram* operator->() noexcept { return program_.get(); }
    const BankProgram* operator->() const noexcept { return program_.get(); }

    BankProgram& emplace() {
        program_ = std::make_unique<BankProgram>();
        return *program_;
    }
    void reset() noexcept { program_.reset(); }
    void swap(BankEntry& other) noexcept { program_.swap(other.program_); }

private:
    std::unique_ptr<BankProgram> program_;
};

struct ProgramBank {
    std::array<BankEntry, kProgramBankSlots> entries{};
    std::uint8_t playing{};
    std::uint8_t editing{};

    [[nodiscard]] bool validSelection() const noexcept {
        return playing < entries.size() && editing < entries.size();
    }
};


enum class BankOperation : std::uint8_t { Clear, Move, Exchange, Copy, Overwrite };

struct BankOperationResult {
    bool changed{};
    bool playing_changed{};
    bool editing_changed{};
};

// Applies a successful content edit to a candidate Bank. The owner prepares
// the indicated playing slot before publishing the candidate and resetting voices.
[[nodiscard]] inline BankOperationResult applyBankOperation(
    ProgramBank& bank, BankOperation operation, std::size_t source, std::size_t destination,
    std::optional<BankProgram> replacement = std::nullopt) {
    if (destination >= bank.entries.size()) return {};
    bool clear_source = false;
    auto& target = bank.entries[destination];
    switch (operation) {
    case BankOperation::Clear:
        if (!target) return {};
        target.reset();
        break;
    case BankOperation::Overwrite:
        if (!replacement) return {};
        target = std::move(*replacement);
        break;
    case BankOperation::Move:
    case BankOperation::Exchange:
    case BankOperation::Copy: {
        if (source >= bank.entries.size() || source == destination) return {};
        auto& from = bank.entries[source];
        if (!from && (operation != BankOperation::Exchange || !target)) return {};
        if (operation == BankOperation::Exchange) {
            target.swap(from);
            clear_source = true;
        } else if (operation == BankOperation::Move) {
            target = std::move(from);
            clear_source = true;
        } else {
            auto copy = BankProgram::fromSound(from->sound, from->provenance_library_id);
            copy.display_name = from->display_name;
            copy.legacy_metadata = from->legacy_metadata;
            copy.automation = {};
            for (std::size_t i = 0; i < from->automation.size(); ++i) {
                const auto& slot = from->automation[i];
                if (slot.kind != AutomationSlotKind::Live) continue;
                const auto found = std::find(from->layer_ids.begin(), from->layer_ids.end(), slot.layer);
                if (found != from->layer_ids.end())
                    copy.automation[i] = {AutomationSlotKind::Live,
                        copy.layer_ids[static_cast<std::size_t>(found - from->layer_ids.begin())]};
            }
            target = std::move(copy);
        }
        break;
    }
    default: return {};
    }
    return {true, bank.playing == destination || (clear_source && bank.playing == source),
        bank.editing == destination || (clear_source && bank.editing == source)};
}

}  // namespace mgstc::engine
