#include "integrations/KeybindConflictBridge.h"
#include "keybind/runtime/KeybindRegistry.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

void expect(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

class TempSkyrimFixture {
public:
    TempSkyrimFixture() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = std::filesystem::temp_directory_path() /
                ("stui_kbi_bridge_" + std::to_string(stamp));
        std::filesystem::create_directories(root_ / "Data" / "SKSE" / "Plugins");
    }

    ~TempSkyrimFixture() {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    [[nodiscard]] const std::filesystem::path& root() const noexcept {
        return root_;
    }

    void write(std::string_view relPath, std::string_view content) const {
        const auto full = root_ / keybind::scanners::pathFromUtf8(relPath);
        std::filesystem::create_directories(full.parent_path());
        std::ofstream out(full, std::ios::binary);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

private:
    std::filesystem::path root_;
};

// Mock Tier 2 server backed by keybind::runtime::KeybindRegistry
keybind::runtime::KeybindRegistry* g_mockServer = nullptr;

std::uint32_t mockQueryConflicts(
    keybind::api::KeySpec key,
    std::uint8_t scope,
    const char* excludeModName,
    keybind::api::ConflictRecord* outBuffer,
    std::uint32_t capacity) {
    return g_mockServer
               ? g_mockServer->queryConflicts(key, scope, excludeModName, outBuffer, capacity)
               : 0u;
}

std::uint8_t mockGetHighestSeverity(
    keybind::api::KeySpec key,
    std::uint8_t scope,
    const char* excludeModName) {
    return g_mockServer
               ? g_mockServer->getHighestSeverity(key, scope, excludeModName)
               : static_cast<std::uint8_t>(keybind::api::ConflictSeverity::None);
}

std::uint32_t mockGetFreeKeys(
    std::uint8_t device,
    std::uint8_t scope,
    std::uint32_t* outDxScanCodes,
    std::uint32_t capacity) {
    return g_mockServer
               ? g_mockServer->getFreeKeys(device, scope, outDxScanCodes, capacity)
               : 0u;
}

bool mockRegisterModBinding(const keybind::api::RegisterBindingRequest* req) {
    return g_mockServer && req ? g_mockServer->registerDirectBinding(*req) : false;
}

bool mockUnregisterModBinding(const char* bindingId) {
    return g_mockServer && bindingId ? g_mockServer->unregisterDirectBinding(bindingId) : false;
}

std::uint64_t mockGetSnapshotGeneration() {
    return g_mockServer ? g_mockServer->snapshotGeneration() : 0u;
}

void testTier1EmbeddedScanAndSelfExclusion() {
    TempSkyrimFixture fx;
    // SlaveTatsUI's own config on F7 (65) must NEVER be flagged as a conflict with itself
    fx.write("Data/SKSE/Plugins/SlaveTatsUI.dll", "stub");
    fx.write("Data/SKSE/Plugins/SlaveTatsUI.json", R"({"hotkey": 65})");

    // Wheeler on F8 (66)
    fx.write("Data/SKSE/Plugins/Wheeler.dll", "stub");
    fx.write("Data/SKSE/Plugins/Wheeler.ini", "[Controls]\nOpenKey = 66\n");

    // Generic heuristic mod on F9 (67)
    fx.write("Data/SKSE/Plugins/ExtraHud.dll", "stub");
    fx.write("Data/SKSE/Plugins/ExtraHud.ini", "[General]\nToggleHotkey = 67\n");

    stui::integrations::KeybindBridgeDependencies deps;
    deps.makePassiveEnv = [&fx]() {
        keybind::scanners::PassiveScanEnvironment env;
        env.gameRootDir = fx.root();
        env.dataDir = fx.root() / "Data";
        return env;
    };
    deps.scanVanillaControls = []() {
        return std::vector<keybind::KeyBindingEntry>{
            keybind::KeyBindingEntry{
                .id = "vanilla:quicksave",
                .modName = "Skyrim",
                .actionName = "Quicksave",
                .key = {keybind::InputDevice::Keyboard, 0x3Fu, keybind::ModifierFlags::None},
                .source = keybind::KeySourceType::VanillaControl,
                .confidence = keybind::ConfidenceLevel::Exact,
                .scope = keybind::InputContextScope::Gameplay,
                .configPath = "ControlMap (Gameplay)",
            },
        };
    };

    stui::integrations::KeybindConflictBridge bridge(std::move(deps));

    // Async lazy start from F7 (65) -> clean (self-excluded!)
    bridge.ensureStarted(65u);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    stui::integrations::HotkeyConflictSnapshot snap;
    while (std::chrono::steady_clock::now() < deadline) {
        snap = bridge.snapshot();
        if (snap.scanState == stui::integrations::ScanLifecycleState::Ready) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    expect(snap.backend == stui::integrations::ScannerBackendMode::Tier1Embedded,
        "Expected Tier 1 Embedded backend when external API is absent");
    expect(snap.scanState == stui::integrations::ScanLifecycleState::Ready,
        "Expected Ready scanState after async completion");
    expect(snap.currentHotkeyEvaluation.conflicts.empty(),
        "SlaveTatsUI.json on F7 must not conflict with itself");
    expect(snap.currentHotkeyEvaluation.occupancy == keybind::KeyOccupancyStatus::Free,
        "F7 should be reported Free after self-exclusion");
    expect(!snap.keyboardMap.empty() && !snap.recommendedFreeKeys.empty(),
        "Keyboard map and free key recommendations must be populated");

    // Evaluating F5 (0x3F) detects Vanilla Quicksave overlap
    const auto f5Eval = bridge.evaluateKey(0x3Fu);
    expect(f5Eval.highestSeverity == keybind::ConflictSeverity::VanillaOverlap,
        "F5 must report VanillaOverlap");
    expect(f5Eval.occupancy == keybind::KeyOccupancyStatus::VanillaUsed,
        "F5 occupancy must be VanillaUsed");

    // Evaluating F8 (66) detects Wheeler Critical conflict
    const auto f8Eval = bridge.evaluateKey(66u);
    expect(f8Eval.highestSeverity == keybind::ConflictSeverity::Critical,
        "F8 must report Critical conflict with Wheeler");
    expect(!f8Eval.conflicts.empty() && f8Eval.conflicts.front().modName == "Wheeler",
        "Wheeler conflict details must be populated");

    // Evaluating F9 (67) detects heuristic Possible conflict
    const auto f9Eval = bridge.evaluateKey(67u);
    expect(f9Eval.highestSeverity == keybind::ConflictSeverity::Possible,
        "F9 must report Possible conflict from heuristic ExtraHud");
}

void testTier2AutoUpgradeAndRegistration() {
    keybind::runtime::KeybindRegistry registry;
    registry.setClassicMcmBindings({
        keybind::KeyBindingEntry{
            .id = "classic_mcm:100:open",
            .modName = "ClassicMcmMod",
            .actionName = "Open Classic MCM",
            .key = {keybind::InputDevice::Keyboard, 68u, keybind::ModifierFlags::None},
            .source = keybind::KeySourceType::SkyUiMcm,
            .confidence = keybind::ConfidenceLevel::High,
            .scope = keybind::InputContextScope::Gameplay,
            .configPath = "ClassicMcmMod.esp",
        },
    });
    g_mockServer = &registry;

    keybind::api::InterfaceV1 iface{
        .version = keybind::api::kInterfaceVersion1,
        .structSize = sizeof(keybind::api::InterfaceV1),
        .queryConflicts = &mockQueryConflicts,
        .getHighestSeverity = &mockGetHighestSeverity,
        .getFreeKeys = &mockGetFreeKeys,
        .registerModBinding = &mockRegisterModBinding,
        .unregisterModBinding = &mockUnregisterModBinding,
        .getSnapshotGeneration = &mockGetSnapshotGeneration,
    };

    stui::integrations::KeybindConflictBridge bridge;
    expect(bridge.attachExternalApi(&iface), "attachExternalApi must succeed for valid v1 API");
    expect(bridge.isTier2Linked(), "isTier2Linked must be true after attachExternalApi");

    const auto snap = bridge.runScanSynchronously(65u);
    expect(snap.backend == stui::integrations::ScannerBackendMode::Tier2Linked,
        "Expected Tier2Linked backend after scan");
    expect(snap.totalBindings > 0,
        "Tier 2 snapshot must count bindings from keyboardMap");

    // Registry now contains SlaveTats UI on F7 (65) AND ClassicMcmMod on F10 (68)
    expect(registry.snapshot().size() == 2u,
        "Tier 2 registry should hold ClassicMcmMod plus registered SlaveTats UI hotkey");

    // Querying F10 (68) finds ClassicMcmMod via Tier 2
    const auto f10Eval = bridge.evaluateKey(68u);
    expect(f10Eval.highestSeverity == keybind::ConflictSeverity::Critical,
        "F10 must report Critical conflict with ClassicMcmMod via Tier 2");

    // Updating hotkey to None unregisters SlaveTats UI from Tier 2
    bridge.notifyHotkeyChanged(std::nullopt);
    expect(registry.snapshot().size() == 1u,
        "Clearing hotkey must unregister SlaveTats UI from Tier 2 registry");

    g_mockServer = nullptr;
}

void testUnicodePathsAndScanErrorCallback() {
    TempSkyrimFixture fx;
    fx.write("Data/SKSE/Plugins/Wheeler.dll", "stub");
    fx.write("Data/SKSE/Plugins/Wheeler.ini", "[Controls]\nOpenKey = 66\n");
    fx.write("Data/SKSE/Plugins/[\xE3\x83\x9D\xE3\x83\xBC\xE3\x82\xBA] Lotus/LotusPoser.json",
             R"({"toggleKey": "F8"})");
    fx.write("Data/SKSE/Plugins/\xEB\xA7\x90\xED\x92\x8D\xEC\x84\xA0\xEB\xAA\xA8\xEB\x93\x9C" "2/EquipBubbles.json",
             R"({"openKey": 67})");
    fx.write("Data/MCM/Config/\xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88Mod/config.json",
             R"({"modName": "TestMod", "displayName": "TestMod", "content": []})");

    std::string recordedError;
    stui::integrations::KeybindBridgeDependencies deps;
    deps.makePassiveEnv = [&fx]() {
        keybind::scanners::PassiveScanEnvironment env;
        env.gameRootDir = fx.root();
        env.dataDir = fx.root() / "Data";
        return env;
    };
    deps.onScanError = [&](std::string_view msg) { recordedError = std::string(msg); };

    stui::integrations::KeybindConflictBridge bridge(std::move(deps));
    const auto okSnap = bridge.runScanSynchronously(65u);
    expect(okSnap.scanState == stui::integrations::ScanLifecycleState::Ready,
        "Unicode paths under Data must not fail passive scan");
    expect(okSnap.lastError.empty(), "Successful scan must leave lastError empty");
    expect(recordedError.empty(), "onScanError must not run on successful scan");

    std::string thrownError;
    stui::integrations::KeybindBridgeDependencies failDeps;
    failDeps.makePassiveEnv = []() -> keybind::scanners::PassiveScanEnvironment {
        throw std::runtime_error("simulated scanner failure");
    };
    failDeps.onScanError = [&](std::string_view msg) { thrownError = std::string(msg); };

    stui::integrations::KeybindConflictBridge failBridge(std::move(failDeps));
    const auto failSnap = failBridge.runScanSynchronously(65u);
    expect(failSnap.scanState == stui::integrations::ScanLifecycleState::Failed,
        "Throwing passive env must transition scanState to Failed");
    expect(failSnap.lastError == "simulated scanner failure",
        "Failed snapshot must capture exception message");
    expect(thrownError == "simulated scanner failure",
        "onScanError callback must receive exception message");
}

}  // namespace

int main() {
    testTier1EmbeddedScanAndSelfExclusion();
    testTier2AutoUpgradeAndRegistration();
    testUnicodePathsAndScanErrorCallback();
    std::cout << "PASS HotkeyConflictBridgeTests\n";
    return 0;
}
