#include "integrations/SkyrimKeybindRuntime.h"

#include "keybind/scanners/ScannerCommon.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <Windows.h>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace stui::integrations {
namespace {

struct ContextSpec {
    std::uint32_t index{0};
    const char* name{""};
    keybind::InputContextScope scope{keybind::InputContextScope::Gameplay};
};

[[nodiscard]] std::vector<ContextSpec> buildControlMapContextList() {
    const auto runtimeVer = REL::Module::get().version();
    const bool hasMarketplace =
        !REL::Module::IsVR() && runtimeVer >= SKSE::RUNTIME_SSE_1_6_1130;

    std::vector<ContextSpec> list{
        {0, "Gameplay", keybind::InputContextScope::Gameplay},
        {1, "Menu Mode", keybind::InputContextScope::MenuOnly},
        {2, "Console", keybind::InputContextScope::MenuOnly},
        {3, "Item Menu", keybind::InputContextScope::MenuOnly},
        {4, "Inventory", keybind::InputContextScope::MenuOnly},
        {6, "Favorites", keybind::InputContextScope::MenuOnly},
        {7, "Map", keybind::InputContextScope::MenuOnly},
        {8, "Stats", keybind::InputContextScope::MenuOnly},
        {9, "Cursor", keybind::InputContextScope::MenuOnly},
        {10, "Book", keybind::InputContextScope::MenuOnly},
        {12, "Journal", keybind::InputContextScope::MenuOnly},
        {13, "TFC Mode", keybind::InputContextScope::Gameplay},
        {15, "Lockpicking", keybind::InputContextScope::MenuOnly},
    };
    if (hasMarketplace) {
        list.push_back({16, "Marketplace", keybind::InputContextScope::MenuOnly});
        list.push_back({17, "Favor", keybind::InputContextScope::Gameplay});
    } else {
        list.push_back({16, "Favor", keybind::InputContextScope::Gameplay});
    }
    return list;
}

[[nodiscard]] std::optional<std::uint32_t> mapGamepadMaskToScanCode(
    std::uint16_t rawInputKey) noexcept {
    switch (rawInputKey) {
    case 0x0001:
        return 266u;
    case 0x0002:
        return 267u;
    case 0x0004:
        return 268u;
    case 0x0008:
        return 269u;
    case 0x0010:
        return 270u;
    case 0x0020:
        return 271u;
    case 0x0040:
        return 272u;
    case 0x0080:
        return 273u;
    case 0x0100:
        return 274u;
    case 0x0200:
        return 275u;
    case 0x1000:
        return 276u;
    case 0x2000:
        return 277u;
    case 0x4000:
        return 278u;
    case 0x8000:
        return 279u;
    case 0x0009:
        return 280u;
    case 0x000A:
        return 281u;
    default:
        if (rawInputKey >= 266u && rawInputKey <= 281u) {
            return static_cast<std::uint32_t>(rawInputKey);
        }
        return std::nullopt;
    }
}

[[nodiscard]] std::optional<keybind::KeyCombo> translateMapping(
    std::size_t devIdx,
    const RE::ControlMap::UserEventMapping& mapping) noexcept {
    if (mapping.inputKey == RE::ControlMap::kInvalid || mapping.inputKey == 0xFFFFu) {
        return std::nullopt;
    }
    std::uint8_t modifiers = keybind::ModifierFlags::None;
    if (mapping.modifier != RE::ControlMap::kInvalid && mapping.modifier != 0xFFFFu) {
        modifiers = keybind::scanners::modifierFlagFromScanCode(mapping.modifier);
    }

    if (devIdx == static_cast<std::size_t>(RE::INPUT_DEVICES::kKeyboard)) {
        if (mapping.inputKey == 0 || mapping.inputKey >= 256u) {
            return std::nullopt;
        }
        return keybind::KeyCombo{
            .device = keybind::InputDevice::Keyboard,
            .dxScanCode = mapping.inputKey,
            .modifiers = modifiers,
        };
    }
    if (devIdx == static_cast<std::size_t>(RE::INPUT_DEVICES::kMouse)) {
        const std::uint32_t scanCode = 256u + mapping.inputKey;
        if (scanCode > 265u) {
            return std::nullopt;
        }
        return keybind::KeyCombo{
            .device = keybind::InputDevice::Mouse,
            .dxScanCode = scanCode,
            .modifiers = modifiers,
        };
    }
    if (devIdx == static_cast<std::size_t>(RE::INPUT_DEVICES::kGamepad)) {
        const auto scanCode = mapGamepadMaskToScanCode(mapping.inputKey);
        if (!scanCode) {
            return std::nullopt;
        }
        return keybind::KeyCombo{
            .device = keybind::InputDevice::Gamepad,
            .dxScanCode = *scanCode,
            .modifiers = keybind::ModifierFlags::None,
        };
    }
    return std::nullopt;
}

}  // namespace

keybind::scanners::PassiveScanEnvironment makeSkyrimPassiveScanEnvironment() {
    keybind::scanners::PassiveScanEnvironment env;

    std::array<wchar_t, 32768> exePath{};
    const DWORD len = GetModuleFileNameW(
        nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (len > 0 && len < exePath.size()) {
        env.gameRootDir = std::filesystem::path(exePath.data(), exePath.data() + len).parent_path();
        env.dataDir = env.gameRootDir / L"Data";
    } else {
        env.dataDir = std::filesystem::path("Data");
    }

    if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
        const auto* mods = dataHandler->GetLoadedMods();
        const auto modCount = dataHandler->GetLoadedModCount();
        if (mods) {
            for (std::uint8_t i = 0; i < modCount; ++i) {
                if (mods[i] && !mods[i]->GetFilename().empty()) {
                    env.activePlugins.insert(
                        keybind::scanners::toLowerAscii(mods[i]->GetFilename()));
                }
            }
        }
        const auto* lightMods = dataHandler->GetLoadedLightMods();
        const auto lightCount = dataHandler->GetLoadedLightModCount();
        if (lightMods) {
            for (std::uint16_t i = 0; i < lightCount; ++i) {
                if (lightMods[i] && !lightMods[i]->GetFilename().empty()) {
                    env.activePlugins.insert(
                        keybind::scanners::toLowerAscii(lightMods[i]->GetFilename()));
                }
            }
        }
    }

    return env;
}

std::vector<keybind::KeyBindingEntry> scanSkyrimControlMap() {
    std::vector<keybind::KeyBindingEntry> entries;
    auto* controlMap = RE::ControlMap::GetSingleton();
    if (!controlMap) {
        return entries;
    }

    const auto contexts = buildControlMapContextList();
    for (const auto& ctx : contexts) {
        const auto* inputCtx = controlMap->controlMap[ctx.index];
        if (!inputCtx) {
            continue;
        }
        const auto deviceMappings = inputCtx->GetDeviceMappings();
        for (std::size_t devIdx = 0; devIdx < deviceMappings.size() && devIdx < 3; ++devIdx) {
            for (const auto& mapping : deviceMappings[devIdx]) {
                if (mapping.eventID.empty()) {
                    continue;
                }
                const auto combo = translateMapping(devIdx, mapping);
                if (!combo || !combo->isBound()) {
                    continue;
                }
                const std::string eventName(mapping.eventID.c_str());
                entries.push_back(keybind::KeyBindingEntry{
                    .id = "vanilla:" + std::to_string(ctx.index) + ":" + std::to_string(devIdx) +
                          ":" + eventName,
                    .modName = "Skyrim",
                    .actionName = eventName,
                    .key = *combo,
                    .source = keybind::KeySourceType::VanillaControl,
                    .confidence = keybind::ConfidenceLevel::Exact,
                    .scope = ctx.scope,
                    .configPath = std::string("ControlMap (") + ctx.name + ")",
                    .configKey = eventName,
                    .disabled = false,
                });
            }
        }
    }
    return entries;
}

keybind::api::InterfaceV1* probeKeybindInspectorApi(
    const SKSE::MessagingInterface* messaging) noexcept {
    if (!messaging) {
        return nullptr;
    }
    keybind::api::InterfaceExchange exchange{};
    exchange.requestedVersion = keybind::api::kInterfaceVersion1;
    const bool dispatched = messaging->Dispatch(
        keybind::api::kMessageRequestInterface,
        &exchange,
        sizeof(exchange),
        keybind::api::kPluginName);
    if (!dispatched || !exchange.interfaceV1) {
        return nullptr;
    }
    if (exchange.interfaceV1->version < keybind::api::kInterfaceVersion1 ||
        exchange.interfaceV1->structSize < sizeof(keybind::api::InterfaceV1)) {
        return nullptr;
    }
    return exchange.interfaceV1;
}

}  // namespace stui::integrations
