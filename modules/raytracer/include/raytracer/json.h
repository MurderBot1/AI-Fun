#pragma once

#include <map>
#include <string>
#include <vector>

namespace rt {

// Minimal JSON value: null, bool, number, string, array, object. Numbers are doubles.
class Json {
  public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(bool b) : m_type(Type::Bool), m_bool(b) {}
    Json(double n) : m_type(Type::Number), m_number(n) {}
    Json(int n) : Json(static_cast<double>(n)) {}
    Json(const char* s) : m_type(Type::String), m_string(s) {}
    Json(std::string s) : m_type(Type::String), m_string(std::move(s)) {}
    static Json array() {
        Json j;
        j.m_type = Type::Array;
        return j;
    }
    static Json object() {
        Json j;
        j.m_type = Type::Object;
        return j;
    }

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Type::Null; }
    bool isBool() const { return m_type == Type::Bool; }
    bool isNumber() const { return m_type == Type::Number; }
    bool isString() const { return m_type == Type::String; }
    bool isArray() const { return m_type == Type::Array; }
    bool isObject() const { return m_type == Type::Object; }

    // Getters return the fallback when the value has a different type.
    bool asBool(bool fallback = false) const { return isBool() ? m_bool : fallback; }
    double asNumber(double fallback = 0.0) const { return isNumber() ? m_number : fallback; }
    const std::string& asString() const { return m_string; } // empty unless a string

    // Arrays.
    void push(Json v) { m_array.push_back(std::move(v)); }
    size_t size() const { return isArray() ? m_array.size() : (isObject() ? m_object.size() : 0); }
    const Json& at(size_t i) const { return i < m_array.size() ? m_array[i] : null(); }
    const std::vector<Json>& items() const { return m_array; }

    // Objects (keys kept sorted, so output is stable).
    void set(const std::string& key, Json v) { m_object[key] = std::move(v); }
    bool has(const std::string& key) const { return m_object.count(key) != 0; }
    const Json& get(const std::string& key) const {
        const auto it = m_object.find(key);
        return it == m_object.end() ? null() : it->second;
    }
    const std::map<std::string, Json>& members() const { return m_object; }

    // Parses a complete document (trailing non-space characters are an error). On failure returns
    // false and sets `error` to a message with a line/column. Nesting deeper than 64 is rejected.
    static bool parse(const std::string& text, Json& out, std::string& error);
    // Serialises with 2-space indentation. Non-finite numbers are written as null.
    std::string dump(bool pretty = true) const;

  private:
    static const Json& null() {
        static const Json n;
        return n;
    }
    void dumpTo(std::string& out, bool pretty, int indent) const;

    Type m_type = Type::Null;
    bool m_bool = false;
    double m_number = 0;
    std::string m_string;
    std::vector<Json> m_array;
    std::map<std::string, Json> m_object;
};

} // namespace rt
