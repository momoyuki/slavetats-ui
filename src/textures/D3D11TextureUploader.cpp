#include "textures/D3D11TextureUploader.h"

#include "textures/DdsDecoder.h"

#include <DirectXTex.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <vector>

namespace stui::textures {
namespace {

// DDS reserved header words identify our already-framed cache representation.
// Phase 2 bumped v8→v9 with the thumbnail tier so old 192-pixel files never reuse.
constexpr std::array<std::uint8_t, 8> kFramedThumbnailTag{'S', 'T', 'U', 'I', 'T', 'H', '9', 0};

D3D11Texture::UvBounds finishVisibleBounds(
    std::size_t left, std::size_t top, std::size_t right, std::size_t bottom,
    std::size_t width, std::size_t height) noexcept {
    if (left >= right || top >= bottom || left == width) return {};

    const auto padX = std::max<std::size_t>(2, (right - left + 9) / 10);
    const auto padY = std::max<std::size_t>(2, (bottom - top + 9) / 10);
    left = left > padX ? left - padX : 0;
    top = top > padY ? top - padY : 0;
    right = std::min(width, right + padX);
    bottom = std::min(height, bottom + padY);

    const auto minWidth = std::max<std::size_t>(1, 1 + (width - 1) / 8);
    const auto minHeight = std::max<std::size_t>(1, 1 + (height - 1) / 8);
    if (right - left < minWidth) {
        const auto center = (left + right) / 2;
        left = center > minWidth / 2 ? center - minWidth / 2 : 0;
        right = std::min(width, left + minWidth);
        left = right - minWidth;
    }
    if (bottom - top < minHeight) {
        const auto center = (top + bottom) / 2;
        top = center > minHeight / 2 ? center - minHeight / 2 : 0;
        bottom = std::min(height, top + minHeight);
        top = bottom - minHeight;
    }
    return {static_cast<float>(left) / width, static_cast<float>(top) / height,
        static_cast<float>(right) / width, static_cast<float>(bottom) / height};
}

constexpr std::uint64_t kBc3LsbMask = 0x0000249249249249ULL;
constexpr std::uint64_t kBc3AllIndexSix = 0x0000DB6DB6DB6DB6ULL;
constexpr std::uint64_t kRgbaAlphaWordMask = 0xFF000000FF000000ULL;

[[nodiscard]] inline std::uint64_t readBc3AlphaIndices(const std::uint8_t* block) noexcept {
    std::uint64_t indices = 0;
    std::memcpy(&indices, block + 2, 6);
    return indices;
}

// Exact check: returns true only when all 16 texels in the BC3 block have alpha <= 8.
[[nodiscard]] inline bool isBc3BlockTransparent(
    const std::uint8_t* block, std::uint64_t indices) noexcept {
    const std::uint8_t a0 = block[0];
    const std::uint8_t a1 = block[1];
    if (a0 > a1) {
        if (a0 <= 8) return true;
        return indices == kBc3LsbMask && a1 <= 8;
    }
    // When a0 <= a1, index 7 is always 255 and index 6 is always 0.
    const bool hasIndex7 = ((indices & (indices >> 1) & (indices >> 2)) & kBc3LsbMask) != 0;
    if (hasIndex7) return false;
    if (a1 <= 8) return true;
    return indices == kBc3AllIndexSix || (indices == 0 && a0 <= 8);
}

inline void decodeBc3AlphaPalette(const std::uint8_t* block, std::uint8_t (&alpha)[8]) noexcept {
    alpha[0] = block[0];
    alpha[1] = block[1];
    if (alpha[0] > alpha[1]) {
        // Exact integer division by 7 for dividends in [0, 7 * 255].
        for (std::size_t i = 2; i < 8; ++i) {
            const std::uint32_t num =
                static_cast<std::uint32_t>((8 - i) * alpha[0] + (i - 1) * alpha[1]);
            alpha[i] = static_cast<std::uint8_t>((num * 9363U) >> 16);
        }
    } else {
        // Exact integer division by 5 for dividends in [0, 5 * 255].
        for (std::size_t i = 2; i < 6; ++i) {
            const std::uint32_t num =
                static_cast<std::uint32_t>((6 - i) * alpha[0] + (i - 1) * alpha[1]);
            alpha[i] = static_cast<std::uint8_t>((num * 13108U) >> 16);
        }
        alpha[6] = 0;
        alpha[7] = 255;
    }
}

constexpr std::array<std::uint8_t, 32> kExpand5Lut = [] {
    std::array<std::uint8_t, 32> lut{};
    for (std::size_t i = 0; i < 32; ++i) lut[i] = static_cast<std::uint8_t>(i * 255 / 31);
    return lut;
}();

constexpr std::array<std::uint8_t, 64> kExpand6Lut = [] {
    std::array<std::uint8_t, 64> lut{};
    for (std::size_t i = 0; i < 64; ++i) lut[i] = static_cast<std::uint8_t>(i * 255 / 63);
    return lut;
}();

[[nodiscard]] bool scanBc3BlockAlphaBounds(
    const std::uint8_t* block, std::size_t blockX, std::size_t blockY,
    std::size_t width, std::size_t height,
    std::size_t& left, std::size_t& top, std::size_t& right, std::size_t& bottom) noexcept {
    const std::uint64_t indices = readBc3AlphaIndices(block);
    if (isBc3BlockTransparent(block, indices)) return false;
    std::uint8_t alpha[8]{};
    decodeBc3AlphaPalette(block, alpha);
    bool found = false;
    const std::size_t yLimit = std::min<std::size_t>(4, height - blockY * 4);
    const std::size_t xLimit = std::min<std::size_t>(4, width - blockX * 4);
    for (std::size_t y = 0; y < yLimit; ++y) {
        const std::size_t pixelY = blockY * 4 + y;
        for (std::size_t x = 0; x < xLimit; ++x) {
            const auto index = (indices >> ((y * 4 + x) * 3)) & 7;
            if (alpha[index] <= 8) continue;
            const std::size_t pixelX = blockX * 4 + x;
            left = std::min(left, pixelX);
            top = std::min(top, pixelY);
            right = std::max(right, pixelX + 1);
            bottom = std::max(bottom, pixelY + 1);
            found = true;
        }
    }
    return found;
}

[[nodiscard]] std::size_t findFirstVisibleAlphaInRange(
    const std::uint8_t* row, std::size_t startX, std::size_t endX) noexcept {
    std::size_t x = startX;
    // Skip 8 fully-zero-alpha pixels (32 bytes) at a time.
    while (x + 8 <= endX) {
        std::uint64_t w0{}, w1{}, w2{}, w3{};
        const auto* ptr = row + x * 4;
        std::memcpy(&w0, ptr, 8);
        std::memcpy(&w1, ptr + 8, 8);
        std::memcpy(&w2, ptr + 16, 8);
        std::memcpy(&w3, ptr + 24, 8);
        if (((w0 | w1 | w2 | w3) & kRgbaAlphaWordMask) == 0) {
            x += 8;
            continue;
        }
        for (std::size_t i = 0; i < 8; ++i) {
            if (ptr[i * 4 + 3] > 8) return x + i;
        }
        x += 8;
    }
    for (; x < endX; ++x) {
        if (row[x * 4 + 3] > 8) return x;
    }
    return endX;
}

[[nodiscard]] std::size_t findLastVisibleAlphaInRange(
    const std::uint8_t* row, std::size_t startX, std::size_t endX) noexcept {
    std::size_t x = endX;
    while (x >= startX + 8) {
        const std::size_t base = x - 8;
        std::uint64_t w0{}, w1{}, w2{}, w3{};
        const auto* ptr = row + base * 4;
        std::memcpy(&w0, ptr, 8);
        std::memcpy(&w1, ptr + 8, 8);
        std::memcpy(&w2, ptr + 16, 8);
        std::memcpy(&w3, ptr + 24, 8);
        if (((w0 | w1 | w2 | w3) & kRgbaAlphaWordMask) == 0) {
            x = base;
            continue;
        }
        for (std::size_t i = 8; i-- > 0;) {
            if (ptr[i * 4 + 3] > 8) return base + i + 1;
        }
        x = base;
    }
    while (x > startX) {
        --x;
        if (row[x * 4 + 3] > 8) return x + 1;
    }
    return startX;
}

void scanRawVisibleAlphaBounds(
    const std::uint8_t* pixels, std::size_t width, std::size_t height,
    std::size_t rowPitch,
    std::size_t& outLeft, std::size_t& outTop,
    std::size_t& outRight, std::size_t& outBottom) noexcept {
    outLeft = width;
    outTop = height;
    outRight = 0;
    outBottom = 0;
    if (!pixels || width == 0 || height == 0) return;

    // 1. Scan top-down to find the first visible row.
    for (std::size_t y = 0; y < height; ++y) {
        const auto* row = pixels + y * rowPitch;
        const auto firstX = findFirstVisibleAlphaInRange(row, 0, width);
        if (firstX < width) {
            outTop = y;
            outBottom = y + 1;
            outLeft = firstX;
            outRight = findLastVisibleAlphaInRange(row, firstX, width);
            break;
        }
    }
    if (outTop == height) return;

    // 2. Scan bottom-up to find the last visible row.
    for (std::size_t y = height; y-- > outTop + 1;) {
        const auto* row = pixels + y * rowPitch;
        const auto firstX = findFirstVisibleAlphaInRange(row, 0, width);
        if (firstX < width) {
            outBottom = y + 1;
            outLeft = std::min(outLeft, firstX);
            if (outRight < width) {
                const auto lastX = findLastVisibleAlphaInRange(
                    row, std::max(firstX, outRight), width);
                outRight = std::max(outRight, lastX);
            }
            break;
        }
    }

    // 3. Scan only the left/right margins for middle rows.
    for (std::size_t y = outTop + 1; y + 1 < outBottom; ++y) {
        if (outLeft == 0 && outRight == width) break;
        const auto* row = pixels + y * rowPitch;
        if (outLeft > 0) {
            const auto firstX = findFirstVisibleAlphaInRange(row, 0, outLeft);
            if (firstX < outLeft) outLeft = firstX;
        }
        if (outRight < width) {
            const auto lastX = findLastVisibleAlphaInRange(row, outRight, width);
            if (lastX > outRight) outRight = lastX;
        }
    }
}

bool makeBc3Thumbnail(const DirectX::Image& source, DirectX::ScratchImage& thumbnail,
    D3D11Texture::UvBounds& visibleBounds, std::size_t maxThumbnailSize) {
    constexpr std::size_t maxSourcePixels = 4096 * 4096;
    if (maxThumbnailSize == 0) return false;
    if (source.width <= maxThumbnailSize && source.height <= maxThumbnailSize)
        return false;
    if (source.width == 0 || source.height == 0 ||
        source.width > maxSourcePixels / source.height ||
        (source.format != DXGI_FORMAT_BC3_UNORM &&
            source.format != DXGI_FORMAT_BC3_UNORM_SRGB)) return false;
    const auto blocksWide = (source.width + 3) / 4;
    const auto blocksHigh = (source.height + 3) / 4;
    if (!source.pixels || source.rowPitch < blocksWide * 16 ||
        source.slicePitch / source.rowPitch < blocksHigh) return false;

    const auto crop = visibleBc3AlphaBounds(
        {source.pixels, source.slicePitch}, source.width, source.height, source.rowPitch);
    const auto cropLeft = std::min(source.width - 1,
        static_cast<std::size_t>(crop.left * source.width));
    const auto cropTop = std::min(source.height - 1,
        static_cast<std::size_t>(crop.top * source.height));
    const auto rawRight = std::min(source.width,
        static_cast<std::size_t>(crop.right * source.width));
    const auto rawBottom = std::min(source.height,
        static_cast<std::size_t>(crop.bottom * source.height));
    const auto cropWidth = std::max<std::size_t>(1, rawRight > cropLeft ? rawRight - cropLeft : 0);
    const auto cropHeight = std::max<std::size_t>(1, rawBottom > cropTop ? rawBottom - cropTop : 0);
    const auto longestSide = std::max(cropWidth, cropHeight);
    const auto targetSize = std::min(maxThumbnailSize, longestSide);
    const auto width = std::max<std::size_t>(1, cropWidth * targetSize / longestSide);
    const auto height = std::max<std::size_t>(1, cropHeight * targetSize / longestSide);
    const auto outputFormat = source.format == DXGI_FORMAT_BC3_UNORM_SRGB
        ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (FAILED(thumbnail.Initialize2D(outputFormat, width, height, 1, 1))) return false;

    auto* image = thumbnail.GetImage(0, 0, 0);
    if (!image) return false;
    std::memset(image->pixels, 0, image->slicePitch);

    struct Accumulator {
        std::uint64_t red{}, green{}, blue{}, alphaSum{};
        std::uint8_t maximumAlpha{};
    };
    // Because height <= cropHeight, one 4-row BC3 block row spans at most 4 output rows.
    // Streaming a 4-row ring buffer keeps peak accumulator memory ~80 KiB (at width=512)
    // instead of ~10.5 MiB while producing bit-identical output.
    constexpr std::size_t kBandRows = 4;
    std::vector<Accumulator> band(kBandRows * width);
    std::size_t flushedY = 0;

    const auto flushRow = [&](std::size_t oy) noexcept {
        auto* accumRow = band.data() + (oy % kBandRows) * width;
        auto* outRow = image->pixels + oy * image->rowPitch;
        for (std::size_t x = 0; x < width; ++x) {
            const auto& value = accumRow[x];
            if (value.alphaSum == 0) continue;
            auto* pixel = outRow + x * 4;
            pixel[0] = static_cast<std::uint8_t>(value.red / value.alphaSum);
            pixel[1] = static_cast<std::uint8_t>(value.green / value.alphaSum);
            pixel[2] = static_cast<std::uint8_t>(value.blue / value.alphaSum);
            pixel[3] = value.maximumAlpha;
        }
        std::memset(accumRow, 0, width * sizeof(Accumulator));
    };

    std::vector<std::uint32_t> outXTable(cropWidth);
    for (std::size_t x = 0; x < cropWidth; ++x) {
        outXTable[x] = static_cast<std::uint32_t>(x * width / cropWidth);
    }
    std::vector<std::uint32_t> outYTable(cropHeight);
    for (std::size_t y = 0; y < cropHeight; ++y) {
        outYTable[y] = static_cast<std::uint32_t>(y * height / cropHeight);
    }

    const auto expand565 = [](std::uint16_t color) noexcept {
        return std::array<std::uint8_t, 3>{
            kExpand5Lut[(color >> 11) & 31],
            kExpand6Lut[(color >> 5) & 63],
            kExpand5Lut[color & 31]};
    };
    const std::size_t cropRight = std::min(source.width, cropLeft + cropWidth);
    const std::size_t cropBottom = std::min(source.height, cropTop + cropHeight);
    const std::size_t startBlockX = cropLeft / 4;
    const std::size_t endBlockX = std::min(blocksWide, (cropRight + 3) / 4);
    const std::size_t startBlockY = cropTop / 4;
    const std::size_t endBlockY = std::min(blocksHigh, (cropBottom + 3) / 4);

    for (std::size_t blockY = startBlockY; blockY < endBlockY; ++blockY) {
        const std::size_t baseY = blockY * 4;
        const std::size_t yStart = baseY < cropTop ? cropTop - baseY : 0;
        const std::size_t yEnd = std::min<std::size_t>(4, cropBottom - baseY);
        if (yStart >= yEnd) continue;
        const std::size_t minOutY = outYTable[baseY + yStart - cropTop];
        while (flushedY < minOutY) {
            flushRow(flushedY++);
        }
        const auto* blockRow = source.pixels + blockY * source.rowPitch;
        for (std::size_t blockX = startBlockX; blockX < endBlockX; ++blockX) {
            const auto* block = blockRow + blockX * 16;
            const std::uint64_t alphaIndices = readBc3AlphaIndices(block);
            if (isBc3BlockTransparent(block, alphaIndices)) continue;

            std::uint8_t alpha[8]{};
            decodeBc3AlphaPalette(block, alpha);
            const auto first = expand565(static_cast<std::uint16_t>(
                block[8] | (static_cast<std::uint16_t>(block[9]) << 8)));
            const auto second = expand565(static_cast<std::uint16_t>(
                block[10] | (static_cast<std::uint16_t>(block[11]) << 8)));
            std::array<std::array<std::uint8_t, 3>, 4> colors{first, second};
            for (std::size_t channel = 0; channel < 3; ++channel) {
                // Exact integer division by 3 for dividends in [0, 3 * 255].
                colors[2][channel] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(2 * first[channel] + second[channel]) * 21846U) >> 16);
                colors[3][channel] = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(first[channel] + 2 * second[channel]) * 21846U) >> 16);
            }
            std::uint32_t colorIndices{};
            std::memcpy(&colorIndices, block + 12, 4);

            const std::size_t baseX = blockX * 4;
            const std::size_t xStart = baseX < cropLeft ? cropLeft - baseX : 0;
            const std::size_t xEnd = std::min<std::size_t>(4, cropRight - baseX);
            for (std::size_t y = yStart; y < yEnd; ++y) {
                const std::size_t outputY = outYTable[baseY + y - cropTop];
                auto* accumRow = band.data() + (outputY % kBandRows) * width;
                for (std::size_t x = xStart; x < xEnd; ++x) {
                    const auto pixel = y * 4 + x;
                    const auto opacity = alpha[(alphaIndices >> (pixel * 3)) & 7];
                    if (opacity <= 8) continue;
                    const auto& color = colors[(colorIndices >> (pixel * 2)) & 3];
                    auto& result = accumRow[outXTable[baseX + x - cropLeft]];
                    result.red += color[0] * opacity;
                    result.green += color[1] * opacity;
                    result.blue += color[2] * opacity;
                    result.alphaSum += opacity;
                    result.maximumAlpha = std::max(result.maximumAlpha, opacity);
                }
            }
        }
    }
    while (flushedY < height) {
        flushRow(flushedY++);
    }
    visibleBounds = {};
    return true;
}

[[nodiscard]] std::size_t compressedBlockBytes(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC4_SNORM:
        return 8;
    case DXGI_FORMAT_BC2_UNORM:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_UF16:
    case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
        return 16;
    default:
        return 0;
    }
}

struct SparseRgbaRegion {
    DirectX::ScratchImage storage;
    std::size_t offsetX{};
    std::size_t offsetY{};
    std::size_t width{};
    std::size_t height{};
    std::size_t fullWidth{};
    std::size_t fullHeight{};
    bool empty{};

    [[nodiscard]] const DirectX::Image* image() const noexcept {
        return empty ? nullptr : storage.GetImage(0, 0, 0);
    }
};

// Decompresses only the non-transparent blocks of a BCn image into a tight RGBA region.
// Skipped blocks are verified via DirectX::Decompress to decode strictly to alpha == 0,
// preserving bit-exact alpha-weighted color and box-averaged alpha results.
bool decompressSparseCompressed(
    const DirectX::Image& source, DXGI_FORMAT outputFormat, SparseRgbaRegion& out) {
    out = {};
    out.fullWidth = source.width;
    out.fullHeight = source.height;
    const std::size_t blockBytes = compressedBlockBytes(source.format);
    if (blockBytes == 0 || !source.pixels || source.width == 0 || source.height == 0) {
        if (FAILED(DirectX::Decompress(source, outputFormat, out.storage))) return false;
        out.width = source.width;
        out.height = source.height;
        return true;
    }
    const std::size_t blocksWide = (source.width + 3) / 4;
    const std::size_t blocksHigh = (source.height + 3) / 4;
    if (blocksWide > std::numeric_limits<std::size_t>::max() / blockBytes ||
        source.rowPitch < blocksWide * blockBytes ||
        source.slicePitch / source.rowPitch < blocksHigh) {
        return false;
    }

    struct BlockKey {
        std::uint64_t lo{};
        std::uint64_t hi{};
        bool operator==(const BlockKey&) const = default;
    };
    const auto loadBlockKey = [blockBytes](const std::uint8_t* ptr) noexcept {
        BlockKey key{};
        std::memcpy(&key.lo, ptr, 8);
        if (blockBytes == 16) std::memcpy(&key.hi, ptr + 8, 8);
        return key;
    };

    std::array<BlockKey, 4> transparentCache{};
    std::size_t transparentCacheCount = 0;
    std::array<BlockKey, 4> nonTransparentCache{};
    std::size_t nonTransparentCacheCount = 0;

    const auto inCache = [](const std::array<BlockKey, 4>& cache, std::size_t count,
                             const BlockKey& key) noexcept {
        for (std::size_t i = 0; i < count; ++i) {
            if (cache[i] == key) return true;
        }
        return false;
    };

    const auto probeBlockTransparent = [&](std::uint8_t* blockPtr, const BlockKey& key) {
        if (inCache(transparentCache, transparentCacheCount, key)) return true;
        if (inCache(nonTransparentCache, nonTransparentCacheCount, key)) return false;
        if (transparentCacheCount >= transparentCache.size()) return false;
        DirectX::Image single{};
        single.width = 4;
        single.height = 4;
        single.format = source.format;
        single.rowPitch = blockBytes;
        single.slicePitch = blockBytes;
        single.pixels = blockPtr;
        DirectX::ScratchImage decodedBlock;
        if (FAILED(DirectX::Decompress(single, outputFormat, decodedBlock))) return false;
        const auto* img = decodedBlock.GetImage(0, 0, 0);
        if (!img || !img->pixels) return false;
        for (std::size_t y = 0; y < 4; ++y) {
            const auto* row = img->pixels + y * img->rowPitch;
            for (std::size_t x = 0; x < 4; ++x) {
                if (row[x * 4 + 3] != 0) {
                    if (nonTransparentCacheCount < nonTransparentCache.size()) {
                        nonTransparentCache[nonTransparentCacheCount++] = key;
                    }
                    return false;
                }
            }
        }
        transparentCache[transparentCacheCount++] = key;
        return true;
    };

    // Seed transparent block cache from the four corners.
    const std::array<std::pair<std::size_t, std::size_t>, 4> corners{{
        {0, 0}, {blocksWide - 1, 0}, {0, blocksHigh - 1}, {blocksWide - 1, blocksHigh - 1}}};
    for (const auto& [cx, cy] : corners) {
        auto* ptr = source.pixels + cy * source.rowPitch + cx * blockBytes;
        probeBlockTransparent(ptr, loadBlockKey(ptr));
    }

    // If no corner block is transparent, the image is likely opaque/full-frame;
    // decompress in one call without per-block scanning overhead.
    if (transparentCacheCount == 0) {
        if (FAILED(DirectX::Decompress(source, outputFormat, out.storage))) return false;
        out.width = source.width;
        out.height = source.height;
        return true;
    }

    // Pass 1: locate block bounding box of all blocks not proven alpha == 0.
    std::size_t minBx = blocksWide;
    std::size_t minBy = blocksHigh;
    std::size_t maxBx = 0;
    std::size_t maxBy = 0;
    for (std::size_t by = 0; by < blocksHigh; ++by) {
        auto* row = source.pixels + by * source.rowPitch;
        BlockKey runKey{};
        std::size_t runLen = 0;
        for (std::size_t bx = 0; bx < blocksWide; ++bx) {
            auto* ptr = row + bx * blockBytes;
            const BlockKey key = loadBlockKey(ptr);
            if (inCache(transparentCache, transparentCacheCount, key)) {
                runLen = 0;
                continue;
            }
            if (transparentCacheCount < transparentCache.size()) {
                if (runLen > 0 && key == runKey) {
                    ++runLen;
                    if (runLen == 8 && probeBlockTransparent(ptr, key)) {
                        // Retroactively discovered transparent block pattern; re-check next rows.
                        runLen = 0;
                        continue;
                    }
                } else {
                    runKey = key;
                    runLen = 1;
                }
            }
            minBx = std::min(minBx, bx);
            minBy = std::min(minBy, by);
            maxBx = std::max(maxBx, bx + 1);
            maxBy = std::max(maxBy, by + 1);
        }
    }

    if (minBx >= maxBx || minBy >= maxBy) {
        out.empty = true;
        return true;
    }

    out.offsetX = minBx * 4;
    out.offsetY = minBy * 4;
    out.width = std::min(source.width - out.offsetX, (maxBx - minBx) * 4);
    out.height = std::min(source.height - out.offsetY, (maxBy - minBy) * 4);
    if (FAILED(out.storage.Initialize2D(outputFormat, out.width, out.height, 1, 1))) return false;
    auto* dest = out.storage.GetImage(0, 0, 0);
    if (!dest || !dest->pixels) return false;
    std::memset(dest->pixels, 0, dest->slicePitch);

    // Pass 2: decompress only horizontal spans of non-transparent blocks inside the bounding box.
    // Merge small transparent gaps (< 4 blocks) to keep DirectX::Decompress call count low.
    constexpr std::size_t kMergeGapBlocks = 4;
    DirectX::ScratchImage spanDecoded;
    for (std::size_t by = minBy; by < maxBy; ++by) {
        auto* srcRow = source.pixels + by * source.rowPitch;
        const std::size_t spanHeight = std::min<std::size_t>(4, source.height - by * 4);
        const std::size_t destY = (by - minBy) * 4;

        std::size_t bx = minBx;
        while (bx < maxBx) {
            while (bx < maxBx && inCache(transparentCache, transparentCacheCount,
                                     loadBlockKey(srcRow + bx * blockBytes))) {
                ++bx;
            }
            if (bx >= maxBx) break;

            const std::size_t spanStart = bx;
            std::size_t spanEnd = bx + 1;
            bx = spanEnd;
            while (bx < maxBx) {
                std::size_t gap = 0;
                while (bx + gap < maxBx && gap < kMergeGapBlocks &&
                       inCache(transparentCache, transparentCacheCount,
                           loadBlockKey(srcRow + (bx + gap) * blockBytes))) {
                    ++gap;
                }
                if (bx + gap >= maxBx || gap >= kMergeGapBlocks) {
                    bx += gap;
                    break;
                }
                spanEnd = bx + gap + 1;
                bx = spanEnd;
            }

            const std::size_t spanBlocks = spanEnd - spanStart;
            const std::size_t spanWidth =
                std::min(source.width - spanStart * 4, spanBlocks * 4);
            DirectX::Image spanSrc{};
            spanSrc.width = spanWidth;
            spanSrc.height = spanHeight;
            spanSrc.format = source.format;
            spanSrc.rowPitch = spanBlocks * blockBytes;
            spanSrc.slicePitch = spanSrc.rowPitch;
            spanSrc.pixels = srcRow + spanStart * blockBytes;

            if (FAILED(DirectX::Decompress(spanSrc, outputFormat, spanDecoded))) return false;
            const auto* spanImg = spanDecoded.GetImage(0, 0, 0);
            const std::size_t destX = (spanStart - minBx) * 4;
            const std::size_t copyBytes = spanWidth * 4;
            if (!spanImg || !spanImg->pixels ||
                spanImg->width < spanWidth || spanImg->height < spanHeight ||
                spanImg->rowPitch < copyBytes ||
                destX > out.width - spanWidth || destY > out.height - spanHeight ||
                dest->rowPitch < (destX + spanWidth) * 4) {
                return false;
            }
            for (std::size_t y = 0; y < spanHeight; ++y) {
                std::memcpy(dest->pixels + (destY + y) * dest->rowPitch + destX * 4,
                    spanImg->pixels + y * spanImg->rowPitch, copyBytes);
            }
        }
    }
    return true;
}

bool downsampleCroppedRgba(
    const std::uint8_t* subPixels, std::size_t subOffsetX, std::size_t subOffsetY,
    std::size_t subWidth, std::size_t subHeight, std::size_t subRowPitch,
    std::size_t cropLeft, std::size_t cropTop, std::size_t cropWidth, std::size_t cropHeight,
    DXGI_FORMAT outputFormat, std::size_t width, std::size_t height,
    DirectX::ScratchImage& thumbnail) {
    if (width == 0 || height == 0 || cropWidth == 0 || cropHeight == 0 ||
        width > cropWidth || height > cropHeight) {
        return false;
    }
    if (FAILED(thumbnail.Initialize2D(outputFormat, width, height, 1, 1))) return false;
    auto* output = thumbnail.GetImage(0, 0, 0);
    if (!output || !output->pixels) return false;
    std::memset(output->pixels, 0, output->slicePitch);
    if (!subPixels || subWidth == 0 || subHeight == 0) return true;

    struct RowAccumulator {
        std::uint64_t red{}, green{}, blue{}, alpha{};
    };
    std::vector<RowAccumulator> rowAcc(width);

    // Precompute exact source X ranges [xStart, xEnd) mapping to each output column ox
    // under the exact rule: ox == x * width / cropWidth.
    struct SpanRange {
        std::size_t start{};
        std::size_t end{};
    };
    std::vector<SpanRange> xRanges(width);
    for (std::size_t ox = 0; ox < width; ++ox) {
        const std::size_t x0 = (ox * cropWidth + width - 1) / width;
        const std::size_t x1 = ((ox + 1) * cropWidth + width - 1) / width;
        xRanges[ox] = {x0, std::min(x1, cropWidth)};
    }

    const std::size_t subRight = subOffsetX + subWidth;
    const std::size_t subBottom = subOffsetY + subHeight;

    for (std::size_t oy = 0; oy < height; ++oy) {
        const std::size_t y0 = (oy * cropHeight + height - 1) / height;
        const std::size_t y1 = std::min(((oy + 1) * cropHeight + height - 1) / height, cropHeight);
        if (y0 >= y1) continue;

        const std::size_t srcYBegin = std::max(cropTop + y0, subOffsetY);
        const std::size_t srcYEnd = std::min(cropTop + y1, subBottom);
        if (srcYBegin >= srcYEnd) continue;

        std::memset(rowAcc.data(), 0, rowAcc.size() * sizeof(RowAccumulator));
        const std::size_t yCount = y1 - y0;

        for (std::size_t sy = srcYBegin; sy < srcYEnd; ++sy) {
            const auto* srcRow = subPixels + (sy - subOffsetY) * subRowPitch;
            for (std::size_t ox = 0; ox < width; ++ox) {
                const auto [x0, x1] = xRanges[ox];
                const std::size_t srcXBegin = std::max(cropLeft + x0, subOffsetX);
                const std::size_t srcXEnd = std::min(cropLeft + x1, subRight);
                if (srcXBegin >= srcXEnd) continue;

                std::uint64_t r{}, g{}, b{}, aSum{};
                const auto* p = srcRow + (srcXBegin - subOffsetX) * 4;
                const std::size_t count = srcXEnd - srcXBegin;
                for (std::size_t i = 0; i < count; ++i, p += 4) {
                    const std::uint64_t a = p[3];
                    if (a == 0) continue;
                    r += p[0] * a;
                    g += p[1] * a;
                    b += p[2] * a;
                    aSum += a;
                }
                if (aSum != 0) {
                    auto& acc = rowAcc[ox];
                    acc.red += r;
                    acc.green += g;
                    acc.blue += b;
                    acc.alpha += aSum;
                }
            }
        }

        auto* outRow = output->pixels + oy * output->rowPitch;
        for (std::size_t ox = 0; ox < width; ++ox) {
            const auto& acc = rowAcc[ox];
            if (acc.alpha == 0) continue;
            if (xRanges[ox].end <= xRanges[ox].start) continue;
            const std::size_t xCount = xRanges[ox].end - xRanges[ox].start;
            const std::size_t totalCount = yCount * xCount;
            if (totalCount == 0) continue;
            auto* pixel = outRow + ox * 4;
            pixel[0] = static_cast<std::uint8_t>(acc.red / acc.alpha);
            pixel[1] = static_cast<std::uint8_t>(acc.green / acc.alpha);
            pixel[2] = static_cast<std::uint8_t>(acc.blue / acc.alpha);
            pixel[3] = static_cast<std::uint8_t>(acc.alpha / totalCount);
        }
    }
    return true;
}

bool makeGenericThumbnail(std::span<const DirectX::Image> mips,
    DirectX::ScratchImage& thumbnail, D3D11Texture::UvBounds& visibleBounds,
    std::size_t maxThumbnailSize) {
    if (mips.empty()) return false;
    const auto* first = &mips[0];
    if (maxThumbnailSize == 0 ||
        (first->width <= maxThumbnailSize && first->height <= maxThumbnailSize)) return false;
    const auto outputFormat = DirectX::IsSRGB(first->format)
        ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;

    const std::uint8_t* subPixels = nullptr;
    std::size_t subOffsetX = 0;
    std::size_t subOffsetY = 0;
    std::size_t subWidth = 0;
    std::size_t subHeight = 0;
    std::size_t subRowPitch = 0;
    std::size_t fullWidth = first->width;
    std::size_t fullHeight = first->height;
    D3D11Texture::UvBounds crop{};

    DirectX::ScratchImage converted;
    SparseRgbaRegion sparseRegion;

    const auto computeRegionCrop = [&](const SparseRgbaRegion& region, bool& hasVisible) noexcept {
        hasVisible = false;
        if (region.empty) return D3D11Texture::UvBounds{};
        const auto* img = region.image();
        if (!img || !img->pixels) return D3D11Texture::UvBounds{};
        std::size_t localLeft{}, localTop{}, localRight{}, localBottom{};
        scanRawVisibleAlphaBounds(img->pixels, img->width, img->height, img->rowPitch,
            localLeft, localTop, localRight, localBottom);
        if (localLeft >= localRight || localTop >= localBottom) return D3D11Texture::UvBounds{};
        hasVisible = true;
        return finishVisibleBounds(
            region.offsetX + localLeft, region.offsetY + localTop,
            region.offsetX + localRight, region.offsetY + localBottom,
            region.fullWidth, region.fullHeight);
    };

    if (DirectX::IsCompressed(first->format)) {
        const std::size_t mipLevels = mips.size();
        std::size_t chosenMip = 0;
        bool reusedCoarse = false;

        if (mipLevels > 1) {
            // Pick a coarse mip (~256..512px) to estimate motif coverage cheaply.
            std::size_t coarseMip = 0;
            for (std::size_t m = 1; m < mipLevels; ++m) {
                const auto* candidate = &mips[m];
                if (std::max(candidate->width, candidate->height) < 256) break;
                coarseMip = m;
                if (std::max(candidate->width, candidate->height) <= 512) break;
            }
            if (coarseMip > 0) {
                const auto* coarseImg = &mips[coarseMip];
                SparseRgbaRegion coarseRegion;
                if (decompressSparseCompressed(*coarseImg, outputFormat, coarseRegion) &&
                    !coarseRegion.empty) {
                    const auto* cImg = coarseRegion.image();
                    std::size_t cL{}, cT{}, cR{}, cB{};
                    if (cImg && cImg->pixels) {
                        scanRawVisibleAlphaBounds(cImg->pixels, cImg->width, cImg->height,
                            cImg->rowPitch, cL, cT, cR, cB);
                    }
                    if (cL < cR && cT < cB) {
                        const auto coarseCrop = finishVisibleBounds(
                            coarseRegion.offsetX + cL, coarseRegion.offsetY + cT,
                            coarseRegion.offsetX + cR, coarseRegion.offsetY + cB,
                            coarseRegion.fullWidth, coarseRegion.fullHeight);
                        const double fracW = static_cast<double>(coarseCrop.right - coarseCrop.left);
                        const double fracH = static_cast<double>(coarseCrop.bottom - coarseCrop.top);
                        const double minDesiredCrop =
                            static_cast<double>(maxThumbnailSize) * 2.0;

                        // Choose the highest mip level whose motif crop still has >= 2x supersampling.
                        for (std::size_t m = 1; m < mipLevels; ++m) {
                            const auto* cand = &mips[m];
                            if (cand->width <= maxThumbnailSize && cand->height <= maxThumbnailSize)
                                break;
                            const double cropLongest = std::max(
                                fracW * static_cast<double>(cand->width),
                                fracH * static_cast<double>(cand->height));
                            if (cropLongest < minDesiredCrop) break;
                            chosenMip = m;
                        }
                        if (chosenMip == coarseMip) {
                            sparseRegion = std::move(coarseRegion);
                            crop = coarseCrop;
                            reusedCoarse = true;
                        }
                    }
                }
            }
        }

        if (!reusedCoarse) {
            const auto* targetImg = &mips[chosenMip];
            bool hasVisible = false;
            bool ok = decompressSparseCompressed(*targetImg, outputFormat, sparseRegion);
            if (ok) {
                crop = computeRegionCrop(sparseRegion, hasVisible);
            }
            // If an intermediate mip failed or proved unexpectedly blank, fall back to mip 0.
            if (chosenMip > 0 && (!ok || sparseRegion.empty || !hasVisible)) {
                if (!decompressSparseCompressed(*first, outputFormat, sparseRegion)) return false;
                crop = computeRegionCrop(sparseRegion, hasVisible);
            } else if (!ok) {
                return false;
            }
        }

        fullWidth = sparseRegion.fullWidth;
        fullHeight = sparseRegion.fullHeight;
        if (!sparseRegion.empty) {
            const auto* img = sparseRegion.image();
            if (!img || !img->pixels) return false;
            subPixels = img->pixels;
            subOffsetX = sparseRegion.offsetX;
            subOffsetY = sparseRegion.offsetY;
            subWidth = img->width;
            subHeight = img->height;
            subRowPitch = img->rowPitch;
        }
    } else {
        const auto* rgba = first;
        if (first->format != outputFormat) {
            if (FAILED(DirectX::Convert(*first, outputFormat, DirectX::TEX_FILTER_DEFAULT,
                    0.5F, converted))) return false;
            rgba = converted.GetImage(0, 0, 0);
        }
        if (!rgba || !rgba->pixels) return false;
        crop = visibleAlphaBounds({rgba->pixels, rgba->slicePitch},
            rgba->width, rgba->height, rgba->rowPitch);
        subPixels = rgba->pixels;
        subWidth = rgba->width;
        subHeight = rgba->height;
        subRowPitch = rgba->rowPitch;
        fullWidth = rgba->width;
        fullHeight = rgba->height;
    }

    const auto left = std::min(fullWidth - 1,
        static_cast<std::size_t>(crop.left * fullWidth));
    const auto top = std::min(fullHeight - 1,
        static_cast<std::size_t>(crop.top * fullHeight));
    const auto rawRight = std::min(fullWidth,
        static_cast<std::size_t>(crop.right * fullWidth));
    const auto rawBottom = std::min(fullHeight,
        static_cast<std::size_t>(crop.bottom * fullHeight));
    const auto cropWidth = std::max<std::size_t>(1, rawRight > left ? rawRight - left : 0);
    const auto cropHeight = std::max<std::size_t>(1, rawBottom > top ? rawBottom - top : 0);
    const auto longest = std::max(cropWidth, cropHeight);
    const auto target = std::min(maxThumbnailSize, longest);
    const auto width = std::max<std::size_t>(1, cropWidth * target / longest);
    const auto height = std::max<std::size_t>(1, cropHeight * target / longest);

    if (!downsampleCroppedRgba(subPixels, subOffsetX, subOffsetY, subWidth, subHeight,
            subRowPitch, left, top, cropWidth, cropHeight, outputFormat, width, height, thumbnail))
        return false;
    visibleBounds = {};
    return true;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> makeCachedThumbnailDds(
    std::span<const std::uint8_t> ddsBytes,
    std::size_t maxThumbnailSize,
    const CachedThumbnailTimingObserver& timingObserver) {
    const auto report = [&](CachedThumbnailTimingStage stage,
                            std::chrono::steady_clock::time_point start) {
        if (!timingObserver) return;
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        timingObserver(stage, elapsed);
    };

    const auto decodeStart = std::chrono::steady_clock::now();
    // Prefer a zero-copy slice view directly into ddsBytes to avoid duplicating
    // 21-85 MiB source mip chains; fall back to DirectXTex decode for legacy formats.
    auto view = tryViewDds(ddsBytes);
    std::optional<DirectX::ScratchImage> decodedStorage;
    std::span<const DirectX::Image> mips;
    if (view) {
        mips = view->mips;
    } else {
        auto decoded = decodeDds(ddsBytes);
        if (!decoded) {
            report(CachedThumbnailTimingStage::decode, decodeStart);
            return std::nullopt;
        }
        decodedStorage = std::move(*decoded);
        mips = {decodedStorage->GetImages(), decodedStorage->GetImageCount()};
    }
    report(CachedThumbnailTimingStage::decode, decodeStart);
    if (mips.empty()) return std::nullopt;
    const auto* first = &mips[0];
    DirectX::ScratchImage thumbnail;
    D3D11Texture::UvBounds bounds;
    const auto resizeStart = std::chrono::steady_clock::now();
    const bool resized = makeBc3Thumbnail(*first, thumbnail, bounds, maxThumbnailSize) ||
        makeGenericThumbnail(mips, thumbnail, bounds, maxThumbnailSize);
    report(CachedThumbnailTimingStage::resize, resizeStart);
    if (!resized) {
        if (first->width <= maxThumbnailSize && first->height <= maxThumbnailSize &&
            ddsBytes.size() <= 2 * 1024 * 1024)
            return std::vector<std::uint8_t>(ddsBytes.begin(), ddsBytes.end());
        return std::nullopt;
    }
    DirectX::Blob blob;
    const auto encodeStart = std::chrono::steady_clock::now();
    const HRESULT saveResult = DirectX::SaveToDDSMemory(thumbnail.GetImages(),
        thumbnail.GetImageCount(), thumbnail.GetMetadata(),
        DirectX::DDS_FLAGS_NONE, blob);
    report(CachedThumbnailTimingStage::encode, encodeStart);
    if (FAILED(saveResult)) return std::nullopt;
    const auto* begin = static_cast<const std::uint8_t*>(blob.GetBufferPointer());
    std::vector<std::uint8_t> result(begin, begin + blob.GetBufferSize());
    if (result.size() < 40) return std::nullopt;
    std::copy(kFramedThumbnailTag.begin(), kFramedThumbnailTag.end(), result.begin() + 32);
    return result;
}

D3D11Texture::UvBounds visibleAlphaBounds(
    std::span<const std::uint8_t> rgba, std::size_t width,
    std::size_t height, std::size_t rowPitch) noexcept {
    if (width == 0 || height == 0 || width > std::numeric_limits<std::size_t>::max() / 4 ||
        rowPitch < width * 4 || rgba.size() / rowPitch < height) return {};

    std::size_t left{}, top{}, right{}, bottom{};
    scanRawVisibleAlphaBounds(rgba.data(), width, height, rowPitch, left, top, right, bottom);
    return finishVisibleBounds(left, top, right, bottom, width, height);
}

D3D11Texture::UvBounds visibleBc3AlphaBounds(
    std::span<const std::uint8_t> blocks, std::size_t width,
    std::size_t height, std::size_t rowPitch) noexcept {
    if (width == 0 || height == 0) return {};
    const auto blocksWide = 1 + (width - 1) / 4;
    const auto blocksHigh = 1 + (height - 1) / 4;
    if (blocksWide > std::numeric_limits<std::size_t>::max() / 16 ||
        rowPitch < blocksWide * 16 || blocks.size() / rowPitch < blocksHigh) return {};

    std::size_t left = width;
    std::size_t top = height;
    std::size_t right = 0;
    std::size_t bottom = 0;

    // 1. Scan top-down to find the first block row containing any visible pixel.
    std::size_t topBlockY = blocksHigh;
    for (std::size_t blockY = 0; blockY < blocksHigh; ++blockY) {
        const auto* blockRow = blocks.data() + blockY * rowPitch;
        bool rowHit = false;
        for (std::size_t blockX = 0; blockX < blocksWide; ++blockX) {
            if (scanBc3BlockAlphaBounds(blockRow + blockX * 16, blockX, blockY,
                    width, height, left, top, right, bottom)) {
                rowHit = true;
            }
        }
        if (rowHit) {
            topBlockY = blockY;
            break;
        }
    }
    if (topBlockY == blocksHigh) return {};

    // 2. Scan bottom-up to find the last block row containing any visible pixel.
    std::size_t bottomBlockY = topBlockY;
    for (std::size_t blockY = blocksHigh; blockY-- > topBlockY + 1;) {
        const auto* blockRow = blocks.data() + blockY * rowPitch;
        bool rowHit = false;
        for (std::size_t blockX = 0; blockX < blocksWide; ++blockX) {
            if (scanBc3BlockAlphaBounds(blockRow + blockX * 16, blockX, blockY,
                    width, height, left, top, right, bottom)) {
                rowHit = true;
            }
        }
        if (rowHit) {
            bottomBlockY = blockY;
            break;
        }
    }

    // 3. For middle block rows, scan only blocks that could extend left or right.
    for (std::size_t blockY = topBlockY + 1; blockY < bottomBlockY; ++blockY) {
        if (left == 0 && right == width) break;
        const auto* blockRow = blocks.data() + blockY * rowPitch;
        if (left > 0) {
            const std::size_t maxLeftBlock = std::min(blocksWide - 1, (left - 1) / 4);
            for (std::size_t blockX = 0; blockX <= maxLeftBlock; ++blockX) {
                if (scanBc3BlockAlphaBounds(blockRow + blockX * 16, blockX, blockY,
                        width, height, left, top, right, bottom)) {
                    break;
                }
            }
        }
        if (right < width) {
            const std::size_t minRightBlock = right > 0 ? (right - 1) / 4 : 0;
            for (std::size_t blockX = blocksWide; blockX-- > minRightBlock;) {
                if (scanBc3BlockAlphaBounds(blockRow + blockX * 16, blockX, blockY,
                        width, height, left, top, right, bottom)) {
                    break;
                }
            }
        }
    }
    return finishVisibleBounds(left, top, right, bottom, width, height);
}

D3D11TextureResult uploadDdsTexture(
    ID3D11Device* device,
    std::span<const std::uint8_t> ddsBytes,
    std::size_t maxThumbnailSize) {
    if (device == nullptr) {
        return std::unexpected(D3D11TextureError::missingDevice);
    }

    auto view = tryViewDds(ddsBytes);
    std::optional<DirectX::ScratchImage> decodedStorage;
    DirectX::TexMetadata metadata{};
    std::span<const DirectX::Image> mips;
    if (view) {
        metadata = view->metadata;
        mips = view->mips;
    } else {
        auto decoded = decodeDds(ddsBytes);
        if (!decoded) {
            return std::unexpected(D3D11TextureError::invalidData);
        }
        metadata = decoded->GetMetadata();
        decodedStorage = std::move(*decoded);
        mips = {decodedStorage->GetImages(), decodedStorage->GetImageCount()};
    }
    if (mips.empty()) {
        return std::unexpected(D3D11TextureError::invalidData);
    }

    D3D11Texture texture;
    ID3D11ShaderResourceView* shaderResourceView = nullptr;
    const auto* firstImage = &mips[0];
    DirectX::ScratchImage thumbnail;
    D3D11Texture::UvBounds reducedBounds;
    const bool reduced =
        makeBc3Thumbnail(*firstImage, thumbnail, reducedBounds, maxThumbnailSize) ||
        makeGenericThumbnail(mips, thumbnail, reducedBounds, maxThumbnailSize);
    if (!reduced && (metadata.width > maxThumbnailSize || metadata.height > maxThumbnailSize))
        return std::unexpected(D3D11TextureError::invalidData);
    const HRESULT result = DirectX::CreateShaderResourceView(
        device,
        reduced ? thumbnail.GetImages() : mips.data(),
        reduced ? thumbnail.GetImageCount() : mips.size(),
        reduced ? thumbnail.GetMetadata() : metadata,
        &shaderResourceView);
    if (FAILED(result)) {
        return std::unexpected(D3D11TextureError::uploadFailed);
    }
    texture.shaderResourceView = std::shared_ptr<ID3D11ShaderResourceView>(
        shaderResourceView, [](ID3D11ShaderResourceView* view) {
            view->Release();
        });

    texture.width = reduced ? thumbnail.GetMetadata().width : metadata.width;
    texture.height = reduced ? thumbnail.GetMetadata().height : metadata.height;
    const auto* uploadedImages = reduced ? thumbnail.GetImages() : mips.data();
    const auto uploadedCount = reduced ? thumbnail.GetImageCount() : mips.size();
    for (std::size_t index = 0; index < uploadedCount; ++index) {
        const auto bytes = uploadedImages[index].slicePitch;
        if (bytes > std::numeric_limits<std::size_t>::max() - texture.byteSize) {
            texture.byteSize = std::numeric_limits<std::size_t>::max();
            break;
        }
        texture.byteSize += bytes;
    }
    if (reduced) texture.visibleBounds = reducedBounds;
    constexpr std::size_t maxAlphaAnalysisPixels = 4096 * 4096;
    const bool preframed = ddsBytes.size() >= 40 &&
        std::equal(kFramedThumbnailTag.begin(), kFramedThumbnailTag.end(), ddsBytes.begin() + 32) &&
        metadata.width <= maxThumbnailSize && metadata.height <= maxThumbnailSize &&
        (metadata.format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            metadata.format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    if (!reduced && !preframed && firstImage && firstImage->height > 0 &&
        firstImage->width <= maxAlphaAnalysisPixels / firstImage->height) {
        if (firstImage->format == DXGI_FORMAT_BC3_UNORM ||
            firstImage->format == DXGI_FORMAT_BC3_UNORM_SRGB) {
            texture.visibleBounds = visibleBc3AlphaBounds(
                {firstImage->pixels, firstImage->slicePitch},
                firstImage->width, firstImage->height, firstImage->rowPitch);
        } else {
            DirectX::ScratchImage converted;
            const DirectX::Image* rgbaImage = firstImage;
            if (firstImage->format != DXGI_FORMAT_R8G8B8A8_UNORM) {
                const HRESULT conversion = DirectX::IsCompressed(firstImage->format)
                    ? DirectX::Decompress(*firstImage, DXGI_FORMAT_R8G8B8A8_UNORM, converted)
                    : DirectX::Convert(*firstImage, DXGI_FORMAT_R8G8B8A8_UNORM,
                        DirectX::TEX_FILTER_DEFAULT, 0.0F, converted);
                if (SUCCEEDED(conversion)) rgbaImage = converted.GetImage(0, 0, 0);
                else rgbaImage = nullptr;
            }
            if (rgbaImage && rgbaImage->pixels) {
                texture.visibleBounds = visibleAlphaBounds(
                    {rgbaImage->pixels, rgbaImage->slicePitch},
                    rgbaImage->width, rgbaImage->height, rgbaImage->rowPitch);
            }
        }
    }
    return texture;
}

}  // namespace stui::textures
