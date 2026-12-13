// pcjson.h - small header-only JSON reader/writer for the PC-Man port.
//
// Standard C++20, no platform headers. Strict JSON (RFC 8259) with these
// choices:
//   * Numbers without '.', 'e' or 'E' that fit in int64 are Kind::Int and stay
//     exact; everything else is Kind::Double. Writing a Double always keeps a
//     '.' or exponent, so the kind survives a round trip.
//   * Objects keep insertion order (needed for stable, diff-friendly files).
//     Duplicate keys are a parse error. Object equality is order-sensitive.
//   * Strings are UTF-8. The reader rejects ill-formed UTF-8, lone surrogate
//     escapes and raw control characters. The writer refuses ill-formed UTF-8
//     (EncodeError) instead of writing a corrupt file; callers that take text
//     from outside (e.g. a Windows edit box) must convert it to valid UTF-8.
//   * A leading UTF-8 byte-order mark is skipped.
//   * Nesting deeper than max_depth is a parse/encode error.
//   * No comments, no trailing commas, no NaN/Infinity.
//
// Errors: every exception derives from pcjson::Error (a std::runtime_error).
//   ParseError  - malformed text (carries 1-based line and byte column)
//   TypeError   - wrong kind of value, or integer out of range for the target
//   KeyError    - missing object key or array index out of range
//   EncodeError - value cannot be written as JSON
//   IoError     - file could not be read or written
#pragma once

#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pcjson {

inline constexpr int max_depth = 100;  // maximum nesting of arrays/objects

// ---------------------------------------------------------------- errors ---

class Error : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class ParseError : public Error {
public:
    ParseError(const std::string& reason, std::size_t line, std::size_t column,
               const std::string& source = {})
        : Error(format(reason, line, column, source)),
          reason_(reason), line_(line), column_(column) {}

    const std::string& reason() const noexcept { return reason_; }
    std::size_t line() const noexcept { return line_; }      // 1-based
    std::size_t column() const noexcept { return column_; }  // 1-based, in bytes

private:
    static std::string format(const std::string& reason, std::size_t line,
                              std::size_t column, const std::string& source) {
        std::string s;
        if (!source.empty()) s += source + ": ";
        s += reason + " (line " + std::to_string(line) + ", column " +
             std::to_string(column) + ")";
        return s;
    }
    std::string reason_;
    std::size_t line_;
    std::size_t column_;
};

class TypeError : public Error {
public:
    using Error::Error;
};
class KeyError : public Error {
public:
    using Error::Error;
};
class EncodeError : public Error {
public:
    using Error::Error;
};
class IoError : public Error {
public:
    using Error::Error;
};

// ------------------------------------------------------------- utf-8 help ---

namespace detail {

// Decodes one UTF-8 sequence starting at p (p < end). Returns its length
// (1..4) and sets cp, or returns 0 if the sequence is ill-formed (stray or
// missing continuation byte, overlong form, surrogate, or above U+10FFFF).
inline int utf8_decode(const unsigned char* p, const unsigned char* end,
                       char32_t& cp) noexcept {
    const unsigned char c = p[0];
    if (c < 0x80) {
        cp = c;
        return 1;
    }
    int n = 0;
    char32_t min_cp = 0;
    if (c >= 0xC2 && c <= 0xDF) {
        n = 2; cp = c & 0x1Fu; min_cp = 0x80;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3; cp = c & 0x0Fu; min_cp = 0x800;
    } else if (c >= 0xF0 && c <= 0xF4) {
        n = 4; cp = c & 0x07u; min_cp = 0x10000;
    } else {
        return 0;
    }
    if (end - p < n) return 0;
    for (int i = 1; i < n; ++i) {
        if ((p[i] & 0xC0) != 0x80) return 0;
        cp = (cp << 6) | (p[i] & 0x3Fu);
    }
    if (cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return n;
}

inline bool is_valid_utf8(std::string_view s) noexcept {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const auto* end = p + s.size();
    while (p < end) {
        char32_t cp = 0;
        const int n = utf8_decode(p, end, cp);
        if (n == 0) return false;
        p += n;
    }
    return true;
}

inline void append_utf8(std::string& out, char32_t cp) {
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

inline std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();  // std::u8string in C++20
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

}  // namespace detail

// ----------------------------------------------------------------- value ---

class Value {
public:
    enum class Kind { Null, Bool, Int, Double, String, Array, Object };
    using Array = std::vector<Value>;
    using Member = std::pair<std::string, Value>;
    using Object = std::vector<Member>;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : kind_(Kind::Bool), bool_(b) {}
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    Value(T v) : kind_(Kind::Int) {
        if (!std::in_range<std::int64_t>(v))
            throw TypeError("integer does not fit in a JSON int64");
        int_ = static_cast<std::int64_t>(v);
    }
    Value(double d) : kind_(Kind::Double), double_(d) {}
    Value(std::string s) : kind_(Kind::String), str_(std::move(s)) {}
    Value(const char* s) : kind_(Kind::String), str_(s) {}

    static Value array(Array items = {}) {
        Value v;
        v.kind_ = Kind::Array;
        v.arr_ = std::move(items);
        return v;
    }
    static Value object(Object members = {}) {
        Value v;
        v.kind_ = Kind::Object;
        v.obj_ = std::move(members);
        return v;
    }

    Kind kind() const noexcept { return kind_; }
    bool is_null() const noexcept { return kind_ == Kind::Null; }
    bool is_bool() const noexcept { return kind_ == Kind::Bool; }
    bool is_int() const noexcept { return kind_ == Kind::Int; }
    bool is_double() const noexcept { return kind_ == Kind::Double; }
    bool is_number() const noexcept { return is_int() || is_double(); }
    bool is_string() const noexcept { return kind_ == Kind::String; }
    bool is_array() const noexcept { return kind_ == Kind::Array; }
    bool is_object() const noexcept { return kind_ == Kind::Object; }

    bool as_bool() const {
        expect(Kind::Bool, "bool");
        return bool_;
    }

    // Int, or a Double that holds a whole number inside the int64 range.
    std::int64_t as_int() const {
        if (kind_ == Kind::Int) return int_;
        if (kind_ == Kind::Double && std::isfinite(double_) &&
            double_ >= -9223372036854775808.0 && double_ < 9223372036854775808.0 &&
            double_ == std::trunc(double_))
            return static_cast<std::int64_t>(double_);
        throw TypeError(std::string("expected an integer, found ") + kind_name());
    }

    // Integer with a range check against the target type.
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    T as() const {
        const std::int64_t v = as_int();
        if (!std::in_range<T>(v)) throw TypeError("integer out of range for the requested type");
        return static_cast<T>(v);
    }

    double as_double() const {
        if (kind_ == Kind::Double) return double_;
        if (kind_ == Kind::Int) return static_cast<double>(int_);
        throw TypeError(std::string("expected a number, found ") + kind_name());
    }

    const std::string& as_string() const {
        expect(Kind::String, "string");
        return str_;
    }
    const Array& as_array() const {
        expect(Kind::Array, "array");
        return arr_;
    }
    Array& as_array() {
        expect(Kind::Array, "array");
        return arr_;
    }
    const Object& as_object() const {
        expect(Kind::Object, "object");
        return obj_;
    }
    Object& as_object() {
        expect(Kind::Object, "object");
        return obj_;
    }

    // Number of elements (array) or members (object).
    std::size_t size() const {
        if (kind_ == Kind::Array) return arr_.size();
        if (kind_ == Kind::Object) return obj_.size();
        throw TypeError(std::string("expected an array or object, found ") + kind_name());
    }
    bool empty() const { return size() == 0; }

    // Object lookup. find() returns nullptr when the key is absent.
    const Value* find(std::string_view key) const {
        expect(Kind::Object, "object");
        for (const auto& m : obj_)
            if (m.first == key) return &m.second;
        return nullptr;
    }
    Value* find(std::string_view key) {
        expect(Kind::Object, "object");
        for (auto& m : obj_)
            if (m.first == key) return &m.second;
        return nullptr;
    }
    bool contains(std::string_view key) const { return find(key) != nullptr; }

    const Value& at(std::string_view key) const {
        if (const Value* v = find(key)) return *v;
        throw KeyError("missing key \"" + std::string(key) + "\"");
    }
    const Value& at(std::size_t index) const {
        expect(Kind::Array, "array");
        if (index >= arr_.size())
            throw KeyError("array index " + std::to_string(index) + " out of range");
        return arr_[index];
    }

    // Finds or appends a member. A null value becomes an empty object first.
    Value& operator[](std::string_view key) {
        if (kind_ == Kind::Null) kind_ = Kind::Object;
        if (Value* v = find(key)) return *v;
        obj_.emplace_back(std::string(key), Value());
        return obj_.back().second;
    }

    // Appends an element. A null value becomes an empty array first.
    void push_back(Value v) {
        if (kind_ == Kind::Null) kind_ = Kind::Array;
        expect(Kind::Array, "array");
        arr_.push_back(std::move(v));
    }

    friend bool operator==(const Value& a, const Value& b) {
        if (a.kind_ != b.kind_) return false;  // Int 1 and Double 1.0 differ
        switch (a.kind_) {
            case Kind::Null: return true;
            case Kind::Bool: return a.bool_ == b.bool_;
            case Kind::Int: return a.int_ == b.int_;
            case Kind::Double: return a.double_ == b.double_;
            case Kind::String: return a.str_ == b.str_;
            case Kind::Array: return a.arr_ == b.arr_;
            case Kind::Object: return a.obj_ == b.obj_;
        }
        return false;
    }

private:
    const char* kind_name() const noexcept {
        switch (kind_) {
            case Kind::Null: return "null";
            case Kind::Bool: return "bool";
            case Kind::Int: return "integer";
            case Kind::Double: return "number";
            case Kind::String: return "string";
            case Kind::Array: return "array";
            case Kind::Object: return "object";
        }
        return "?";
    }
    void expect(Kind k, const char* what) const {
        if (kind_ != k)
            throw TypeError(std::string("expected ") + what + ", found " + kind_name());
    }

    Kind kind_ = Kind::Null;
    bool bool_ = false;
    std::int64_t int_ = 0;
    double double_ = 0.0;
    std::string str_;
    Array arr_;
    Object obj_;
};

// ---------------------------------------------------------------- reader ---

namespace detail {

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    Value parse_document() {
        if (text_.substr(0, 3) == "\xEF\xBB\xBF") {
            pos_ = 3;
            start_ = 3;
        }
        skip_ws();
        Value v = parse_value(0);
        skip_ws();
        if (pos_ != text_.size()) fail("unexpected data after the JSON value");
        return v;
    }

private:
    [[noreturn]] void fail(const std::string& msg) const { fail_at(pos_, msg); }
    [[noreturn]] void fail_at(std::size_t offset, const std::string& msg) const {
        std::size_t line = 1, col = 1;
        for (std::size_t i = start_; i < offset && i < text_.size(); ++i) {
            if (text_[i] == '\n') { ++line; col = 1; }
            else ++col;
        }
        throw ParseError(msg, line, col);
    }

    bool at_end() const noexcept { return pos_ >= text_.size(); }
    char peek() const noexcept { return text_[pos_]; }

    void skip_ws() noexcept {
        while (!at_end()) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }

    void expect_literal(std::string_view lit) {
        if (text_.substr(pos_, lit.size()) != lit) fail("invalid literal");
        pos_ += lit.size();
    }

    Value parse_value(int depth) {
        if (at_end()) fail("unexpected end of input");
        const char c = peek();
        switch (c) {
            case '{': return parse_object(depth);
            case '[': return parse_array(depth);
            case '"': return Value(parse_string());
            case 't': expect_literal("true"); return Value(true);
            case 'f': expect_literal("false"); return Value(false);
            case 'n': expect_literal("null"); return Value(nullptr);
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
                fail("unexpected character");
        }
    }

    Value parse_array(int depth) {
        if (depth >= max_depth) fail("nesting too deep");
        ++pos_;  // '['
        Value::Array items;
        skip_ws();
        if (!at_end() && peek() == ']') {
            ++pos_;
            return Value::array(std::move(items));
        }
        for (;;) {
            items.push_back(parse_value(depth + 1));
            skip_ws();
            if (at_end()) fail("unterminated array");
            const char c = peek();
            ++pos_;
            if (c == ']') break;
            if (c != ',') { --pos_; fail("expected ',' or ']'"); }
            skip_ws();
        }
        return Value::array(std::move(items));
    }

    Value parse_object(int depth) {
        if (depth >= max_depth) fail("nesting too deep");
        ++pos_;  // '{'
        Value::Object members;
        skip_ws();
        if (!at_end() && peek() == '}') {
            ++pos_;
            return Value::object(std::move(members));
        }
        for (;;) {
            if (at_end()) fail("unterminated object");
            if (peek() != '"') fail("expected a string key");
            const std::size_t key_pos = pos_;
            std::string key = parse_string();
            for (const auto& m : members)
                if (m.first == key) fail_at(key_pos, "duplicate key \"" + key + "\"");
            skip_ws();
            if (at_end() || peek() != ':') fail("expected ':'");
            ++pos_;
            skip_ws();
            Value v = parse_value(depth + 1);
            members.emplace_back(std::move(key), std::move(v));
            skip_ws();
            if (at_end()) fail("unterminated object");
            const char c = peek();
            ++pos_;
            if (c == '}') break;
            if (c != ',') { --pos_; fail("expected ',' or '}'"); }
            skip_ws();
        }
        return Value::object(std::move(members));
    }

    unsigned parse_hex4() {
        if (text_.size() - pos_ < 4) fail("incomplete \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_ + static_cast<std::size_t>(i)];
            unsigned d;
            if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A') + 10;
            else fail_at(pos_ + static_cast<std::size_t>(i), "invalid hex digit in \\u escape");
            v = (v << 4) | d;
        }
        pos_ += 4;
        return v;
    }

    std::string parse_string() {
        ++pos_;  // opening quote
        std::string out;
        for (;;) {
            if (at_end()) fail("unterminated string");
            const auto c = static_cast<unsigned char>(peek());
            if (c == '"') { ++pos_; return out; }
            if (c < 0x20) fail("control character in string");
            if (c == '\\') {
                ++pos_;
                if (at_end()) fail("unterminated string");
                const char e = peek();
                ++pos_;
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
                        const std::size_t esc_pos = pos_ - 2;
                        char32_t cp = parse_hex4();
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (text_.substr(pos_, 2) != "\\u") fail_at(esc_pos, "unpaired surrogate escape");
                            pos_ += 2;
                            const char32_t lo = parse_hex4();
                            if (lo < 0xDC00 || lo > 0xDFFF) fail_at(esc_pos, "unpaired surrogate escape");
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            fail_at(esc_pos, "unpaired surrogate escape");
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        --pos_;
                        fail("invalid escape sequence");
                }
            } else if (c < 0x80) {
                out.push_back(static_cast<char>(c));
                ++pos_;
            } else {
                const auto* p = reinterpret_cast<const unsigned char*>(text_.data()) + pos_;
                const auto* end = reinterpret_cast<const unsigned char*>(text_.data()) + text_.size();
                char32_t cp = 0;
                const int n = utf8_decode(p, end, cp);
                if (n == 0) fail("invalid UTF-8");
                out.append(text_.substr(pos_, static_cast<std::size_t>(n)));
                pos_ += static_cast<std::size_t>(n);
            }
        }
    }

    bool digit_here() const noexcept { return !at_end() && peek() >= '0' && peek() <= '9'; }

    Value parse_number() {
        const std::size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (at_end()) fail("invalid number");
        if (peek() == '0') {
            ++pos_;
        } else if (peek() >= '1' && peek() <= '9') {
            while (digit_here()) ++pos_;
        } else {
            fail("invalid number");
        }
        bool integral = true;
        if (!at_end() && peek() == '.') {
            integral = false;
            ++pos_;
            if (!digit_here()) fail("digit expected after '.'");
            while (digit_here()) ++pos_;
        }
        if (!at_end() && (peek() == 'e' || peek() == 'E')) {
            integral = false;
            ++pos_;
            if (!at_end() && (peek() == '+' || peek() == '-')) ++pos_;
            if (!digit_here()) fail("digit expected in exponent");
            while (digit_here()) ++pos_;
        }
        const char* first = text_.data() + start;
        const char* last = text_.data() + pos_;
        if (integral) {
            std::int64_t iv = 0;
            const auto r = std::from_chars(first, last, iv);
            if (r.ec == std::errc()) return Value(iv);
            // Too large for int64: fall through and keep it as a double.
        }
        double dv = 0.0;
        const auto r = std::from_chars(first, last, dv);
        if (r.ec == std::errc::result_out_of_range) fail_at(start, "number out of range");
        if (r.ec != std::errc()) fail_at(start, "invalid number");
        return Value(dv);
    }

    std::string_view text_;
    std::size_t pos_ = 0;
    std::size_t start_ = 0;  // where line/column counting starts (after a BOM)
};

}  // namespace detail

inline Value parse(std::string_view text) { return detail::Parser(text).parse_document(); }

// ---------------------------------------------------------------- writer ---

namespace detail {

inline void write_string(std::string& out, const std::string& s) {
    if (!is_valid_utf8(s)) throw EncodeError("string is not valid UTF-8");
    static constexpr char hex[] = "0123456789abcdef";
    out.push_back('"');
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[c >> 4]);
                    out.push_back(hex[c & 0x0F]);
                } else {
                    out.push_back(ch);
                }
        }
    }
    out.push_back('"');
}

inline void write_double(std::string& out, double d) {
    if (!std::isfinite(d)) throw EncodeError("NaN and infinity cannot be written as JSON");
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof buf, d);  // shortest round-trip form
    const std::string_view t(buf, static_cast<std::size_t>(r.ptr - buf));
    out.append(t);
    if (t.find_first_of(".eE") == std::string_view::npos) out += ".0";
}

inline void write_int(std::string& out, std::int64_t v) {
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof buf, v);
    out.append(buf, static_cast<std::size_t>(r.ptr - buf));
}

inline void newline_indent(std::string& out, int indent, int level) {
    out.push_back('\n');
    out.append(static_cast<std::size_t>(indent) * static_cast<std::size_t>(level), ' ');
}

inline void write_value(std::string& out, const Value& v, int indent, int level) {
    using Kind = Value::Kind;
    switch (v.kind()) {
        case Kind::Null: out += "null"; return;
        case Kind::Bool: out += v.as_bool() ? "true" : "false"; return;
        case Kind::Int: write_int(out, v.as_int()); return;
        case Kind::Double: write_double(out, v.as_double()); return;
        case Kind::String: write_string(out, v.as_string()); return;
        case Kind::Array: {
            if (level >= max_depth) throw EncodeError("nesting too deep");
            const auto& items = v.as_array();
            if (items.empty()) { out += "[]"; return; }
            out.push_back('[');
            bool first = true;
            for (const auto& item : items) {
                if (!first) out.push_back(',');
                first = false;
                if (indent >= 0) newline_indent(out, indent, level + 1);
                write_value(out, item, indent, level + 1);
            }
            if (indent >= 0) newline_indent(out, indent, level);
            out.push_back(']');
            return;
        }
        case Kind::Object: {
            if (level >= max_depth) throw EncodeError("nesting too deep");
            const auto& members = v.as_object();
            if (members.empty()) { out += "{}"; return; }
            out.push_back('{');
            bool first = true;
            for (const auto& m : members) {
                if (!first) out.push_back(',');
                first = false;
                if (indent >= 0) newline_indent(out, indent, level + 1);
                write_string(out, m.first);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                write_value(out, m.second, indent, level + 1);
            }
            if (indent >= 0) newline_indent(out, indent, level);
            out.push_back('}');
            return;
        }
    }
}

}  // namespace detail

// indent < 0: compact. indent >= 0: pretty-printed with that many spaces.
inline std::string dump(const Value& v, int indent = -1) {
    std::string out;
    detail::write_value(out, v, indent, 0);
    return out;
}

// ----------------------------------------------------------------- files ---

inline Value parse_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw IoError("cannot open " + detail::path_to_utf8(path));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) throw IoError("error reading " + detail::path_to_utf8(path));
    try {
        return parse(text);
    } catch (const ParseError& e) {
        throw ParseError(e.reason(), e.line(), e.column(), detail::path_to_utf8(path));
    }
}

// Writes the value (plus a final newline) to a temporary file next to `path`
// and renames it over `path`, so a crash cannot leave a half-written file.
// Missing parent directories are created. The value is encoded before the
// disk is touched, so an EncodeError leaves any existing file unchanged.
inline void save_file(const std::filesystem::path& path, const Value& v, int indent = 2) {
    namespace fs = std::filesystem;
    std::string text = dump(v, indent);
    text.push_back('\n');

    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec)
            throw IoError("cannot create directory " + detail::path_to_utf8(path.parent_path()) +
                          ": " + ec.message());
    }
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) throw IoError("cannot create " + detail::path_to_utf8(tmp));
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            throw IoError("error writing " + detail::path_to_utf8(tmp));
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        const std::string msg = ec.message();
        std::error_code ignore;
        fs::remove(tmp, ignore);
        throw IoError("cannot replace " + detail::path_to_utf8(path) + ": " + msg);
    }
}

}  // namespace pcjson

namespace pcman {

// The three game data files, parsed once and handed to every class that needs a part of them: the engine
// (game_data.json and sounds.json), the assets (assets.json and game_data.json, plus sprites.bmp from `dir`)
// and the sound bank (sounds.json).
struct GameFiles {
    std::filesystem::path dir;
    pcjson::Value assets, game_data, sounds;
};

// Throws pcjson::Error (or a subclass) with a message on a missing or malformed file.
inline GameFiles load_game_files(const std::filesystem::path& dir) {
    GameFiles f;
    f.dir = dir;
    f.assets = pcjson::parse_file(dir / "assets.json");
    f.game_data = pcjson::parse_file(dir / "game_data.json");
    f.sounds = pcjson::parse_file(dir / "sounds.json");
    return f;
}

}  // namespace pcman
