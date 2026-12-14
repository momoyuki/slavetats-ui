#include "repository/TattooSourceParser.h"

#include "repository/AsciiFold.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace stui::repository {
namespace {

using Json = nlohmann::json;

constexpr bool isAsciiWhitespace(const unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
}

std::string trimAsciiWhitespace(std::string_view value) {
    std::size_t first = 0;
    while (first < value.size() && isAsciiWhitespace(static_cast<unsigned char>(value[first]))) {
        ++first;
    }
    std::size_t last = value.size();
    while (last > first && isAsciiWhitespace(static_cast<unsigned char>(value[last - 1]))) {
        --last;
    }
    return std::string(value.substr(first, last - first));
}

bool isSafeDisplayLabel(std::string_view label) noexcept {
    if (label.empty() || label.find("##") != std::string_view::npos) {
        return false;
    }
    for (const unsigned char ch : label) {
        if (ch < 0x20 || ch == 0x7F) {
            return false;
        }
    }
    return true;
}

class TattooSourceSaxHandler final : public Json::json_sax_t {
public:
    TattooSourceSaxHandler(const TattooSourceFile& source, TattooSourceParseReport& report)
        : m_source(source), m_report(report) {}

    [[nodiscard]] bool rootInvalid() const noexcept { return m_rootInvalid; }
    [[nodiscard]] bool sawParseError() const noexcept { return m_parseError; }

    bool null() override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            rejectFieldValue();
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            return true;
        }
        return true;
    }

    bool boolean(const bool val) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            if (m_field == EntryField::inBsa) {
                m_entry.inBsa = val;
                m_field = EntryField::none;
            } else {
                rejectFieldValue();
            }
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            return true;
        }
        return true;
    }

    bool number_integer(const number_integer_t val) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            switch (m_field) {
            case EntryField::glow:
                if (val < std::numeric_limits<std::int32_t>::min() ||
                    val > std::numeric_limits<std::int32_t>::max()) {
                    setEntryError("field 'glow' is outside the supported range");
                } else {
                    m_entry.glow = static_cast<std::int32_t>(val);
                }
                m_field = EntryField::none;
                return true;
            case EntryField::inBsa:
                m_entry.inBsa = (val != 0);
                m_field = EntryField::none;
                return true;
            case EntryField::emissiveMult:
            case EntryField::glossiness:
            case EntryField::specularStrength:
                assignMaterialFloat(static_cast<double>(val));
                return true;
            default:
                rejectFieldValue();
                return true;
            }
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            return true;
        }
        return true;
    }

    bool number_unsigned(const number_unsigned_t val) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            switch (m_field) {
            case EntryField::glow:
                if (val > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
                    setEntryError("field 'glow' is outside the supported range");
                } else {
                    m_entry.glow = static_cast<std::int32_t>(val);
                }
                m_field = EntryField::none;
                return true;
            case EntryField::inBsa:
                m_entry.inBsa = (val != 0);
                m_field = EntryField::none;
                return true;
            case EntryField::emissiveMult:
            case EntryField::glossiness:
            case EntryField::specularStrength:
                assignMaterialFloat(static_cast<double>(val));
                return true;
            default:
                rejectFieldValue();
                return true;
            }
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            return true;
        }
        return true;
    }

    bool number_float(const number_float_t val, const string_t&) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            switch (m_field) {
            case EntryField::emissiveMult:
            case EntryField::glossiness:
            case EntryField::specularStrength:
                assignMaterialFloat(static_cast<double>(val));
                return true;
            default:
                rejectFieldValue();
                return true;
            }
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            return true;
        }
        return true;
    }

    bool string(string_t& val) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) return true;
        if (m_depth == 1) {
            recordNonObjectEntry();
            return true;
        }
        if (m_depth == 2) {
            switch (m_field) {
            case EntryField::name:
                m_entry.name = std::move(val);
                m_hasName = true;
                break;
            case EntryField::section:
                m_entry.section = std::move(val);
                m_hasSection = true;
                break;
            case EntryField::texture:
                m_entry.texturePath = std::move(val);
                m_hasTexture = true;
                break;
            case EntryField::area:
                m_entry.area = std::move(val);
                m_hasArea = true;
                break;
            case EntryField::domain:
                if (!val.empty()) {
                    m_entry.domain = std::move(val);
                } else {
                    m_entry.domain = "default";
                }
                break;
            case EntryField::credit:
                m_entry.credit = std::move(val);
                break;
            case EntryField::glowTexture:
                m_entry.glowTexture = std::move(val);
                break;
            case EntryField::bump:
                m_entry.bump = std::move(val);
                break;
            default:
                rejectFieldValue();
                return true;
            }
            m_field = EntryField::none;
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            if (m_optField == OptField::label) {
                m_optLabel = std::move(val);
                m_optHasLabel = true;
            } else if (m_optField == OptField::path) {
                m_optPath = std::move(val);
                m_optHasPath = true;
            } else {
                m_optFieldTypeInvalid = true;
            }
            m_optField = OptField::none;
            return true;
        }
        return true;
    }

    bool binary(binary_t&) override { return true; }

    bool start_object(std::size_t) override {
        if (m_depth == 0) {
            m_rootInvalid = true;
            return false;
        }
        if (m_skipDepth > 0) {
            ++m_skipDepth;
            return true;
        }
        if (m_depth == 1) {
            beginEntry();
            ++m_depth;
            return true;
        }
        if (m_depth == 2) {
            rejectFieldValue();
            m_skipDepth = 1;
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            m_optKeyCount = 0;
            m_optHasLabel = false;
            m_optHasPath = false;
            m_optFieldTypeInvalid = false;
            m_optLabel.clear();
            m_optPath.clear();
            m_optField = OptField::none;
            ++m_depth;
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            m_skipDepth = 1;
            return true;
        }
        m_skipDepth = 1;
        return true;
    }

    bool key(string_t& val) override {
        if (m_skipDepth > 0) return true;
        if (m_depth == 2) {
            m_field = classifyEntryField(val);
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            ++m_optKeyCount;
            if (val == "label") {
                m_optField = OptField::label;
            } else if (val == "path") {
                m_optField = OptField::path;
            } else {
                m_optField = OptField::unknown;
                m_optFieldTypeInvalid = true;
            }
            return true;
        }
        return true;
    }

    bool end_object() override {
        if (m_skipDepth > 0) {
            --m_skipDepth;
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            finalizeTextureOption();
            --m_depth;
            return true;
        }
        if (m_depth == 2) {
            finalizeEntry();
            --m_depth;
            return true;
        }
        return true;
    }

    bool start_array(std::size_t) override {
        if (m_depth == 0) {
            ++m_depth;
            return true;
        }
        if (m_skipDepth > 0) {
            ++m_skipDepth;
            return true;
        }
        if (m_depth == 1) {
            recordNonObjectEntry();
            m_skipDepth = 1;
            return true;
        }
        if (m_depth == 2) {
            if (m_field == EntryField::glowTextureOptions) {
                m_entry.glowTextureOptions.clear();
                m_activeOptions = &m_entry.glowTextureOptions;
                m_activeOptionsFieldName = "glowTextureOptions";
                ++m_depth;
                return true;
            }
            if (m_field == EntryField::bumpOptions) {
                m_entry.bumpOptions.clear();
                m_activeOptions = &m_entry.bumpOptions;
                m_activeOptionsFieldName = "bumpOptions";
                ++m_depth;
                return true;
            }
            rejectFieldValue();
            m_skipDepth = 1;
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            setOptionStructError();
            m_skipDepth = 1;
            return true;
        }
        if (m_depth == 4 && inTextureOptionsArray()) {
            m_optFieldTypeInvalid = true;
            m_skipDepth = 1;
            return true;
        }
        m_skipDepth = 1;
        return true;
    }

    bool end_array() override {
        if (m_skipDepth > 0) {
            --m_skipDepth;
            return true;
        }
        if (m_depth == 3 && inTextureOptionsArray()) {
            m_activeOptions = nullptr;
            m_activeOptionsFieldName = {};
            m_field = EntryField::none;
            --m_depth;
            return true;
        }
        if (m_depth == 1) {
            --m_depth;
            return true;
        }
        return true;
    }

    bool parse_error(std::size_t, const std::string&, const Json::exception&) override {
        m_parseError = true;
        return false;
    }

private:
    enum class EntryField : std::uint8_t {
        none,
        unknown,
        name,
        section,
        texture,
        area,
        domain,
        glow,
        inBsa,
        credit,
        glowTexture,
        emissiveMult,
        glossiness,
        specularStrength,
        bump,
        glowTextureOptions,
        bumpOptions,
    };

    enum class OptField : std::uint8_t {
        none,
        unknown,
        label,
        path,
    };

    [[nodiscard]] bool inTextureOptionsArray() const noexcept {
        return m_activeOptions != nullptr;
    }

    [[nodiscard]] static EntryField classifyEntryField(std::string_view key) noexcept {
        switch (key.size()) {
        case 4:
            if (key == "name") return EntryField::name;
            if (key == "area") return EntryField::area;
            if (key == "glow") return EntryField::glow;
            if (key == "bump") return EntryField::bump;
            return EntryField::unknown;
        case 6:
            if (key == "domain") return EntryField::domain;
            if (key == "in_bsa") return EntryField::inBsa;
            if (key == "credit") return EntryField::credit;
            return EntryField::unknown;
        case 7:
            if (key == "section") return EntryField::section;
            if (key == "texture") return EntryField::texture;
            return EntryField::unknown;
        case 10:
            if (key == "glossiness") return EntryField::glossiness;
            return EntryField::unknown;
        case 11:
            if (key == "glowTexture") return EntryField::glowTexture;
            if (key == "bumpOptions") return EntryField::bumpOptions;
            return EntryField::unknown;
        case 12:
            if (key == "emissiveMult") return EntryField::emissiveMult;
            return EntryField::unknown;
        case 16:
            if (key == "specularStrength") return EntryField::specularStrength;
            return EntryField::unknown;
        case 18:
            if (key == "glowTextureOptions") return EntryField::glowTextureOptions;
            return EntryField::unknown;
        default:
            return EntryField::unknown;
        }
    }

    void beginEntry() {
        m_entry = TattooDefinition{
            .sourceId = m_source.sourceId,
            .sourceFile = m_source.sourceFile,
            .packName = m_source.packName,
            .sourceIndex = m_entryIndex,
        };
        m_hasName = false;
        m_hasSection = false;
        m_hasTexture = false;
        m_hasArea = false;
        m_entryError.clear();
        m_field = EntryField::none;
    }

    void recordNonObjectEntry() {
        m_report.issues.push_back({
            .entryIndex = m_entryIndex,
            .message = "entry must be an object",
        });
        ++m_entryIndex;
    }

    void setEntryError(std::string message) {
        if (m_entryError.empty()) {
            m_entryError = std::move(message);
        }
    }

    void rejectFieldValue() {
        switch (m_field) {
        case EntryField::name:
            setEntryError("field 'name' must be a string");
            break;
        case EntryField::section:
            setEntryError("field 'section' must be a string");
            break;
        case EntryField::texture:
            setEntryError("field 'texture' must be a string");
            break;
        case EntryField::area:
            setEntryError("field 'area' must be a string");
            break;
        case EntryField::domain:
            setEntryError("field 'domain' must be a string");
            break;
        case EntryField::glow:
            setEntryError("field 'glow' must be an integer");
            break;
        case EntryField::inBsa:
            setEntryError("field 'in_bsa' must be a boolean or integer");
            break;
        case EntryField::credit:
            setEntryError("field 'credit' must be a string");
            break;
        case EntryField::glowTexture:
            setEntryError("field 'glowTexture' must be a string");
            break;
        case EntryField::bump:
            setEntryError("field 'bump' must be a string");
            break;
        case EntryField::emissiveMult:
            setEntryError("field 'emissiveMult' must be a finite non-negative number");
            break;
        case EntryField::glossiness:
            setEntryError("field 'glossiness' must be a finite non-negative number");
            break;
        case EntryField::specularStrength:
            setEntryError("field 'specularStrength' must be a finite non-negative number");
            break;
        case EntryField::glowTextureOptions:
            setEntryError("field 'glowTextureOptions' must be an array");
            break;
        case EntryField::bumpOptions:
            setEntryError("field 'bumpOptions' must be an array");
            break;
        case EntryField::none:
        case EntryField::unknown:
            break;
        }
        m_field = EntryField::none;
    }

    void assignMaterialFloat(const double raw) {
        const float parsedValue = static_cast<float>(raw);
        if (!std::isfinite(parsedValue) || parsedValue < 0.0F) {
            rejectFieldValue();
            return;
        }
        switch (m_field) {
        case EntryField::emissiveMult:
            m_entry.emissiveMult = parsedValue;
            break;
        case EntryField::glossiness:
            m_entry.glossiness = parsedValue;
            break;
        case EntryField::specularStrength:
            m_entry.specularStrength = parsedValue;
            break;
        default:
            break;
        }
        m_field = EntryField::none;
    }

    void setOptionStructError() {
        setEntryError("field '" + std::string(m_activeOptionsFieldName) +
            "' entries must contain string label and path fields");
    }

    void finalizeTextureOption() {
        if (!m_entryError.empty()) {
            return;
        }
        if (m_optFieldTypeInvalid || m_optKeyCount != 2 || !m_optHasLabel || !m_optHasPath) {
            setOptionStructError();
            return;
        }
        auto label = trimAsciiWhitespace(m_optLabel);
        if (!isSafeDisplayLabel(label)) {
            setEntryError("field '" + std::string(m_activeOptionsFieldName) +
                "' labels must be non-empty and safe for display");
            return;
        }
        if (m_optPath.empty() || m_optPath.find('\0') != std::string::npos) {
            setEntryError("field '" + std::string(m_activeOptionsFieldName) +
                "' paths must be non-empty");
            return;
        }
        for (const auto& existing : *m_activeOptions) {
            if (detail::equalsFoldedAscii(existing.path, m_optPath)) {
                setEntryError("field '" + std::string(m_activeOptionsFieldName) +
                    "' paths must be unique");
                return;
            }
        }
        m_activeOptions->push_back(TattooTextureOption{
            .label = std::move(label),
            .path = std::move(m_optPath),
        });
    }

    void finalizeEntry() {
        if (!m_entryError.empty()) {
            m_report.issues.push_back({
                .entryIndex = m_entryIndex,
                .message = std::move(m_entryError),
            });
        } else if (!m_hasName) {
            m_report.issues.push_back({
                .entryIndex = m_entryIndex,
                .message = "field 'name' must be a string",
            });
        } else if (!m_hasSection) {
            m_report.issues.push_back({
                .entryIndex = m_entryIndex,
                .message = "field 'section' must be a string",
            });
        } else if (!m_hasTexture) {
            m_report.issues.push_back({
                .entryIndex = m_entryIndex,
                .message = "field 'texture' must be a string",
            });
        } else if (!m_hasArea) {
            m_report.issues.push_back({
                .entryIndex = m_entryIndex,
                .message = "field 'area' must be a string",
            });
        } else {
            m_report.definitions.push_back(std::move(m_entry));
        }
        ++m_entryIndex;
    }

    const TattooSourceFile& m_source;
    TattooSourceParseReport& m_report;
    std::size_t m_depth{};
    std::size_t m_skipDepth{};
    std::size_t m_entryIndex{};
    bool m_rootInvalid{};
    bool m_parseError{};

    TattooDefinition m_entry;
    EntryField m_field{EntryField::none};
    bool m_hasName{};
    bool m_hasSection{};
    bool m_hasTexture{};
    bool m_hasArea{};
    std::string m_entryError;

    std::vector<TattooTextureOption>* m_activeOptions{};
    std::string_view m_activeOptionsFieldName;
    OptField m_optField{OptField::none};
    std::size_t m_optKeyCount{};
    bool m_optHasLabel{};
    bool m_optHasPath{};
    bool m_optFieldTypeInvalid{};
    std::string m_optLabel;
    std::string m_optPath;
};

}  // namespace

TattooSourceParseReport parseTattooSource(const TattooSourceFile& source) {
    TattooSourceParseReport report;
    std::ifstream stream(source.effectivePath, std::ios::binary | std::ios::ate);
    if (!stream) {
        report.issues.push_back({.message = "could not open source file"});
        return report;
    }

    const auto endPos = stream.tellg();
    if (endPos < 0) {
        report.issues.push_back({.message = "could not open source file"});
        return report;
    }
    const auto fileSize = static_cast<std::size_t>(endPos);
    std::string buffer(fileSize, '\0');
    if (fileSize > 0) {
        stream.seekg(0, std::ios::beg);
        if (!stream.read(buffer.data(), static_cast<std::streamsize>(fileSize))) {
            report.issues.push_back({.message = "could not open source file"});
            return report;
        }
    }

    if (fileSize >= 256) {
        report.definitions.reserve(std::min<std::size_t>(fileSize / 160, 65536));
    }

    TattooSourceSaxHandler handler(source, report);
    const bool parsed = Json::sax_parse(buffer, &handler);
    if (handler.rootInvalid()) {
        report.definitions.clear();
        report.issues.clear();
        report.issues.push_back({.message = "root must be an array"});
        return report;
    }
    if (!parsed || handler.sawParseError()) {
        report.definitions.clear();
        report.issues.clear();
        report.issues.push_back({.message = "invalid JSON"});
        return report;
    }

    return report;
}

}  // namespace stui::repository
