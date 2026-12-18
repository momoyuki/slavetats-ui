#include "integrations/KeybindConflictBridge.h"

#include "keybind/ConflictAnalyzer.h"
#include "keybind/KeyCode.h"
#include "keybind/scanners/KnownModProfileScanner.h"
#include "keybind/scanners/McmHelperScanner.h"
#include "keybind/scanners/PassiveScanCoordinator.h"
#include "keybind/scanners/SmfConfigScanner.h"
#include "keybind/scanners/GenericConfigScanner.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <string_view>
#include <unordered_set>

namespace stui::integrations {
namespace {

constexpr std::string_view kBuiltinKnownModProfilesJson = R"json({
  "schemaVersion": 1,
  "profiles": [
    {
      "id": "wheeler",
      "modName": "Wheeler",
      "root": "data",
      "format": "ini",
      "configPaths": [
        "SKSE/Plugins/Wheeler.ini",
        "SKSE/Plugins/Wheeler/Wheeler.ini",
        "SKSE/Plugins/Wheeler/config.json"
      ],
      "activeMarkers": ["Wheeler.dll"],
      "encoding": "dxscancode",
      "scope": "gameplay",
      "bindings": [
        { "actionName": "Open Wheel", "section": "Controls", "keyPath": "OpenKey" },
        { "actionName": "Open Wheel", "section": "Keybinds", "keyPath": "ToggleKey" },
        { "actionName": "Open Wheel", "section": "General", "keyPath": "Hotkey" },
        { "actionName": "Next Wheel", "section": "Controls", "keyPath": "NextWheelKey" },
        { "actionName": "Previous Wheel", "section": "Controls", "keyPath": "PrevWheelKey" },
        { "actionName": "Edit Mode", "section": "Controls", "keyPath": "EditKey" }
      ]
    },
    {
      "id": "immersive-equipment-displays",
      "modName": "Immersive Equipment Displays",
      "root": "data",
      "format": "ini",
      "configPaths": ["SKSE/Plugins/ImmersiveEquipmentDisplays.ini"],
      "activeMarkers": ["ImmersiveEquipmentDisplays.dll"],
      "encoding": "dxscancode",
      "scope": "gameplay",
      "modifierSection": "UI",
      "modifierKeyPath": "OpenModifierKey",
      "bindings": [
        { "actionName": "Open IED Menu", "section": "UI", "keyPath": "OpenKey" },
        { "actionName": "Open IED Menu", "section": "Hotkeys", "keyPath": "ToggleMenuKey" }
      ]
    },
    {
      "id": "smoothcam",
      "modName": "SmoothCam",
      "root": "data",
      "format": "json",
      "configPaths": ["SKSE/Plugins/SmoothCam.json"],
      "activeMarkers": ["SmoothCam.dll"],
      "encoding": "dxscancode",
      "scope": "gameplay",
      "bindings": [
        { "actionName": "Toggle Mod", "keyPath": "modToggleKey" },
        { "actionName": "Shoulder Swap", "keyPath": "shoulderSwapKey" },
        { "actionName": "Toggle Custom Z Offset", "keyPath": "customZKey" },
        { "actionName": "Next Preset", "keyPath": "nextPresetKey" }
      ]
    },
    {
      "id": "quickloot-ie",
      "modName": "QuickLoot IE",
      "root": "data",
      "format": "json",
      "configPaths": ["SKSE/Plugins/QuickLootIE.json", "SKSE/Plugins/QuickLootIE.ini"],
      "activeMarkers": ["QuickLootIE.dll"],
      "encoding": "dxscancode",
      "scope": "gameplay",
      "bindings": [
        { "actionName": "Toggle / Take All", "section": "Controls", "keyPath": "takeAllKey" },
        { "actionName": "Hide Loot Menu", "section": "Controls", "keyPath": "hideKey" },
        { "actionName": "Open Container", "section": "Controls", "keyPath": "openKey" }
      ]
    },
    {
      "id": "dmenu",
      "modName": "dMenu",
      "root": "data",
      "format": "ini",
      "configPaths": ["SKSE/Plugins/dMenu.ini"],
      "activeMarkers": ["dMenu.dll"],
      "encoding": "dxscancode",
      "scope": "global",
      "bindings": [
        { "actionName": "Open dMenu", "section": "Controls", "keyPath": "ToggleKey" },
        { "actionName": "Open dMenu", "section": "General", "keyPath": "OpenKey" },
        { "actionName": "Open dMenu", "section": "Hotkeys", "keyPath": "Hotkey" }
      ]
    },
    {
      "id": "outfit-gallery",
      "modName": "OutfitGallery",
      "root": "data",
      "format": "json",
      "configPaths": ["SKSE/Plugins/OutfitGallery.json", "SKSE/Plugins/OutfitGallery.ini"],
      "activeMarkers": ["OutfitGallery.dll"],
      "encoding": "auto",
      "scope": "gameplay",
      "bindings": [
        { "actionName": "Open Outfit Gallery", "section": "Controls", "keyPath": "hotkey" },
        { "actionName": "Open Outfit Gallery", "section": "Controls", "keyPath": "toggleKey" }
      ]
    },
    {
      "id": "enb",
      "modName": "ENB",
      "root": "game",
      "format": "ini",
      "configPaths": ["enblocal.ini"],
      "activeMarkers": [],
      "encoding": "win32vk",
      "scope": "global",
      "modifierSection": "INPUT",
      "modifierKeyPath": "KeyCombination",
      "bindings": [
        { "actionName": "Toggle ENB GUI", "section": "INPUT", "keyPath": "KeyEditor" },
        { "actionName": "Toggle Effects", "section": "INPUT", "keyPath": "KeyUseEffect" },
        { "actionName": "Toggle FPS Limiter", "section": "INPUT", "keyPath": "KeyFPSLimit" },
        { "actionName": "Toggle FPS Counter", "section": "INPUT", "keyPath": "KeyShowFPS", "modifierKeyPath": "" },
        { "actionName": "Take Screenshot", "section": "INPUT", "keyPath": "KeyScreenshot", "modifierKeyPath": "" },
        { "actionName": "Free VRAM", "section": "INPUT", "keyPath": "KeyFreeVRAM" },
        { "actionName": "Reload Config", "section": "INPUT", "keyPath": "KeyReadConfig", "modifierKeyPath": "" }
      ]
    },
    {
      "id": "reshade",
      "modName": "ReShade",
      "root": "game",
      "format": "ini",
      "configPaths": ["ReShade.ini"],
      "activeMarkers": [],
      "encoding": "reshade_tuple",
      "scope": "global",
      "bindings": [
        { "actionName": "Toggle ReShade Overlay", "section": "INPUT", "keyPath": "KeyOverlay" },
        { "actionName": "Toggle Effects", "section": "INPUT", "keyPath": "KeyEffects" },
        { "actionName": "Take Screenshot", "section": "INPUT", "keyPath": "KeyScreenshot" },
        { "actionName": "Next Preset", "section": "INPUT", "keyPath": "KeyNextPreset" },
        { "actionName": "Previous Preset", "section": "INPUT", "keyPath": "KeyPreviousPreset" }
      ]
    }
  ]
})json";

[[nodiscard]] keybind::ConflictSeverity toCoreSeverity(std::uint8_t raw) noexcept {
    switch (raw) {
    case static_cast<std::uint8_t>(keybind::api::ConflictSeverity::SameModOrIgnored):
        return keybind::ConflictSeverity::SameModOrIgnored;
    case static_cast<std::uint8_t>(keybind::api::ConflictSeverity::Possible):
        return keybind::ConflictSeverity::Possible;
    case static_cast<std::uint8_t>(keybind::api::ConflictSeverity::VanillaOverlap):
        return keybind::ConflictSeverity::VanillaOverlap;
    case static_cast<std::uint8_t>(keybind::api::ConflictSeverity::Critical):
        return keybind::ConflictSeverity::Critical;
    case static_cast<std::uint8_t>(keybind::api::ConflictSeverity::None):
    default:
        return keybind::ConflictSeverity::None;
    }
}

[[nodiscard]] keybind::KeySourceType toCoreSource(std::uint8_t raw) noexcept {
    switch (raw) {
    case static_cast<std::uint8_t>(keybind::api::SourceType::VanillaControl):
        return keybind::KeySourceType::VanillaControl;
    case static_cast<std::uint8_t>(keybind::api::SourceType::McmHelper):
        return keybind::KeySourceType::McmHelper;
    case static_cast<std::uint8_t>(keybind::api::SourceType::SkyUiMcm):
        return keybind::KeySourceType::SkyUiMcm;
    case static_cast<std::uint8_t>(keybind::api::SourceType::PapyrusRegisterKey):
        return keybind::KeySourceType::PapyrusRegisterKey;
    case static_cast<std::uint8_t>(keybind::api::SourceType::SkseMenuFramework):
        return keybind::KeySourceType::SkseMenuFramework;
    case static_cast<std::uint8_t>(keybind::api::SourceType::SksePluginKnown):
        return keybind::KeySourceType::SksePluginKnown;
    case static_cast<std::uint8_t>(keybind::api::SourceType::DirectApi):
        return keybind::KeySourceType::DirectApi;
    case static_cast<std::uint8_t>(keybind::api::SourceType::SksePluginHeuristic):
    default:
        return keybind::KeySourceType::SksePluginHeuristic;
    }
}

[[nodiscard]] keybind::ConfidenceLevel toCoreConfidence(std::uint8_t raw) noexcept {
    switch (raw) {
    case static_cast<std::uint8_t>(keybind::api::Confidence::Exact):
        return keybind::ConfidenceLevel::Exact;
    case static_cast<std::uint8_t>(keybind::api::Confidence::High):
        return keybind::ConfidenceLevel::High;
    case static_cast<std::uint8_t>(keybind::api::Confidence::Heuristic):
    default:
        return keybind::ConfidenceLevel::Heuristic;
    }
}

[[nodiscard]] keybind::InputContextScope toCoreScope(std::uint8_t raw) noexcept {
    switch (raw) {
    case static_cast<std::uint8_t>(keybind::api::ContextScope::MenuOnly):
        return keybind::InputContextScope::MenuOnly;
    case static_cast<std::uint8_t>(keybind::api::ContextScope::Global):
        return keybind::InputContextScope::Global;
    case static_cast<std::uint8_t>(keybind::api::ContextScope::Gameplay):
    default:
        return keybind::InputContextScope::Gameplay;
    }
}

[[nodiscard]] std::uint8_t severityRank(keybind::ConflictSeverity s) noexcept {
    return static_cast<std::uint8_t>(s);
}

[[nodiscard]] keybind::KeyOccupancyStatus classifyOccupancy(
    std::uint32_t dxScanCode,
    std::span<const KeyConflictItem> conflicts) noexcept {
    if (keybind::isReservedSystemKey(dxScanCode)) {
        return keybind::KeyOccupancyStatus::ReservedSystem;
    }
    if (conflicts.empty()) {
        return keybind::KeyOccupancyStatus::Free;
    }

    bool hasModExactOrHigh = false;
    bool hasVanilla = false;
    bool hasHeuristicOrPossible = false;
    std::size_t distinctMods = 0;
    std::string firstMod;

    for (const auto& c : conflicts) {
        if (c.source == keybind::KeySourceType::VanillaControl) {
            hasVanilla = true;
        } else if (c.severity == keybind::ConflictSeverity::Possible ||
                   c.confidence == keybind::ConfidenceLevel::Heuristic) {
            hasHeuristicOrPossible = true;
        } else {
            hasModExactOrHigh = true;
            const auto lower = keybind::scanners::toLowerAscii(c.modName);
            if (firstMod.empty()) {
                firstMod = lower;
                distinctMods = 1;
            } else if (lower != firstMod) {
                ++distinctMods;
            }
        }
    }

    if ((hasModExactOrHigh && hasVanilla) || distinctMods >= 2) {
        return keybind::KeyOccupancyStatus::Conflicted;
    }
    if (hasModExactOrHigh) {
        return keybind::KeyOccupancyStatus::ModUsed;
    }
    if (hasVanilla) {
        return keybind::KeyOccupancyStatus::VanillaUsed;
    }
    if (hasHeuristicOrPossible) {
        return keybind::KeyOccupancyStatus::PossibleConflict;
    }
    return keybind::KeyOccupancyStatus::Free;
}

[[nodiscard]] std::vector<keybind::KeyStatusSummary> buildTier2KeyboardMap(
    keybind::api::InterfaceV1* api,
    std::string_view excludeModName) {
    std::vector<keybind::KeyStatusSummary> map;
    const auto layout = keybind::keyboardLayoutRows();
    map.reserve(layout.size());

    std::array<keybind::api::ConflictRecord, 8> buf{};
    for (const auto& cell : layout) {
        keybind::KeyStatusSummary summary;
        summary.dxScanCode = cell.dxScanCode;

        if (keybind::isReservedSystemKey(cell.dxScanCode)) {
            summary.status = keybind::KeyOccupancyStatus::ReservedSystem;
            map.push_back(std::move(summary));
            continue;
        }

        const keybind::api::KeySpec spec{
            static_cast<std::uint8_t>(keybind::api::Device::Keyboard),
            keybind::api::ModifierBits::None,
            0,
            cell.dxScanCode,
        };
        const std::string excludeCopy(excludeModName);
        const std::uint32_t count = api->queryConflicts(
            spec,
            static_cast<std::uint8_t>(keybind::api::ContextScope::Gameplay),
            excludeCopy.c_str(),
            buf.data(),
            static_cast<std::uint32_t>(buf.size()));

        std::vector<KeyConflictItem> items;
        items.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& rec = buf[i];
            const auto src = toCoreSource(rec.source);
            const auto conf = toCoreConfidence(rec.confidence);
            const auto scope = toCoreScope(rec.scope);
            const auto sev = toCoreSeverity(rec.severity);

            summary.bindings.push_back(keybind::KeyBindingEntry{
                .modName = rec.modName,
                .actionName = rec.actionName,
                .key =
                    keybind::KeyCombo{
                        .device = keybind::InputDevice::Keyboard,
                        .dxScanCode = rec.key.dxScanCode,
                        .modifiers = rec.key.modifiers,
                    },
                .source = src,
                .confidence = conf,
                .scope = scope,
                .configPath = rec.configPath,
            });
            items.push_back(KeyConflictItem{
                .severity = sev,
                .source = src,
                .confidence = conf,
                .scope = scope,
                .modName = rec.modName,
                .actionName = rec.actionName,
                .configPath = rec.configPath,
            });
        }
        summary.status = classifyOccupancy(cell.dxScanCode, items);
        map.push_back(std::move(summary));
    }

    return map;
}

}  // namespace

KeybindConflictBridge::KeybindConflictBridge(KeybindBridgeDependencies deps)
    : deps_(std::move(deps)) {}

KeybindConflictBridge::~KeybindConflictBridge() {
    stopRequested_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool KeybindConflictBridge::attachExternalApi(keybind::api::InterfaceV1* api) noexcept {
    if (!api || api->version < keybind::api::kInterfaceVersion1 ||
        api->structSize < sizeof(keybind::api::InterfaceV1) ||
        !api->queryConflicts || !api->getHighestSeverity || !api->getFreeKeys) {
        return false;
    }

    std::optional<std::uint32_t> currentKey;
    {
        std::scoped_lock lock(mutex_);
        externalApi_ = api;
        snapshot_.backend = ScannerBackendMode::Tier2Linked;
        currentKey = snapshot_.currentHotkey;
    }
    syncHotkeyWithTier2(api, currentKey);
    return true;
}

void KeybindConflictBridge::syncHotkeyWithTier2(
    keybind::api::InterfaceV1* api,
    std::optional<std::uint32_t> currentHotkey) const noexcept {
    if (!api) {
        return;
    }
    if (!currentHotkey || *currentHotkey == 0) {
        if (api->unregisterModBinding) {
            (void)api->unregisterModBinding(deps_.selfBindingId.c_str());
        }
        return;
    }
    if (api->registerModBinding) {
        const keybind::api::RegisterBindingRequest req{
            .bindingId = deps_.selfBindingId.c_str(),
            .modName = deps_.selfModName.c_str(),
            .actionName = deps_.selfActionName.c_str(),
            .key =
                keybind::api::KeySpec{
                    static_cast<std::uint8_t>(keybind::deviceFromDxScanCode(*currentHotkey)),
                    keybind::api::ModifierBits::None,
                    0,
                    *currentHotkey,
                },
            .scope = static_cast<std::uint8_t>(keybind::api::ContextScope::Gameplay),
        };
        (void)api->registerModBinding(&req);
    }
}

void KeybindConflictBridge::notifyHotkeyChanged(std::optional<std::uint32_t> newKey) {
    keybind::api::InterfaceV1* api = nullptr;
    std::vector<keybind::KeyBindingEntry> tier1Copy;
    {
        std::scoped_lock lock(mutex_);
        snapshot_.currentHotkey = newKey;
        api = externalApi_;
        if (!api) {
            tier1Copy = cachedTier1Entries_;
        }
    }

    if (api) {
        syncHotkeyWithTier2(api, newKey);
        auto eval = newKey ? evaluateKeyFromTier2(api, *newKey) : KeyEvaluation{};
        std::scoped_lock lock(mutex_);
        snapshot_.currentHotkeyEvaluation = std::move(eval);
        if (api->getSnapshotGeneration) {
            snapshot_.apiGeneration = api->getSnapshotGeneration();
        }
    } else {
        auto eval = newKey ? evaluateKeyFromEntries(tier1Copy, *newKey) : KeyEvaluation{};
        std::scoped_lock lock(mutex_);
        snapshot_.currentHotkeyEvaluation = std::move(eval);
    }
}

void KeybindConflictBridge::ensureStarted(std::optional<std::uint32_t> currentHotkey) {
    bool shouldLaunch = false;
    {
        std::scoped_lock lock(mutex_);
        if (!scanStartedOnce_) {
            scanStartedOnce_ = true;
            shouldLaunch = true;
        }
    }
    if (shouldLaunch) {
        requestRescanAsync(currentHotkey);
    }
}

void KeybindConflictBridge::requestRescanAsync(std::optional<std::uint32_t> currentHotkey) {
    if (stopRequested_.load(std::memory_order_acquire)) {
        return;
    }

    std::thread previousWorker;
    {
        std::scoped_lock lock(mutex_);
        if (snapshot_.scanState == ScanLifecycleState::Scanning) {
            return;
        }
        snapshot_.scanState = ScanLifecycleState::Scanning;
        snapshot_.currentHotkey = currentHotkey;
        scanStartedOnce_ = true;
        if (worker_.joinable()) {
            previousWorker = std::move(worker_);
        }
        worker_ = std::thread([this, currentHotkey]() {
            if (stopRequested_.load(std::memory_order_acquire)) {
                return;
            }
            (void)executeScan(currentHotkey);
        });
    }
    if (previousWorker.joinable()) {
        previousWorker.join();
    }
}

HotkeyConflictSnapshot KeybindConflictBridge::runScanSynchronously(
    std::optional<std::uint32_t> currentHotkey) {
    {
        std::scoped_lock lock(mutex_);
        scanStartedOnce_ = true;
        snapshot_.scanState = ScanLifecycleState::Scanning;
        snapshot_.currentHotkey = currentHotkey;
    }
    return executeScan(currentHotkey);
}

HotkeyConflictSnapshot KeybindConflictBridge::executeScan(
    std::optional<std::uint32_t> currentHotkey) {
    keybind::api::InterfaceV1* api = nullptr;
    {
        std::scoped_lock lock(mutex_);
        api = externalApi_;
    }

    if (api) {
        syncHotkeyWithTier2(api, currentHotkey);

        HotkeyConflictSnapshot next;
        next.backend = ScannerBackendMode::Tier2Linked;
        next.scanState = ScanLifecycleState::Ready;
        next.currentHotkey = currentHotkey;
        next.apiGeneration = api->getSnapshotGeneration ? api->getSnapshotGeneration() : 0;
        next.currentHotkeyEvaluation =
            currentHotkey ? evaluateKeyFromTier2(api, *currentHotkey) : KeyEvaluation{};
        next.keyboardMap = buildTier2KeyboardMap(api, deps_.selfModName);
        std::size_t tier2Bindings = 0;
        for (const auto& cell : next.keyboardMap) {
            tier2Bindings += cell.bindings.size();
        }
        next.totalBindings = tier2Bindings;

        std::array<std::uint32_t, 32> freeCodes{};
        const std::uint32_t freeCount = api->getFreeKeys(
            static_cast<std::uint8_t>(keybind::api::Device::Keyboard),
            static_cast<std::uint8_t>(keybind::api::ContextScope::Gameplay),
            freeCodes.data(),
            static_cast<std::uint32_t>(freeCodes.size()));
        next.recommendedFreeKeys.assign(freeCodes.begin(), freeCodes.begin() + freeCount);

        std::scoped_lock lock(mutex_);
        next.generation = snapshot_.generation + 1;
        snapshot_ = next;
        return snapshot_;
    }

    // Tier 1 embedded passive scan (zero hooks)
    std::vector<keybind::KeyBindingEntry> combined;
    try {
        if (deps_.scanVanillaControls) {
            auto vanilla = deps_.scanVanillaControls();
            combined.insert(
                combined.end(),
                std::make_move_iterator(vanilla.begin()),
                std::make_move_iterator(vanilla.end()));
        }

        const auto env = deps_.makePassiveEnv
                             ? deps_.makePassiveEnv()
                             : keybind::scanners::PassiveScanEnvironment{};

        std::unordered_set<std::string> claimedPaths;
        if (!deps_.selfConfigRelativePath.empty()) {
            claimedPaths.insert(keybind::scanners::toLowerAscii(deps_.selfConfigRelativePath));
        }

        auto mcmRes = keybind::scanners::scanMcmHelper(env);
        combined.insert(
            combined.end(),
            std::make_move_iterator(mcmRes.entries.begin()),
            std::make_move_iterator(mcmRes.entries.end()));

        auto smfRes = keybind::scanners::scanSmfConfig(env, &claimedPaths);
        combined.insert(
            combined.end(),
            std::make_move_iterator(smfRes.entries.begin()),
            std::make_move_iterator(smfRes.entries.end()));

        std::vector<keybind::scanners::ModProfile> profiles;
        bool loadedFromDisk = false;
        const auto profilesPath = keybind::scanners::resolveProfilesJsonPath(env);
        if (!profilesPath.empty()) {
            std::error_code ec;
            if (std::filesystem::exists(profilesPath, ec) && !ec) {
                loadedFromDisk =
                    keybind::scanners::loadKnownModProfilesFromFile(profilesPath, profiles);
            }
        }
        if (!loadedFromDisk) {
            (void)keybind::scanners::loadKnownModProfilesFromJson(
                kBuiltinKnownModProfilesJson, profiles);
        }

        auto knownRes = keybind::scanners::scanKnownModProfiles(env, profiles, &claimedPaths);
        for (auto& entry : knownRes.entries) {
            if (!keybind::scanners::ciEquals(entry.modName, deps_.selfModName)) {
                combined.push_back(std::move(entry));
            }
        }

        keybind::scanners::GenericScannerOptions genericOpts;
        genericOpts.claimedPaths = std::move(claimedPaths);
        auto genericRes = keybind::scanners::scanGenericConfigs(env, genericOpts);
        combined.insert(
            combined.end(),
            std::make_move_iterator(genericRes.entries.begin()),
            std::make_move_iterator(genericRes.entries.end()));

        combined = keybind::deduplicateBindings(combined);

        HotkeyConflictSnapshot next;
        next.backend = ScannerBackendMode::Tier1Embedded;
        next.scanState = ScanLifecycleState::Ready;
        next.totalBindings = combined.size();
        next.currentHotkey = currentHotkey;
        next.currentHotkeyEvaluation =
            currentHotkey ? evaluateKeyFromEntries(combined, *currentHotkey) : KeyEvaluation{};
        next.keyboardMap = keybind::evaluateKeyboardMap(
            combined, keybind::InputContextScope::Gameplay, deps_.selfModName);
        next.recommendedFreeKeys = keybind::findRecommendedFreeKeys(
            combined,
            keybind::InputDevice::Keyboard,
            keybind::InputContextScope::Gameplay,
            deps_.selfModName,
            {},
            24);

        std::scoped_lock lock(mutex_);
        cachedTier1Entries_ = std::move(combined);
        next.generation = snapshot_.generation + 1;
        snapshot_ = next;
        return snapshot_;
    } catch (const std::exception& ex) {
        HotkeyConflictSnapshot failed;
        std::string errorMessage = ex.what();
        {
            std::scoped_lock lock(mutex_);
            snapshot_.backend = ScannerBackendMode::Tier1Embedded;
            snapshot_.scanState = ScanLifecycleState::Failed;
            snapshot_.lastError = errorMessage;
            failed = snapshot_;
        }
        if (deps_.onScanError) {
            try {
                deps_.onScanError(errorMessage);
            } catch (...) {
            }
        }
        return failed;
    } catch (...) {
        HotkeyConflictSnapshot failed;
        constexpr std::string_view kUnknownError = "Unknown error during keybind scan.";
        {
            std::scoped_lock lock(mutex_);
            snapshot_.backend = ScannerBackendMode::Tier1Embedded;
            snapshot_.scanState = ScanLifecycleState::Failed;
            snapshot_.lastError = std::string(kUnknownError);
            failed = snapshot_;
        }
        if (deps_.onScanError) {
            try {
                deps_.onScanError(kUnknownError);
            } catch (...) {
            }
        }
        return failed;
    }
}

KeyEvaluation KeybindConflictBridge::evaluateKeyFromTier2(
    keybind::api::InterfaceV1* api,
    std::uint32_t dxScanCode) const {
    KeyEvaluation eval;
    eval.dxScanCode = dxScanCode;
    if (!api || dxScanCode == 0) {
        return eval;
    }

    const keybind::api::KeySpec spec{
        static_cast<std::uint8_t>(keybind::deviceFromDxScanCode(dxScanCode)),
        keybind::api::ModifierBits::None,
        0,
        dxScanCode,
    };

    std::array<keybind::api::ConflictRecord, 16> buf{};
    const std::uint32_t count = api->queryConflicts(
        spec,
        static_cast<std::uint8_t>(keybind::api::ContextScope::Gameplay),
        deps_.selfModName.c_str(),
        buf.data(),
        static_cast<std::uint32_t>(buf.size()));

    eval.conflicts.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& rec = buf[i];
        const auto sev = toCoreSeverity(rec.severity);
        if (severityRank(sev) > severityRank(eval.highestSeverity)) {
            eval.highestSeverity = sev;
        }
        eval.conflicts.push_back(KeyConflictItem{
            .severity = sev,
            .source = toCoreSource(rec.source),
            .confidence = toCoreConfidence(rec.confidence),
            .scope = toCoreScope(rec.scope),
            .modName = rec.modName,
            .actionName = rec.actionName,
            .configPath = rec.configPath,
            .reason = std::string(rec.modName) + " (" + rec.actionName + ")",
        });
    }
    eval.occupancy = classifyOccupancy(dxScanCode, eval.conflicts);
    return eval;
}

KeyEvaluation KeybindConflictBridge::evaluateKeyFromEntries(
    const std::vector<keybind::KeyBindingEntry>& entries,
    std::uint32_t dxScanCode) const {
    KeyEvaluation eval;
    eval.dxScanCode = dxScanCode;
    if (dxScanCode == 0) {
        return eval;
    }

    const keybind::KeyCombo candidate{
        .device = keybind::deviceFromDxScanCode(dxScanCode),
        .dxScanCode = dxScanCode,
        .modifiers = keybind::ModifierFlags::None,
    };
    const auto findings = keybind::queryConflictsForKey(
        entries, candidate, keybind::InputContextScope::Gameplay, deps_.selfModName);

    eval.conflicts.reserve(findings.size());
    for (const auto& finding : findings) {
        if (severityRank(finding.severity) > severityRank(eval.highestSeverity)) {
            eval.highestSeverity = finding.severity;
        }
        eval.conflicts.push_back(KeyConflictItem{
            .severity = finding.severity,
            .source = finding.entry.source,
            .confidence = finding.entry.confidence,
            .scope = finding.entry.scope,
            .modName = finding.entry.modName,
            .actionName = finding.entry.actionName,
            .configPath = finding.entry.configPath,
            .reason = finding.reason,
        });
    }
    eval.occupancy = classifyOccupancy(dxScanCode, eval.conflicts);
    return eval;
}

KeyEvaluation KeybindConflictBridge::evaluateKey(std::uint32_t dxScanCode) const {
    keybind::api::InterfaceV1* api = nullptr;
    std::vector<keybind::KeyBindingEntry> tier1Copy;
    {
        std::scoped_lock lock(mutex_);
        api = externalApi_;
        if (!api) {
            tier1Copy = cachedTier1Entries_;
        }
    }
    if (api) {
        return evaluateKeyFromTier2(api, dxScanCode);
    }
    return evaluateKeyFromEntries(tier1Copy, dxScanCode);
}

HotkeyConflictSnapshot KeybindConflictBridge::snapshot() const {
    std::scoped_lock lock(mutex_);
    return snapshot_;
}

bool KeybindConflictBridge::isTier2Linked() const noexcept {
    std::scoped_lock lock(mutex_);
    return externalApi_ != nullptr;
}

}  // namespace stui::integrations
