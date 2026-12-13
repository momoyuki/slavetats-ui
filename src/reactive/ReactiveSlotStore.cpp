#include "reactive/ReactiveSlotStore.h"

#include "reactive/ReactiveTattooEvaluator.h"

#include <nlohmann/json.hpp>
#include <utility>

namespace stui::reactive {
namespace {

using Json = nlohmann::json;

bool isValidArea(int area) noexcept {
    return area >= static_cast<int>(core::TattooArea::body) &&
        area <= static_cast<int>(core::TattooArea::feet);
}

bool isValidKey(const ReactiveSlotKey& key) noexcept {
    return isValidArea(static_cast<int>(key.area)) && key.slot >= 0 && key.slot < 64;
}

bool isValidBinding(const ReactiveTattooBinding& binding) noexcept {
    return !binding.name.empty() && !binding.texturePath.empty() &&
        binding.domain.size() <= 128 && binding.section.size() <= 256 &&
        binding.name.size() <= 256 && binding.texturePath.size() <= 512;
}

}  // namespace

std::optional<ReactiveSlotRule> ReactiveSlotStore::find(ReactiveSlotKey key) const {
    std::scoped_lock lock(m_mutex);
    const auto it = m_rules.find(key);
    return it == m_rules.end() ? std::nullopt : std::optional(it->second);
}

std::vector<ReactiveSlotRule> ReactiveSlotStore::enabledRules() const {
    std::scoped_lock lock(m_mutex);
    std::vector<ReactiveSlotRule> result;
    result.reserve(m_rules.size());
    for (const auto& [key, rule] : m_rules) {
        if (rule.profile.enabled) {
            result.push_back(rule);
        }
    }
    return result;
}

std::size_t ReactiveSlotStore::enabledCount() const {
    std::scoped_lock lock(m_mutex);
    std::size_t count = 0;
    for (const auto& [key, rule] : m_rules) {
        if (rule.profile.enabled) ++count;
    }
    return count;
}

std::size_t ReactiveSlotStore::size() const {
    std::scoped_lock lock(m_mutex);
    return m_rules.size();
}

bool ReactiveSlotStore::upsert(ReactiveSlotRule rule) {
    if (!isValidKey(rule.key) || !isValidBinding(rule.binding)) {
        return false;
    }
    if (rule.binding.domain.empty()) {
        rule.binding.domain = "default";
    }
    rule.profile = sanitizeReactiveProfile(rule.profile);
    std::scoped_lock lock(m_mutex);
    if (!m_rules.contains(rule.key) && m_rules.size() >= kMaxReactiveSlotRules) {
        return false;
    }
    m_rules.insert_or_assign(rule.key, std::move(rule));
    return true;
}

bool ReactiveSlotStore::remove(ReactiveSlotKey key) {
    std::scoped_lock lock(m_mutex);
    return m_rules.erase(key) > 0;
}

void ReactiveSlotStore::clear() {
    std::scoped_lock lock(m_mutex);
    m_rules.clear();
}

std::string ReactiveSlotStore::serialize() const {
    std::scoped_lock lock(m_mutex);
    Json root;
    root["version"] = 1;
    Json rules = Json::array();
    for (const auto& [key, rule] : m_rules) {
        Json item;
        item["area"] = static_cast<int>(key.area);
        item["slot"] = key.slot;
        item["domain"] = rule.binding.domain;
        item["section"] = rule.binding.section;
        item["name"] = rule.binding.name;
        item["texture"] = rule.binding.texturePath;
        item["enabled"] = rule.profile.enabled;
        item["minArousal"] = rule.profile.minArousal;
        item["maxArousal"] = rule.profile.maxArousal;
        item["arousalPerHour"] = rule.profile.arousalPerHour;
        item["affectGlow"] = rule.profile.affectGlow;
        item["lowGlowColor"] = rule.profile.lowGlowColor;
        item["highGlowColor"] = rule.profile.highGlowColor;
        item["lowEmissiveMult"] = rule.profile.lowEmissiveMult;
        item["highEmissiveMult"] = rule.profile.highEmissiveMult;
        item["affectAlpha"] = rule.profile.affectAlpha;
        item["lowAlpha"] = rule.profile.lowAlpha;
        item["highAlpha"] = rule.profile.highAlpha;
        item["affectColor"] = rule.profile.affectColor;
        item["lowColor"] = rule.profile.lowColor;
        item["highColor"] = rule.profile.highColor;
        rules.push_back(std::move(item));
    }
    root["rules"] = std::move(rules);
    return root.dump();
}

bool ReactiveSlotStore::deserialize(std::string_view payload) {
    if (payload.empty() || payload.size() > kMaxSerializedBytes) {
        return false;
    }
    const auto root = Json::parse(payload.begin(), payload.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }
    if (!root.contains("version") || !root.at("version").is_number_integer() ||
        root.at("version").get<int>() != 1) {
        return false;
    }
    if (!root.contains("rules") || !root.at("rules").is_array()) {
        return false;
    }

    std::map<ReactiveSlotKey, ReactiveSlotRule> parsed;
    for (const auto& item : root.at("rules")) {
        if (parsed.size() >= kMaxReactiveSlotRules) break;
        if (!item.is_object()) continue;
        if (!item.contains("area") || !item.at("area").is_number_integer() ||
            !item.contains("slot") || !item.at("slot").is_number_integer() ||
            !item.contains("name") || !item.at("name").is_string() ||
            !item.contains("texture") || !item.at("texture").is_string()) {
            continue;
        }
        const int areaInt = item.at("area").get<int>();
        if (!isValidArea(areaInt)) continue;

        ReactiveSlotRule rule{};
        rule.key = ReactiveSlotKey{
            .area = static_cast<core::TattooArea>(areaInt),
            .slot = item.at("slot").get<std::int32_t>(),
        };
        if (!isValidKey(rule.key)) continue;

        rule.binding = ReactiveTattooBinding{
            .domain = (item.contains("domain") && item.at("domain").is_string())
                ? item.at("domain").get<std::string>() : std::string("default"),
            .section = (item.contains("section") && item.at("section").is_string())
                ? item.at("section").get<std::string>() : std::string{},
            .name = item.at("name").get<std::string>(),
            .texturePath = item.at("texture").get<std::string>(),
        };
        if (rule.binding.domain.empty()) rule.binding.domain = "default";
        if (!isValidBinding(rule.binding)) continue;

        const auto readBool = [&](const char* field, bool fallback) {
            return (item.contains(field) && item.at(field).is_boolean())
                ? item.at(field).get<bool>() : fallback;
        };
        const auto readFloat = [&](const char* field, float fallback) {
            return (item.contains(field) && item.at(field).is_number())
                ? item.at(field).get<float>() : fallback;
        };
        const auto readInt = [&](const char* field, std::int32_t fallback) {
            return (item.contains(field) && item.at(field).is_number_integer())
                ? item.at(field).get<std::int32_t>() : fallback;
        };

        ReactiveTattooProfile profile{};
        profile.enabled = readBool("enabled", false);
        profile.minArousal = readFloat("minArousal", 40.0F);
        profile.maxArousal = readFloat("maxArousal", 100.0F);
        profile.arousalPerHour = readFloat("arousalPerHour", 0.0F);
        profile.affectGlow = readBool("affectGlow", true);
        profile.lowGlowColor = readInt("lowGlowColor", 0x000000);
        profile.highGlowColor = readInt("highGlowColor", kDefaultReactiveGlowColor);
        profile.lowEmissiveMult = readFloat("lowEmissiveMult", 0.0F);
        profile.highEmissiveMult = readFloat("highEmissiveMult", 1.5F);
        profile.affectAlpha = readBool("affectAlpha", false);
        profile.lowAlpha = readFloat("lowAlpha", 0.25F);
        profile.highAlpha = readFloat("highAlpha", 1.0F);
        profile.affectColor = readBool("affectColor", false);
        profile.lowColor = readInt("lowColor", 0x000000);
        profile.highColor = readInt("highColor", kDefaultReactiveGlowColor);
        rule.profile = sanitizeReactiveProfile(profile);

        parsed.insert_or_assign(rule.key, std::move(rule));
    }

    std::scoped_lock lock(m_mutex);
    m_rules = std::move(parsed);
    return true;
}

}  // namespace stui::reactive
