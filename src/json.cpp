#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace ldw {

namespace {
const Json kNull;
}

Json & Json::set(const std::string & key, Json v) {
    type_ = Type::Object;
    for (auto & kv : obj_)
        if (kv.first == key) {
            kv.second = std::move(v);
            return kv.second;
        }
    obj_.emplace_back(key, std::move(v));
    return obj_.back().second;
}

const Json & Json::operator[](const std::string & key) const {
    if (type_ != Type::Object) return kNull;
    for (const auto & kv : obj_)
        if (kv.first == key) return kv.second;
    return kNull;
}

Json & Json::at(const std::string & key) {
    for (auto & kv : obj_)
        if (kv.first == key) return kv.second;
    return set(key, Json());
}

Json & Json::push(Json v) {
    type_ = Type::Array;
    arr_.push_back(std::move(v));
    return arr_.back();
}

const Json & Json::operator[](size_t i) const {
    return type_ == Type::Array && i < arr_.size() ? arr_[i] : kNull;
}

namespace {

void escape(std::string & out, const std::string & s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof(b), "\\u%04x", c);
                    out += b;
                } else {
                    out += (char) c;
                }
        }
    }
    out += '"';
}

}  // namespace

void Json::dump_to(std::string & out, int indent, int level) const {
    auto newline = [&](int l) {
        if (indent <= 0) return;
        out += '\n';
        out.append((size_t) (indent * l), ' ');
    };
    switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += b_ ? "true" : "false"; break;
        case Type::Number: {
            if (!std::isfinite(n_)) {
                out += "null";
            } else if (n_ == std::floor(n_) && std::fabs(n_) < 9e15) {
                out += std::to_string((long long) n_);
            } else {
                char b[32];
                std::snprintf(b, sizeof(b), "%.6g", n_);
                out += b;
            }
            break;
        }
        case Type::String: escape(out, s_); break;
        case Type::Array:
            out += '[';
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) out += ',';
                newline(level + 1);
                arr_[i].dump_to(out, indent, level + 1);
            }
            if (!arr_.empty()) newline(level);
            out += ']';
            break;
        case Type::Object:
            out += '{';
            for (size_t i = 0; i < obj_.size(); ++i) {
                if (i) out += ',';
                newline(level + 1);
                escape(out, obj_[i].first);
                out += indent > 0 ? ": " : ":";
                obj_[i].second.dump_to(out, indent, level + 1);
            }
            if (!obj_.empty()) newline(level);
            out += '}';
            break;
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    if (indent > 0) out += '\n';
    return out;
}

namespace {

struct Parser {
    const std::string & s;
    size_t i = 0;
    std::string error;
    int depth = 0;

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool fail(const char * what) {
        if (error.empty()) error = std::string(what) + " at offset " + std::to_string(i);
        return false;
    }
    static void utf8(std::string & out, unsigned cp) {
        if (cp < 0x80) {
            out += (char) cp;
        } else if (cp < 0x800) {
            out += (char) (0xC0 | (cp >> 6));
            out += (char) (0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char) (0xE0 | (cp >> 12));
            out += (char) (0x80 | ((cp >> 6) & 0x3F));
            out += (char) (0x80 | (cp & 0x3F));
        } else {
            out += (char) (0xF0 | (cp >> 18));
            out += (char) (0x80 | ((cp >> 12) & 0x3F));
            out += (char) (0x80 | ((cp >> 6) & 0x3F));
            out += (char) (0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned & v) {
        if (i + 4 > s.size()) return fail("short \\u escape");
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned) (c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned) (c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned) (c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }
    bool string(std::string & out) {
        if (s[i] != '"') return fail("expected a string");
        ++i;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i >= s.size()) break;
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        unsigned lo;
                        if (!hex4(lo)) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }
    bool value(Json & out) {
        if (++depth > 64) return fail("too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        const char c = s[i];
        bool ok = true;
        if (c == '{') {
            ++i;
            out = Json::object();
            ws();
            if (i < s.size() && s[i] == '}') {
                ++i;
            } else {
                for (;;) {
                    ws();
                    std::string key;
                    if (i >= s.size() || !string(key)) return fail("expected a key");
                    ws();
                    if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                    ++i;
                    Json v;
                    if (!value(v)) return false;
                    out.set(key, std::move(v));
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < s.size() && s[i] == '}') {
                        ++i;
                        break;
                    }
                    return fail("expected ',' or '}'");
                }
            }
        } else if (c == '[') {
            ++i;
            out = Json::array();
            ws();
            if (i < s.size() && s[i] == ']') {
                ++i;
            } else {
                for (;;) {
                    Json v;
                    if (!value(v)) return false;
                    out.push(std::move(v));
                    ws();
                    if (i < s.size() && s[i] == ',') {
                        ++i;
                        continue;
                    }
                    if (i < s.size() && s[i] == ']') {
                        ++i;
                        break;
                    }
                    return fail("expected ',' or ']'");
                }
            }
        } else if (c == '"') {
            std::string str;
            ok = string(str);
            out = Json(str);
        } else if (s.compare(i, 4, "true") == 0) {
            i += 4;
            out = Json(true);
        } else if (s.compare(i, 5, "false") == 0) {
            i += 5;
            out = Json(false);
        } else if (s.compare(i, 4, "null") == 0) {
            i += 4;
            out = Json();
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            const char * begin = s.c_str() + i;
            char * end = nullptr;
            const double d = std::strtod(begin, &end);
            if (end == begin) return fail("bad number");
            i += (size_t) (end - begin);
            out = Json(d);
        } else {
            return fail("unexpected character");
        }
        --depth;
        return ok;
    }
};

}  // namespace

bool Json::parse(const std::string & text, Json & out, std::string & error) {
    Parser p{text};
    if (!p.value(out)) {
        error = p.error;
        return false;
    }
    p.ws();
    if (p.i != text.size()) {
        error = "trailing data at offset " + std::to_string(p.i);
        return false;
    }
    return true;
}

}  // namespace ldw
