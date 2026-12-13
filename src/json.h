// A small JSON value with a writer and a parser, for record.json of My Recordings (our own files; the parser is
// strict and refuses what it does not know rather than guessing).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ldw {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(bool b) : type_(Type::Bool), b_(b) {}
    Json(int n) : type_(Type::Number), n_(n) {}
    Json(long long n) : type_(Type::Number), n_((double) n) {}
    Json(double n) : type_(Type::Number), n_(n) {}
    Json(const char * s) : type_(Type::String), s_(s) {}
    Json(const std::string & s) : type_(Type::String), s_(s) {}
    static Json array() {
        Json j;
        j.type_ = Type::Array;
        return j;
    }
    static Json object() {
        Json j;
        j.type_ = Type::Object;
        return j;
    }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool as_bool(bool def = false) const { return type_ == Type::Bool ? b_ : def; }
    double as_number(double def = 0) const { return type_ == Type::Number ? n_ : def; }
    std::string as_string(const std::string & def = "") const { return type_ == Type::String ? s_ : def; }

    // Object: insertion order is kept in the output.
    Json & set(const std::string & key, Json v);
    const Json & operator[](const std::string & key) const;  // Null when missing
    Json & at(const std::string & key);                       // inserts Null when missing
    const std::vector<std::pair<std::string, Json>> & items() const { return obj_; }

    // Array.
    Json & push(Json v);
    size_t size() const { return type_ == Type::Array ? arr_.size() : obj_.size(); }
    const Json & operator[](size_t i) const;
    std::vector<Json> & elements() { return arr_; }
    const std::vector<Json> & elements() const { return arr_; }

    std::string dump(int indent = 2) const;
    static bool parse(const std::string & text, Json & out, std::string & error);

private:
    void dump_to(std::string & out, int indent, int level) const;
    Type type_ = Type::Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

}  // namespace ldw
