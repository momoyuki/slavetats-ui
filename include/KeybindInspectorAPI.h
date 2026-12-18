#pragma once

#include <cstdint>
#include <type_traits>

namespace keybind::api {

inline constexpr const char* kPluginName = "KeybindInspector";
inline constexpr std::uint32_t kInterfaceVersion1 = 1u;
inline constexpr std::uint32_t kMessageRequestInterface = 0x4B424931u;  // 'KBI1'

enum class Device : std::uint8_t {
    Keyboard = 0,
    Mouse = 1,
    Gamepad = 2,
};

enum ModifierBits : std::uint8_t {
    None = 0,
    Shift = 1u << 0,
    Ctrl = 1u << 1,
    Alt = 1u << 2,
};

enum class SourceType : std::uint8_t {
    VanillaControl = 0,
    McmHelper = 1,
    SkyUiMcm = 2,
    PapyrusRegisterKey = 3,
    SkseMenuFramework = 4,
    SksePluginKnown = 5,
    SksePluginHeuristic = 6,
    DirectApi = 7,
};

enum class Confidence : std::uint8_t {
    Exact = 0,
    High = 1,
    Heuristic = 2,
};

enum class ContextScope : std::uint8_t {
    Gameplay = 0,
    MenuOnly = 1,
    Global = 2,
};

enum class ConflictSeverity : std::uint8_t {
    None = 0,
    SameModOrIgnored = 1,
    Possible = 2,
    VanillaOverlap = 3,
    Critical = 4,
};

struct KeySpec {
    std::uint8_t device{static_cast<std::uint8_t>(Device::Keyboard)};
    std::uint8_t modifiers{ModifierBits::None};
    std::uint16_t reserved{0};
    std::uint32_t dxScanCode{0};
};

static_assert(sizeof(KeySpec) == 8);
static_assert(std::is_trivially_copyable_v<KeySpec>);
static_assert(std::is_standard_layout_v<KeySpec>);

struct ConflictRecord {
    KeySpec key{};
    std::uint8_t source{static_cast<std::uint8_t>(SourceType::SksePluginHeuristic)};
    std::uint8_t confidence{static_cast<std::uint8_t>(Confidence::Heuristic)};
    std::uint8_t scope{static_cast<std::uint8_t>(ContextScope::Gameplay)};
    std::uint8_t severity{static_cast<std::uint8_t>(ConflictSeverity::None)};
    char modName[96]{};
    char actionName[128]{};
    char configPath[260]{};
};

static_assert(sizeof(ConflictRecord) == 496);
static_assert(std::is_trivially_copyable_v<ConflictRecord>);
static_assert(std::is_standard_layout_v<ConflictRecord>);

struct RegisterBindingRequest {
    const char* bindingId{nullptr};
    const char* modName{nullptr};
    const char* actionName{nullptr};
    KeySpec key{};
    std::uint8_t scope{static_cast<std::uint8_t>(ContextScope::Gameplay)};
};

static_assert(std::is_trivially_copyable_v<RegisterBindingRequest>);
static_assert(std::is_standard_layout_v<RegisterBindingRequest>);

struct InterfaceV1 {
    std::uint32_t version{kInterfaceVersion1};
    std::uint32_t structSize{sizeof(InterfaceV1)};

    std::uint32_t (*queryConflicts)(
        KeySpec key,
        std::uint8_t scope,
        const char* excludeModName,
        ConflictRecord* outBuffer,
        std::uint32_t capacity){nullptr};

    std::uint8_t (*getHighestSeverity)(
        KeySpec key,
        std::uint8_t scope,
        const char* excludeModName){nullptr};

    std::uint32_t (*getFreeKeys)(
        std::uint8_t device,
        std::uint8_t scope,
        std::uint32_t* outDxScanCodes,
        std::uint32_t capacity){nullptr};

    bool (*registerModBinding)(const RegisterBindingRequest* request){nullptr};
    bool (*unregisterModBinding)(const char* bindingId){nullptr};
    std::uint64_t (*getSnapshotGeneration)(){nullptr};
};

static_assert(std::is_trivially_copyable_v<InterfaceV1>);
static_assert(std::is_standard_layout_v<InterfaceV1>);

struct InterfaceExchange {
    std::uint32_t requestedVersion{kInterfaceVersion1};
    InterfaceV1* interfaceV1{nullptr};
};

static_assert(std::is_trivially_copyable_v<InterfaceExchange>);
static_assert(std::is_standard_layout_v<InterfaceExchange>);

}  // namespace keybind::api
