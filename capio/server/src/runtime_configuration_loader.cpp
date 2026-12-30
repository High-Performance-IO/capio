/**
 * @file runtime_configuration_loader.cpp
 * @brief Implementation of RuntimeConfigurationLoader multi-source configuration loading.
 */
#include "utils/runtime_configuration/loader.hpp"

#include <yaml-cpp/yaml.h>

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>

void RuntimeConfigurationLoader::loadNode(RuntimeConfigurationSchema::Values &values,
                                          const YAML::Node &node, const std::string &origin,
                                          const std::string &prefix) const {
    for (const auto &entry : node) {
        const auto name   = entry.first.as<std::string>();
        const auto key    = prefix.empty() ? name : prefix + "." + name;
        const auto &child = entry.second;
        if (child.IsMap()) {
            loadNode(values, child, origin, key);
        } else if (child.IsSequence()) {
            // A list of single-name mappings: `config: [- mtcl: {...}, - mpi: {...}]`. The names
            // are the next part of the key.
            for (const auto &item : child) {
                if (!item.IsMap()) {
                    throw std::runtime_error(origin + ": every item of '" + key +
                                             "' must be a mapping");
                }
                loadNode(values, item, origin, key);
            }
        } else if (child.IsScalar() || child.IsNull()) {
            _validator.set(values, key,
                           _validator.parseText(key, child.IsNull() ? "" : child.Scalar(), origin),
                           origin);
        } else {
            throw std::runtime_error(origin + ": '" + key + "' must be a single value or a list");
        }
    }
}

void RuntimeConfigurationLoader::loadFile(RuntimeConfigurationSchema::Values &values,
                                          const std::filesystem::path &file) const {
    YAML::Node document;
    try {
        document = YAML::LoadFile(file.string());
    } catch (const YAML::BadFile &) {
        throw std::runtime_error("cannot read " + file.string());
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(file.string() + ":" + std::to_string(error.mark.line + 1) + ":" +
                                 std::to_string(error.mark.column + 1) + ": " + error.msg);
    }
    if (!document.IsNull() && !document.IsMap()) {
        throw std::runtime_error(file.string() + ": expected a mapping of settings");
    }
    try {
        loadNode(values, document, file.string());
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(file.string() + ": " + error.msg);
    }
}

void RuntimeConfigurationLoader::loadOverrides(RuntimeConfigurationSchema::Values &values,
                                               const std::vector<std::string> &assignments) const {
    for (const auto &assignment : assignments) {
        const auto equal = assignment.find('=');
        if (equal == std::string::npos || equal == 0) {
            throw std::runtime_error("invalid override '" + assignment + "', expected key=value");
        }
        const auto key    = assignment.substr(0, equal);
        const auto origin = "override '" + assignment + "'";
        _validator.set(values, key, _validator.parseText(key, assignment.substr(equal + 1), origin),
                       origin);
    }
}

RuntimeConfigurationSchema::Values
RuntimeConfigurationLoader::load(const std::optional<std::filesystem::path> &file,
                                 const std::vector<std::string> &overrides) const {
    RuntimeConfigurationSchema::Values values;
    for (const auto &option : _schema.options()) {
        if (_schema.section(option.key) == "capio") {
            values[option.key] = option.defaultValue;
        }
        // CAPIO-CL applies its own defaults to keys that are not set.
        if (option.environment != nullptr) {
            if (const char *environment = std::getenv(option.environment);
                environment != nullptr && *environment != '\0') {
                _validator.set(values, option.key,
                               _validator.parseText(option.key, environment, option.environment),
                               std::string{"environment variable "} + option.environment);
            }
        }
    }

    if (file) {
        loadFile(values, *file);
    }
    loadOverrides(values, overrides);
    return values;
}
