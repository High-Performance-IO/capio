/**
 * @file validator.hpp
 * @brief Configuration assignment validation, root directory verification, and secret masking.
 */
#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIG_VALIDATOR_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIG_VALIDATOR_HPP

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

#include "schema.hpp"

/**
 * @brief Validates configuration assignments, verifies `capio.root`, and enforces secret masking.
 *
 * Consults RuntimeConfigurationSchema for declared types, integer `[minimum, maximum]` bounds, and
 * allowed string choices. Keys must begin with `capio.` or `capiocl.`; unknown `capio.*` keys are
 * rejected, whereas unknown `capiocl.*` keys emit a warning and are forwarded as-is. Also owns the
 * secret-masking policy (`auth_key`, `api_key`, `token` leaf names) used by ControlSerializer so
 * formatting code does not duplicate security rules.
 */
class RuntimeConfigurationValidator {
    const RuntimeConfigurationSchema &_schema; ///< Option metadata used for validation.

  public:
    /**
     * @brief Create a validator for one schema.
     * @param schema Option metadata used by validation and masking.
     */
    explicit RuntimeConfigurationValidator(const RuntimeConfigurationSchema &schema)
        : _schema(schema) {}

    /**
     * @brief Validate and store one assignment under its full key.
     * @param values Values being loaded.
     * @param key Full dotted option key.
     * @param value Parsed value to store.
     * @param origin Description of the assignment source used in errors.
     * @throws std::runtime_error On an unknown key, wrong type or invalid value.
     */
    void set(RuntimeConfigurationSchema::Values &values, const std::string &key,
             RuntimeConfigurationSchema::Value value, const std::string &origin) const;

    /**
     * @brief Convert textual input to the type declared by the schema.
     * @param key Full dotted option key.
     * @param text Text from an environment variable, YAML file or CLI override.
     * @param origin Description of the input source used in errors.
     * @return The parsed scalar value.
     * @throws std::runtime_error If the text has the wrong type.
     */
    [[nodiscard]] RuntimeConfigurationSchema::Value
    parseText(const std::string &key, const std::string &text, const std::string &origin) const;

    /**
     * @brief Whether a configuration key names a secret.
     * @param key Full dotted option key.
     * @return Whether a non-empty string value must be hidden.
     */
    [[nodiscard]] bool isSecret(std::string_view key) const;

    /**
     * @brief Copy values with every non-empty secret replaced by a placeholder.
     * @param values Resolved values, including unknown CAPIO-CL keys.
     * @return A copy suitable for rendering without exposing secrets.
     */
    [[nodiscard]] RuntimeConfigurationSchema::Values
    maskSecrets(const RuntimeConfigurationSchema::Values &values) const;

    /**
     * @brief Validate and canonicalize the configured real root directory.
     * @param values Resolved values containing capio.root.
     * @return The canonical root, or an empty path when capio.root is empty.
     * @throws std::runtime_error If capio.root is not an existing directory.
     */
    [[nodiscard]] std::filesystem::path
    validateRoot(const RuntimeConfigurationSchema::Values &values) const;
};

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIG_VALIDATOR_HPP
