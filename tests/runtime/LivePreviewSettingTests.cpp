#include "runtime/LivePreviewSetting.h"
#include "runtime/PluginConfigFile.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void livePreviewPersistsAndRejectsInvalidConfiguration() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUILivePreviewTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::LivePreviewSetting setting(config);
    expect(setting.load() && setting.enabled(), "missing preference defaults to enabled");
    expect(config->update([](nlohmann::json& value) -> stui::runtime::ConfigUpdateResult {
        value["hotkey"] = 67;
        value["menuSide"] = "right";
        value["favorites"] = {"keep"};
        return {};
    }).has_value(), "fixture should save");
    for (const bool enabled : {false, true}) {
        expect(setting.select(enabled), "selection should save");
        stui::runtime::LivePreviewSetting restored(config);
        expect(restored.load() && restored.enabled() == enabled,
            "live preview restores after restart");
    }
    const auto saved = config->read();
    expect(saved && saved->at("hotkey") == 67 && saved->at("menuSide") == "right" &&
        saved->at("favorites") == nlohmann::json({"keep"}), "save preserves unrelated keys");
    for (const auto* invalid : {"null", "1", "\"true\"", "\"off\"", "{}", "[]"}) {
        expect(setting.select(true), "fixture selects enabled");
        { std::ofstream output(path); output << "{\"livePreviewEnabled\":" << invalid << "}"; }
        expect(!setting.load() && setting.enabled(),
            "invalid value falls back to enabled");
    }
    { std::ofstream output(path); output << "{}"; }
    expect(setting.select(false), "disabled should save");
    { std::ofstream output(path); output << "broken"; }
    expect(!setting.select(true) && !setting.enabled(),
        "failed save preserves displayed value");
    expect(!setting.load() && setting.enabled(), "malformed configuration defaults to enabled");
    stui::runtime::LivePreviewSetting unavailable(nullptr);
    expect(!unavailable.load() && !unavailable.select(false) && unavailable.enabled(),
        "unavailable store stays at enabled");
    std::filesystem::remove(path, ignored);
}
}
int main() {
    try { livePreviewPersistsAndRejectsInvalidConfiguration(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "PASS live preview setting\n";
}
