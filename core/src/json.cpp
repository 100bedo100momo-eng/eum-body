// EUM Emulator - minimal JSON implementation.
// SPDX-License-Identifier: Apache-2.0
#include "eum/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace eum::json {
namespace {

const Value& null_value() {
    static const Value kNull{};
    return kNull;
}

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    ParseResult run() {
        skip_ws();
        Value v;
        if (!parse_value(v)) return fail();
        skip_ws();
        if (pos_ != text_.size()) {
            error_ = "trailing content after top-level value";
            return fail();
        }
        ParseResult r;
        r.ok = true;
        r.value = std::move(v);
        return r;
    }

private:
    ParseResult fail() {
        ParseResult r;
        r.ok = false;
        r.error = error_.empty() ? "parse error" : error_;
        r.offset = pos_;
        return r;
    }

    bool eof() const { return pos_ >= text_.size(); }
    char peek() const { return text_[pos_]; }

    void skip_ws() {
        while (!eof()) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool expect_lit(std::string_view lit) {
        if (text_.substr(pos_, lit.size()) != lit) {
            error_ = "expected literal '" + std::string(lit) + "'";
            return false;
        }
        pos_ += lit.size();
        return true;
    }

    bool parse_value(Value& out) {
        if (eof()) {
            error_ = "unexpected end of input";
            return false;
        }
        switch (peek()) {
            case '{': return parse_object(out);
            case '[': return parse_array(out);
            case '"': {
                std::string s;
                if (!parse_string(s)) return false;
                out = Value(std::move(s));
                return true;
            }
            case 't':
                if (!expect_lit("true")) return false;
                out = Value(true);
                return true;
            case 'f':
                if (!expect_lit("false")) return false;
                out = Value(false);
                return true;
            case 'n':
                if (!expect_lit("null")) return false;
                out = Value();
                return true;
            default: return parse_number(out);
        }
    }

    bool parse_number(Value& out) {
        const std::size_t start = pos_;
        if (!eof() && (peek() == '-' || peek() == '+')) ++pos_;
        bool digits = false;
        while (!eof() && peek() >= '0' && peek() <= '9') { ++pos_; digits = true; }
        if (!eof() && peek() == '.') {
            ++pos_;
            while (!eof() && peek() >= '0' && peek() <= '9') { ++pos_; digits = true; }
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            ++pos_;
            if (!eof() && (peek() == '-' || peek() == '+')) ++pos_;
            while (!eof() && peek() >= '0' && peek() <= '9') ++pos_;
        }
        if (!digits) {
            error_ = "invalid value";
            pos_ = start;
            return false;
        }
        const std::string token(text_.substr(start, pos_ - start));
        out = Value(std::strtod(token.c_str(), nullptr));
        return true;
    }

    static void append_utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parse_hex4(unsigned& out) {
        if (pos_ + 4 > text_.size()) {
            error_ = "truncated \\u escape";
            return false;
        }
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_ + static_cast<std::size_t>(i)];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else { error_ = "bad hex digit in \\u escape"; return false; }
        }
        pos_ += 4;
        out = v;
        return true;
    }

    bool parse_string(std::string& out) {
        if (peek() != '"') {
            error_ = "expected string";
            return false;
        }
        ++pos_;
        out.clear();
        while (true) {
            if (eof()) {
                error_ = "unterminated string";
                return false;
            }
            const char c = text_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) {
                error_ = "control character in string";
                return false;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (eof()) {
                error_ = "truncated escape";
                return false;
            }
            const char e = text_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned cp = 0;
                    if (!parse_hex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && text_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        unsigned lo = 0;
                        if (!parse_hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else {
                            append_utf8(out, cp);
                            cp = lo;
                        }
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    error_ = "invalid escape sequence";
                    return false;
            }
        }
    }

    bool parse_array(Value& out) {
        ++pos_;  // '['
        Value v = Value::array();
        skip_ws();
        if (!eof() && peek() == ']') { ++pos_; out = std::move(v); return true; }
        while (true) {
            skip_ws();
            Value item;
            if (!parse_value(item)) return false;
            v.push(std::move(item));
            skip_ws();
            if (eof()) { error_ = "unterminated array"; return false; }
            const char c = text_[pos_++];
            if (c == ']') { out = std::move(v); return true; }
            if (c != ',') { error_ = "expected ',' or ']' in array"; return false; }
        }
    }

    bool parse_object(Value& out) {
        ++pos_;  // '{'
        Value v = Value::object();
        skip_ws();
        if (!eof() && peek() == '}') { ++pos_; out = std::move(v); return true; }
        while (true) {
            skip_ws();
            std::string key;
            if (eof() || peek() != '"') { error_ = "expected object key"; return false; }
            if (!parse_string(key)) return false;
            skip_ws();
            if (eof() || text_[pos_] != ':') { error_ = "expected ':'"; return false; }
            ++pos_;
            skip_ws();
            Value item;
            if (!parse_value(item)) return false;
            v[std::string_view(key)] = std::move(item);
            skip_ws();
            if (eof()) { error_ = "unterminated object"; return false; }
            const char c = text_[pos_++];
            if (c == '}') { out = std::move(v); return true; }
            if (c != ',') { error_ = "expected ',' or '}' in object"; return false; }
        }
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::string error_;
};

void dump_value(const Value& v, bool pretty, int indent, std::string& out) {
    const auto pad = [&](int n) { out.append(static_cast<std::size_t>(n) * 2, ' '); };
    switch (v.type()) {
        case Value::Type::Null: out += "null"; break;
        case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
        case Value::Type::Number: {
            const double d = v.as_number();
            char buf[40];
            if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%.0f", d);
            } else {
                std::snprintf(buf, sizeof(buf), "%.10g", d);
            }
            out += buf;
            break;
        }
        case Value::Type::String: out += '"'; out += escape(v.as_string()); out += '"'; break;
        case Value::Type::Array: {
            const Array& a = v.items();
            if (a.empty()) { out += "[]"; break; }
            out += '[';
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (i) out += ',';
                if (pretty) { out += '\n'; pad(indent + 1); }
                dump_value(a[i], pretty, indent + 1, out);
            }
            if (pretty) { out += '\n'; pad(indent); }
            out += ']';
            break;
        }
        case Value::Type::Object: {
            const Object& o = v.members();
            if (o.empty()) { out += "{}"; break; }
            out += '{';
            bool first = true;
            for (const auto& [k, val] : o) {
                if (!first) out += ',';
                first = false;
                if (pretty) { out += '\n'; pad(indent + 1); }
                out += '"'; out += escape(k); out += '"';
                out += pretty ? ": " : ":";
                dump_value(val, pretty, indent + 1, out);
            }
            if (pretty) { out += '\n'; pad(indent); }
            out += '}';
            break;
        }
    }
}

}  // namespace

const std::string& Value::as_string() const {
    static const std::string kEmpty;
    return type_ == Type::String ? str_ : kEmpty;
}

const Array& Value::items() const {
    static const Array kEmpty;
    return arr_ ? *arr_ : kEmpty;
}

Array& Value::items() {
    if (!arr_) arr_ = std::make_shared<Array>();
    type_ = Type::Array;
    return *arr_;
}

const Object& Value::members() const {
    static const Object kEmpty;
    return obj_ ? *obj_ : kEmpty;
}

Object& Value::members() {
    if (!obj_) obj_ = std::make_shared<Object>();
    type_ = Type::Object;
    return *obj_;
}

bool Value::contains(std::string_view key) const {
    return obj_ && obj_->find(key) != obj_->end();
}

const Value& Value::at(std::string_view key) const {
    if (!obj_) return null_value();
    const auto it = obj_->find(key);
    return it == obj_->end() ? null_value() : it->second;
}

Value& Value::operator[](std::string_view key) {
    Object& o = members();
    return o[std::string(key)];
}

void Value::push(Value v) { items().push_back(std::move(v)); }

std::size_t Value::size() const {
    if (type_ == Type::Array) return arr_ ? arr_->size() : 0;
    if (type_ == Type::Object) return obj_ ? obj_->size() : 0;
    return 0;
}

std::string escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c) & 0xFF);
                    out += buf;
                } else {
                    out.push_back(c);
                }
        }
    }
    return out;
}

ParseResult parse(std::string_view text) { return Parser(text).run(); }

std::string dump(const Value& value, bool pretty) {
    std::string out;
    out.reserve(256);
    dump_value(value, pretty, 0, out);
    return out;
}

std::string_view type_name(Value::Type t) {
    switch (t) {
        case Value::Type::Null: return "null";
        case Value::Type::Bool: return "bool";
        case Value::Type::Number: return "number";
        case Value::Type::String: return "string";
        case Value::Type::Array: return "array";
        case Value::Type::Object: return "object";
    }
    return "?";
}

}  // namespace eum::json
