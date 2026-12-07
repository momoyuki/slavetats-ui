#include "textures/DdsDecoder.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

bool decodesValidDdsMetadata() {
    DirectX::ScratchImage source;
    if (FAILED(source.Initialize2D(
            DXGI_FORMAT_R8G8B8A8_UNORM, 2, 3, 1, 1))) {
        std::cerr << "FAIL could not create DDS fixture\n";
        return false;
    }

    DirectX::Blob dds;
    if (FAILED(DirectX::SaveToDDSMemory(
            source.GetImages(), source.GetImageCount(), source.GetMetadata(),
            DirectX::DDS_FLAGS_NONE, dds))) {
        std::cerr << "FAIL could not encode DDS fixture\n";
        return false;
    }

    const auto bytes = std::span(
        static_cast<const std::uint8_t*>(dds.GetBufferPointer()), dds.GetBufferSize());
    const auto decoded = stui::textures::decodeDds(bytes);
    if (!decoded || decoded->GetMetadata().width != 2 || decoded->GetMetadata().height != 3) {
        std::cerr << "FAIL valid DDS should preserve 2x3 metadata\n";
        return false;
    }
    return true;
}

bool zeroCopyViewMatchesDecodedMipsAndFallsBackForLegacyFormats() {
    // 1. Standard BC3 (DXT5) + DX10 BC7 with mip chain + RGBA8 + BGRA8 must all support zero-copy view.
    for (const auto format : {
             DXGI_FORMAT_BC3_UNORM,
             DXGI_FORMAT_BC7_UNORM,
             DXGI_FORMAT_R8G8B8A8_UNORM,
             DXGI_FORMAT_B8G8R8A8_UNORM}) {
        DirectX::ScratchImage source;
        const std::size_t mipLevels = (format == DXGI_FORMAT_BC7_UNORM) ? 4 : 2;
        if (FAILED(source.Initialize2D(format, 32, 32, 1, mipLevels))) {
            std::cerr << "FAIL could not initialize zero-copy test fixture\n";
            return false;
        }
        for (std::size_t m = 0; m < mipLevels; ++m) {
            auto* img = source.GetImage(m, 0, 0);
            for (std::size_t i = 0; i < img->slicePitch; ++i) {
                img->pixels[i] = static_cast<std::uint8_t>((i + m * 37) & 0xFF);
            }
        }
        DirectX::Blob blob;
        if (FAILED(DirectX::SaveToDDSMemory(source.GetImages(), source.GetImageCount(),
                source.GetMetadata(), DirectX::DDS_FLAGS_NONE, blob))) {
            std::cerr << "FAIL could not save zero-copy test DDS\n";
            return false;
        }
        const auto bytes = std::span(
            static_cast<const std::uint8_t*>(blob.GetBufferPointer()), blob.GetBufferSize());
        const auto view = stui::textures::tryViewDds(bytes);
        if (!view || view->mips.size() != mipLevels) {
            std::cerr << "FAIL expected zero-copy view for standard DDS format\n";
            return false;
        }
        for (std::size_t m = 0; m < mipLevels; ++m) {
            const auto* srcImg = source.GetImage(m, 0, 0);
            const auto* viewImg = view->image(m);
            if (!viewImg || viewImg->width != srcImg->width || viewImg->height != srcImg->height ||
                viewImg->rowPitch != srcImg->rowPitch || viewImg->slicePitch != srcImg->slicePitch ||
                std::memcmp(viewImg->pixels, srcImg->pixels, srcImg->slicePitch) != 0) {
                std::cerr << "FAIL zero-copy view bytes mismatch source mip\n";
                return false;
            }
        }
        // Truncated payload must be rejected by tryViewDds.
        if (stui::textures::tryViewDds(bytes.subspan(0, bytes.size() - 1)).has_value()) {
            std::cerr << "FAIL truncated DDS must be rejected by tryViewDds\n";
            return false;
        }
    }

    // 2. Non-zero-copy format (R16G16B16A16_FLOAT) must return nullopt from tryViewDds
    //    while decodeDds still succeeds as the fallback path.
    {
        DirectX::ScratchImage hdr;
        DirectX::Blob blob;
        if (FAILED(hdr.Initialize2D(DXGI_FORMAT_R16G16B16A16_FLOAT, 16, 16, 1, 1)) ||
            FAILED(DirectX::SaveToDDSMemory(hdr.GetImages(), hdr.GetImageCount(),
                hdr.GetMetadata(), DirectX::DDS_FLAGS_NONE, blob))) {
            return false;
        }
        const auto bytes = std::span(
            static_cast<const std::uint8_t*>(blob.GetBufferPointer()), blob.GetBufferSize());
        if (stui::textures::tryViewDds(bytes).has_value() ||
            !stui::textures::decodeDds(bytes).has_value()) {
            std::cerr << "FAIL non-zero-copy format must fall back to decodeDds\n";
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    {
        // 4K RGBA payload is 64MiB plus its header; header bytes must not reject it.
        DirectX::ScratchImage rgba;
        DirectX::Blob blob;
        if (FAILED(rgba.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 4096, 4096, 1, 1)) ||
            FAILED(DirectX::SaveToDDSMemory(rgba.GetImages(), rgba.GetImageCount(),
                rgba.GetMetadata(), DirectX::DDS_FLAGS_NONE, blob)) ||
            !stui::textures::decodeDds({static_cast<const std::uint8_t*>(blob.GetBufferPointer()),
                blob.GetBufferSize()})) {
            std::cerr << "FAIL bounded 4K RGBA must include room for DDS header\n";
            return 1;
        }
    }

    for (const auto width : {8u, 4097u}) {
        DirectX::ScratchImage source;
        if (FAILED(source.Initialize2D(DXGI_FORMAT_BC1_UNORM, width,
                width == 8 ? 8 : 4097, width == 8 ? 2 : 1, 1))) return 1;
        DirectX::Blob blob;
        if (FAILED(DirectX::SaveToDDSMemory(source.GetImages(), source.GetImageCount(),
                source.GetMetadata(), DirectX::DDS_FLAGS_NONE, blob))) return 1;
        if (stui::textures::decodeDds({static_cast<const std::uint8_t*>(
                blob.GetBufferPointer()), blob.GetBufferSize()})) {
            std::cerr << "FAIL array/excessive DDS must be rejected before decode\n";
            return 1;
        }
    }

    for (const bool cube : {false, true}) {
        DirectX::ScratchImage unsupported;
        const auto initialized = cube
            ? unsupported.InitializeCube(DXGI_FORMAT_BC1_UNORM, 4, 4, 1, 1)
            : unsupported.Initialize3D(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 4, 1);
        DirectX::Blob blob;
        if (FAILED(initialized) || FAILED(DirectX::SaveToDDSMemory(
                unsupported.GetImages(), unsupported.GetImageCount(), unsupported.GetMetadata(),
                DirectX::DDS_FLAGS_NONE, blob))) return 1;
        if (stui::textures::decodeDds({static_cast<const std::uint8_t*>(
                blob.GetBufferPointer()), blob.GetBufferSize()})) {
            std::cerr << "FAIL cube/volume DDS must not reach thumbnail decode\n";
            return 1;
        }
    }
    const std::vector<std::uint8_t> invalidDds{0x44, 0x44, 0x53, 0x20};
    const auto decoded = stui::textures::decodeDds(invalidDds);
    if (decoded || decoded.error() != stui::textures::DdsDecodeError::invalidData) {
        std::cerr << "FAIL broken DDS should return invalidData\n";
        return 1;
    }
    std::cout << "PASS broken DDS returns invalidData\n";
    if (!decodesValidDdsMetadata()) {
        return 1;
    }
    std::cout << "PASS valid DDS preserves metadata\n";
    if (!zeroCopyViewMatchesDecodedMipsAndFallsBackForLegacyFormats()) {
        return 1;
    }
    std::cout << "PASS zero-copy DDS view matches mips and falls back cleanly\n";
    return 0;
}
