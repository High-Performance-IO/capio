#include "control/json_writer.hpp"

#include <cmath>
#include <cstdio>

void JsonWriter::_separate() {
    if (_after_key) {
        _after_key = false;
        return;
    }
    if (!_not_empty.empty()) {
        if (_not_empty.back()) {
            _text.push_back(',');
        }
        _not_empty.back() = true;
    }
}

void JsonWriter::_string(const std::string_view text) {
    _text.push_back('"');
    for (const char c : text) {
        switch (c) {
        case '"':
            _text += "\\\"";
            break;
        case '\\':
            _text += "\\\\";
            break;
        case '\n':
            _text += "\\n";
            break;
        case '\r':
            _text += "\\r";
            break;
        case '\t':
            _text += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char escaped[8];
                snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned char>(c));
                _text += escaped;
            } else {
                _text.push_back(c);
            }
        }
    }
    _text.push_back('"');
}

JsonWriter &JsonWriter::beginObject() {
    _separate();
    _text.push_back('{');
    _not_empty.push_back(false);
    return *this;
}

JsonWriter &JsonWriter::endObject() {
    _text.push_back('}');
    _not_empty.pop_back();
    return *this;
}

JsonWriter &JsonWriter::beginArray() {
    _separate();
    _text.push_back('[');
    _not_empty.push_back(false);
    return *this;
}

JsonWriter &JsonWriter::endArray() {
    _text.push_back(']');
    _not_empty.pop_back();
    return *this;
}

JsonWriter &JsonWriter::key(const std::string_view name) {
    _separate();
    _string(name);
    _text.push_back(':');
    _after_key = true;
    return *this;
}

JsonWriter &JsonWriter::value(const std::string_view text) {
    _separate();
    _string(text);
    return *this;
}

JsonWriter &JsonWriter::value(const char *text) { return value(std::string_view(text)); }

JsonWriter &JsonWriter::value(const bool flag) {
    _separate();
    _text += flag ? "true" : "false";
    return *this;
}

JsonWriter &JsonWriter::value(const long long number) {
    _separate();
    _text += std::to_string(number);
    return *this;
}

JsonWriter &JsonWriter::value(const unsigned long number) {
    _separate();
    _text += std::to_string(number);
    return *this;
}

JsonWriter &JsonWriter::value(const unsigned long long number) {
    _separate();
    _text += std::to_string(number);
    return *this;
}

JsonWriter &JsonWriter::value(const double number) {
    if (!std::isfinite(number)) {
        return null(); // JSON has no infinity nor NaN
    }
    _separate();
    char text[32];
    snprintf(text, sizeof(text), "%.6g", number);
    _text += text;
    return *this;
}

JsonWriter &JsonWriter::null() {
    _separate();
    _text += "null";
    return *this;
}

JsonWriter &JsonWriter::raw(const std::string_view json) {
    _separate();
    _text += json;
    return *this;
}
