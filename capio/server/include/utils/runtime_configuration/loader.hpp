/**
 * @file loader.hpp
 * @brief Multi-source configuration loader (defaults, environment, YAML, and CLI overrides).
 */
#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIG_LOADER_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIG_LOADER_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "schema.hpp"
#include "validator.hpp"

namespace YAML {
class Node;
} // namespace YAML

/**
 * @brief Loads configuration values from defaults, environment, YAML, and CLI overrides.
 *
 * Applies sources in strictly increasing precedence:
 * 1. Built-in defaults from RuntimeConfigurationSchema (for `capio.*` keys; `capiocl.*` defaults
 *    are left to CAPIO-CL unless explicitly set).
 * 2. Non-empty `CAPIO_*` environment variables mapped in the schema.
 * 3. Optional YAML configuration file (supporting nested mappings and `config:` sequence-of-map
 *    entries).
 * 4. `-o`/`--set` `key=value` CLI overrides, applied in order.
 *
 * Every external assignment is parsed and validated through RuntimeConfigurationValidator. The
 * loader borrows both dependencies and does not access server globals.
 */
class RuntimeConfigurationLoader {
  private:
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

    /**
     * @brief Check whether a string is a valid POSIX environment variable name.
     * @param name Candidate variable name between `${` and `}`.
     * @return Whether @p name matches `[A-Za-z_][A-Za-z0-9_]*`.
     */
    [[nodiscard]] static bool isValidEnvVarName(std::string_view name);

    /**
     * @brief Expand `${ENV_VAR}` references in a YAML scalar value.
     *
     * Performs a single left-to-right pass, replacing `${NAME}` with `std::getenv(NAME)` and
     * `$${` with literal `${`. Does not re-expand substituted values.
     *
     * @param text Raw scalar text read from the YAML file.
     * @param key Full dotted option key, used in error messages.
     * @param origin Description of the YAML source, used in error messages.
     * @return Scalar text with all environment variable references expanded.
     * @throws std::runtime_error On an unclosed reference, invalid variable name or unset variable.
     */
    [[nodiscard]] static std::string expandEnvVars(const std::string &text, const std::string &key,
                                                   const std::string &origin);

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

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIG_LOADER_HPP
