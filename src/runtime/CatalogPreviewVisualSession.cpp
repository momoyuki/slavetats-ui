#include "runtime/CatalogPreviewVisualSession.h"
#include "textures/TextureResolver.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>

namespace stui::runtime {
namespace {

std::optional<std::string> previewTexturePath(std::string_view path) {
    if (path.empty()) return std::string{};
    const auto normalized = textures::TextureResolver::normalize(path);
    if (!normalized) return std::nullopt;
    return std::string("textures\\actors\\character\\slavetats\\") + *normalized;
}

std::string describeSnapshotMismatch(
    const CatalogPreviewVisualSnapshot& expected,
    const CatalogPreviewVisualSnapshot& actual) {
    if (expected.diffuse != actual.diffuse) {
        return std::format("readback-mismatch(diffuse: expected='{}', actual='{}')",
            expected.diffuse, actual.diffuse);
    }
    if (expected.normal != actual.normal) {
        return std::format("readback-mismatch(normal: expected='{}', actual='{}')",
            expected.normal, actual.normal);
    }
    if (expected.glowTexture != actual.glowTexture) {
        return std::format("readback-mismatch(glowTexture: expected='{}', actual='{}')",
            expected.glowTexture, actual.glowTexture);
    }
    if (expected.tint != actual.tint) {
        return std::format("readback-mismatch(tint: expected=0x{:06X}, actual=0x{:06X})",
            expected.tint, actual.tint);
    }
    if (expected.alpha != actual.alpha) {
        return std::format("readback-mismatch(alpha: expected={:.4f}, actual={:.4f})",
            expected.alpha, actual.alpha);
    }
    if (expected.glow != actual.glow) {
        return std::format("readback-mismatch(glow: expected=0x{:06X}, actual=0x{:06X})",
            expected.glow, actual.glow);
    }
    if (expected.emissiveMult != actual.emissiveMult) {
        return std::format("readback-mismatch(emissiveMult: expected={:.4f}, actual={:.4f})",
            expected.emissiveMult, actual.emissiveMult);
    }
    if (expected.glossiness != actual.glossiness) {
        return std::format("readback-mismatch(glossiness: expected={:.4f}, actual={:.4f})",
            expected.glossiness, actual.glossiness);
    }
    if (expected.specularStrength != actual.specularStrength) {
        return std::format("readback-mismatch(specularStrength: expected={:.4f}, actual={:.4f})",
            expected.specularStrength, actual.specularStrength);
    }
    return "readback-mismatch(unknown)";
}

}  // namespace

CatalogPreviewVisualSession::CatalogPreviewVisualSession(
    CatalogPreviewVisualBindings bindings) :
    m_bindings(std::move(bindings)) {}

bool CatalogPreviewVisualSession::begin(const CatalogPreviewVisualContext& context) {
    if (m_context || !context.actorFormId || context.slot < 0 || !m_bindings.resolve ||
        !m_bindings.capture || !m_bindings.write) {
        return false;
    }

    const auto target = m_bindings.resolve(context);
    if (!target || !target->actor || !target->root || !target->geometry || !target->material) {
        return false;
    }
    const auto original = m_bindings.capture(*target);
    if (!original) {
        return false;
    }

    m_context = context;
    m_target = *target;
    m_original = *original;
    m_restorePending = false;
    return true;
}

std::optional<CatalogPreviewVisualTarget>
CatalogPreviewVisualSession::resolveStableTarget(
    const CatalogPreviewVisualContext& context) const {
    if (!m_context || !m_target || context != *m_context || !m_bindings.resolve) {
        return std::nullopt;
    }
    const auto current = m_bindings.resolve(context);
    if (!current || *current != *m_target) {
        return std::nullopt;
    }
    return current;
}

bool CatalogPreviewVisualSession::writeAndVerify(
    const CatalogPreviewVisualSnapshot& value) {
    if (!m_target || !m_bindings.write || !m_bindings.capture) {
        m_lastFailureReason = "bindings-unavailable";
        return false;
    }
    m_restorePending = true;
    if (!m_bindings.write(*m_target, value)) {
        m_lastFailureReason = "write-failed";
        return false;
    }
    const auto readback = m_bindings.capture(*m_target);
    if (!readback) {
        m_lastFailureReason = "readback-unavailable";
        return false;
    }
    if (*readback != value) {
        m_lastFailureReason = describeSnapshotMismatch(value, *readback);
        return false;
    }
    return true;
}

bool CatalogPreviewVisualSession::paint(
    const CatalogPreviewVisualContext& context,
    const core::TattooEntry& candidate) {
    m_lastFailureReason.clear();
    if (!resolveStableTarget(context)) {
        m_lastFailureReason = "target-changed";
        return false;
    }
    const auto diffuse = previewTexturePath(candidate.texturePath);
    if (!diffuse || diffuse->empty()) {
        m_lastFailureReason = "invalid-path(diffuse)";
        return false;
    }
    const auto normal = previewTexturePath(candidate.bump);
    if (!normal) {
        m_lastFailureReason = "invalid-path(bump)";
        return false;
    }
    const auto glowTexture = previewTexturePath(candidate.glowTexture);
    if (!glowTexture) {
        m_lastFailureReason = "invalid-path(glowTexture)";
        return false;
    }
    // Skyrim's BSLightingShaderMaterial / SKEE clamps shader glossiness (specularPower)
    // to at least 1.0. Normalizing the nonpersistent preview write to >= 1.0 prevents
    // readback verification mismatches on matte tattoos (glossiness == 0) while leaving
    // the persisted Save Tattoo candidate untouched.
    const float previewGlossiness = std::max(1.0F, candidate.glossiness);
    const CatalogPreviewVisualSnapshot desired{
        .diffuse = *diffuse,
        .normal = *normal,
        .glowTexture = *glowTexture,
        .tint = candidate.color,
        .alpha = candidate.alpha,
        .glow = candidate.glow,
        .emissiveMult = candidate.emissiveMult,
        .glossiness = previewGlossiness,
        .specularStrength = candidate.specularStrength,
    };
    // A concurrent overlay refresh can replace the visible material while Browse stays open.
    // Polling an unchanged preview should not issue another full SKEE write.
    if (m_restorePending && m_bindings.capture &&
        m_bindings.capture(*m_target) == desired) {
        return true;
    }
    return writeAndVerify(desired);
}

bool CatalogPreviewVisualSession::restore(const CatalogPreviewVisualContext& context) {
    if (!clear(context)) {
        return false;
    }
    m_context.reset();
    m_target.reset();
    m_original.reset();
    return true;
}

bool CatalogPreviewVisualSession::clear(const CatalogPreviewVisualContext& context) {
    m_lastFailureReason.clear();
    if (!m_original || !m_context || context != *m_context) {
        m_lastFailureReason = "session-inactive";
        return false;
    }
    if (m_restorePending) {
        if (!resolveStableTarget(context)) {
            m_lastFailureReason = "target-changed";
            return false;
        }
        if (!writeAndVerify(*m_original)) {
            return false;
        }
    }
    m_restorePending = false;
    return true;
}

bool CatalogPreviewVisualSession::restorePending() const noexcept {
    return m_restorePending;
}

std::string_view CatalogPreviewVisualSession::lastFailureReason() const noexcept {
    return m_lastFailureReason;
}

bool CatalogPreviewVisualSession::targetStillStable(
    const CatalogPreviewVisualContext& context) const {
    return resolveStableTarget(context).has_value();
}

void CatalogPreviewVisualSession::invalidate() noexcept {
    m_context.reset();
    m_target.reset();
    m_original.reset();
    m_restorePending = false;
    m_lastFailureReason.clear();
}

}  // namespace stui::runtime
