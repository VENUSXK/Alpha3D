#include "rhi/ShaderReflection.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include "core/Log.h"

namespace rhi {

namespace {

// Lightweight self-contained RFC-8259 JSON DOM parser for Slang `-reflection-json` sidecars.
struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::vector<std::pair<std::string, JsonValue>> objVal;

    const JsonValue* Get(const char* key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& kv : objVal) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    std::string GetString(const char* key, const char* fallback = "") const {
        const JsonValue* v = Get(key);
        return (v && v->kind == Kind::String) ? v->strVal : std::string(fallback);
    }

    uint32_t GetUInt(const char* key, uint32_t fallback = 0) const {
        const JsonValue* v = Get(key);
        return (v && v->kind == Kind::Number) ? static_cast<uint32_t>(v->numVal) : fallback;
    }

    bool GetBool(const char* key, bool fallback = false) const {
        const JsonValue* v = Get(key);
        if (!v) return fallback;
        if (v->kind == Kind::Bool) return v->boolVal;
        if (v->kind == Kind::Number) return v->numVal != 0.0;
        return fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : m_src(src) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out)) return false;
        SkipWs();
        return m_pos == m_src.size();
    }

private:
    void SkipWs() {
        while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    bool ParseValue(JsonValue& out) {
        SkipWs();
        if (m_pos >= m_src.size()) return false;
        const char c = m_src[m_pos];
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (c == '"') {
            out.kind = JsonValue::Kind::String;
            return ParseString(out.strVal);
        }
        if (c == 't' && m_src.compare(m_pos, 4, "true") == 0) {
            out.kind = JsonValue::Kind::Bool;
            out.boolVal = true;
            m_pos += 4;
            return true;
        }
        if (c == 'f' && m_src.compare(m_pos, 5, "false") == 0) {
            out.kind = JsonValue::Kind::Bool;
            out.boolVal = false;
            m_pos += 5;
            return true;
        }
        if (c == 'n' && m_src.compare(m_pos, 4, "null") == 0) {
            out.kind = JsonValue::Kind::Null;
            m_pos += 4;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return ParseNumber(out);
        }
        return false;
    }

    bool ParseString(std::string& out) {
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') return false;
        ++m_pos;
        out.clear();
        while (m_pos < m_src.size()) {
            const char c = m_src[m_pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (m_pos >= m_src.size()) return false;
                const char esc = m_src[m_pos++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u':
                        if (m_pos + 4 > m_src.size()) return false;
                        m_pos += 4;
                        out.push_back('?');
                        break;
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        const char* start = m_src.c_str() + m_pos;
        char* endPtr = nullptr;
        const double val = std::strtod(start, &endPtr);
        if (endPtr == start) return false;
        m_pos = static_cast<std::size_t>(endPtr - m_src.c_str());
        out.kind = JsonValue::Kind::Number;
        out.numVal = val;
        return true;
    }

    bool ParseArray(JsonValue& out) {
        out.kind = JsonValue::Kind::Array;
        out.arrVal.clear();
        ++m_pos; // '['
        SkipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_src.size()) {
            JsonValue elem;
            if (!ParseValue(elem)) return false;
            out.arrVal.push_back(std::move(elem));
            SkipWs();
            if (m_pos >= m_src.size()) return false;
            if (m_src[m_pos] == ']') {
                ++m_pos;
                return true;
            }
            if (m_src[m_pos] != ',') return false;
            ++m_pos;
        }
        return false;
    }

    bool ParseObject(JsonValue& out) {
        out.kind = JsonValue::Kind::Object;
        out.objVal.clear();
        ++m_pos; // '{'
        SkipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_src.size()) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (m_pos >= m_src.size() || m_src[m_pos] != ':') return false;
            ++m_pos;
            JsonValue val;
            if (!ParseValue(val)) return false;
            out.objVal.emplace_back(std::move(key), std::move(val));
            SkipWs();
            if (m_pos >= m_src.size()) return false;
            if (m_src[m_pos] == '}') {
                ++m_pos;
                return true;
            }
            if (m_src[m_pos] != ',') return false;
            ++m_pos;
        }
        return false;
    }

    const std::string& m_src;
    std::size_t m_pos = 0;
};

bool ReadTextFile(const std::string& path, std::string& outText) {
    if (path.empty()) return false;
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    outText = oss.str();
    return true;
}

uint32_t ExtractConstantBufferByteSize(const JsonValue* typeObj) {
    if (!typeObj) return 0;
    if (const JsonValue* elemLayout = typeObj->Get("elementVarLayout")) {
        if (const JsonValue* bindObj = elemLayout->Get("binding")) {
            const uint32_t sz = bindObj->GetUInt("size", 0);
            if (sz > 0) return sz;
        }
    }
    if (const JsonValue* elemType = typeObj->Get("elementType")) {
        if (const JsonValue* fields = elemType->Get("fields")) {
            uint32_t maxEnd = 0;
            for (const JsonValue& f : fields->arrVal) {
                if (const JsonValue* fb = f.Get("binding")) {
                    maxEnd = std::max(maxEnd, fb->GetUInt("offset", 0) + fb->GetUInt("size", 0));
                }
            }
            return maxEnd;
        }
    }
    return 0;
}

ReflectedDescriptorType ClassifyParameterType(const JsonValue* typeObj) {
    if (!typeObj) return ReflectedDescriptorType::CombinedImageSampler;
    const std::string kind = typeObj->GetString("kind");
    if (kind == "constantBuffer") return ReflectedDescriptorType::UniformBuffer;
    if (kind == "samplerState") return ReflectedDescriptorType::Sampler;
    if (kind == "shaderStorageBuffer") return ReflectedDescriptorType::StorageBuffer;
    if (kind == "resource") {
        const std::string baseShape = typeObj->GetString("baseShape");
        if (baseShape == "structuredBuffer" || baseShape == "byteAddressBuffer") {
            return ReflectedDescriptorType::StorageBuffer;
        }
        const std::string access = typeObj->GetString("access");
        if (access == "readWrite" || access == "write") {
            return ReflectedDescriptorType::StorageImage;
        }
        return typeObj->GetBool("combined", false)
            ? ReflectedDescriptorType::CombinedImageSampler
            : ReflectedDescriptorType::SampledImage;
    }
    return ReflectedDescriptorType::CombinedImageSampler;
}

bool MergeStageReflectionJson(const std::string& jsonPath, ShaderStage stage, ShaderReflection& inoutRefl) {
    std::string text;
    if (!ReadTextFile(jsonPath, text)) {
        LOG_ERROR("[ShaderReflection] Failed to open '{}'", jsonPath);
        return false;
    }

    JsonValue root;
    JsonParser parser(text);
    if (!parser.Parse(root)) {
        LOG_ERROR("[ShaderReflection] Invalid JSON in '{}'", jsonPath);
        return false;
    }

    // Track whether the entryPoint explicitly reports per-parameter usage
    std::unordered_map<std::string, bool> entryUsedMap;
    bool hasEntryUsage = false;
    if (const JsonValue* entryPoints = root.Get("entryPoints")) {
        for (const JsonValue& ep : entryPoints->arrVal) {
            if (const JsonValue* epBindings = ep.Get("bindings")) {
                hasEntryUsage = true;
                for (const JsonValue& eb : epBindings->arrVal) {
                    const std::string bName = eb.GetString("name");
                    if (const JsonValue* bindObj = eb.Get("binding")) {
                        const JsonValue* usedVal = bindObj->Get("used");
                        const bool isUsed = usedVal ? bindObj->GetBool("used", true) : true;
                        if (isUsed) entryUsedMap[bName] = true;
                        else if (entryUsedMap.find(bName) == entryUsedMap.end()) entryUsedMap[bName] = false;
                    }
                }
            }
        }
    }

    const JsonValue* params = root.Get("parameters");
    if (!params || params->kind != JsonValue::Kind::Array) {
        return true;
    }

    for (const JsonValue& param : params->arrVal) {
        const std::string name = param.GetString("name");
        const JsonValue* bindObj = param.Get("binding");
        const JsonValue* typeObj = param.Get("type");
        if (!bindObj) continue;

        const bool usedInThisStage = !hasEntryUsage ||
            (entryUsedMap.find(name) == entryUsedMap.end() ? true : entryUsedMap[name]);

        const std::string bindKind = bindObj->GetString("kind");
        if (bindKind == "pushConstantBuffer") {
            const uint32_t pcSize = ExtractConstantBufferByteSize(typeObj);
            if (usedInThisStage) {
                inoutRefl.pushConstantSize = std::max(inoutRefl.pushConstantSize, pcSize);
                inoutRefl.pushConstantStages = inoutRefl.pushConstantStages | stage;
            }
            continue;
        }

        if (bindKind != "descriptorTableSlot") continue;
        if (!usedInThisStage) continue;

        const uint32_t set = bindObj->GetUInt("space", 0);
        const uint32_t slot = bindObj->GetUInt("index", 0);
        const uint32_t count = std::max(bindObj->GetUInt("count", 1), 1u);
        const ReflectedDescriptorType descType = ClassifyParameterType(typeObj);
        const uint32_t byteSize = (descType == ReflectedDescriptorType::UniformBuffer)
            ? ExtractConstantBufferByteSize(typeObj)
            : 0;

        auto existing = std::find_if(inoutRefl.bindings.begin(), inoutRefl.bindings.end(),
            [&](const ReflectedBinding& b) {
                return b.set == set && b.binding == slot && b.type == descType;
            });

        if (existing != inoutRefl.bindings.end()) {
            existing->stageMask = existing->stageMask | stage;
            existing->byteSize = std::max(existing->byteSize, byteSize);
        } else {
            ReflectedBinding rb{};
            rb.name = name;
            rb.type = descType;
            rb.set = set;
            rb.binding = slot;
            rb.count = count;
            rb.byteSize = byteSize;
            rb.stageMask = stage;
            inoutRefl.bindings.push_back(std::move(rb));
        }
    }

    return true;
}

} // namespace

const ReflectedBinding* ShaderReflection::FindBinding(const char* name) const {
    if (!name) return nullptr;
    for (const ReflectedBinding& b : bindings) {
        if (b.name == name) return &b;
    }
    return nullptr;
}

const ReflectedBinding* ShaderReflection::FindBinding(uint32_t set, uint32_t binding) const {
    for (const ReflectedBinding& b : bindings) {
        if (b.set == set && b.binding == binding) return &b;
    }
    return nullptr;
}

bool LoadShaderReflectionFromJsonFiles(
    const std::string& vertJsonPath,
    const std::string& fragJsonPath,
    ShaderReflection& outReflection
) {
    outReflection = ShaderReflection{};
    bool ok = true;
    if (!vertJsonPath.empty()) {
        ok = MergeStageReflectionJson(vertJsonPath, ShaderStage::Vertex, outReflection) && ok;
    }
    if (!fragJsonPath.empty()) {
        ok = MergeStageReflectionJson(fragJsonPath, ShaderStage::Fragment, outReflection) && ok;
    }
    std::sort(outReflection.bindings.begin(), outReflection.bindings.end(),
        [](const ReflectedBinding& a, const ReflectedBinding& b) {
            if (a.set != b.set) return a.set < b.set;
            return a.binding < b.binding;
        });
    outReflection.valid = ok;
    return ok;
}

} // namespace rhi
