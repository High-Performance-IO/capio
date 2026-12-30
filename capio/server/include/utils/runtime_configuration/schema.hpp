/**
 * @file schema.hpp
 * @brief Authoritative option metadata, defaults, and documentation schema for server settings.
 */
#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIG_SCHEMA_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIG_SCHEMA_HPP

#include <limits>
#include <map>
#include <string>
#include <variant>
#include <vector>

/**
 * @brief Declares the server configuration options and their metadata.
 *
 * Single source of truth for every `capio.*` and known `capiocl.*` option: full dotted key,
 * built-in default value, help string (from `common/constants.hpp`), mapped environment variable,
 * allowed string choices, integer bounds, template comment rules, and documentation group titles.
 * Does not load values, validate assignments, or render output.
 */
class RuntimeConfigurationSchema {
  public:
    /// @brief The value of a configuration option.
    using Value = std::variant<bool, long long, std::string>;

    /// @brief Configuration values indexed by their full option key.
    using Values = std::map<std::string, Value>;

    /// @brief The scalar type of an option value.
    enum class Kind {
        BOOL,    ///< A boolean value.
        INTEGER, ///< A signed integer value.
        STRING   ///< A string value.
    };

    /// @brief Description of one configuration option.
    struct Option {
        std::string key;                       ///< Full dotted option key.
        Value defaultValue;                    ///< Built-in default value.
        std::string help;                      ///< Help text used by generated documentation.
        const char *environment = nullptr;     ///< Environment variable that overrides the default.
        std::vector<std::string> choices = {}; ///< Allowed string values, or empty for any string.
        long long minimum = std::numeric_limits<long long>::min(); ///< Minimum integer value.
        long long maximum = std::numeric_limits<long long>::max(); ///< Maximum integer value.
    };

    /**
     * @brief Get every option in documentation order.
     * @return The immutable option table.
     */
    [[nodiscard]] const std::vector<Option> &options() const;

    /**
     * @brief Find an option by its full key.
     * @param key Full dotted option key.
     * @return The option, or nullptr when the key is not declared.
     */
    [[nodiscard]] const Option *find(const std::string &key) const;

    /**
     * @brief Get the first component of a dotted key.
     * @param key Full dotted option key.
     * @return The section name.
     */
    [[nodiscard]] std::string section(const std::string &key) const;

    /**
     * @brief Get the scalar kind of a value.
     * @param value Value whose kind is requested.
     * @return The value kind.
     */
    [[nodiscard]] Kind kindOf(const Value &value) const;

    /**
     * @brief Describe a scalar kind for an error message.
     * @param kind Kind to describe.
     * @return A human-readable kind name.
     */
    [[nodiscard]] std::string kindName(Kind kind) const;

    /**
     * @brief Whether a template leaves an option commented out.
     * @param key Full dotted option key.
     * @return Whether the server chooses this option's value.
     */
    [[nodiscard]] bool commentedInTemplate(const std::string &key) const;

    /**
     * @brief Get the documentation heading that starts each option group.
     * @return Group headings indexed by the first option key of each group.
     */
    [[nodiscard]] const std::map<std::string, std::string> &groupTitles() const;

    /**
     * @brief Convert a scalar value to its configuration text representation.
     * @param value Value to convert.
     * @return Boolean, integer or string text.
     */
    [[nodiscard]] std::string toString(const Value &value) const;
};

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIG_SCHEMA_HPP
