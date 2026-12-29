#pragma once

#include "DelveCore/Api.h"

#include <string>
#include <string_view>
#include <vector>

namespace delve
{
// A small JSON reader for content files. It uses no exceptions, because Unreal
// turns them off, and it remembers line numbers so errors can point at the problem.
struct JsonValue
{
    enum class Type
    {
        Null,
        Boolean,
        Number,
        String,
        Array,
        Object
    };

    Type type = Type::Null;
    int line = 0;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<JsonValue> items;  // Array elements, or Object values in file order
    std::vector<std::string> keys; // Object only: keys[i] names items[i]

    DELVECORE_API const JsonValue* Find(std::string_view key) const;
};

// On failure, returns false and sets the error to "source:line: problem".
DELVECORE_API bool ParseJson(std::string_view json, std::string_view source, JsonValue& out, std::string& error);

DELVECORE_API std::string ErrorAt(std::string_view source, int line, std::string_view problem);
}
