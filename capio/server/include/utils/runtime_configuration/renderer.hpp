/**
 * @file renderer.hpp
 * @brief YAML template and resolved-configuration renderer.
 */
#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIG_RENDERER_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIG_RENDERER_HPP

#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "schema.hpp"

/**
 * @brief Renders configuration templates (`--genconf`) and resolved values (`--print-config`) as
 * YAML.
 *
 * Reads option metadata, group headings, wrapped help text, and template comment rules from
 * RuntimeConfigurationSchema, formatting nested keys and `config:` list items (`- <name>:`).
 * Validation and secret masking are deliberately handled by RuntimeConfigurationValidator rather
 * than by this class.
 */
class RuntimeConfigurationRenderer {
    const RuntimeConfigurationSchema &_schema; ///< Option metadata used by the template.

    /**
     * @brief Convert a scalar value to YAML text.
     * @param value Value to render.
     * @return YAML scalar text.
     */
    [[nodiscard]] static std::string toYaml(const RuntimeConfigurationSchema::Value &value);

    /**
     * @brief Write a wrapped comment line.
     * @param output Destination stream.
     * @param comment Comment text.
     * @param prefix Text before the comment indentation.
     * @param indent Comment indentation.
     */
    static void writeComment(std::ostream &output, std::string_view comment,
                             std::string_view prefix, std::string_view indent);

    /**
     * @brief Split a dotted key into its components.
     * @param key Full dotted key.
     * @return Key components in order.
     */
    [[nodiscard]] static std::vector<std::string> splitKey(const std::string &key);

    /**
     * @brief Write mapping headers needed for the next key.
     * @param output Destination stream.
     * @param comment Comment prefix for a server-chosen value.
     * @param parts Key components.
     * @param open Mapping headers currently open.
     */
    static void writeHeaders(std::ostream &output, std::string_view comment,
                             const std::vector<std::string> &parts, std::vector<std::string> &open);

  public:
    /**
     * @brief Create a renderer for one schema.
     * @param schema Option metadata used by the template.
     */
    explicit RuntimeConfigurationRenderer(const RuntimeConfigurationSchema &schema)
        : _schema(schema) {}

    /**
     * @brief Write a commented YAML template listing every option and its default.
     * @param output Destination stream.
     */
    void writeTemplate(std::ostream &output) const;

    /**
     * @brief Write resolved values as YAML.
     * @param values Values indexed by full option key.
     * @param output Destination stream.
     */
    void write(const RuntimeConfigurationSchema::Values &values, std::ostream &output) const;
};

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIG_RENDERER_HPP
