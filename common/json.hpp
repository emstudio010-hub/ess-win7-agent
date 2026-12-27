// json.hpp — 极简 JSON 解析 / 序列化（主程序与调节器共用，零依赖）
#pragma once
#include <string>
#include <vector>
#include <utility>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>

namespace mj {

struct Value {
    enum Type { NUL = 0, BOOL, NUM, STR, ARR, OBJ };
    Type type = NUL;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool v) : type(BOOL), b(v) {}
    Value(int v) : type(NUM), num((double)v) {}
    Value(double v) : type(NUM), num(v) {}
    Value(const char* s) : type(STR), str(s) {}
    Value(const std::string& s) : type(STR), str(s) {}
    Value(std::string&& s) : type(STR), str(std::move(s)) {}

    static Value make_array() {
        Value v;
        v.type = ARR;
        return v;
    }
    static Value make_object() {
        Value v;
        v.type = OBJ;
        return v;
    }

    bool is_null() const { return type == NUL; }
    bool is_bool() const { return type == BOOL; }
    bool is_num() const { return type == NUM; }
    bool is_str() const { return type == STR; }
    bool is_arr() const { return type == ARR; }
    bool is_obj() const { return type == OBJ; }

    void push(Value v) { arr.push_back(std::move(v)); }

    Value& operator[](const std::string& k) {
        for (auto& kv : obj)
            if (kv.first == k)
                return kv.second;
        obj.push_back({k, Value()});
        return obj.back().second;
    }
    const Value* find(const std::string& k) const {
        for (auto& kv : obj)
            if (kv.first == k)
                return &kv.second;
        return nullptr;
    }
    std::string get_str(const std::string& k, const std::string& def = "") const {
        const Value* v = find(k);
        return (v && v->is_str()) ? v->str : def;
    }
    double get_num(const std::string& k, double def = 0) const {
        const Value* v = find(k);
        return (v && v->is_num()) ? v->num : def;
    }
    bool get_bool(const std::string& k, bool def = false) const {
        const Value* v = find(k);
        return (v && v->is_bool()) ? v->b : def;
    }

    // ---------- 序列化 ----------
    static void escape_into(const std::string& s, std::string& out) {
        out += '"';
        for (unsigned char c : s) {
            switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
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
                if (c < 0x20) {
                    char buf[8];
                    sprintf_s(buf, "\\u%04x", c);
                    out += buf;
                } else
                    out += (char)c;
            }
        }
        out += '"';
    }

    void dump_into(std::string& out) const {
        switch (type) {
        case NUL:
            out += "null";
            break;
        case BOOL:
            out += (b ? "true" : "false");
            break;
        case NUM: {
            if (std::isnan(num) || std::isinf(num)) {
                out += "null";
                break;
            }
            if (std::fabs(num) < 9.0e15 && num == (double)(long long)num) {
                char buf[32];
                sprintf_s(buf, "%lld", (long long)num);
                out += buf;
            } else {
                char buf[40];
                sprintf_s(buf, "%.17g", num);
                out += buf;
            }
            break;
        }
        case STR:
            escape_into(str, out);
            break;
        case ARR: {
            out += '[';
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i)
                    out += ',';
                arr[i].dump_into(out);
            }
            out += ']';
            break;
        }
        case OBJ: {
            out += '{';
            for (size_t i = 0; i < obj.size(); ++i) {
                if (i)
                    out += ',';
                escape_into(obj[i].first, out);
                out += ':';
                obj[i].second.dump_into(out);
            }
            out += '}';
            break;
        }
        }
    }

    std::string dump() const {
        std::string out;
        out.reserve(256);
        dump_into(out);
        return out;
    }

    // ---------- 解析 ----------
    struct Parser {
        const char* p;
        const char* end;
        unsigned nodes = 0;

        void skip_ws() {
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
                ++p;
        }

        static void append_utf8(std::string& out, uint32_t cp) {
            if (cp < 0x80)
                out += (char)cp;
            else if (cp < 0x800) {
                out += (char)(0xC0 | (cp >> 6));
                out += (char)(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out += (char)(0xE0 | (cp >> 12));
                out += (char)(0x80 | ((cp >> 6) & 0x3F));
                out += (char)(0x80 | (cp & 0x3F));
            } else {
                out += (char)(0xF0 | (cp >> 18));
                out += (char)(0x80 | ((cp >> 12) & 0x3F));
                out += (char)(0x80 | ((cp >> 6) & 0x3F));
                out += (char)(0x80 | (cp & 0x3F));
            }
        }

        bool parse_hex4(uint32_t& v) {
            if (end - p < 4)
                return false;
            v = 0;
            for (int i = 0; i < 4; ++i) {
                char c = p[i];
                v <<= 4;
                if (c >= '0' && c <= '9')
                    v |= (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f')
                    v |= (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F')
                    v |= (uint32_t)(c - 'A' + 10);
                else
                    return false;
            }
            p += 4;
            return true;
        }

        bool parse_string(std::string& out) {
            if (p >= end || *p != '"')
                return false;
            ++p;
            out.clear();
            while (p < end) {
                char c = *p++;
                if (c == '"')
                    return true;
                if ((unsigned char)c < 0x20)
                    return false;
                if (c != '\\') {
                    out += c;
                    continue;
                }
                if (p >= end)
                    return false;
                char e = *p++;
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
                    uint32_t cp = 0;
                    if (!parse_hex4(cp))
                        return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 2 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        uint32_t lo = 0;
                        if (!parse_hex4(lo))
                            return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                    }
                    if (cp >= 0xD800 && cp <= 0xDFFF)
                        return false;
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return false;
                }
            }
            return false;
        }

        bool parse_value(Value& v, unsigned depth = 0) {
            if (++nodes > 65536 || depth > 48)
                return false;
            skip_ws();
            if (p >= end)
                return false;
            char c = *p;
            if (c == '{') {
                v.type = OBJ;
                ++p;
                skip_ws();
                if (p < end && *p == '}') {
                    ++p;
                    return true;
                }
                for (;;) {
                    skip_ws();
                    std::string k;
                    if (!parse_string(k) || v.obj.size() >= 4096 || v.find(k))
                        return false;
                    skip_ws();
                    if (p >= end || *p != ':')
                        return false;
                    ++p;
                    Value child;
                    if (!parse_value(child, depth + 1))
                        return false;
                    v.obj.push_back({std::move(k), std::move(child)});
                    skip_ws();
                    if (p < end && *p == ',') {
                        ++p;
                        continue;
                    }
                    if (p < end && *p == '}') {
                        ++p;
                        return true;
                    }
                    return false;
                }
            }
            if (c == '[') {
                v.type = ARR;
                ++p;
                skip_ws();
                if (p < end && *p == ']') {
                    ++p;
                    return true;
                }
                for (;;) {
                    Value child;
                    if (!parse_value(child, depth + 1))
                        return false;
                    v.arr.push_back(std::move(child));
                    skip_ws();
                    if (p < end && *p == ',') {
                        ++p;
                        continue;
                    }
                    if (p < end && *p == ']') {
                        ++p;
                        return true;
                    }
                    return false;
                }
            }
            if (c == '"') {
                v.type = STR;
                return parse_string(v.str);
            }
            if (end - p >= 4 && strncmp(p, "true", 4) == 0) {
                v.type = BOOL;
                v.b = true;
                p += 4;
                return true;
            }
            if (end - p >= 5 && strncmp(p, "false", 5) == 0) {
                v.type = BOOL;
                v.b = false;
                p += 5;
                return true;
            }
            if (end - p >= 4 && strncmp(p, "null", 4) == 0) {
                v.type = NUL;
                p += 4;
                return true;
            }
            // number
            {
                const char* start = p;
                if (p < end && (*p == '-' || *p == '+'))
                    ++p;
                bool digits = false;
                while (p < end && (*p >= '0' && *p <= '9')) {
                    ++p;
                    digits = true;
                }
                if (p < end && *p == '.') {
                    ++p;
                    while (p < end && (*p >= '0' && *p <= '9')) {
                        ++p;
                        digits = true;
                    }
                }
                if (p < end && (*p == 'e' || *p == 'E')) {
                    ++p;
                    if (p < end && (*p == '-' || *p == '+'))
                        ++p;
                    while (p < end && (*p >= '0' && *p <= '9'))
                        ++p;
                }
                if (!digits)
                    return false;
                std::string numstr(start, p - start);
                v.type = NUM;
                v.num = std::strtod(numstr.c_str(), nullptr);
                return true;
            }
        }
    };

    static bool parse(const std::string& s, Value& out) {
        Parser ps{s.data(), s.data() + s.size()};
        out = Value();
        if (!ps.parse_value(out))
            return false;
        ps.skip_ws();
        return ps.p == ps.end;
    }
};

} // namespace mj
