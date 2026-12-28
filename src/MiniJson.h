#pragma once
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace miau::json {

class Value {
public:
    using Object = std::map<std::string, Value, std::less<>>;
    using Array = std::vector<Value>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    Value() : data_(nullptr) {}
    explicit Value(Storage v) : data_(std::move(v)) {}

    bool IsNull() const { return std::holds_alternative<std::nullptr_t>(data_); }
    bool IsBool() const { return std::holds_alternative<bool>(data_); }
    bool IsNumber() const { return std::holds_alternative<double>(data_); }
    bool IsString() const { return std::holds_alternative<std::string>(data_); }
    bool IsArray() const { return std::holds_alternative<Array>(data_); }
    bool IsObject() const { return std::holds_alternative<Object>(data_); }

    bool Bool(bool fallback = false) const {
        return IsBool() ? std::get<bool>(data_) : fallback;
    }
    double Number(double fallback = 0.0) const {
        return IsNumber() ? std::get<double>(data_) : fallback;
    }
    std::string String(std::string fallback = {}) const {
        return IsString() ? std::get<std::string>(data_) : std::move(fallback);
    }
    const Array& AsArray() const {
        static const Array empty;
        return IsArray() ? std::get<Array>(data_) : empty;
    }
    const Object& AsObject() const {
        static const Object empty;
        return IsObject() ? std::get<Object>(data_) : empty;
    }

    const Value* Get(std::string_view key) const {
        if (!IsObject()) return nullptr;
        const auto& o = std::get<Object>(data_);
        auto it = o.find(key);
        return it == o.end() ? nullptr : &it->second;
    }

private:
    Storage data_;
};

class Parser {
public:
    explicit Parser(std::string_view input) : input_(input) {}

    Value Parse() {
        SkipWs();
        Value result = ParseValue();
        SkipWs();
        if (pos_ != input_.size()) throw std::runtime_error("Trailing JSON data");
        return result;
    }

private:
    Value ParseValue() {
        if (depth_ >= 64) throw std::runtime_error("JSON nesting limit exceeded");
        struct DepthGuard { size_t& depth; ~DepthGuard() { --depth; } } guard{depth_};
        ++depth_;
        SkipWs();
        if (pos_ >= input_.size()) throw std::runtime_error("Unexpected end of JSON");
        const char c = input_[pos_];
        if (c == '{') return Value(ParseObject());
        if (c == '[') return Value(ParseArray());
        if (c == '"') return Value(ParseString());
        if (c == 't') { ExpectLiteral("true"); return Value(true); }
        if (c == 'f') { ExpectLiteral("false"); return Value(false); }
        if (c == 'n') { ExpectLiteral("null"); return Value(nullptr); }
        if (c == '-' || (c >= '0' && c <= '9')) return Value(ParseNumber());
        throw std::runtime_error("Invalid JSON token");
    }

    Value::Object ParseObject() {
        Expect('{');
        Value::Object out;
        SkipWs();
        if (Consume('}')) return out;
        while (true) {
            SkipWs();
            if (pos_ >= input_.size() || input_[pos_] != '"') throw std::runtime_error("Expected JSON object key");
            std::string key = ParseString();
            SkipWs();
            Expect(':');
            out.emplace(std::move(key), ParseValue());
            SkipWs();
            if (Consume('}')) break;
            Expect(',');
        }
        return out;
    }

    Value::Array ParseArray() {
        Expect('[');
        Value::Array out;
        SkipWs();
        if (Consume(']')) return out;
        while (true) {
            out.push_back(ParseValue());
            SkipWs();
            if (Consume(']')) break;
            Expect(',');
        }
        return out;
    }

    static void AppendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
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

    uint32_t ParseHex4() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            if (pos_ >= input_.size()) throw std::runtime_error("Invalid unicode escape");
            const char c = input_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(10 + c - 'A');
            else throw std::runtime_error("Invalid unicode escape");
        }
        return v;
    }

    std::string ParseString() {
        Expect('"');
        std::string out;
        while (pos_ < input_.size()) {
            char c = input_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) throw std::runtime_error("Control char in JSON string");
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= input_.size()) throw std::runtime_error("Invalid JSON escape");
            const char e = input_[pos_++];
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
                uint32_t cp = ParseHex4();
                if (cp >= 0xDC00 && cp <= 0xDFFF) throw std::runtime_error("Unpaired JSON surrogate");
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') {
                        throw std::runtime_error("Invalid JSON surrogate pair");
                    }
                    pos_ += 2;
                    const uint32_t low = ParseHex4();
                    if (low < 0xDC00 || low > 0xDFFF) throw std::runtime_error("Invalid JSON surrogate pair");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                AppendUtf8(out, cp);
                break;
            }
            default: throw std::runtime_error("Invalid JSON escape");
            }
        }
        throw std::runtime_error("Unterminated JSON string");
    }

    double ParseNumber() {
        const size_t start = pos_;
        if (Consume('-')) {}
        if (Consume('0')) {
        } else {
            if (pos_ >= input_.size() || !std::isdigit(static_cast<unsigned char>(input_[pos_]))) throw std::runtime_error("Invalid JSON number");
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
        }
        if (Consume('.')) {
            if (pos_ >= input_.size() || !std::isdigit(static_cast<unsigned char>(input_[pos_]))) throw std::runtime_error("Invalid JSON number");
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            if (pos_ >= input_.size() || !std::isdigit(static_cast<unsigned char>(input_[pos_]))) throw std::runtime_error("Invalid JSON number");
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
        }
        return std::stod(std::string(input_.substr(start, pos_ - start)));
    }

    void SkipWs() {
        while (pos_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
    }
    bool Consume(char c) {
        if (pos_ < input_.size() && input_[pos_] == c) { ++pos_; return true; }
        return false;
    }
    void Expect(char c) {
        if (!Consume(c)) throw std::runtime_error("Unexpected JSON character");
    }
    void ExpectLiteral(std::string_view literal) {
        if (input_.substr(pos_, literal.size()) != literal) throw std::runtime_error("Invalid JSON literal");
        pos_ += literal.size();
    }

    std::string_view input_;
    size_t pos_ = 0;
    size_t depth_ = 0;
};

inline std::optional<Value> Parse(std::string_view input) {
    try { return Parser(input).Parse(); }
    catch (...) { return std::nullopt; }
}

} // namespace miau::json
