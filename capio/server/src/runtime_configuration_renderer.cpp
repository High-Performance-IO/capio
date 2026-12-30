/**
 * @file runtime_configuration_renderer.cpp
 * @brief Implementation of RuntimeConfigurationRenderer YAML template and value formatting.
 */
#include "utils/runtime_configuration/renderer.hpp"

#include "common/constants.hpp"

#include <algorithm>
#include <sstream>

void RuntimeConfigurationRenderer::writeTemplate(std::ostream &output) const {
    output << CAPIO_SERVER_CONFIG_INTRO;
    std::vector<std::string> open;
    for (const auto &option : _schema.options()) {
        const auto parts = splitKey(option.key);
        if (const auto title = _schema.groupTitles().find(option.key);
            title != _schema.groupTitles().end()) {
            output << "\n# " << title->second << "\n# " << std::string(title->second.size(), '-')
                   << '\n';
            if (option.key == "capiocl.config_path") {
                writeComment(output, CAPIO_SERVER_CONFIG_CAPIOCL_HELP, "", "");
            }
        }
        // Uncommenting a key means uncommenting the names above it as well.
        const std::string_view comment = _schema.commentedInTemplate(option.key) ? "# " : "";
        writeHeaders(output, comment, parts, open);
        const std::string indent((parts.size() - 1) * 2, ' ');
        auto help = option.help;
        if (option.environment != nullptr) {
            std::string environmentHelp = CAPIO_SERVER_CONFIG_ENV_HELP;
            environmentHelp.replace(environmentHelp.find("%s"), 2, option.environment);
            help += (help.empty() ? "" : " ") + environmentHelp;
        }
        writeComment(output, help, "", indent);
        output << indent << comment << parts.back() << ": " << toYaml(option.defaultValue) << '\n';
    }
}

void RuntimeConfigurationRenderer::write(const RuntimeConfigurationSchema::Values &values,
                                         std::ostream &output) const {
    std::vector<std::string> open;
    for (const auto &[key, value] : values) {
        const auto parts = splitKey(key);
        writeHeaders(output, "", parts, open);
        output << std::string((parts.size() - 1) * 2, ' ') << parts.back() << ": " << toYaml(value)
               << '\n';
    }
}

std::string RuntimeConfigurationRenderer::toYaml(const RuntimeConfigurationSchema::Value &value) {
    if (const auto *string = std::get_if<std::string>(&value)) {
        std::string quoted = "\"";
        for (const char character : *string) {
            if (character == '"' || character == '\\') {
                quoted += '\\';
            }
            quoted += character;
        }
        return quoted + '"';
    }
    if (const auto *boolean = std::get_if<bool>(&value)) {
        return *boolean ? "true" : "false";
    }
    return std::to_string(std::get<long long>(value));
}

void RuntimeConfigurationRenderer::writeComment(std::ostream &output, std::string_view comment,
                                                std::string_view prefix, std::string_view indent) {
    constexpr size_t max_line_length = 100;
    const auto width                 = max_line_length - prefix.size() - indent.size() - 2;
    while (!comment.empty()) {
        auto split = comment.size() <= width ? comment.size() : comment.rfind(' ', width);
        if (split == std::string_view::npos || split == 0) {
            split = std::min(width, comment.size());
        }
        output << prefix << indent << "# " << comment.substr(0, split) << '\n';
        comment.remove_prefix(split);
        while (!comment.empty() && comment.front() == ' ') {
            comment.remove_prefix(1);
        }
    }
}

std::vector<std::string> RuntimeConfigurationRenderer::splitKey(const std::string &key) {
    std::vector<std::string> parts;
    std::istringstream stream(key);
    for (std::string part; std::getline(stream, part, '.');) {
        parts.push_back(part);
    }
    return parts;
}

void RuntimeConfigurationRenderer::writeHeaders(std::ostream &output, std::string_view comment,
                                                const std::vector<std::string> &parts,
                                                std::vector<std::string> &open) {
    size_t common = 0;
    while (common < open.size() && common + 1 < parts.size() && open[common] == parts[common]) {
        ++common;
    }
    open.resize(common);
    for (size_t depth = common; depth + 1 < parts.size(); ++depth) {
        const bool item = depth > 0 && parts[depth - 1] == "config";
        output << std::string((item ? depth - 1 : depth) * 2, ' ') << comment << (item ? "- " : "")
               << parts[depth] << ":\n";
        open.push_back(parts[depth]);
    }
}
