#include "textures/DdsDecoder.h"

#include <algorithm>
#include <cstring>

namespace stui::textures {
namespace {

constexpr std::size_t kMaxSourcePixels = 4096 * 4096;
constexpr std::size_t kMaxSourceBytes = 128 * 1024 * 1024;
constexpr std::size_t kDdsMagicBytes = 4;
constexpr std::size_t kDdsHeaderBytes = 124;
constexpr std::size_t kDdsBaseOffset = kDdsMagicBytes + kDdsHeaderBytes;  // 128
constexpr std::size_t kDdsDx10HeaderBytes = 20;
constexpr std::size_t kDdsDx10Offset = kDdsBaseOffset + kDdsDx10HeaderBytes;  // 148

constexpr std::uint32_t makeFourCC(char a, char b, char c, char d) noexcept {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) |
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 8) |
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 16) |
        (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d)) << 24);
}

[[nodiscard]] std::uint32_t readU32LE(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept {
    std::uint32_t value{};
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

[[nodiscard]] bool isZeroCopyDx10Format(DXGI_FORMAT format) noexcept {
    if (DirectX::IsCompressed(format)) return true;
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return true;
    default:
        return false;
    }
}

struct ValidatedDdsLayout {
    DirectX::TexMetadata metadata{};
    std::vector<DirectX::Image> mips;
    std::size_t totalBytes{};
};

[[nodiscard]] std::optional<ValidatedDdsLayout> validateDdsHeader(
    std::span<const std::uint8_t> bytes) {
    DirectX::TexMetadata metadata{};
    // Inspect only the header before DirectXTex allocates the source mip chain.
    if (bytes.size() > kMaxSourceBytes ||
        FAILED(DirectX::GetMetadataFromDDSMemory(bytes.data(), bytes.size(),
            DirectX::DDS_FLAGS_NONE, metadata)) ||
        metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D ||
        metadata.arraySize != 1 || metadata.IsCubemap() || metadata.depth != 1 ||
        metadata.width == 0 || metadata.height == 0 ||
        metadata.width > 16384 || metadata.height > 16384 ||
        metadata.width > kMaxSourcePixels / metadata.height ||
        DirectX::IsTypeless(metadata.format) || DirectX::IsDepthStencil(metadata.format) ||
        DirectX::IsPlanar(metadata.format) || DirectX::IsVideo(metadata.format)) {
        return std::nullopt;
    }
    auto width = metadata.width;
    auto height = metadata.height;
    std::size_t maxMipLevels = 1;
    for (auto side = std::max(width, height); side > 1; side >>= 1) ++maxMipLevels;
    if (metadata.mipLevels == 0 || metadata.mipLevels > maxMipLevels) {
        return std::nullopt;
    }

    ValidatedDdsLayout layout;
    layout.metadata = metadata;
    layout.mips.reserve(metadata.mipLevels);
    for (std::size_t mip = 0; mip < metadata.mipLevels; ++mip) {
        std::size_t rowPitch{}, slicePitch{};
        if (FAILED(DirectX::ComputePitch(metadata.format, width, height,
                rowPitch, slicePitch, DirectX::CP_FLAGS_NONE)) ||
            slicePitch > kMaxSourceBytes - layout.totalBytes) {
            return std::nullopt;
        }
        DirectX::Image entry{};
        entry.width = width;
        entry.height = height;
        entry.format = metadata.format;
        entry.rowPitch = rowPitch;
        entry.slicePitch = slicePitch;
        entry.pixels = nullptr;
        layout.mips.push_back(entry);
        layout.totalBytes += slicePitch;
        width = std::max<std::size_t>(1, width / 2);
        height = std::max<std::size_t>(1, height / 2);
    }
    return layout;
}

}  // namespace

DdsDecodeResult decodeDds(std::span<const std::uint8_t> bytes) {
    auto validated = validateDdsHeader(bytes);
    if (!validated) {
        return std::unexpected(DdsDecodeError::invalidData);
    }
    DirectX::ScratchImage image;
    DirectX::TexMetadata metadata = validated->metadata;
    const HRESULT result = DirectX::LoadFromDDSMemory(
        bytes.data(), bytes.size(), DirectX::DDS_FLAGS_NONE, &metadata, image);
    if (FAILED(result)) {
        return std::unexpected(DdsDecodeError::invalidData);
    }
    return image;
}

std::optional<DdsImageView> tryViewDds(std::span<const std::uint8_t> bytes) {
    auto validated = validateDdsHeader(bytes);
    if (!validated || bytes.size() < kDdsBaseOffset) {
        return std::nullopt;
    }
    if (readU32LE(bytes, 0) != makeFourCC('D', 'D', 'S', ' ') ||
        readU32LE(bytes, 4) != kDdsHeaderBytes ||
        readU32LE(bytes, 76) != 32u) {
        return std::nullopt;
    }

    const std::uint32_t headerFlags = readU32LE(bytes, 8);
    const std::uint32_t pitchOrLinearSize = readU32LE(bytes, 20);
    const std::uint32_t pfFlags = readU32LE(bytes, 80);
    const std::uint32_t fourCC = readU32LE(bytes, 84);
    constexpr std::uint32_t kDdpfAlphaPixels = 0x1u;
    constexpr std::uint32_t kDdpfFourCC = 0x4u;
    constexpr std::uint32_t kDdpfRgb = 0x40u;
    constexpr std::uint32_t kDdsdPitch = 0x8u;

    std::size_t dataOffset = kDdsBaseOffset;
    if ((pfFlags & kDdpfFourCC) != 0 && fourCC == makeFourCC('D', 'X', '1', '0')) {
        if (bytes.size() < kDdsDx10Offset) {
            return std::nullopt;
        }
        const auto dxgiFormat = static_cast<DXGI_FORMAT>(readU32LE(bytes, 128));
        const std::uint32_t resourceDimension = readU32LE(bytes, 132);
        const std::uint32_t arraySize = readU32LE(bytes, 140);
        if (dxgiFormat != validated->metadata.format ||
            resourceDimension != 3u || arraySize != 1u ||
            !isZeroCopyDx10Format(dxgiFormat)) {
            return std::nullopt;
        }
        dataOffset = kDdsDx10Offset;
    } else if ((pfFlags & kDdpfFourCC) != 0) {
        const auto format = validated->metadata.format;
        const bool exactMatch =
            (fourCC == makeFourCC('D', 'X', 'T', '1') && format == DXGI_FORMAT_BC1_UNORM) ||
            (fourCC == makeFourCC('D', 'X', 'T', '3') && format == DXGI_FORMAT_BC2_UNORM) ||
            (fourCC == makeFourCC('D', 'X', 'T', '5') && format == DXGI_FORMAT_BC3_UNORM) ||
            ((fourCC == makeFourCC('A', 'T', 'I', '1') || fourCC == makeFourCC('B', 'C', '4', 'U')) &&
                format == DXGI_FORMAT_BC4_UNORM) ||
            (fourCC == makeFourCC('B', 'C', '4', 'S') && format == DXGI_FORMAT_BC4_SNORM) ||
            ((fourCC == makeFourCC('A', 'T', 'I', '2') || fourCC == makeFourCC('B', 'C', '5', 'U')) &&
                format == DXGI_FORMAT_BC5_UNORM) ||
            (fourCC == makeFourCC('B', 'C', '5', 'S') && format == DXGI_FORMAT_BC5_SNORM);
        if (!exactMatch) {
            return std::nullopt;
        }
    } else if ((pfFlags & (kDdpfRgb | kDdpfAlphaPixels)) == (kDdpfRgb | kDdpfAlphaPixels) &&
               readU32LE(bytes, 88) == 32u) {
        const std::uint32_t rMask = readU32LE(bytes, 92);
        const std::uint32_t gMask = readU32LE(bytes, 96);
        const std::uint32_t bMask = readU32LE(bytes, 100);
        const std::uint32_t aMask = readU32LE(bytes, 104);
        const bool isRgba = rMask == 0x000000FFu && gMask == 0x0000FF00u &&
            bMask == 0x00FF0000u && aMask == 0xFF000000u &&
            validated->metadata.format == DXGI_FORMAT_R8G8B8A8_UNORM;
        const bool isBgra = rMask == 0x00FF0000u && gMask == 0x0000FF00u &&
            bMask == 0x000000FFu && aMask == 0xFF000000u &&
            validated->metadata.format == DXGI_FORMAT_B8G8R8A8_UNORM;
        if (!isRgba && !isBgra) {
            return std::nullopt;
        }
    } else {
        return std::nullopt;
    }

    if (!DirectX::IsCompressed(validated->metadata.format) &&
        (headerFlags & kDdsdPitch) != 0 && pitchOrLinearSize != 0 &&
        pitchOrLinearSize != validated->mips.front().rowPitch) {
        return std::nullopt;
    }
    if (validated->totalBytes > bytes.size() - dataOffset) {
        return std::nullopt;
    }

    std::size_t cursor = dataOffset;
    for (auto& mip : validated->mips) {
        // DirectX::Image::pixels is non-const by API contract; consumers of DdsImageView
        // only pass it to read-only DirectXTex operations.
        mip.pixels = const_cast<std::uint8_t*>(bytes.data() + cursor);
        cursor += mip.slicePitch;
    }

    return DdsImageView{
        .metadata = validated->metadata,
        .mips = std::move(validated->mips),
    };
}

}  // namespace stui::textures
