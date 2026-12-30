/**
 * @file runtime_configuration_validator.cpp
 * @brief Implementation of RuntimeConfigurationValidator type/range checks and secret masking.
 */
#include "utils/runtime_configuration/validator.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>
#include <system_error>
#include <utility>

void RuntimeConfigurationValidator::set(RuntimeConfigurationSchema::Values &values,
                                        const std::string &key,
                                        RuntimeConfigurationSchema::Value value,
                                        const std::string &origin) const {
    const auto section = _schema.section(key);
    if (section != "capio" && section != "capiocl") {
        throw std::runtime_error(origin + ": unknown key '" + key +
                                 "' (keys must start with 'capio.' or 'capiocl.')");
    }
    const auto *option = _schema.find(key);
    if (option == nullptr) {
        if (section == "capio") {
            throw std::runtime_error(origin + ": unknown key '" + key +
                                     "' (run 'capio_server --genconf' to list valid keys)");
        }
        // Accept unknown CAPIO-CL keys so newer CAPIO-CL releases can be configured as well.
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "%s: unknown CAPIO-CL key '%s' forwarded as is",
                         origin.c_str(), key.c_str());
        values[key] = std::move(value);
        return;
    }

    const auto expected = _schema.kindOf(option->defaultValue);
    if (_schema.kindOf(value) != expected) {
        throw std::runtime_error(origin + ": '" + key + "' must be " + _schema.kindName(expected));
    }
    if (const auto *integer = std::get_if<long long>(&value);
        integer && (*integer < option->minimum || *integer > option->maximum)) {
        throw std::runtime_error(origin + ": '" + key + "' must be between " +
                                 std::to_string(option->minimum) + " and " +
                                 std::to_string(option->maximum));
    }
    if (!option->choices.empty()) {
        const auto &string = std::get<std::string>(value);
        if (std::find(option->choices.begin(), option->choices.end(), string) ==
            option->choices.end()) {
            std::string allowed;
            for (const auto &choice : option->choices) {
                allowed += (allowed.empty() ? "'" : ", '") + choice + "'";
            }
            throw std::runtime_error(origin + ": invalid value '" + string + "' for '" + key +
                                     "' (allowed: " + allowed + ")");
        }
    }
    values[key] = std::move(value);
}

RuntimeConfigurationSchema::Value
RuntimeConfigurationValidator::parseText(const std::string &key, const std::string &text,
                                         const std::string &origin) const {
    const auto *option = _schema.find(key);
    if (option == nullptr) {
        return text;
    }
    switch (_schema.kindOf(option->defaultValue)) {
    case RuntimeConfigurationSchema::Kind::BOOL:
        if (text == "true" || text == "false") {
            return text == "true";
        }
        throw std::runtime_error(origin + ": '" + key + "' must be true or false, got '" + text +
                                 "'");
    case RuntimeConfigurationSchema::Kind::INTEGER: {
        long long number        = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
        if (error != std::errc() || end != text.data() + text.size()) {
            throw std::runtime_error(origin + ": '" + key + "' must be an integer, got '" + text +
                                     "'");
        }
        return number;
    }
    default:
        return text;
    }
}

bool RuntimeConfigurationValidator::isSecret(const std::string_view key) const {
    constexpr std::array<std::string_view, 3> names = {"auth_key", "api_key", "token"};
    const auto name                                 = key.substr(key.rfind('.') + 1);
    return std::find(names.begin(), names.end(), name) != names.end();
}

RuntimeConfigurationSchema::Values
RuntimeConfigurationValidator::maskSecrets(const RuntimeConfigurationSchema::Values &values) const {
    auto masked = values;
    for (auto &[key, value] : masked) {
        const auto *text = std::get_if<std::string>(&value);
        if (text != nullptr && !text->empty() && isSecret(key)) {
            value = std::string{"<hidden>"};
        }
    }
    return masked;
}

std::filesystem::path RuntimeConfigurationValidator::validateRoot(
    const RuntimeConfigurationSchema::Values &values) const {
    const auto &directory = std::get<std::string>(values.at("capio.root"));
    if (directory.empty()) {
        return {};
    }
    std::error_code error;
    const auto root = std::filesystem::canonical(directory, error);
    if (error || !std::filesystem::is_directory(root, error)) {
        throw std::runtime_error("capio.root '" + directory + "' must be an existing directory");
    }
    return root;
}
