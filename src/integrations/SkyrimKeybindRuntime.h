#pragma once

#include "KeybindInspectorAPI.h"
#include "integrations/KeybindConflictBridge.h"
#include "keybind/KeybindModels.h"
#include "keybind/scanners/ScannerCommon.h"

#include <vector>

namespace SKSE {
class MessagingInterface;
}

namespace stui::integrations {

// Builds a PassiveScanEnvironment rooted at the running Skyrim process directory
// and populated with the active ESP/ESL/ESM load order from TESDataHandler.
[[nodiscard]] keybind::scanners::PassiveScanEnvironment makeSkyrimPassiveScanEnvironment();

// Reads RE::ControlMap across SE 1.5.97, AE 1.6.x, and 1.7.x contexts.
[[nodiscard]] std::vector<keybind::KeyBindingEntry> scanSkyrimControlMap();

// Probes KeybindInspector.dll for InterfaceV1 via SKSE::MessagingInterface ('KBI1').
[[nodiscard]] keybind::api::InterfaceV1* probeKeybindInspectorApi(
    const SKSE::MessagingInterface* messaging) noexcept;

}  // namespace stui::integrations
