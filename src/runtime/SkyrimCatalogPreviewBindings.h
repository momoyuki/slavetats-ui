#pragma once

#include "reactive/ReactiveTattooCoordinator.h"
#include "runtime/CatalogPreviewVisualSession.h"
#include "runtime/SkeeCapabilityProbe.h"

#include <cstdint>
#include <optional>

namespace stui::runtime {

void collectExternalTextures(core::TattooSlots& slots, skee::OverrideInterface* interface);

CatalogPreviewVisualBindings makeSkyrimCatalogPreviewBindings(
    skee::OverrideInterface* interface);

[[nodiscard]] std::optional<reactive::ReactiveNodeTarget> resolveReactiveOverlayNode(
    std::uint32_t actorFormId, core::TattooArea area, std::int32_t slot);

[[nodiscard]] bool writeReactiveOverlayScalars(
    skee::OverrideInterface* interface,
    const reactive::ReactiveNodeTarget& target,
    const reactive::ReactiveVisualState& visual);

}  // namespace stui::runtime
