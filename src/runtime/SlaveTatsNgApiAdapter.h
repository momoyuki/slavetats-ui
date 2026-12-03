#pragma once

#include "SlaveTatsNgInterface.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace stui::runtime {

enum class SlaveTatsAddOutcomeKind { failed, ready, queued };

struct SlaveTatsAddOutcome {
    SlaveTatsAddOutcomeKind kind{SlaveTatsAddOutcomeKind::failed};
    // Non-zero only for ready (v1 immediate handle).
    std::int32_t handle{0};
};

// Thin call table filled at bind time so SlaveTatsRuntime never mixes v1/v2 types.
struct SlaveTatsNgApiAdapter {
    using Actor = RE::Actor*;

    std::function<SlaveTatsAddOutcome(Actor, int tattoo, int slot)> addAndGet;
    std::function<bool(Actor, RE::BSFixedString area, int slot)> removeFromSlot;
    std::function<bool(Actor)> synchronize;  // true = error (fail_t)
    std::function<int(Actor, RE::BSFixedString area, int slot)> getInSlot;
    std::function<bool(int a_template, int matches, int applied, RE::BSFixedString domain)>
        queryAvailable;
    std::function<bool(
        Actor, int a_template, int matches, RE::BSFixedString except_area, int except_slot)>
        queryApplied;
    std::function<bool(Actor, RE::BSFixedString area, int matches)> externalSlots;

    [[nodiscard]] bool ready() const noexcept { return static_cast<bool>(addAndGet); }

    static SlaveTatsNgApiAdapter fromV1(const slavetats::interface::Addresses* api);
    static SlaveTatsNgApiAdapter fromV2(const slavetats::interface_v2::Addresses* api);
};

}  // namespace stui::runtime
