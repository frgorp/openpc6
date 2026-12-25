#pragma once
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace openpc6 {

struct JsonValue {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JsonValue> arr;
    std::map<std::string, JsonValue> obj;

    static JsonValue make_null() { return JsonValue{}; }
    static JsonValue make_bool(bool v) { JsonValue j; j.type = Bool; j.b = v; return j; }
    static JsonValue make_num(double v) { JsonValue j; j.type = Number; j.num = v; return j; }
    static JsonValue make_str(std::string v) { JsonValue j; j.type = String; j.str = std::move(v); return j; }
    static JsonValue make_arr() { JsonValue j; j.type = Array; return j; }
    static JsonValue make_obj() { JsonValue j; j.type = Object; return j; }

    bool has(const std::string& k) const { return type == Object && obj.count(k) > 0; }
    const JsonValue& at(const std::string& k) const {
        static const JsonValue kNull;
        auto it = obj.find(k);
        return (it != obj.end()) ? it->second : kNull;
    }
    double as_num(double def = 0.0) const { return type == Number ? num : def; }
    int as_int(int def = 0) const { return type == Number ? static_cast<int>(std::llround(num)) : def; }
    bool as_bool(bool def = false) const { return type == Bool ? b : def; }
    std::string as_str(const std::string& def = "") const { return type == String ? str : def; }
};

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

inline void json_dump_into(const JsonValue& v, std::ostringstream& oss) {
    switch (v.type) {
        case JsonValue::Null: oss << "null"; break;
        case JsonValue::Bool: oss << (v.b ? "true" : "false"); break;
        case JsonValue::Number:
            if (!std::isfinite(v.num)) oss << "0";
            else if (std::fabs(v.num - std::round(v.num)) < 1e-9 && std::fabs(v.num) < 1e15)
                oss << static_cast<int64_t>(std::llround(v.num));
            else oss << std::setprecision(6) << v.num;
            break;
        case JsonValue::String: oss << json_escape(v.str); break;
        case JsonValue::Array:
            oss << '[';
            for (size_t i = 0; i < v.arr.size(); ++i) {
                if (i) oss << ',';
                json_dump_into(v.arr[i], oss);
            }
            oss << ']';
            break;
        case JsonValue::Object: {
            oss << '{';
            bool first = true;
            for (const auto& kv : v.obj) {
                if (!first) oss << ',';
                first = false;
                oss << json_escape(kv.first) << ':';
                json_dump_into(kv.second, oss);
            }
            oss << '}';
            break;
        }
    }
}

inline std::string json_dump(const JsonValue& v) {
    std::ostringstream oss;
    json_dump_into(v, oss);
    return oss.str();
}

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    bool parse(JsonValue& out) {
        skip_ws();
        if (!parse_val(out)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

private:
    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    bool parse_val(JsonValue& out) {
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '{') return parse_obj(out);
        if (c == '[') return parse_arr(out);
        if (c == '"') { out.type = JsonValue::String; return parse_str(out.str); }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = JsonValue::make_bool(true); return true; }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = JsonValue::make_bool(false); return true; }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = JsonValue::make_null(); return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_num(out);
        return false;
    }
    bool parse_str(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char e = s_[pos_++];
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
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned int code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s_[pos_++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) out.push_back(static_cast<char>(code));
                        else out.push_back('?');
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parse_num(JsonValue& out) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        try {
            out = JsonValue::make_num(std::stod(s_.substr(start, pos_ - start)));
            return true;
        } catch (...) {
            return false;
        }
    }
    bool parse_arr(JsonValue& out) {
        ++pos_;
        out = JsonValue::make_arr();
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            JsonValue elem;
            if (!parse_val(elem)) return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
    }
    bool parse_obj(JsonValue& out) {
        ++pos_;
        out = JsonValue::make_obj();
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < s_.size()) {
            skip_ws();
            std::string key;
            if (!parse_str(key)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            JsonValue val;
            if (!parse_val(val)) return false;
            out.obj[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    const std::string& s_;
    size_t pos_ = 0;
};

inline bool json_parse(const std::string& s, JsonValue& out) {
    return JsonParser(s).parse(out);
}

} // namespace openpc6
