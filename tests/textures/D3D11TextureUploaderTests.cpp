#include "textures/D3D11TextureUploader.h"

#include <DirectXTex.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <vector>

int main() {
    for (const auto format : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_BC1_UNORM}) {
        DirectX::ScratchImage image;
        if (FAILED(image.Initialize2D(format, 1024, 512, 1, 1))) return 1;
        std::memset(image.GetPixels(), 255, image.GetPixelsSize());
        DirectX::Blob blob;
        if (FAILED(DirectX::SaveToDDSMemory(image.GetImages(), image.GetImageCount(),
                image.GetMetadata(), DirectX::DDS_FLAGS_NONE, blob))) return 1;
        const auto cached = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(blob.GetBufferPointer()), blob.GetBufferSize()});
        DirectX::TexMetadata metadata{};
        if (!cached || FAILED(DirectX::GetMetadataFromDDSMemory(cached->data(),
                cached->size(), DirectX::DDS_FLAGS_NONE, metadata)) ||
            metadata.width > 192 || metadata.height > 192 || metadata.mipLevels != 1) {
            std::cerr << "FAIL RGBA/BC1 fallback must fit 192px\n";
            return 1;
        }
    }

    std::array<std::uint8_t, 16 * 16 * 4> sparse{};
    for (std::size_t y = 6; y < 10; ++y) {
        for (std::size_t x = 6; x < 10; ++x) sparse[(y * 16 + x) * 4 + 3] = 255;
    }
    const auto bounds = stui::textures::visibleAlphaBounds(sparse, 16, 16, 16 * 4);
    if (!(bounds.left > 0.0F && bounds.top > 0.0F &&
            bounds.right < 1.0F && bounds.bottom < 1.0F &&
            bounds.right - bounds.left >= 0.125F)) {
        std::cerr << "FAIL sparse alpha should produce a padded, bounded crop\n";
        return 1;
    }
    std::array<std::uint8_t, 64 * 64 * 4> singlePixel{};
    singlePixel[(32 * 64 + 32) * 4 + 3] = 255;
    const auto limited = stui::textures::visibleAlphaBounds(singlePixel, 64, 64, 64 * 4);
    if (limited.right - limited.left < 0.125F ||
        limited.bottom - limited.top < 0.125F) {
        std::cerr << "FAIL tiny mark should not be magnified beyond eightfold\n";
        return 1;
    }
    if (stui::textures::visibleAlphaBounds({}, 16, 16, 16 * 4).right != 1.0F ||
        stui::textures::visibleAlphaBounds(sparse, 16, 16, 3).left != 0.0F) {
        std::cerr << "FAIL empty or invalid image should use the full texture\n";
        return 1;
    }
    sparse.fill(255);
    const auto opaque = stui::textures::visibleAlphaBounds(sparse, 16, 16, 16 * 4);
    if (opaque.left != 0.0F || opaque.top != 0.0F ||
        opaque.right != 1.0F || opaque.bottom != 1.0F) {
        std::cerr << "FAIL opaque image should keep full texture bounds\n";
        return 1;
    }

    // A narrow motif must keep source detail before the full canvas is reduced.
    for (const auto format : {DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC1_UNORM}) {
        DirectX::ScratchImage detail;
        if (FAILED(detail.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, 1)))
            return 1;
        auto* image = detail.GetImage(0, 0, 0);
        std::memset(image->pixels, 0, image->slicePitch);
        for (std::size_t y = 224; y < 288; ++y) {
            for (std::size_t x = 224; x < 288; ++x) {
                auto* pixel = image->pixels + y * image->rowPitch + x * 4;
                pixel[0] = ((x - 224) / 2) % 2 == 0 ? 255 : 0;
                pixel[2] = 255 - pixel[0];
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(*image, format, DirectX::TEX_COMPRESS_BC7_QUICK,
                0.5F, packed)) || FAILED(DirectX::SaveToDDSMemory(packed.GetImages(),
                packed.GetImageCount(), packed.GetMetadata(), DirectX::DDS_FLAGS_NONE,
                encoded))) return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()});
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output))) return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        std::size_t transitions = 0;
        bool previousRed = false;
        for (std::size_t x = 0; x < preview->width; ++x) {
            const auto* pixel = preview->pixels + (preview->height / 2) *
                preview->rowPitch + x * 4;
            if (pixel[3] <= 8) continue;
            const bool red = pixel[0] > pixel[2];
            if (red != previousRed) ++transitions;
            previousRed = red;
        }
        if (transitions < 30) {
            std::cerr << "FAIL crop-before-resize must preserve 32 motif stripes: "
                << transitions << " format " << format << "\n";
            return 1;
        }
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    D3D_FEATURE_LEVEL featureLevel{};
    const HRESULT deviceResult = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, device.GetAddressOf(), &featureLevel, nullptr);
    if (FAILED(deviceResult)) {
        std::cerr << "FAIL could not create WARP D3D11 device\n";
        return 1;
    }

    // Upload and disk preparation must enforce the same bound for fallback formats.
    for (const auto format : {DXGI_FORMAT_R8G8B8A8_UNORM,
            DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_BC1_UNORM}) {
        DirectX::ScratchImage fallback;
        if (FAILED(fallback.Initialize2D(format, 1024, 512, 1, 1))) return 1;
        std::memset(fallback.GetPixels(), 255, fallback.GetPixelsSize());
        DirectX::Blob encoded;
        if (FAILED(DirectX::SaveToDDSMemory(fallback.GetImages(), fallback.GetImageCount(),
                fallback.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded))) return 1;
        const auto uploaded = stui::textures::uploadDdsTexture(device.Get(), {
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()), encoded.GetBufferSize()});
        if (!uploaded || uploaded->width != 192 || uploaded->height != 96 ||
            uploaded->byteSize > 192 * 192 * 4) {
            std::cerr << "FAIL fallback GPU texture must fit thumbnail bound\n";
            return 1;
        }
    }

    DirectX::ScratchImage source;
    if (FAILED(source.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 3, 1, 1))) {
        std::cerr << "FAIL could not create DDS fixture\n";
        return 1;
    }
    DirectX::Blob dds;
    if (FAILED(DirectX::SaveToDDSMemory(
            source.GetImages(), source.GetImageCount(), source.GetMetadata(),
            DirectX::DDS_FLAGS_NONE, dds))) {
        std::cerr << "FAIL could not encode DDS fixture\n";
        return 1;
    }

    const auto bytes = std::span(
        static_cast<const std::uint8_t*>(dds.GetBufferPointer()), dds.GetBufferSize());

    const auto missingDevice = stui::textures::uploadDdsTexture(nullptr, bytes);
    if (missingDevice ||
        missingDevice.error() != stui::textures::D3D11TextureError::missingDevice) {
        std::cerr << "FAIL null device should return missingDevice\n";
        return 1;
    }

    const std::vector<std::uint8_t> malformedDds{1, 2, 3};
    const auto invalidData = stui::textures::uploadDdsTexture(device.Get(), malformedDds);
    if (invalidData ||
        invalidData.error() != stui::textures::D3D11TextureError::invalidData) {
        std::cerr << "FAIL malformed DDS should return invalidData\n";
        return 1;
    }

    std::cout << "PASS uploader rejects missing device and malformed DDS\n";

    const auto texture = stui::textures::uploadDdsTexture(device.Get(), bytes);
    if (!texture || !texture->shaderResourceView ||
        texture->width != 2 || texture->height != 3) {
        std::cerr << "FAIL valid DDS should create a 2x3 shader resource view\n";
        return 1;
    }

    std::cout << "PASS valid DDS creates D3D11 shader resource view\n";

    DirectX::ScratchImage sparseSource;
    if (FAILED(sparseSource.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 32, 32, 1, 1))) {
        std::cerr << "FAIL could not create sparse DDS fixture\n";
        return 1;
    }
    auto* sparseImage = sparseSource.GetImage(0, 0, 0);
    for (std::size_t y = 0; y < 32; ++y) {
        for (std::size_t x = 0; x < 32; ++x) {
            auto* pixel = sparseImage->pixels + y * sparseImage->rowPitch + x * 4;
            pixel[0] = 255;
            pixel[1] = 128;
            pixel[2] = 64;
            pixel[3] = x >= 12 && x < 20 && y >= 12 && y < 20 ? 255 : 0;
        }
    }
    DirectX::ScratchImage compressed;
    if (FAILED(DirectX::Compress(*sparseImage, DXGI_FORMAT_BC3_UNORM,
            DirectX::TEX_COMPRESS_DEFAULT, 0.5F, compressed))) {
        std::cerr << "FAIL could not compress sparse DDS fixture\n";
        return 1;
    }
    const auto* compressedImage = compressed.GetImage(0, 0, 0);
    DirectX::ScratchImage decompressed;
    if (FAILED(DirectX::Decompress(*compressedImage, DXGI_FORMAT_R8G8B8A8_UNORM,
            decompressed))) {
        std::cerr << "FAIL could not decompress sparse DDS fixture\n";
        return 1;
    }
    const auto* decompressedImage = decompressed.GetImage(0, 0, 0);
    const auto directBounds = stui::textures::visibleBc3AlphaBounds(
        {compressedImage->pixels, compressedImage->slicePitch},
        compressedImage->width, compressedImage->height, compressedImage->rowPitch);
    const auto decodedBounds = stui::textures::visibleAlphaBounds(
        {decompressedImage->pixels, decompressedImage->slicePitch},
        decompressedImage->width, decompressedImage->height, decompressedImage->rowPitch);
    if (directBounds.left != decodedBounds.left || directBounds.top != decodedBounds.top ||
        directBounds.right != decodedBounds.right ||
        directBounds.bottom != decodedBounds.bottom) {
        std::cerr << "FAIL BC3 alpha scan should match decompressed RGBA bounds\n";
        return 1;
    }
    std::array<std::uint8_t, 4 * 4 * 16> bc3Blocks{};
    const std::size_t markedBlock = (2 * 4 + 2) * 16;
    bc3Blocks[markedBlock + 2] = 7;  // Alpha index 7 is opaque when endpoints match.
    const auto explicitAlpha = stui::textures::visibleBc3AlphaBounds(
        bc3Blocks, 16, 16, 4 * 16);
    if (explicitAlpha.left <= 0.0F || explicitAlpha.top <= 0.0F ||
        explicitAlpha.right >= 1.0F || explicitAlpha.bottom >= 1.0F ||
        stui::textures::visibleBc3AlphaBounds({}, 16, 16, 4 * 16).left != 0.0F) {
        std::cerr << "FAIL BC3 endpoint ordering or invalid data fallback\n";
        return 1;
    }
    DirectX::Blob compressedDds;
    if (FAILED(DirectX::SaveToDDSMemory(
            compressed.GetImages(), compressed.GetImageCount(), compressed.GetMetadata(),
            DirectX::DDS_FLAGS_NONE, compressedDds))) {
        std::cerr << "FAIL could not encode compressed DDS fixture\n";
        return 1;
    }
    const auto compressedBytes = std::span(
        static_cast<const std::uint8_t*>(compressedDds.GetBufferPointer()),
        compressedDds.GetBufferSize());
    const auto croppedTexture = stui::textures::uploadDdsTexture(device.Get(), compressedBytes);
    if (!croppedTexture || croppedTexture->visibleBounds.left <= 0.0F ||
        croppedTexture->visibleBounds.top <= 0.0F ||
        croppedTexture->visibleBounds.right >= 1.0F ||
        croppedTexture->visibleBounds.bottom >= 1.0F) {
        std::cerr << "FAIL compressed DDS should retain its alpha crop\n";
        return 1;
    }

    DirectX::ScratchImage largeBc3;
    if (FAILED(largeBc3.Initialize2D(DXGI_FORMAT_BC3_UNORM, 1024, 1024, 1, 1))) {
        std::cerr << "FAIL could not create large BC3 fixture\n";
        return 1;
    }
    auto* largeImage = largeBc3.GetImage(0, 0, 0);
    std::memset(largeImage->pixels, 0, largeImage->slicePitch);
    auto* mark = largeImage->pixels + 128 * largeImage->rowPitch + 128 * 16;
    mark[0] = mark[1] = 255;
    mark[9] = 0xF8;  // Opaque red RGB565 endpoint.
    DirectX::Blob largeDds;
    if (FAILED(DirectX::SaveToDDSMemory(
            largeBc3.GetImages(), largeBc3.GetImageCount(), largeBc3.GetMetadata(),
            DirectX::DDS_FLAGS_NONE, largeDds))) {
        std::cerr << "FAIL could not encode large BC3 fixture\n";
        return 1;
    }
    const auto smallPreview = stui::textures::uploadDdsTexture(device.Get(),
        {static_cast<const std::uint8_t*>(largeDds.GetBufferPointer()),
            largeDds.GetBufferSize()});
    if (!smallPreview || smallPreview->width != 128 || smallPreview->height != 128 ||
        !smallPreview->shaderResourceView || smallPreview->visibleBounds.left != 0.0F ||
        smallPreview->visibleBounds.right != 1.0F) {
        std::cerr << "FAIL large BC3 should upload its padded source crop\n";
        return 1;
    }
    const auto cachedCrop = stui::textures::makeCachedThumbnailDds({
        static_cast<const std::uint8_t*>(largeDds.GetBufferPointer()), largeDds.GetBufferSize()});
    const auto reloadedCrop = cachedCrop ? stui::textures::uploadDdsTexture(device.Get(),
        *cachedCrop) : stui::textures::D3D11TextureResult(
            std::unexpected(stui::textures::D3D11TextureError::invalidData));
    if (!reloadedCrop || reloadedCrop->width != smallPreview->width ||
        reloadedCrop->height != smallPreview->height ||
        reloadedCrop->visibleBounds.left != 0.0F ||
        reloadedCrop->visibleBounds.right != 1.0F) {
        std::cerr << "FAIL disk roundtrip must not crop the thumbnail a second time\n";
        return 1;
    }
    Microsoft::WRL::ComPtr<ID3D11Resource> previewResource;
    smallPreview->shaderResourceView->GetResource(previewResource.GetAddressOf());
    Microsoft::WRL::ComPtr<ID3D11Texture2D> previewTexture;
    if (FAILED(previewResource.As(&previewTexture))) {
        std::cerr << "FAIL preview resource should be a 2D texture\n";
        return 1;
    }
    D3D11_TEXTURE2D_DESC previewDesc{};
    previewTexture->GetDesc(&previewDesc);
    if (previewDesc.Width != 128 || previewDesc.Height != 128 ||
        previewDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) {
        std::cerr << "FAIL GPU should retain only the small RGBA preview\n";
        return 1;
    }
    auto stagingDesc = previewDesc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(context.GetAddressOf());
    if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf()))) {
        std::cerr << "FAIL could not inspect reduced GPU texture\n";
        return 1;
    }
    context->CopyResource(staging.Get(), previewTexture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        std::cerr << "FAIL could not read reduced GPU texture\n";
        return 1;
    }
    const auto* markedPixel = static_cast<const std::uint8_t*>(mapped.pData) +
        64 * mapped.RowPitch + 64 * 4;
    const auto* emptyPixel = static_cast<const std::uint8_t*>(mapped.pData);
    const bool correctPixels = markedPixel[0] > 240 && markedPixel[1] < 8 &&
        markedPixel[2] < 8 && markedPixel[3] == 255 && emptyPixel[3] == 0;
    context->Unmap(staging.Get(), 0);
    if (!correctPixels) {
        std::cerr << "FAIL reduced BC3 pixels should retain color and alpha\n";
        return 1;
    }

    DirectX::ScratchImage bc7Source;
    if (FAILED(bc7Source.Initialize2D(DXGI_FORMAT_BC7_UNORM, 512, 512, 1, 4))) {
        std::cerr << "FAIL could not create mipmapped BC7 fixture\n";
        return 1;
    }
    for (std::size_t mip = 0; mip < 4; ++mip) {
        auto* image = bc7Source.GetImage(mip, 0, 0);
        std::memset(image->pixels, 0, image->slicePitch);
    }
    DirectX::Blob bc7Dds;
    if (FAILED(DirectX::SaveToDDSMemory(bc7Source.GetImages(),
            bc7Source.GetImageCount(), bc7Source.GetMetadata(),
            DirectX::DDS_FLAGS_NONE, bc7Dds))) {
        std::cerr << "FAIL could not encode mipmapped BC7 fixture\n";
        return 1;
    }
    const auto bc7Bytes = std::span(
        static_cast<const std::uint8_t*>(bc7Dds.GetBufferPointer()),
        bc7Dds.GetBufferSize());
    const auto cachedBc7 = stui::textures::makeCachedThumbnailDds(bc7Bytes);
    DirectX::TexMetadata cachedMetadata{};
    DirectX::ScratchImage cachedImage;
    if (!cachedBc7 || FAILED(DirectX::LoadFromDDSMemory(cachedBc7->data(),
            cachedBc7->size(), DirectX::DDS_FLAGS_NONE, &cachedMetadata,
            cachedImage)) || cachedMetadata.width != 192 ||
        cachedMetadata.height != 192 || cachedMetadata.mipLevels != 1 ||
        cachedMetadata.format != DXGI_FORMAT_R8G8B8A8_UNORM) {
        std::cerr << "FAIL BC7 cache should use a 192px decompressed mip\n";
        return 1;
    }

    std::vector<stui::textures::CachedThumbnailTimingStage> stages;
    const auto timed = stui::textures::makeCachedThumbnailDds(bc7Bytes, 192,
        [&](stui::textures::CachedThumbnailTimingStage stage, double elapsedMs) {
            if (elapsedMs < 0.0) {
                std::cerr << "FAIL cached thumbnail stage ms must be nonnegative\n";
                std::exit(1);
            }
            stages.push_back(stage);
        });
    if (!timed || stages != std::vector<stui::textures::CachedThumbnailTimingStage>{
            stui::textures::CachedThumbnailTimingStage::decode,
            stui::textures::CachedThumbnailTimingStage::resize,
            stui::textures::CachedThumbnailTimingStage::encode}) {
        std::cerr << "FAIL makeCachedThumbnailDds should report decode/resize/encode\n";
        return 1;
    }

    // Mipmapped BC7/BC1 with a narrow 64x64 motif must still select mip 0 and preserve all stripes.
    for (const auto format : {DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC1_UNORM}) {
        DirectX::ScratchImage detail;
        if (FAILED(detail.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, 1))) return 1;
        auto* image = detail.GetImage(0, 0, 0);
        std::memset(image->pixels, 0, image->slicePitch);
        for (std::size_t y = 224; y < 288; ++y) {
            for (std::size_t x = 224; x < 288; ++x) {
                auto* pixel = image->pixels + y * image->rowPitch + x * 4;
                pixel[0] = ((x - 224) / 2) % 2 == 0 ? 255 : 0;
                pixel[2] = 255 - pixel[0];
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage mipChain;
        if (FAILED(DirectX::GenerateMipMaps(*image,
                DirectX::TEX_FILTER_BOX | DirectX::TEX_FILTER_FORCE_NON_WIC, 0, mipChain)))
            return 1;
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(mipChain.GetImages(), mipChain.GetImageCount(),
                mipChain.GetMetadata(), format, DirectX::TEX_COMPRESS_BC7_QUICK, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 192);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        std::size_t transitions = 0;
        bool previousRed = false;
        for (std::size_t x = 0; x < preview->width; ++x) {
            const auto* pixel =
                preview->pixels + (preview->height / 2) * preview->rowPitch + x * 4;
            if (pixel[3] <= 8) continue;
            const bool red = pixel[0] > pixel[2];
            if (red != previousRed) ++transitions;
            previousRed = red;
        }
        if (transitions < 30) {
            std::cerr << "FAIL mipmapped narrow motif must preserve stripes: " << transitions
                      << " format " << format << "\n";
            return 1;
        }
    }

    // Mipmapped 1024x1024 BC2 with a large motif exercises mip-guided selection (>2x supersampling).
    {
        DirectX::ScratchImage raw;
        if (FAILED(raw.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 1024, 1024, 1, 1))) return 1;
        auto* img = raw.GetImage(0, 0, 0);
        std::memset(img->pixels, 0, img->slicePitch);
        for (std::size_t y = 256; y < 768; ++y) {
            for (std::size_t x = 256; x < 768; ++x) {
                auto* pixel = img->pixels + y * img->rowPitch + x * 4;
                pixel[0] = 40;
                pixel[1] = 220;
                pixel[2] = 60;
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage mipChain;
        if (FAILED(DirectX::GenerateMipMaps(*img,
                DirectX::TEX_FILTER_BOX | DirectX::TEX_FILTER_FORCE_NON_WIC, 0, mipChain)))
            return 1;
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(mipChain.GetImages(), mipChain.GetImageCount(),
                mipChain.GetMetadata(), DXGI_FORMAT_BC2_UNORM,
                DirectX::TEX_COMPRESS_DEFAULT, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 192);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        const auto* center = preview->pixels + (preview->height / 2) * preview->rowPitch +
            (preview->width / 2) * 4;
        if (preview->width != 192 || preview->height != 192 ||
            center[1] < 200 || center[0] > 60 || center[3] < 240) {
            std::cerr << "FAIL mipmapped large BC7 motif should preserve color and framing\n";
            return 1;
        }
    }

    // Corrupt/zeroed lower mips must fall back to mip 0 instead of returning a blank thumbnail.
    {
        DirectX::ScratchImage raw;
        if (FAILED(raw.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, 1))) return 1;
        auto* img = raw.GetImage(0, 0, 0);
        std::memset(img->pixels, 0, img->slicePitch);
        for (std::size_t y = 200; y < 312; ++y) {
            for (std::size_t x = 200; x < 312; ++x) {
                auto* pixel = img->pixels + y * img->rowPitch + x * 4;
                pixel[0] = 240;
                pixel[1] = 30;
                pixel[2] = 30;
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage mipChain;
        if (FAILED(DirectX::GenerateMipMaps(*img,
                DirectX::TEX_FILTER_BOX | DirectX::TEX_FILTER_FORCE_NON_WIC, 0, mipChain)))
            return 1;
        for (std::size_t m = 1; m < mipChain.GetMetadata().mipLevels; ++m) {
            auto* lower = mipChain.GetImage(m, 0, 0);
            std::memset(lower->pixels, 0, lower->slicePitch);
        }
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(mipChain.GetImages(), mipChain.GetImageCount(),
                mipChain.GetMetadata(), DXGI_FORMAT_BC7_UNORM,
                DirectX::TEX_COMPRESS_BC7_QUICK, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 192);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        const auto* center = preview->pixels + (preview->height / 2) * preview->rowPitch +
            (preview->width / 2) * 4;
        if (center[0] < 200 || center[3] < 240) {
            std::cerr << "FAIL zeroed lower mips must fall back to mip 0 motif\n";
            return 1;
        }
    }

    // Non-multiple-of-4 compressed dimensions (502x302 BC7) must crop and downsample safely.
    {
        DirectX::ScratchImage raw;
        if (FAILED(raw.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 502, 302, 1, 1))) return 1;
        auto* img = raw.GetImage(0, 0, 0);
        std::memset(img->pixels, 0, img->slicePitch);
        for (std::size_t y = 260; y < 302; ++y) {
            for (std::size_t x = 460; x < 502; ++x) {
                auto* pixel = img->pixels + y * img->rowPitch + x * 4;
                pixel[0] = 30;
                pixel[1] = 60;
                pixel[2] = 240;
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(*img, DXGI_FORMAT_BC7_UNORM,
                DirectX::TEX_COMPRESS_BC7_QUICK, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 192);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        if (preview->width == 0 || preview->height == 0 ||
            preview->width > 192 || preview->height > 192) {
            std::cerr << "FAIL non-multiple-of-4 BC7 must produce valid thumbnail bounds\n";
            return 1;
        }
        bool foundBlue = false;
        for (std::size_t y = 0; y < preview->height && !foundBlue; ++y) {
            for (std::size_t x = 0; x < preview->width; ++x) {
                const auto* pixel = preview->pixels + y * preview->rowPitch + x * 4;
                if (pixel[2] > 200 && pixel[3] > 200) {
                    foundBlue = true;
                    break;
                }
            }
        }
        if (!foundBlue) {
            std::cerr << "FAIL non-multiple-of-4 BC7 edge motif must remain visible\n";
            return 1;
        }
    }

    // BC3 transparent blocks encoded with index-6 (explicit zero) must be skipped accurately.
    {
        std::array<std::uint8_t, 8 * 8 * 16> bc3Blocks{};
        for (std::size_t i = 0; i < 64; ++i) {
            auto* b = bc3Blocks.data() + i * 16;
            b[0] = 0;
            b[1] = 255;
            // All 16 texels use alpha index 6 (0b110 = explicit 0): 0x0000DB6DB6DB6DB6.
            constexpr std::uint64_t allSix = 0x0000DB6DB6DB6DB6ULL;
            std::memcpy(b + 2, &allSix, 6);
        }
        const auto emptyIdx6 = stui::textures::visibleBc3AlphaBounds(bc3Blocks, 32, 32, 8 * 16);
        if (emptyIdx6.left != 0.0F || emptyIdx6.top != 0.0F ||
            emptyIdx6.right != 1.0F || emptyIdx6.bottom != 1.0F) {
            std::cerr << "FAIL all-index-6 transparent BC3 must fall back to full bounds\n";
            return 1;
        }
        // Place one visible block at (3, 4) with alpha index 7 (explicit 255) on texel 0.
        auto* visible = bc3Blocks.data() + (4 * 8 + 3) * 16;
        constexpr std::uint64_t oneSevenRestSix = 0x0000DB6DB6DB6DB7ULL;
        std::memcpy(visible + 2, &oneSevenRestSix, 6);
        const auto singleIdx7 = stui::textures::visibleBc3AlphaBounds(bc3Blocks, 32, 32, 8 * 16);
        if (!(singleIdx7.left > 0.0F && singleIdx7.top > 0.0F &&
                singleIdx7.right < 1.0F && singleIdx7.bottom < 1.0F)) {
            std::cerr << "FAIL BC3 index-7 pixel among index-6 transparent blocks must be detected\n";
            return 1;
        }
    }

    // Sparse RGBA with extreme corner-adjacent marks validates exterior-only bounds scanning.
    {
        constexpr std::size_t w = 64, h = 64;
        std::vector<std::uint8_t> rgba(w * h * 4, 0);
        // Two pixels: one near top-right, one near bottom-left.
        rgba[(10 * w + 50) * 4 + 3] = 255;
        rgba[(52 * w + 12) * 4 + 3] = 255;
        const auto bounds = stui::textures::visibleAlphaBounds(rgba, w, h, w * 4);
        // Expected raw box [12, 10]..[51, 53], padX=(39+9)/10=4 -> [8, 55], padY=(43+9)/10=5 -> [5, 58].
        if (bounds.left != 8.0F / w || bounds.top != 5.0F / h ||
            bounds.right != 55.0F / w || bounds.bottom != 58.0F / h) {
            std::cerr << "FAIL exterior-only RGBA alpha bounds mismatch\n";
            return 1;
        }
    }

    // Corrupt/zeroed intermediate mip (chosenMip != coarseMip) must fall back to mip 0.
    {
        DirectX::ScratchImage raw;
        if (FAILED(raw.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 2048, 2048, 1, 1))) return 1;
        auto* img = raw.GetImage(0, 0, 0);
        std::memset(img->pixels, 0, img->slicePitch);
        for (std::size_t y = 200; y < 1848; ++y) {
            for (std::size_t x = 200; x < 1848; ++x) {
                auto* pixel = img->pixels + y * img->rowPitch + x * 4;
                pixel[0] = 20;
                pixel[1] = 200;
                pixel[2] = 220;
                pixel[3] = 255;
            }
        }
        DirectX::ScratchImage mipChain;
        if (FAILED(DirectX::GenerateMipMaps(*img,
                DirectX::TEX_FILTER_BOX | DirectX::TEX_FILTER_FORCE_NON_WIC, 0, mipChain)))
            return 1;
        // Keep mip 0 and coarse mip 2 (512px) valid, but zero intermediate mip 1 (1024px).
        if (auto* mip1 = mipChain.GetImage(1, 0, 0)) {
            std::memset(mip1->pixels, 0, mip1->slicePitch);
        }
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(mipChain.GetImages(), mipChain.GetImageCount(),
                mipChain.GetMetadata(), DXGI_FORMAT_BC2_UNORM,
                DirectX::TEX_COMPRESS_DEFAULT, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 384);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        const auto* center = preview->pixels + (preview->height / 2) * preview->rowPitch +
            (preview->width / 2) * 4;
        if (center[1] < 160 || center[2] < 180 || center[3] < 240) {
            std::cerr << "FAIL zeroed intermediate mip must fall back to mip 0 motif\n";
            return 1;
        }
    }

    // Streaming BC3 row-band accumulator must preserve gradients across top, middle, and bottom
    // output rows at near-1:1 and fractional downsample ratios.
    {
        DirectX::ScratchImage raw;
        if (FAILED(raw.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, 1))) return 1;
        auto* img = raw.GetImage(0, 0, 0);
        std::memset(img->pixels, 0, img->slicePitch);
        // Place three distinct colored bands inside a 210x210 motif (fractional ratio -> 192x192).
        for (std::size_t y = 101; y < 311; ++y) {
            for (std::size_t x = 101; x < 311; ++x) {
                auto* pixel = img->pixels + y * img->rowPitch + x * 4;
                if (y < 171) {
                    pixel[0] = 240; pixel[1] = 20; pixel[2] = 20; pixel[3] = 255;
                } else if (y < 241) {
                    pixel[0] = 20; pixel[1] = 240; pixel[2] = 20; pixel[3] = 255;
                } else {
                    pixel[0] = 20; pixel[1] = 20; pixel[2] = 240; pixel[3] = 255;
                }
            }
        }
        DirectX::ScratchImage packed;
        DirectX::Blob encoded;
        if (FAILED(DirectX::Compress(*img, DXGI_FORMAT_BC3_UNORM,
                DirectX::TEX_COMPRESS_DEFAULT, 0.5F, packed)) ||
            FAILED(DirectX::SaveToDDSMemory(packed.GetImages(), packed.GetImageCount(),
                packed.GetMetadata(), DirectX::DDS_FLAGS_NONE, encoded)))
            return 1;
        const auto result = stui::textures::makeCachedThumbnailDds({
            static_cast<const std::uint8_t*>(encoded.GetBufferPointer()),
            encoded.GetBufferSize()}, 192);
        DirectX::ScratchImage output;
        if (!result || FAILED(DirectX::LoadFromDDSMemory(result->data(), result->size(),
                DirectX::DDS_FLAGS_NONE, nullptr, output)))
            return 1;
        const auto* preview = output.GetImage(0, 0, 0);
        const auto* topBand = preview->pixels + (preview->height / 4) * preview->rowPitch +
            (preview->width / 2) * 4;
        const auto* midBand = preview->pixels + (preview->height / 2) * preview->rowPitch +
            (preview->width / 2) * 4;
        const auto* botBand = preview->pixels + (preview->height * 3 / 4) * preview->rowPitch +
            (preview->width / 2) * 4;
        if (topBand[0] < 200 || topBand[3] < 240 ||
            midBand[1] < 200 || midBand[3] < 240 ||
            botBand[2] < 200 || botBand[3] < 240) {
            std::cerr << "FAIL streaming BC3 row-band accumulator corrupted vertical bands\n";
            return 1;
        }
    }

    return 0;
}
