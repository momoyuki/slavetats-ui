#include "runtime/ThumbnailCacheSetting.h"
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
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUICacheLimitTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::ThumbnailCacheSetting setting(config);
    expect(setting.load() && setting.automatic() && setting.limitMiB() == 256,
        "missing limit defaults to automatic (display default 256)");
    expect(config->update([](nlohmann::json& value) -> stui::runtime::ConfigUpdateResult {
        value["hotkey"] = 67;
        value["menuSide"] = "right";
        value["favorites"] = {"keep"};
        return {};
    }).has_value(), "fixture should save");
    for (const auto limit : {128U, 256U, 512U, 1024U, 2048U, 4096U}) {
        expect(setting.select(limit), "approved limit should save");
        stui::runtime::ThumbnailCacheSetting restored(config);
        expect(restored.load() && restored.manualLimitMiB() == limit,
            "saved manual limit should restore");
    }
    expect(setting.selectAutomatic() && setting.automatic(), "automatic should save");
    stui::runtime::ThumbnailCacheSetting automatic(config);
    expect(automatic.load() && automatic.automatic(), "automatic should restore");
    const auto saved = config->read();
    expect(saved && saved->at("hotkey") == 67 && saved->at("menuSide") == "right" &&
        saved->at("favorites") == nlohmann::json({"keep"}), "save preserves other settings");
    expect(setting.select(1536) && setting.manualLimitMiB() == 1536,
        "extended limit above 1024 should save for manual override");
    expect(setting.select(256), "reset after extended should save");
    for (const auto invalid : {0U, 127U, 255U, 257U, 2000U, 4224U, 4294967295U}) {
        expect(!setting.select(invalid) && setting.manualLimitMiB() == 256,
            "invalid selections must preserve applied value");
    }
    for (const auto* invalid : {"true", "null", "\"512\"", "512.0", "-128", "0", "257",
             "4294967552", "18446744073709551615", "{}", "[]"}) {
        expect(setting.select(512), "fixture should select nondefault");
        { std::ofstream output(path); output << "{\"thumbnailDiskCacheLimitMiB\":" << invalid << "}"; }
        expect(!setting.load() && setting.automatic(),
            "invalid config must fall back to automatic without conversion overflow");
    }
    { std::ofstream output(path); output << "broken"; }
    expect(!setting.select(512) && setting.automatic(),
        "failed save must preserve the previous value");
    expect(!setting.load() && setting.automatic(), "broken config defaults safely");
    stui::runtime::ThumbnailCacheSetting unavailable(nullptr);
    expect(!unavailable.load() && !unavailable.select(128) &&
        !unavailable.selectAutomatic() && unavailable.automatic(),
        "unavailable config stays safely at automatic");
    std::filesystem::remove(path, ignored);
}
}
int main() {
    try { settingsValidateAndPreserveOtherKeys(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "PASS thumbnail cache setting\n";
}
