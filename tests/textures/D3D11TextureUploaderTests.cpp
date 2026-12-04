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

    return 0;
}
