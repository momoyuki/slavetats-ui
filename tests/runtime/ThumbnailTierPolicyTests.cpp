#include "runtime/ThumbnailTierPolicy.h"

#include <iostream>
#include <stdexcept>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void tierFollowsViewportWidthAndPerRowCount() {
    using Policy = stui::runtime::ThumbnailTierPolicy;
    // 1080p panel stand-in ~895 → content ~879; 4 per row → ~220 → 256.
    expect(Policy::coveringTier(Policy::cardPixels(879.0F, 4)) == 256,
        "1080p 4-per-row should pick 256");
    // 1440p panel ~1193 → content ~1177; 4 per row → ~294 → 320.
    expect(Policy::coveringTier(Policy::cardPixels(1177.0F, 4)) == 320,
        "1440p 4-per-row should pick 320");
    // 4K panel ~1789 → content ~1773; 4 per row → ~443 → 448.
    expect(Policy::coveringTier(Policy::cardPixels(1773.0F, 4)) == 448,
        "4K 4-per-row covering tier should be 448 before smoothness step-down");
    expect(Policy::coveringTier(50.0F) == 64, "tiny cards can use 64");
    expect(Policy::coveringTier(100.0F) == 128, "small cards pick 128");
    expect(Policy::coveringTier(180.0F) == 192, "sub-192 cards still land on 192");
    expect(Policy::coveringTier(300.0F) == 320, "300-pixel cards pick 320");
    expect(Policy::coveringTier(400.0F) == 448, "400-pixel cards pick 448");
    expect(Policy::coveringTier(600.0F) == 512, "above 512 still caps at 512");
    expect(Policy::cardPixels(0.0F, 4) == 0.0F, "non-positive width yields zero card");
    expect(Policy::coveringTier(0.0F) == 64, "zero card falls back to the smallest tier");
}

void automaticStepsDownWhenGpuCannotHoldOneScreen() {
    using Policy = stui::runtime::ThumbnailTierPolicy;
    // 4K-ish content with 4 per row: covering wants 448, but 448 only fits ~20 in 16 MiB
    // while one screen with margin needs more → step to 384.
    const auto selected = Policy::resolve(1773.0F, 2000.0F, 4, 500);
    expect(selected.tier == 384, "GPU smoothness should step 448 down to 384");
    expect(selected.steppedDownForGpu, "GPU step-down flag should be set");
    expect(Policy::gpuPicturesFit(384) >= 28, "384 should fit about 28 pictures");
    expect(Policy::gpuPicturesFit(448) == 20, "448 should fit exactly 20 pictures");
    expect(Policy::gpuPicturesFit(512) == 16, "512 should fit exactly 16 pictures");
}

void automaticDiskLimitFromTierAndTextureCount() {
    using Policy = stui::runtime::ThumbnailTierPolicy;
    // 384² * 4 * 1500 ≈ 844 MiB → 1024 MiB choice.
    expect(Policy::diskLimitMiBFor(384, 1500) == 1024,
        "384 x 1500 should need the 1024 MiB limit");
    // 256² * 4 * 1500 ≈ 375 MiB → 512.
    expect(Policy::diskLimitMiBFor(256, 1500) == 512,
        "256 x 1500 should need the 512 MiB limit");
    // 192² * 4 * 1500 ≈ 211 MiB → 256.
    expect(Policy::diskLimitMiBFor(192, 1500) == 256,
        "192 x 1500 should need the 256 MiB limit");
    // 128² * 4 * 1500 ≈ 94 MiB → 128.
    expect(Policy::diskLimitMiBFor(128, 1500) == 128,
        "128 x 1500 should need the 128 MiB limit");
    // 64² * 4 * 1500 ≈ 23 MiB → 128.
    expect(Policy::diskLimitMiBFor(64, 1500) == 128,
        "64 x 1500 should still use the 128 MiB floor choice");
    // 512² * 4 * 1500 = 1500 MiB → extended above 1024.
    expect(Policy::diskLimitMiBFor(512, 1500) > 1024,
        "512 x 1500 should extend past 1024 MiB");
}

void automaticStepsDownWhenDiskExceeds1024() {
    using Policy = stui::runtime::ThumbnailTierPolicy;
    // Force a covering tier of 512 with a library that cannot fit in 1024 at 512,
    // and a short panel so GPU does not also force the step (one short row).
    const auto selected = Policy::resolve(1773.0F, 200.0F, 4, 1500);
    expect(selected.tier <= 384, "disk budget should step 512 down for a 1500 library");
    expect(selected.diskLimitMiB <= 1024, "automatic disk limit never exceeds 1024");
    expect(selected.steppedDownForDisk || selected.steppedDownForGpu,
        "step-down reason should be recorded");
}

void manualTierIsKeptAndAutomaticDiskStaysAtOrBelow1024() {
    using Policy = stui::runtime::ThumbnailTierPolicy;
    const auto selected = Policy::resolve(1773.0F, 2000.0F, 4, 1500, 512);
    expect(selected.tier == 512, "manual tier must stick");
    expect(selected.diskLimitMiB <= 1024,
        "automatic disk suggestion for resolve never exceeds 1024");
    expect(Policy::diskLimitMiBFor(512, 1500) == 1536,
        "manual disk suggestions may still estimate above 1024 up to 4096");
    expect(!selected.steppedDownForGpu && !selected.steppedDownForDisk,
        "manual tier choice does not auto step down");
}
}

int main() {
    try {
        tierFollowsViewportWidthAndPerRowCount();
        automaticStepsDownWhenGpuCannotHoldOneScreen();
        automaticDiskLimitFromTierAndTextureCount();
        automaticStepsDownWhenDiskExceeds1024();
        manualTierIsKeptAndAutomaticDiskStaysAtOrBelow1024();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS thumbnail tier policy\n";
}
