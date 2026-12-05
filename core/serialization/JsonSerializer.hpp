#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <sstream>
#include <iomanip>
#include <cstdint>
#include <algorithm>

namespace kms::core::json {

// Lightweight, zero-dependency JSON Value type for C++20
enum class Type {
    Null,
    Boolean,
    Number,
    String,
    Array,
    Object
};

class Value;
using Array = std::vector<Value>;
using Object = std::map<std::string, Value>;

class Value {
public:
    Value() : m_type(Type::Null) {}
    Value(std::nullptr_t) : m_type(Type::Null) {}
    Value(bool b) : m_type(Type::Boolean), m_bool(b) {}
    Value(int n) : m_type(Type::Number), m_isInteger(true), m_int(n), m_num(static_cast<double>(n)) {}
    Value(int64_t n) : m_type(Type::Number), m_isInteger(true), m_int(n), m_num(static_cast<double>(n)) {}
    Value(uint32_t n) : m_type(Type::Number), m_isInteger(true), m_int(static_cast<int64_t>(n)), m_num(static_cast<double>(n)) {}
    Value(uint64_t n) : m_type(Type::Number), m_isInteger(true), m_int(static_cast<int64_t>(n)), m_num(static_cast<double>(n)) {}
    Value(double n) : m_type(Type::Number), m_isInteger(false), m_int(static_cast<int64_t>(n)), m_num(n) {}
    Value(const char* s) : m_type(Type::String), m_str(s ? s : "") {}
    Value(std::string s) : m_type(Type::String), m_str(std::move(s)) {}
    Value(std::string_view s) : m_type(Type::String), m_str(s) {}
    Value(Array arr) : m_type(Type::Array), m_arr(std::move(arr)) {}
    Value(Object obj) : m_type(Type::Object), m_obj(std::move(obj)) {}

    [[nodiscard]] Type type() const noexcept { return m_type; }
    [[nodiscard]] bool isNull() const noexcept { return m_type == Type::Null; }
    [[nodiscard]] bool isBool() const noexcept { return m_type == Type::Boolean; }
    [[nodiscard]] bool isNumber() const noexcept { return m_type == Type::Number; }
    [[nodiscard]] bool isInteger() const noexcept { return isNumber() && m_isInteger; }
    [[nodiscard]] bool isString() const noexcept { return m_type == Type::String; }
    [[nodiscard]] bool isArray() const noexcept { return m_type == Type::Array; }
    [[nodiscard]] bool isObject() const noexcept { return m_type == Type::Object; }

    [[nodiscard]] bool asBool(bool def = false) const noexcept { return isBool() ? m_bool : def; }
    [[nodiscard]] int asInt(int def = 0) const noexcept {
        if (!isNumber()) return def;
        return m_isInteger ? static_cast<int>(m_int) : static_cast<int>(m_num);
    }
    [[nodiscard]] int64_t asInt64(int64_t def = 0) const noexcept {
        if (!isNumber()) return def;
        return m_isInteger ? m_int : static_cast<int64_t>(m_num);
    }
    [[nodiscard]] int64_t asInt64Or(int64_t def) const noexcept { return asInt64(def); }
    [[nodiscard]] double asDouble(double def = 0.0) const noexcept {
        if (!isNumber()) return def;
        return m_num;
    }
    [[nodiscard]] const std::string& asString() const noexcept { return m_str; }
    [[nodiscard]] std::string asStringOr(const std::string& def) const noexcept { return isString() ? m_str : def; }
    [[nodiscard]] const Array& asArray() const noexcept { return m_arr; }
    [[nodiscard]] Array& asArray() noexcept { return m_arr; }
    [[nodiscard]] const Object& asObject() const noexcept { return m_obj; }
    [[nodiscard]] Object& asObject() noexcept { return m_obj; }

    [[nodiscard]] bool hasKey(const std::string& key) const noexcept {
        if (!isObject()) return false;
        return m_obj.find(key) != m_obj.end();
    }

    [[nodiscard]] const Value& operator[](const std::string& key) const {
        static const Value s_null;
        if (!isObject()) return s_null;
        auto it = m_obj.find(key);
        return (it != m_obj.end()) ? it->second : s_null;
    }

    [[nodiscard]] const Value& operator[](const char* key) const {
        return operator[](std::string(key));
    }

    Value& operator[](const std::string& key) {
        if (!isObject()) {
            m_type = Type::Object;
            m_obj.clear();
        }
        return m_obj[key];
    }

    Value& operator[](const char* key) {
        return operator[](std::string(key));
    }

    [[nodiscard]] const Value& operator[](size_t index) const {
        static const Value s_null;
        if (!isArray() || index >= m_arr.size()) return s_null;
        return m_arr[index];
    }

    [[nodiscard]] const Value& operator[](int index) const {
        if (index < 0) {
            static const Value s_null;
            return s_null;
        }
        return operator[](static_cast<size_t>(index));
    }

    Value& operator[](size_t index) {
        if (!isArray()) {
            m_type = Type::Array;
            m_arr.clear();
        }
        if (index >= m_arr.size()) {
            m_arr.resize(index + 1);
        }
        return m_arr[index];
    }

    Value& operator[](int index) {
        return operator[](static_cast<size_t>(std::max(0, index)));
    }

    void push_back(Value val) {
        if (!isArray()) {
            m_type = Type::Array;
            m_arr.clear();
        }
        m_arr.push_back(std::move(val));
    }

    [[nodiscard]] std::string serialize() const {
        std::stringstream ss;
        serializeImpl(ss);
        return ss.str();
    }

    [[nodiscard]] static Value parse(std::string_view jsonStr) {
        size_t pos = 0;
        skipWhitespace(jsonStr, pos);
        if (pos >= jsonStr.length()) return Value();
        Value v = parseValue(jsonStr, pos, 0);
        skipWhitespace(jsonStr, pos);
        if (pos < jsonStr.length()) {
            // Trailing garbage detected -> reject malformed input
            return Value();
        }
        return v;
    }

private:
    void serializeImpl(std::stringstream& ss) const {
        switch (m_type) {
            case Type::Null:
                ss << "null";
                break;
            case Type::Boolean:
                ss << (m_bool ? "true" : "false");
                break;
            case Type::Number:
                if (m_isInteger) {
                    ss << m_int;
                } else if (m_num == static_cast<int64_t>(m_num)) {
                    ss << static_cast<int64_t>(m_num);
                } else {
                    ss << m_num;
                }
                break;
            case Type::String:
                ss << escapeString(m_str);
                break;
            case Type::Array: {
                ss << "[";
                for (size_t i = 0; i < m_arr.size(); ++i) {
                    if (i > 0) ss << ",";
                    m_arr[i].serializeImpl(ss);
                }
                ss << "]";
                break;
            }
            case Type::Object: {
                ss << "{";
                bool first = true;
                for (const auto& [k, v] : m_obj) {
                    if (!first) ss << ",";
                    first = false;
                    ss << escapeString(k) << ":";
                    v.serializeImpl(ss);
                }
                ss << "}";
                break;
            }
        }
    }

    static std::string escapeString(std::string_view s) {
        std::stringstream ss;
        ss << '"';
        for (char c : s) {
            switch (c) {
                case '"': ss << "\\\""; break;
                case '\\': ss << "\\\\"; break;
                case '\b': ss << "\\b"; break;
                case '\f': ss << "\\f"; break;
                case '\n': ss << "\\n"; break;
                case '\r': ss << "\\r"; break;
                case '\t': ss << "\\t"; break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        ss << "\\u" << std::hex << std::setfill('0') << std::setw(4) << static_cast<int>(c);
                    } else {
                        ss << c;
                    }
            }
        }
        ss << '"';
        return ss.str();
    }

    static void skipWhitespace(std::string_view s, size_t& pos) {
        while (pos < s.length() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) {
            ++pos;
        }
    }

    static constexpr size_t MAX_DEPTH = 64;

    static Value parseValue(std::string_view s, size_t& pos, size_t depth = 0) {
        if (depth > MAX_DEPTH) {
            return Value(); // Recursion depth exceeded
        }
        skipWhitespace(s, pos);
        if (pos >= s.length()) return Value();

        char c = s[pos];
        if (c == '{') return parseObject(s, pos, depth + 1);
        if (c == '[') return parseArray(s, pos, depth + 1);
        if (c == '"') return parseString(s, pos);
        if (c == 't' || c == 'f') return parseBool(s, pos);
        if (c == 'n') return parseNull(s, pos);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(s, pos);

        return Value();
    }

    static Value parseObject(std::string_view s, size_t& pos, size_t depth) {
        Object obj;
        ++pos; // skip '{'
        skipWhitespace(s, pos);

        if (pos < s.length() && s[pos] == '}') {
            ++pos;
            return Value(obj);
        }

        while (pos < s.length()) {
            skipWhitespace(s, pos);
            if (pos >= s.length() || s[pos] != '"') break;
            std::string key = parseString(s, pos).asString();
            skipWhitespace(s, pos);
            if (pos >= s.length() || s[pos] != ':') break;
            ++pos; // skip ':'
            Value val = parseValue(s, pos, depth);
            obj[std::move(key)] = std::move(val);

            skipWhitespace(s, pos);
            if (pos < s.length() && s[pos] == ',') {
                ++pos;
            } else if (pos < s.length() && s[pos] == '}') {
                ++pos;
                break;
            } else {
                break;
            }
        }
        return Value(obj);
    }

    static Value parseArray(std::string_view s, size_t& pos, size_t depth) {
        Array arr;
        ++pos; // skip '['
        skipWhitespace(s, pos);

        if (pos < s.length() && s[pos] == ']') {
            ++pos;
            return Value(arr);
        }

        while (pos < s.length()) {
            Value val = parseValue(s, pos, depth);
            arr.push_back(std::move(val));

            skipWhitespace(s, pos);
            if (pos < s.length() && s[pos] == ',') {
                ++pos;
            } else if (pos < s.length() && s[pos] == ']') {
                ++pos;
                break;
            } else {
                break;
            }
        }
        return Value(arr);
    }

    static Value parseString(std::string_view s, size_t& pos) {
        ++pos; // skip opening '"'
        std::string res;
        while (pos < s.length()) {
            char c = s[pos++];
            if (c == '"') {
                return Value(res);
            }
            if (c == '\\' && pos < s.length()) {
                char esc = s[pos++];
                switch (esc) {
                    case '"': res += '"'; break;
                    case '\\': res += '\\'; break;
                    case '/': res += '/'; break;
                    case 'b': res += '\b'; break;
                    case 'f': res += '\f'; break;
                    case 'n': res += '\n'; break;
                    case 'r': res += '\r'; break;
                    case 't': res += '\t'; break;
                    case 'u': {
                        if (pos + 4 <= s.length()) {
                            uint32_t codepoint = 0;
                            bool validHex = true;
                            for (int i = 0; i < 4; ++i) {
                                char hc = s[pos + i];
                                codepoint <<= 4;
                                if (hc >= '0' && hc <= '9') codepoint |= (hc - '0');
                                else if (hc >= 'a' && hc <= 'f') codepoint |= (hc - 'a' + 10);
                                else if (hc >= 'A' && hc <= 'F') codepoint |= (hc - 'A' + 10);
                                else { validHex = false; break; }
                            }
                            if (validHex) {
                                pos += 4;
                                if (codepoint <= 0x7F) {
                                    res += static_cast<char>(codepoint);
                                } else if (codepoint <= 0x7FF) {
                                    res += static_cast<char>(0xC0 | (codepoint >> 6));
                                    res += static_cast<char>(0x80 | (codepoint & 0x3F));
                                } else {
                                    res += static_cast<char>(0xE0 | (codepoint >> 12));
                                    res += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
                                    res += static_cast<char>(0x80 | (codepoint & 0x3F));
                                }
                            } else {
                                res += 'u';
                            }
                        } else {
                            res += 'u';
                        }
                        break;
                    }
                    default: res += esc; break;
                }
            } else {
                res += c;
            }
        }
        return Value(res);
    }

    static Value parseBool(std::string_view s, size_t& pos) {
        if (s.substr(pos, 4) == "true") {
            pos += 4;
            return Value(true);
        }
        if (s.substr(pos, 5) == "false") {
            pos += 5;
            return Value(false);
        }
        return Value();
    }

    static Value parseNull(std::string_view s, size_t& pos) {
        if (s.substr(pos, 4) == "null") {
            pos += 4;
            return Value(nullptr);
        }
        return Value();
    }

    static Value parseNumber(std::string_view s, size_t& pos) {
        size_t start = pos;
        if (pos < s.length() && s[pos] == '-') ++pos;
        while (pos < s.length() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        if (pos < s.length() && s[pos] == '.') {
            ++pos;
            while (pos < s.length() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        }
        if (pos < s.length() && (s[pos] == 'e' || s[pos] == 'E')) {
            ++pos;
            if (pos < s.length() && (s[pos] == '+' || s[pos] == '-')) ++pos;
            while (pos < s.length() && (s[pos] >= '0' && s[pos] <= '9')) ++pos;
        }
        std::string numStr(s.substr(start, pos - start));
        bool isFloating = (numStr.find('.') != std::string::npos ||
                           numStr.find('e') != std::string::npos ||
                           numStr.find('E') != std::string::npos);
        if (!isFloating) {
            try {
                int64_t val = std::stoll(numStr);
                Value v;
                v.m_type = Type::Number;
                v.m_isInteger = true;
                v.m_int = val;
                v.m_num = static_cast<double>(val);
                return v;
            } catch (...) {}
        }
        try {
            double d = std::stod(numStr);
            Value v(d);
            return v;
        } catch (...) {
            return Value(0.0);
        }
    }

    Type m_type{Type::Null};
    bool m_bool{false};
    bool m_isInteger{false};
    int64_t m_int{0};
    double m_num{0.0};
    std::string m_str{};
    Array m_arr{};
    Object m_obj{};
};

} // namespace kms::core::json
