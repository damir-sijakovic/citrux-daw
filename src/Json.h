#pragma once
// A small JSON reader / writer (for the Drum Synth's Geonkick preset files): a tree of values,
// parsed from text and written back compact (one line).
#include <string>
#include <utility>
#include <vector>

namespace daw {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> items;                           // Array
    std::vector<std::pair<std::string, Json>> members; // Object, in file order

    // nullptr if not an object or no such member
    const Json* get(const std::string& key) const;
    bool isNum() const { return type == Number; }
    bool isBool() const { return type == Bool; }
    bool isObj() const { return type == Object; }
    bool isArr() const { return type == Array; }
    bool isStr() const { return type == String; }
    double num(double def = 0) const { return type == Number ? n : def; }

    static bool Parse(const std::string& text, Json& out, std::string& error);
    std::string Dump() const; // compact, no newlines
};

} // namespace daw
