#include "runtime/ThumbnailTierSetting.h"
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
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUIThumbnailTierTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::ThumbnailTierSetting setting(config);
    expect(setting.load() && setting.automatic() && !setting.manualTier(),
        "missing tier defaults to automatic");
    expect(config->update([](nlohmann::json& value) -> stui::runtime::ConfigUpdateResult {
        value["hotkey"] = 67;
        value["tattoosPerRow"] = 6;
        value["thumbnailDiskCacheLimitMiB"] = 512;
        value["favorites"] = {"keep"};
        return {};
    }).has_value(), "fixture should save");
    for (const auto tier : {64U, 128U, 192U, 256U, 320U, 384U, 448U, 512U}) {
        expect(setting.selectManual(tier), "approved tier should save");
        stui::runtime::ThumbnailTierSetting restored(config);
        expect(restored.load() && restored.manualTier() == tier,
            "saved manual tier should restore");
    }
    expect(setting.selectAutomatic(), "automatic should save");
    stui::runtime::ThumbnailTierSetting automatic(config);
    expect(automatic.load() && automatic.automatic(), "automatic should restore");
    const auto saved = config->read();
    expect(saved && saved->at("hotkey") == 67 && saved->at("tattoosPerRow") == 6 &&
        saved->at("thumbnailDiskCacheLimitMiB") == 512 &&
        saved->at("favorites") == nlohmann::json({"keep"}),
        "save preserves other settings");
    for (const auto invalid : {0U, 96U, 200U, 768U, 1024U}) {
        expect(setting.selectManual(256), "fixture should select manual");
        expect(!setting.selectManual(invalid) && setting.manualTier() == 256,
            "invalid selections must preserve applied value");
    }
    for (const auto* invalid : {"true", "null", "\"512\"", "512.0", "\"auto\"", "96", "{}"}) {
        expect(setting.selectManual(384), "fixture should select nondefault");
        { std::ofstream output(path); output << "{\"thumbnailTier\":" << invalid << "}"; }
        expect(!setting.load() && setting.automatic(),
            "invalid config must fall back to automatic");
    }
    { std::ofstream output(path); output << "broken"; }
    expect(!setting.selectManual(256) && setting.automatic(),
        "failed save must preserve the previous value");
    expect(!setting.load() && setting.automatic(), "broken config defaults safely");
    stui::runtime::ThumbnailTierSetting unavailable(nullptr);
    expect(!unavailable.load() && !unavailable.selectManual(256) &&
        !unavailable.selectAutomatic() && unavailable.automatic(),
        "unavailable config stays safely at automatic");
    std::filesystem::remove(path, ignored);
}
}

int main() {
    try { settingsValidateAndPreserveOtherKeys(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "PASS thumbnail tier setting\n";
}
