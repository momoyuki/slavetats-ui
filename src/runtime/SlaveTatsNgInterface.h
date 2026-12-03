#pragma once

#include "SlaveTatsNG_Interface.h"
#include "SlaveTatsNG_InterfaceV2.h"

#include <cstdint>
#include <optional>

namespace stui::runtime {

// Peek the leading uint32_t version field without binding.
[[nodiscard]] inline std::uint32_t peekSlaveTatsInterfaceVersion(
    const void* data, std::uint32_t dataLen) noexcept {
    if (!data || dataLen < sizeof(std::uint32_t)) return 0;
    return *static_cast<const std::uint32_t*>(data);
}

enum class SlaveTatsInterfaceBindKind { none, v1, v2 };

struct SlaveTatsInterfaceBind {
    SlaveTatsInterfaceBindKind kind{SlaveTatsInterfaceBindKind::none};
    const slavetats::interface::Addresses* v1{nullptr};
    const slavetats::interface_v2::Addresses* v2{nullptr};
    std::uint32_t peekedVersion{0};
};

// Accept only interface 1 or 2. Anything else stays unbound.
[[nodiscard]] inline SlaveTatsInterfaceBind bindSlaveTatsInterface(
    void* data, std::uint32_t dataLen) noexcept {
    SlaveTatsInterfaceBind result;
    result.peekedVersion = peekSlaveTatsInterfaceVersion(data, dataLen);
    if (result.peekedVersion == slavetats::interface::Addresses::version) {
        result.v1 = slavetats::interface::Addresses::from_void(data);
        if (result.v1) result.kind = SlaveTatsInterfaceBindKind::v1;
        return result;
    }
    if (result.peekedVersion == slavetats::interface_v2::Addresses::version) {
        result.v2 = slavetats::interface_v2::Addresses::from_void(data);
        if (result.v2) result.kind = SlaveTatsInterfaceBindKind::v2;
        return result;
    }
    return result;
}

}  // namespace stui::runtime
