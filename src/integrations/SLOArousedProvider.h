#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string_view>

namespace RE {
class Actor;
}

namespace stui::integrations {

class IArousalProvider {
public:
    virtual ~IArousalProvider() = default;

    [[nodiscard]] virtual bool isAvailable() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t interfaceVersion() const noexcept { return 0; }
    [[nodiscard]] virtual std::uint32_t modVersion() const noexcept { return 0; }
    [[nodiscard]] virtual std::optional<float> getArousal(std::uint32_t actorFormId) const = 0;
    [[nodiscard]] virtual bool supportsDynamicEffects() const noexcept { return false; }
    virtual void setLinearEffect(
        std::uint32_t, std::string_view, float, float) const {}
    virtual void clearDynamicEffect(
        std::uint32_t, std::string_view) const {}
};

// Optional dynamic binding to SexlabArousedNG.dll (SLO Aroused NG native C++ API).
// Never links against SexlabArousedNG; degrades cleanly to unavailable when absent.
class SkyrimSloArousedProvider final : public IArousalProvider {
public:
    static constexpr std::uint32_t kMinimumInterfaceVersion = 10000u;

    // Resolves SexlabArousedNG.dll exports via GetModuleHandleW + GetProcAddress.
    // Call once after all SKSE plugins are loaded (kPostPostLoad / kDataLoaded).
    bool probe() noexcept;

    [[nodiscard]] bool isAvailable() const noexcept override;
    [[nodiscard]] std::uint32_t interfaceVersion() const noexcept override;
    [[nodiscard]] std::uint32_t modVersion() const noexcept override;
    [[nodiscard]] std::optional<float> getArousal(std::uint32_t actorFormId) const override;
    [[nodiscard]] bool supportsDynamicEffects() const noexcept override;
    void setLinearEffect(
        std::uint32_t actorFormId,
        std::string_view effectId,
        float ratePerHour,
        float cap) const override;
    void clearDynamicEffect(
        std::uint32_t actorFormId,
        std::string_view effectId) const override;

private:
    using GetVersionFn = std::uint32_t (*)();
    using GetArousalFn = float (*)(RE::Actor*);
    using AddLinearEffectFn = void (*)(RE::Actor*, const char*, float, float, float);
    using SetDynamicEffectFn = void (*)(RE::Actor*, const char*, float, std::int32_t, float, float);
    using ClearDynamicEffectFn = void (*)(RE::Actor*, const char*);
    using HasDynamicEffectFn = bool (*)(RE::Actor*, const char*);

    std::atomic_bool m_available{};
    std::atomic_bool m_supportsDynamicEffects{};
    std::atomic<std::uint32_t> m_interfaceVersion{};
    std::atomic<std::uint32_t> m_modVersion{};
    GetArousalFn m_getArousal{};
    AddLinearEffectFn m_addLinearEffect{};
    SetDynamicEffectFn m_setDynamicEffect{};
    ClearDynamicEffectFn m_clearDynamicEffect{};
    HasDynamicEffectFn m_hasDynamicEffect{};
};

}  // namespace stui::integrations
