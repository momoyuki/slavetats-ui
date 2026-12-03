#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace stui::runtime {

// Pure helpers for Phase 2 thumbnail tier + automatic disk-cache sizing.
// dpiScale stays 1: match the game backbuffer from ImGui::GetMainViewport()->Size.
struct ThumbnailTierPolicy {
    static constexpr std::array<std::uint32_t, 8> tiers{
        64, 128, 192, 256, 320, 384, 448, 512};
    static constexpr std::uint64_t gpuBudgetBytes = 16ull * 1024ull * 1024ull;
    static constexpr std::uint32_t maxAutomaticDiskLimitMiB = 1024;
    static constexpr std::uint32_t maximumManualDiskLimitMiB = 4096;
    static constexpr std::array<std::uint32_t, 4> diskLimitChoicesMiB{128, 256, 512, 1024};
    static constexpr float defaultNameLine = 20.0F;
    static constexpr float defaultVerticalPadding = 4.0F;
    static constexpr float defaultWindowPadding = 8.0F;

    [[nodiscard]] static constexpr bool validTier(std::uint32_t value) noexcept {
        for (const auto tier : tiers) {
            if (value == tier) return true;
        }
        return false;
    }

    [[nodiscard]] static float cardPixels(
        float contentWidth, std::uint32_t tattoosPerRow) noexcept {
        if (!(contentWidth > 0.0F) || tattoosPerRow == 0) return 0.0F;
        return contentWidth / static_cast<float>(tattoosPerRow);
    }

    // Smallest listed tier that covers the card. Cards above 512 use 512.
    [[nodiscard]] static std::uint32_t coveringTier(float cardPixelSize) noexcept {
        if (!(cardPixelSize > 0.0F)) return tiers.front();
        for (const auto tier : tiers) {
            if (static_cast<float>(tier) >= cardPixelSize) return tier;
        }
        return tiers.back();
    }

    [[nodiscard]] static std::uint64_t bytesPerSquareThumbnail(std::uint32_t tier) noexcept {
        const auto side = static_cast<std::uint64_t>(tier);
        return side * side * 4ull;
    }

    [[nodiscard]] static std::uint32_t gpuPicturesFit(
        std::uint32_t tier,
        std::uint64_t budgetBytes = gpuBudgetBytes) noexcept {
        const auto bytes = bytesPerSquareThumbnail(tier);
        if (bytes == 0 || budgetBytes < bytes) return 0;
        return static_cast<std::uint32_t>(budgetBytes / bytes);
    }

    // Panel content estimate: foundation panel minus typical ImGui window padding.
    [[nodiscard]] static float estimateContentWidth(float panelWidth) noexcept {
        return std::max(0.0F, panelWidth - defaultWindowPadding * 2.0F);
    }

    [[nodiscard]] static float estimateContentHeight(float panelHeight) noexcept {
        // Target line + filters/search + footer chrome inside the browser panel.
        constexpr float chrome = 120.0F;
        return std::max(0.0F, panelHeight - chrome);
    }

    // Visible rows plus one row of margin above and below (matches catalogVisibleCardRange).
    [[nodiscard]] static std::uint32_t estimatedOneScreenPictures(
        float contentWidth,
        float contentHeight,
        std::uint32_t tattoosPerRow,
        float nameLine = defaultNameLine,
        float verticalPadding = defaultVerticalPadding) noexcept {
        if (!(contentWidth > 0.0F) || !(contentHeight > 0.0F) || tattoosPerRow == 0) {
            return tattoosPerRow;
        }
        const auto card = cardPixels(contentWidth, tattoosPerRow);
        const auto rowHeight = card + nameLine + verticalPadding;
        if (!(rowHeight > 0.0F)) return tattoosPerRow;
        const auto visibleRows = std::max(1.0F, std::floor(contentHeight / rowHeight));
        const auto rowsWithMargin = static_cast<std::uint32_t>(visibleRows) + 2U;
        return rowsWithMargin * tattoosPerRow;
    }

    // Smallest existing limit that holds the library, or a rounded extended MiB
    // above 1024 (capped at 4096) for manual disk-limit suggestions.
    [[nodiscard]] static std::uint32_t diskLimitMiBFor(
        std::uint32_t tier, std::size_t textureCount) noexcept {
        const auto neededBytes =
            bytesPerSquareThumbnail(tier) * static_cast<std::uint64_t>(textureCount);
        const auto neededMiB = static_cast<std::uint32_t>(
            (neededBytes + 1024ull * 1024ull - 1ull) / (1024ull * 1024ull));
        for (const auto limit : diskLimitChoicesMiB) {
            if (limit >= neededMiB) return limit;
        }
        if (neededMiB == 0) return diskLimitChoicesMiB.front();
        const auto rounded = ((neededMiB + 127U) / 128U) * 128U;
        const auto extended = std::max(rounded, maxAutomaticDiskLimitMiB + 128U);
        return std::min(extended, maximumManualDiskLimitMiB);
    }

    struct Selection {
        std::uint32_t tier{tiers.front()};
        std::uint32_t diskLimitMiB{256};
        bool steppedDownForGpu{false};
        bool steppedDownForDisk{false};
    };

    // Automatic disk path never exceeds 1024 MiB. Manual disk overrides live in
    // ThumbnailCacheSetting and are applied separately up to 4096 MiB.
    [[nodiscard]] static Selection resolve(
        float contentWidth,
        float contentHeight,
        std::uint32_t tattoosPerRow,
        std::size_t textureCount,
        std::optional<std::uint32_t> manualTier = std::nullopt) noexcept {
        Selection result;
        if (manualTier && validTier(*manualTier)) {
            result.tier = *manualTier;
            result.diskLimitMiB = std::min(
                diskLimitMiBFor(result.tier, textureCount), maxAutomaticDiskLimitMiB);
            return result;
        }

        result.tier = coveringTier(cardPixels(contentWidth, tattoosPerRow));
        const auto oneScreen =
            estimatedOneScreenPictures(contentWidth, contentHeight, tattoosPerRow);
        while (result.tier > tiers.front() &&
            gpuPicturesFit(result.tier) < oneScreen) {
            result.tier = previousTier(result.tier);
            result.steppedDownForGpu = true;
        }
        while (result.tier > tiers.front() &&
            diskLimitMiBFor(result.tier, textureCount) > maxAutomaticDiskLimitMiB) {
            result.tier = previousTier(result.tier);
            result.steppedDownForDisk = true;
        }
        result.diskLimitMiB = diskLimitMiBFor(result.tier, textureCount);
        if (result.diskLimitMiB > maxAutomaticDiskLimitMiB) {
            result.diskLimitMiB = maxAutomaticDiskLimitMiB;
        }
        return result;
    }

private:
    [[nodiscard]] static std::uint32_t previousTier(std::uint32_t tier) noexcept {
        std::uint32_t previous = tiers.front();
        for (const auto candidate : tiers) {
            if (candidate >= tier) return previous;
            previous = candidate;
        }
        return previous;
    }
};

}  // namespace stui::runtime
