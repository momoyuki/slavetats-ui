#include "runtime/TattoosPerRowSetting.h"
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

void settingsValidateAndPreserveOtherKeys() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUITattoosPerRowTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::TattoosPerRowSetting setting(config);
    expect(setting.load() && setting.count() == 4, "missing count defaults to 4");
    expect(config->update([](nlohmann::json& value) -> stui::runtime::ConfigUpdateResult {
        value["hotkey"] = 67;
        value["menuSide"] = "right";
        value["favorites"] = {"keep"};
        value["loadouts"] = {"keep"};
        value["thumbnailDiskCacheLimitMiB"] = 512;
        return {};
    }).has_value(), "fixture should save");
    for (const auto count : {3U, 4U, 8U}) {
        expect(setting.select(count), "approved count should save");
        stui::runtime::TattoosPerRowSetting restored(config);
        expect(restored.load() && restored.count() == count, "saved count should restore");
    }
    expect(setting.select(4), "reset to default should save");
    const auto saved = config->read();
    expect(saved && saved->at("hotkey") == 67 && saved->at("menuSide") == "right" &&
        saved->at("favorites") == nlohmann::json({"keep"}) &&
        saved->at("loadouts") == nlohmann::json({"keep"}) &&
        saved->at("thumbnailDiskCacheLimitMiB") == 512,
        "save preserves other settings");
    for (const auto invalid : {0U, 2U, 9U, 1U, 99U, 4294967295U}) {
        expect(!setting.select(invalid) && setting.count() == 4,
            "invalid selections must preserve applied value");
    }
    for (const auto* invalid : {"true", "null", "\"4\"", "4.0", "-3", "0", "2", "9",
             "4294967552", "18446744073709551615", "{}", "[]"}) {
        expect(setting.select(6), "fixture should select nondefault");
        { std::ofstream output(path); output << "{\"tattoosPerRow\":" << invalid << "}"; }
        expect(!setting.load() && setting.count() == 4,
            "invalid config must fall back to default without conversion overflow");
    }
    { std::ofstream output(path); output << "broken"; }
    expect(!setting.select(6) && setting.count() == 4,
        "failed save must preserve the previous value");
    expect(!setting.load() && setting.count() == 4, "broken config defaults safely");
    stui::runtime::TattoosPerRowSetting unavailable(nullptr);
    expect(!unavailable.load() && !unavailable.select(3) && unavailable.count() == 4,
        "unavailable config stays safely at default");
    std::filesystem::remove(path, ignored);
}
}

int main() {
    try { settingsValidateAndPreserveOtherKeys(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "PASS tattoos per row setting\n";
}
