#include "integrations/SLOArousedProvider.h"

#include <RE/Skyrim.h>
#include <Windows.h>

#include <cmath>
#include <string>

namespace stui::integrations {
namespace {

RE::Actor* resolveSkyrimActor(std::uint32_t actorFormId) {
    if (actorFormId == 0) return nullptr;
    return actorFormId == 0x00000014u
        ? static_cast<RE::Actor*>(RE::PlayerCharacter::GetSingleton())
        : RE::TESForm::LookupByID<RE::Actor>(actorFormId);
}

}  // namespace

bool SkyrimSloArousedProvider::probe() noexcept {
    m_available.store(false, std::memory_order_release);
    m_supportsDynamicEffects.store(false, std::memory_order_release);
    m_interfaceVersion.store(0, std::memory_order_release);
    m_modVersion.store(0, std::memory_order_release);
    m_getArousal = nullptr;
    m_addLinearEffect = nullptr;
    m_setDynamicEffect = nullptr;
    m_clearDynamicEffect = nullptr;
    m_hasDynamicEffect = nullptr;

    const HMODULE module = GetModuleHandleW(L"SexlabArousedNG.dll");
    if (!module) {
        return false;
    }

    const auto getInterfaceVersion = reinterpret_cast<GetVersionFn>(
        GetProcAddress(module, "SLA_GetInterfaceVersion"));
    const auto getVersion = reinterpret_cast<GetVersionFn>(
        GetProcAddress(module, "SLA_GetVersion"));
    const auto getArousal = reinterpret_cast<GetArousalFn>(
        GetProcAddress(module, "SLA_GetArousal"));

    if (!getInterfaceVersion || !getArousal) {
        return false;
    }

    std::uint32_t ifaceVersion = 0;
    std::uint32_t dllVersion = 0;
    try {
        ifaceVersion = getInterfaceVersion();
        if (getVersion) {
            dllVersion = getVersion();
        }
    } catch (...) {
        return false;
    }

    if (ifaceVersion < kMinimumInterfaceVersion) {
        return false;
    }

    const auto addLinearEffect = reinterpret_cast<AddLinearEffectFn>(
        GetProcAddress(module, "SLA_AddLinearEffect"));
    const auto setDynamicEffect = reinterpret_cast<SetDynamicEffectFn>(
        GetProcAddress(module, "SLA_SetDynamicEffect"));
    const auto clearDynamicEffect = reinterpret_cast<ClearDynamicEffectFn>(
        GetProcAddress(module, "SLA_ClearDynamicEffect"));
    const auto hasDynamicEffect = reinterpret_cast<HasDynamicEffectFn>(
        GetProcAddress(module, "SLA_HasDynamicEffect"));

    m_getArousal = getArousal;
    if (addLinearEffect && setDynamicEffect && clearDynamicEffect && hasDynamicEffect) {
        m_addLinearEffect = addLinearEffect;
        m_setDynamicEffect = setDynamicEffect;
        m_clearDynamicEffect = clearDynamicEffect;
        m_hasDynamicEffect = hasDynamicEffect;
        m_supportsDynamicEffects.store(true, std::memory_order_release);
    }
    m_interfaceVersion.store(ifaceVersion, std::memory_order_release);
    m_modVersion.store(dllVersion, std::memory_order_release);
    m_available.store(true, std::memory_order_release);
    return true;
}

bool SkyrimSloArousedProvider::isAvailable() const noexcept {
    return m_available.load(std::memory_order_acquire);
}

bool SkyrimSloArousedProvider::supportsDynamicEffects() const noexcept {
    return isAvailable() && m_supportsDynamicEffects.load(std::memory_order_acquire);
}

std::uint32_t SkyrimSloArousedProvider::interfaceVersion() const noexcept {
    return m_interfaceVersion.load(std::memory_order_acquire);
}

std::uint32_t SkyrimSloArousedProvider::modVersion() const noexcept {
    return m_modVersion.load(std::memory_order_acquire);
}

std::optional<float> SkyrimSloArousedProvider::getArousal(std::uint32_t actorFormId) const {
    if (!isAvailable() || !m_getArousal || actorFormId == 0) {
        return std::nullopt;
    }

    auto* actor = resolveSkyrimActor(actorFormId);
    if (!actor) {
        return std::nullopt;
    }

    try {
        const float arousal = m_getArousal(actor);
        if (!std::isfinite(arousal)) {
            return std::nullopt;
        }
        return arousal;
    } catch (...) {
        return std::nullopt;
    }
}

void SkyrimSloArousedProvider::setLinearEffect(
    std::uint32_t actorFormId,
    std::string_view effectId,
    float ratePerHour,
    float cap) const {
    if (!supportsDynamicEffects() || effectId.empty()) return;
    if (!std::isfinite(ratePerHour) || !std::isfinite(cap) || ratePerHour <= 0.0F) {
        clearDynamicEffect(actorFormId, effectId);
        return;
    }

    auto* actor = resolveSkyrimActor(actorFormId);
    if (!actor) return;

    const std::string id(effectId);
    try {
        constexpr std::int32_t kFuncLinear = 2;
        if (m_hasDynamicEffect(actor, id.c_str())) {
            // initialValue == 0 preserves the current accumulated value while updating rate/cap.
            m_setDynamicEffect(actor, id.c_str(), 0.0F, kFuncLinear, ratePerHour * 24.0F, cap);
        } else {
            // Small non-zero start amount registers the linear ramp cleanly in SLO Aroused NG.
            m_addLinearEffect(actor, id.c_str(), 0.01F, ratePerHour, cap);
        }
    } catch (...) {}
}

void SkyrimSloArousedProvider::clearDynamicEffect(
    std::uint32_t actorFormId,
    std::string_view effectId) const {
    if (!supportsDynamicEffects() || effectId.empty()) return;
    auto* actor = resolveSkyrimActor(actorFormId);
    if (!actor) return;

    const std::string id(effectId);
    try {
        m_clearDynamicEffect(actor, id.c_str());
    } catch (...) {}
}

}  // namespace stui::integrations
