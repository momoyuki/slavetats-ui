#pragma once

#include <DirectXTex.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace stui::textures {

enum class DdsDecodeError {
    invalidData,
};

using DdsDecodeResult = std::expected<DirectX::ScratchImage, DdsDecodeError>;

// Non-owning read-only view of mip surfaces inside a caller-owned DDS byte buffer.
// Pixels pointers are passed to read-only DirectXTex APIs; callers must never mutate them.
struct DdsImageView {
    DirectX::TexMetadata metadata{};
    std::vector<DirectX::Image> mips;

    [[nodiscard]] const DirectX::Image* image(std::size_t mip) const noexcept {
        return mip < mips.size() ? &mips[mip] : nullptr;
    }
};

[[nodiscard]] DdsDecodeResult decodeDds(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::optional<DdsImageView> tryViewDds(std::span<const std::uint8_t> bytes);

}  // namespace stui::textures
