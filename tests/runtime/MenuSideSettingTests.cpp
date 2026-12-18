#include "runtime/MenuSideSetting.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

#include <nlohmann/json.hpp>

namespace {

void expect(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void menuSideDefaultsAndPersistsWithoutChangingOtherSettings() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUIMenuSideTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::MenuSideSetting setting(config);
    expect(setting.load(), "missing side should load");
    expect(setting.side() == stui::runtime::MenuSide::left, "default side should be left");
    expect(config->update([](nlohmann::json& json) -> stui::runtime::ConfigUpdateResult {
        json["hotkey"] = 67;
        return {};
    }).has_value(), "hotkey fixture should save");
    expect(setting.select(stui::runtime::MenuSide::right), "right side should save");
    stui::runtime::MenuSideSetting restored(config);
    expect(restored.load(), "saved side should load");
    expect(restored.side() == stui::runtime::MenuSide::right, "saved right side should restore");
    const auto json = config->read();
    expect(json && json->at("hotkey") == 67, "side save should preserve hotkey");
    std::filesystem::remove(path, ignored);
}

void invalidValueKeepsSafeDefault() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUIMenuSideInvalid.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::MenuSideSetting setting(config);
    expect(setting.select(stui::runtime::MenuSide::right), "right-side fixture should save");
    { std::ofstream output(path); output << R"({"menuSide":"center"})"; }
    expect(!setting.load(), "invalid value should report failure");
    expect(setting.side() == stui::runtime::MenuSide::left, "invalid value should keep left side");
    std::filesystem::remove(path, ignored);
}

void cameraOffsetsPersistIndependentlyAndRejectInvalidValues() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUICameraOffsetTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::MenuSideSetting setting(config);
    expect(setting.load(), "missing offsets should load");
    expect(setting.initialCameraOffset(stui::runtime::MenuSide::left) == 0.0F,
        "left offset should default to center");
    expect(setting.initialCameraOffset(stui::runtime::MenuSide::right) == 0.0F,
        "right offset should default to center");
    expect(setting.setInitialCameraOffset(stui::runtime::MenuSide::left, -0.08F),
        "left offset should save");
    expect(setting.setInitialCameraOffset(stui::runtime::MenuSide::right, 0.12F),
        "right offset should save");
    expect(setting.setInitialCameraPan(stui::runtime::MenuSide::left, {24.0F, -11.0F}),
        "left opening pan should save");
    expect(setting.setInitialCameraPan(stui::runtime::MenuSide::right, {-8.0F, 13.0F}),
        "right opening pan should save independently");
    expect(!setting.setInitialCameraPan(stui::runtime::MenuSide::left, {501.0F, 0.0F}),
        "out-of-range opening pan should be rejected");
    expect(!setting.setInitialCameraOffset(stui::runtime::MenuSide::left, 0.2F),
        "out-of-range offset should be rejected");
    stui::runtime::MenuSideSetting restored(config);
    expect(restored.load(), "valid saved offsets should load");
    expect(restored.initialCameraOffset(stui::runtime::MenuSide::left) == -0.08F,
        "left offset should restore independently");
    expect(restored.initialCameraOffset(stui::runtime::MenuSide::right) == 0.12F,
        "right offset should restore independently");
    expect(restored.initialCameraPan(stui::runtime::MenuSide::left) ==
        stui::runtime::CameraPanSetting{24.0F, -11.0F},
        "left opening pan should restore independently");
    expect(restored.initialCameraPan(stui::runtime::MenuSide::right) ==
        stui::runtime::CameraPanSetting{-8.0F, 13.0F},
        "right opening pan should restore independently");
    std::filesystem::remove(path, ignored);
}

void rememberCameraViewDefaultsTrueAndPersistsBoolean() {
    const auto path = std::filesystem::temp_directory_path() / "SlaveTatsUIRememberViewTests.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto config = std::make_shared<stui::runtime::PluginConfigFile>(path);
    stui::runtime::MenuSideSetting setting(config);
    expect(setting.load(), "missing rememberCameraView should load with default");
    expect(setting.rememberCameraView(), "rememberCameraView should default to true");
    expect(setting.setRememberCameraView(false), "setting rememberCameraView to false should save");
    expect(!setting.rememberCameraView(), "rememberCameraView getter should update");

    stui::runtime::MenuSideSetting restored(config);
    expect(restored.load() && !restored.rememberCameraView(),
        "saved rememberCameraView=false should restore");

    { std::ofstream output(path); output << R"({"rememberCameraView":"yes"})"; }
    expect(!restored.load() && restored.rememberCameraView(),
        "non-boolean rememberCameraView should fail load and fall back to true");
    std::filesystem::remove(path, ignored);
}

}  // namespace

int main() {
    try {
        menuSideDefaultsAndPersistsWithoutChangingOtherSettings();
        invalidValueKeepsSafeDefault();
        cameraOffsetsPersistIndependentlyAndRejectInvalidValues();
        rememberCameraViewDefaultsTrueAndPersistsBoolean();
        std::cout << "PASS menu side setting\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
    return 0;
}
