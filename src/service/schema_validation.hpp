#pragma once
#include <algorithm>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <string>

namespace her_memeries::service {
/** 校验本服务实际采用的 JSON Schema 子集，不把缺字段当作默认成功。开发
 * App：Codex；模型：GPT-6；模型 ID 无法确认。 */
inline void validate_schema(const nlohmann::json &schema, const nlohmann::json &value) {
    using Json = nlohmann::json;
    static const std::set<std::string> supported{
        "type",      "oneOf",    "anyOf",      "const",
        "enum",      "required", "properties", "additionalProperties",
        "items",     "minItems", "maxItems",   "minLength",
        "maxLength", "title",    "description"};
    for (auto it = schema.begin(); it != schema.end(); ++it)
        if (!supported.contains(it.key()))
            throw std::invalid_argument("model_schema_keyword_not_supported");
    if (schema.contains("oneOf")) {
        int valid = 0;
        for (const auto &candidate : schema["oneOf"]) {
            try {
                validate_schema(candidate, value);
                ++valid;
            } catch (const std::invalid_argument &) {
            }
        }
        if (valid != 1)
            throw std::invalid_argument("model_schema_one_of");
        return;
    }
    if (schema.contains("anyOf")) {
        bool valid = false;
        for (const auto &candidate : schema["anyOf"]) {
            try {
                validate_schema(candidate, value);
                valid = true;
            } catch (const std::invalid_argument &) {
            }
        }
        if (!valid)
            throw std::invalid_argument("model_schema_any_of");
        return;
    }
    if (schema.contains("const") && schema["const"] != value)
        throw std::invalid_argument("model_schema_constant");
    if (schema.contains("enum")) {
        bool found = false;
        for (const auto &item : schema["enum"])
            found = found || item == value;
        if (!found)
            throw std::invalid_argument("model_schema_enum");
    }
    if (schema.contains("type")) {
        const auto type = schema["type"].get<std::string>();
        const bool valid = type == "object"    ? value.is_object()
                           : type == "array"   ? value.is_array()
                           : type == "string"  ? value.is_string()
                           : type == "boolean" ? value.is_boolean()
                           : type == "integer" ? value.is_number_integer()
                           : type == "number"  ? value.is_number()
                           : type == "null"    ? value.is_null()
                                               : false;
        if (!valid)
            throw std::invalid_argument("model_schema_type");
    }
    if (value.is_object()) {
        if (schema.contains("required"))
            for (const auto &key : schema["required"])
                if (!value.contains(key.get<std::string>()))
                    throw std::invalid_argument("model_schema_missing_field");
        const auto properties = schema.value("properties", Json::object());
        for (auto it = value.begin(); it != value.end(); ++it) {
            if (properties.contains(it.key()))
                validate_schema(properties[it.key()], it.value());
            else if (schema.contains("additionalProperties") &&
                     schema["additionalProperties"] == false)
                throw std::invalid_argument("model_schema_extra_field");
        }
    }
    if (value.is_array()) {
        if (schema.contains("minItems") && value.size() < schema["minItems"].get<std::size_t>())
            throw std::invalid_argument("model_schema_array_short");
        if (schema.contains("maxItems") && value.size() > schema["maxItems"].get<std::size_t>())
            throw std::invalid_argument("model_schema_array_long");
        if (schema.contains("items"))
            for (const auto &item : value)
                validate_schema(schema["items"], item);
    }
    if (value.is_string()) {
        const auto &text = value.get_ref<const std::string &>();
        const auto length = static_cast<std::size_t>(std::count_if(
            text.begin(), text.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; }));
        if (schema.contains("minLength") && length < schema["minLength"].get<std::size_t>())
            throw std::invalid_argument("model_schema_text_short");
        if (schema.contains("maxLength") && length > schema["maxLength"].get<std::size_t>())
            throw std::invalid_argument("model_schema_text_long");
    }
}
} // namespace her_memeries::service
