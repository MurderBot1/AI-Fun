#include "raytracer/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rt {

namespace {
constexpr int kMaxDepth = 64;

class Parser {
  public:
    Parser(const std::string& text, std::string& error) : m_s(text), m_error(error) {}

    bool parseDocument(Json& out) {
        skipSpace();
        if (!parseValue(out, 0))
            return false;
        skipSpace();
        if (m_pos != m_s.size())
            return fail("unexpected trailing characters");
        return true;
    }

  private:
    bool fail(const std::string& what) {
        int line = 1, col = 1;
        for (size_t i = 0; i < m_pos && i < m_s.size(); ++i) {
            if (m_s[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        m_error = "line " + std::to_string(line) + ", column " + std::to_string(col) + ": " + what;
        return false;
    }

    void skipSpace() {
        while (m_pos < m_s.size() && (m_s[m_pos] == ' ' || m_s[m_pos] == '\t' ||
                                      m_s[m_pos] == '\n' || m_s[m_pos] == '\r'))
            ++m_pos;
    }

    bool literal(const char* word) {
        size_t i = 0;
        while (word[i]) {
            if (m_pos + i >= m_s.size() || m_s[m_pos + i] != word[i])
                return false;
            ++i;
        }
        m_pos += i;
        return true;
    }

    bool parseValue(Json& out, int depth) {
        if (depth > kMaxDepth)
            return fail("nesting too deep");
        if (m_pos >= m_s.size())
            return fail("unexpected end of input");
        const char c = m_s[m_pos];
        if (c == '{')
            return parseObject(out, depth);
        if (c == '[')
            return parseArray(out, depth);
        if (c == '"') {
            std::string s;
            if (!parseString(s))
                return false;
            out = Json(std::move(s));
            return true;
        }
        if (c == 't') {
            if (!literal("true"))
                return fail("invalid literal");
            out = Json(true);
            return true;
        }
        if (c == 'f') {
            if (!literal("false"))
                return fail("invalid literal");
            out = Json(false);
            return true;
        }
        if (c == 'n') {
            if (!literal("null"))
                return fail("invalid literal");
            out = Json();
            return true;
        }
        return parseNumber(out);
    }

    bool parseNumber(Json& out) {
        const size_t start = m_pos;
        if (m_pos < m_s.size() && m_s[m_pos] == '-')
            ++m_pos;
        auto digits = [&] {
            const size_t b = m_pos;
            while (m_pos < m_s.size() && m_s[m_pos] >= '0' && m_s[m_pos] <= '9')
                ++m_pos;
            return m_pos > b;
        };
        if (m_pos < m_s.size() && m_s[m_pos] == '0')
            ++m_pos; // no leading zeros
        else if (!digits())
            return fail("invalid value");
        if (m_pos < m_s.size() && m_s[m_pos] == '.') {
            ++m_pos;
            if (!digits())
                return fail("digits expected after '.'");
        }
        if (m_pos < m_s.size() && (m_s[m_pos] == 'e' || m_s[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_s.size() && (m_s[m_pos] == '+' || m_s[m_pos] == '-'))
                ++m_pos;
            if (!digits())
                return fail("digits expected in exponent");
        }
        const double v = std::strtod(m_s.substr(start, m_pos - start).c_str(), nullptr);
        if (!std::isfinite(v)) {
            m_pos = start;
            return fail("number out of range");
        }
        out = Json(v);
        return true;
    }

    static void appendUtf8(std::string& s, unsigned cp) {
        if (cp < 0x80) {
            s += static_cast<char>(cp);
        } else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned& out) {
        if (m_pos + 4 > m_s.size())
            return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = m_s[m_pos++];
            out <<= 4;
            if (h >= '0' && h <= '9')
                out |= static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f')
                out |= static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F')
                out |= static_cast<unsigned>(h - 'A' + 10);
            else
                return false;
        }
        return true;
    }

    bool parseString(std::string& out) {
        ++m_pos; // opening quote
        out.clear();
        while (m_pos < m_s.size()) {
            const char c = m_s[m_pos++];
            if (c == '"')
                return true;
            if (static_cast<unsigned char>(c) < 0x20)
                return fail("control character in string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (m_pos >= m_s.size())
                break;
            const char e = m_s[m_pos++];
            switch (e) {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                unsigned cp;
                if (!hex4(cp))
                    return fail("invalid \\u escape");
                if (cp >= 0xD800 && cp < 0xDC00) { // high surrogate: needs a low one
                    unsigned lo;
                    if (m_pos + 2 > m_s.size() || m_s[m_pos] != '\\' || m_s[m_pos + 1] != 'u')
                        return fail("unpaired surrogate");
                    m_pos += 2;
                    if (!hex4(lo) || lo < 0xDC00 || lo >= 0xE000)
                        return fail("invalid surrogate pair");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp < 0xE000) {
                    return fail("unpaired surrogate");
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                --m_pos;
                return fail("invalid escape");
            }
        }
        return fail("unterminated string");
    }

    bool parseArray(Json& out, int depth) {
        ++m_pos;
        out = Json::array();
        skipSpace();
        if (m_pos < m_s.size() && m_s[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        for (;;) {
            skipSpace();
            Json v;
            if (!parseValue(v, depth + 1))
                return false;
            out.push(std::move(v));
            skipSpace();
            if (m_pos >= m_s.size())
                return fail("unterminated array");
            if (m_s[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_s[m_pos] == ']') {
                ++m_pos;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parseObject(Json& out, int depth) {
        ++m_pos;
        out = Json::object();
        skipSpace();
        if (m_pos < m_s.size() && m_s[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        for (;;) {
            skipSpace();
            if (m_pos >= m_s.size() || m_s[m_pos] != '"')
                return fail("expected a string key");
            std::string key;
            if (!parseString(key))
                return false;
            skipSpace();
            if (m_pos >= m_s.size() || m_s[m_pos] != ':')
                return fail("expected ':'");
            ++m_pos;
            skipSpace();
            Json v;
            if (!parseValue(v, depth + 1))
                return false;
            out.set(key, std::move(v)); // a repeated key keeps the last value
            skipSpace();
            if (m_pos >= m_s.size())
                return fail("unterminated object");
            if (m_s[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_s[m_pos] == '}') {
                ++m_pos;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    const std::string& m_s;
    std::string& m_error;
    size_t m_pos = 0;
};

void escapeTo(std::string& out, const std::string& s) {
    out += '"';
    for (char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    out += '"';
}
} // namespace

bool Json::parse(const std::string& text, Json& out, std::string& error) {
    error.clear();
    Json result;
    Parser p(text, error);
    if (!p.parseDocument(result))
        return false;
    out = std::move(result);
    return true;
}

void Json::dumpTo(std::string& out, bool pretty, int indent) const {
    auto nl = [&](int level) {
        if (pretty) {
            out += '\n';
            out.append(static_cast<size_t>(level) * 2, ' ');
        }
    };
    switch (m_type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Bool:
        out += m_bool ? "true" : "false";
        break;
    case Type::Number: {
        if (!std::isfinite(m_number)) {
            out += "null";
        } else if (m_number == std::floor(m_number) && std::fabs(m_number) < 1e15) {
            out += std::to_string(static_cast<long long>(m_number));
        } else {
            char buf[40];
            std::snprintf(buf, sizeof buf, "%.9g", m_number); // enough for a float round trip
            out += buf;
        }
        break;
    }
    case Type::String:
        escapeTo(out, m_string);
        break;
    case Type::Array:
        if (m_array.empty()) {
            out += "[]";
            break;
        }
        out += '[';
        for (size_t i = 0; i < m_array.size(); ++i) {
            if (i)
                out += ',';
            nl(indent + 1);
            m_array[i].dumpTo(out, pretty, indent + 1);
        }
        nl(indent);
        out += ']';
        break;
    case Type::Object:
        if (m_object.empty()) {
            out += "{}";
            break;
        }
        out += '{';
        bool first = true;
        for (const auto& kv : m_object) {
            if (!first)
                out += ',';
            first = false;
            nl(indent + 1);
            escapeTo(out, kv.first);
            out += pretty ? ": " : ":";
            kv.second.dumpTo(out, pretty, indent + 1);
        }
        nl(indent);
        out += '}';
        break;
    }
}

std::string Json::dump(bool pretty) const {
    std::string out;
    dumpTo(out, pretty, 0);
    return out;
}

} // namespace rt
