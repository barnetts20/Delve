#include "DelveCore/Json.h"

#include <charconv>
#include <cmath>
#include <utility>

namespace delve
{
namespace
{
constexpr int kMaxDepth = 64;

class Parser
{
public:
    Parser(std::string_view inJson, std::string_view inSource, std::string& inError)
        : json(inJson)
        , source(inSource)
        , error(inError)
    {
    }

    bool ParseDocument(JsonValue& out)
    {
        SkipSpace();
        if (!ParseValue(out, 0))
        {
            return false;
        }
        SkipSpace();
        return AtEnd() || Fail("unexpected text after the end of the file's content");
    }

private:
    bool AtEnd() const { return position >= json.size(); }
    char Peek() const { return AtEnd() ? '\0' : json[position]; }

    bool Fail(std::string_view problem)
    {
        error = ErrorAt(source, line, problem);
        return false;
    }

    void SkipSpace()
    {
        while (!AtEnd() && (Peek() == ' ' || Peek() == '\t' || Peek() == '\r' || Peek() == '\n'))
        {
            line += Peek() == '\n' ? 1 : 0;
            ++position;
        }
    }

    bool Consume(char expected)
    {
        if (Peek() != expected)
        {
            return false;
        }
        ++position;
        return true;
    }

    bool ConsumeWord(std::string_view word)
    {
        if (json.substr(position, word.size()) != word)
        {
            return false;
        }
        position += word.size();
        return true;
    }

    bool ParseValue(JsonValue& out, int depth)
    {
        if (depth > kMaxDepth)
        {
            return Fail("nested too deeply");
        }
        out.line = line;
        switch (Peek())
        {
        case '{': return ParseObject(out, depth);
        case '[': return ParseArray(out, depth);
        case '"': out.type = JsonValue::Type::String; return ParseString(out.text);
        case 't': out.type = JsonValue::Type::Boolean; out.boolean = true; return ConsumeWord("true") || Fail("expected a value");
        case 'f': out.type = JsonValue::Type::Boolean; out.boolean = false; return ConsumeWord("false") || Fail("expected a value");
        case 'n': out.type = JsonValue::Type::Null; return ConsumeWord("null") || Fail("expected a value");
        default: return ParseNumber(out);
        }
    }

    bool ParseNumber(JsonValue& out)
    {
        const char first = Peek();
        if (first != '-' && (first < '0' || first > '9'))
        {
            return Fail("expected a value");
        }
        out.type = JsonValue::Type::Number;
        const char* begin = json.data() + position;
        const auto result = std::from_chars(begin, json.data() + json.size(), out.number);
        if (result.ec != std::errc() || !std::isfinite(out.number))
        {
            return Fail("this number can't be read");
        }
        position += static_cast<std::size_t>(result.ptr - begin);
        return true;
    }

    bool ParseString(std::string& out)
    {
        ++position; // opening quote
        out.clear();
        while (!AtEnd())
        {
            const char character = json[position++];
            if (character == '"')
            {
                return true;
            }
            if (static_cast<unsigned char>(character) < 0x20)
            {
                return Fail("text must end on the line it starts on");
            }
            if (character != '\\')
            {
                out.push_back(character);
                continue;
            }
            const char escaped = AtEnd() ? '\0' : json[position++];
            switch (escaped)
            {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            default: return Fail("unsupported escape in text; write the character directly as UTF-8");
            }
        }
        return Fail("text is missing its closing quote");
    }

    bool ParseArray(JsonValue& out, int depth)
    {
        out.type = JsonValue::Type::Array;
        ++position;
        SkipSpace();
        if (Consume(']'))
        {
            return true;
        }
        while (true)
        {
            SkipSpace();
            if (!ParseValue(out.items.emplace_back(), depth + 1))
            {
                return false;
            }
            SkipSpace();
            if (Consume(']'))
            {
                return true;
            }
            if (!Consume(','))
            {
                return Fail("expected ',' or ']'");
            }
        }
    }

    bool ParseObject(JsonValue& out, int depth)
    {
        out.type = JsonValue::Type::Object;
        ++position;
        SkipSpace();
        if (Consume('}'))
        {
            return true;
        }
        while (true)
        {
            SkipSpace();
            if (Peek() != '"')
            {
                return Fail("expected a field name in quotes");
            }
            std::string key;
            if (!ParseString(key))
            {
                return false;
            }
            if (out.Find(key) != nullptr)
            {
                return Fail("field \"" + key + "\" appears twice");
            }
            SkipSpace();
            if (!Consume(':'))
            {
                return Fail("expected ':' after field \"" + key + "\"");
            }
            SkipSpace();
            out.keys.push_back(std::move(key));
            if (!ParseValue(out.items.emplace_back(), depth + 1))
            {
                return false;
            }
            SkipSpace();
            if (Consume('}'))
            {
                return true;
            }
            if (!Consume(','))
            {
                return Fail("expected ',' or '}'");
            }
        }
    }

    std::string_view json;
    std::string_view source;
    std::string& error;
    std::size_t position = 0;
    int line = 1;
};
}

const JsonValue* JsonValue::Find(std::string_view key) const
{
    if (type != Type::Object)
    {
        return nullptr;
    }
    for (std::size_t i = 0; i < keys.size() && i < items.size(); ++i)
    {
        if (keys[i] == key)
        {
            return &items[i];
        }
    }
    return nullptr;
}

bool ParseJson(std::string_view json, std::string_view source, JsonValue& out, std::string& error)
{
    out = JsonValue{};
    if (json.substr(0, 3) == "\xEF\xBB\xBF")
    {
        json.remove_prefix(3); // some Windows editors add this marker
    }
    return Parser(json, source, error).ParseDocument(out);
}

std::string ErrorAt(std::string_view source, int line, std::string_view problem)
{
    std::string message(source);
    message += ":" + std::to_string(line) + ": ";
    message += problem;
    return message;
}
}
