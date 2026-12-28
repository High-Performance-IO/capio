#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIGURATION_LOADER_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIGURATION_LOADER_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "utils/runtime_configuration_schema.hpp"
#include "utils/runtime_configuration_validator.hpp"

namespace YAML {
class Node;
} // namespace YAML

/**
 * @brief Loads configuration values from defaults, environment, YAML and CLI overrides.
 *
 * The loader applies sources in increasing precedence and delegates every assignment to the
 * validator. It does not own the option schema or render the resulting values.
 */
class RuntimeConfigurationLoader {
    const RuntimeConfigurationSchema &_schema;       ///< Option metadata and defaults.
    const RuntimeConfigurationValidator &_validator; ///< Assignment validation and conversion.

    /**
     * @brief Add the scalars of a YAML mapping to values, joining nested mapping names.
     * @param values Values being loaded.
     * @param node YAML mapping or sequence node.
     * @param origin Description of the YAML source used in errors.
     * @param prefix Names of the containing mappings.
     * @throws std::runtime_error On an invalid YAML shape, key or value.
     */
    void loadNode(RuntimeConfigurationSchema::Values &values, const YAML::Node &node,
                  const std::string &origin, const std::string &prefix = "") const;

    /**
     * @brief Load and validate one YAML file into values.
     * @param values Values being loaded.
     * @param file YAML file to read.
     * @throws std::runtime_error On a file, YAML shape, key or value error.
     */
    void loadFile(RuntimeConfigurationSchema::Values &values,
                  const std::filesystem::path &file) const;

    /**
     * @brief Apply CLI key=value assignments in order.
     * @param values Values being loaded.
     * @param assignments CLI assignments.
     * @throws std::runtime_error On a malformed assignment, key or value.
     */
    void loadOverrides(RuntimeConfigurationSchema::Values &values,
                       const std::vector<std::string> &assignments) const;

  public:
    /**
     * @brief Create a loader with explicit schema and validator dependencies.
     * @param schema Option metadata and defaults.
     * @param validator Assignment validation and textual conversion.
     */
    RuntimeConfigurationLoader(const RuntimeConfigurationSchema &schema,
                               const RuntimeConfigurationValidator &validator)
        : _schema(schema), _validator(validator) {}

    /**
     * @brief Resolve values from all supported input sources.
     * @param file Optional YAML configuration file.
     * @param overrides CLI key=value assignments, applied in order after the file.
     * @return Resolved values, with CAPIO defaults and user-set CAPIO-CL values.
     * @throws std::runtime_error On a file, key, type or value error.
     */
    [[nodiscard]] RuntimeConfigurationSchema::Values
    load(const std::optional<std::filesystem::path> &file,
         const std::vector<std::string> &overrides) const;
};

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIGURATION_LOADER_HPP
