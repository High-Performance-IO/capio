#include "utils/runtime_configuration.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "capiocl/configuration.h"
#include "capiocl/parser.h"
#include "common/constants.hpp"
#include "control/json_writer.hpp"
#include "utils/common.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <variant>

namespace {

using Value    = std::variant<bool, long long, std::string>;
using ValueMap = std::map<std::string, Value>;

enum class Kind { BOOL, INTEGER, STRING };

/// @brief Description of a single configuration option. This table is the single source of truth
/// for defaults, validation, documentation and the generated template.
struct Option {
    std::string key;
    Value default_value;
    std::string help;
    /// @brief Environment variable that, if set, replaces the built-in default
    const char *env                  = nullptr;
    std::vector<std::string> choices = {};
    long long min                    = LLONG_MIN;
    long long max                    = LLONG_MAX;
    /// @brief Whether the value is a secret, which the control service does not show
    bool secret                      = false;
};

constexpr std::string_view CAPIO_SECTION   = "capio";
constexpr std::string_view CAPIOCL_SECTION = "capiocl";

const std::vector<Option> &options() {
    static const std::vector<Option> table = {
        // CAPIO server
        {"capio.root", std::string{""}, CAPIO_SERVER_CONFIG_ROOT_HELP},
        {"capio.metadata_dir", std::string{""}, CAPIO_SERVER_CONFIG_METADATA_DIR_HELP,
         "CAPIO_METADATA_DIR"},
        {"capio.storage.file_initial_size",
         static_cast<long long>(CAPIO_DEFAULT_FILE_INITIAL_SIZE),
         CAPIO_SERVER_CONFIG_FILE_INITIAL_SIZE_HELP,
         "CAPIO_FILE_INIT_SIZE",
         {},
         1},
        {"capio.storage.prefetch_data_size",
         0LL,
         CAPIO_SERVER_CONFIG_PREFETCH_DATA_SIZE_HELP,
         "CAPIO_PREFETCH_DATA_SIZE",
         {},
         0},
        {"capio.cache.lines",
         static_cast<long long>(CAPIO_CACHE_LINES_DEFAULT),
         CAPIO_SERVER_CONFIG_CACHE_LINES_HELP,
         "CAPIO_CACHE_LINES",
         {},
         1},
        {"capio.cache.line_size",
         static_cast<long long>(CAPIO_CACHE_LINE_SIZE_DEFAULT),
         CAPIO_SERVER_CONFIG_CACHE_LINE_SIZE_HELP,
         "CAPIO_CACHE_LINE_SIZE",
         {},
         1},
        {"capio.discovery.selected",
         std::string{CAPIO_MCAST_PROTO_FLAG},
         CAPIO_SERVER_CONFIG_DISCOVERY_TYPE_HELP,
         nullptr,
         {CAPIO_MCAST_PROTO_FLAG, CAPIO_FS_PROTO_FLAG, CAPIO_HEADSCALE_PROTO_FLAG}},
        {"capio.discovery.config.mcast.address", std::string{CAPIO_MCAST_ADV_DEFAULT_ADDR},
         CAPIO_SERVER_CONFIG_MCAST_ADDRESS_HELP},
        {"capio.discovery.config.mcast.port",
         static_cast<long long>(CAPIO_MCAST_ADV_DEFAULT_PORT),
         CAPIO_SERVER_CONFIG_MCAST_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capio.discovery.config.fs.token_directory", std::string{CAPIO_FS_DEFAULT_TOKEN_DIRECTORY},
         CAPIO_SERVER_CONFIG_TOKEN_DIRECTORY_HELP},
        {"capio.discovery.config.headscale.tag", std::string{},
         CAPIO_SERVER_CONFIG_HEADSCALE_TAG_HELP},
        {"capio.backend.selected", std::string{"none"}, CAPIO_SERVER_CONFIG_BACKEND_TYPE_HELP},
        {"capio.backend.config.mtcl.protocol", std::string{CAPIO_MTCL_DEFAULT_PROTOCOL},
         CAPIO_SERVER_CONFIG_MTCL_PROTOCOL_HELP},
        {"capio.backend.config.mtcl.port",
         static_cast<long long>(CAPIO_MTCL_DEFAULT_PORT),
         CAPIO_SERVER_CONFIG_MTCL_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capio.backend.config.mtcl.poll_interval_us",
         static_cast<long long>(CAPIO_MTCL_DEFAULT_POLL_INTERVAL),
         CAPIO_SERVER_CONFIG_MTCL_POLL_INTERVAL_HELP,
         nullptr,
         {},
         1,
         INT_MAX},
        {"capio.backend.config.tailnet.control_url", std::string{},
         CAPIO_SERVER_CONFIG_TAILNET_URL_HELP},
        {"capio.backend.config.tailnet.auth_key",
         std::string{},
         CAPIO_SERVER_CONFIG_TAILNET_AUTH_KEY_HELP,
         "CAPIO_TAILNET_AUTHKEY",
         {},
         LLONG_MIN,
         LLONG_MAX,
         true},
        {"capio.backend.config.tailnet.hostname", std::string{},
         CAPIO_SERVER_CONFIG_TAILNET_HOSTNAME_HELP},
        {"capio.backend.config.tailnet.port",
         static_cast<long long>(CAPIO_TAILNET_DEFAULT_PORT),
         CAPIO_SERVER_CONFIG_TAILNET_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capio.backend.config.tailnet.state_dir", std::string{".capio_tailnet"},
         CAPIO_SERVER_CONFIG_TAILNET_STATE_DIR_HELP},
        {"capio.location.query_timeout_ms",
         static_cast<long long>(CAPIO_LOCATION_QUERY_TIMEOUT_DEFAULT_MS),
         CAPIO_SERVER_CONFIG_LOCATION_QUERY_TIMEOUT_HELP,
         nullptr,
         {},
         1},
        {"capio.location.requery_interval_ms",
         static_cast<long long>(CAPIO_LOCATION_REQUERY_INTERVAL_DEFAULT_MS),
         CAPIO_SERVER_CONFIG_LOCATION_REQUERY_INTERVAL_HELP,
         nullptr,
         {},
         1},
        {"capio.polling.max_interval_ms",
         static_cast<long long>(CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS),
         CAPIO_SERVER_CONFIG_POLL_MAX_INTERVAL_HELP,
         nullptr,
         {},
         1},
        {"capio.control.enabled", false, CAPIO_SERVER_CONFIG_CONTROL_ENABLED_HELP},
        {"capio.control.socket", std::string{}, CAPIO_SERVER_CONFIG_CONTROL_SOCKET_HELP},
        {"capio.control.address", std::string{}, CAPIO_SERVER_CONFIG_CONTROL_ADDRESS_HELP},
        {"capio.control.tailnet_port",
         0LL,
         CAPIO_SERVER_CONFIG_CONTROL_TAILNET_PORT_HELP,
         nullptr,
         {},
         0,
         65535},
        {"capio.control.token",
         std::string{},
         CAPIO_SERVER_CONFIG_CONTROL_TOKEN_HELP,
         "CAPIO_CONTROL_TOKEN",
         {},
         LLONG_MIN,
         LLONG_MAX,
         true},
        {"capio.control.relay_timeout_ms",
         static_cast<long long>(CAPIO_CONTROL_RELAY_TIMEOUT_DEFAULT_MS),
         CAPIO_SERVER_CONFIG_CONTROL_RELAY_TIMEOUT_HELP,
         nullptr,
         {},
         1},
        {"capio.continue_on_error", false, CAPIO_SERVER_CONFIG_CONTINUE_ON_ERROR_HELP},

        // CAPIO-CL. These keys are forwarded to CAPIO-CL only when set; the others take the CAPIO
        // server's choice, described in their help, or CAPIO-CL's default.
        {"capiocl.config_path", std::string{""}, CAPIO_SERVER_CONFIG_CL_CONFIG_PATH_HELP},
        {"capiocl.resolve_path", std::string{"/"}, CAPIO_SERVER_CONFIG_CL_RESOLVE_PATH_HELP},
        {"capiocl.workflow_name", std::string{CAPIO_DEFAULT_WORKFLOW_NAME},
         CAPIO_SERVER_CONFIG_CL_WORKFLOW_NAME_HELP, "CAPIO_WORKFLOW_NAME"},
        {"capiocl.store_all_in_memory", false, CAPIO_SERVER_CONFIG_CL_STORE_ALL_IN_MEMORY_HELP},
        {"capiocl.dynamic_api.enabled", false, CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_ENABLED_HELP},
        {"capiocl.dynamic_api.ip", std::string{"224.224.224.3"},
         CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_IP_HELP},
        {"capiocl.dynamic_api.port",
         11223LL,
         CAPIO_SERVER_CONFIG_CL_DYNAMIC_API_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capiocl.monitor.mcast.enabled", true, CAPIO_SERVER_CONFIG_CL_MCAST_ENABLED_HELP},
        {"capiocl.monitor.mcast.delay_ms",
         300LL,
         CAPIO_SERVER_CONFIG_CL_MCAST_DELAY_HELP,
         nullptr,
         {},
         0},
        {"capiocl.monitor.mcast.commit.ip", std::string{"224.224.224.1"},
         CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_IP_HELP},
        {"capiocl.monitor.mcast.commit.port",
         12345LL,
         CAPIO_SERVER_CONFIG_CL_MCAST_COMMIT_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capiocl.monitor.mcast.homenode.ip", std::string{"224.224.224.2"},
         CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_IP_HELP},
        {"capiocl.monitor.mcast.homenode.port",
         12345LL,
         CAPIO_SERVER_CONFIG_CL_MCAST_HOMENODE_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capiocl.monitor.filesystem.enabled", false, CAPIO_SERVER_CONFIG_CL_FS_ENABLED_HELP},
        {"capiocl.monitor.filesystem.root", std::string{""}, CAPIO_SERVER_CONFIG_CL_FS_ROOT_HELP},
        {"capiocl.monitor.filesystem.metadata_dir", std::string{""},
         CAPIO_SERVER_CONFIG_CL_FS_METADATA_DIR_HELP},
    };
    return table;
} // namespace

/// @brief Whether the template shows @p key commented out: the server chooses its value, from the
/// configuration file of CAPIO-CL or from capio.root, and a value written in the file would
/// override that choice
bool commented_in_template(const std::string &key) {
    return key == "capiocl.workflow_name" || key == "capiocl.monitor.filesystem.enabled" ||
           key == "capiocl.monitor.filesystem.root" ||
           key == "capiocl.monitor.filesystem.metadata_dir";
}

const Option *find_option(const std::string &key) {
    const auto &table = options();
    const auto it =
        std::find_if(table.begin(), table.end(), [&](const Option &o) { return o.key == key; });
    return it == table.end() ? nullptr : &*it;
}

Kind kind_of(const Value &value) { return static_cast<Kind>(value.index()); }

const char *kind_name(Kind kind) {
    switch (kind) {
    case Kind::BOOL:
        return "a boolean";
    case Kind::INTEGER:
        return "an integer";
    default:
        return "a string";
    }
}

std::string section_of(const std::string &key) { return key.substr(0, key.find('.')); }

std::string to_string(const Value &value) {
    if (const auto *b = std::get_if<bool>(&value)) {
        return *b ? "true" : "false";
    }
    if (const auto *i = std::get_if<long long>(&value)) {
        return std::to_string(*i);
    }
    return std::get<std::string>(value);
}

/// @brief Validate @p value against the option table and store it under @p key.
void set_value(ValueMap &values, const std::string &key, Value value, const std::string &origin) {
    const auto section = section_of(key);
    if (section != CAPIO_SECTION && section != CAPIOCL_SECTION) {
        throw std::runtime_error(origin + ": unknown key '" + key +
                                 "' (keys must start with 'capio.' or 'capiocl.')");
    }
    const auto *option = find_option(key);
    if (option == nullptr) {
        if (section == CAPIO_SECTION) {
            throw std::runtime_error(origin + ": unknown key '" + key +
                                     "' (run 'capio_server --genconf' to list valid keys)");
        }
        // Accept unknown CAPIO-CL keys so newer CAPIO-CL releases can be configured as well
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "%s: unknown CAPIO-CL key '%s' forwarded as is",
                         origin.c_str(), key.c_str());
        values[key] = std::move(value);
        return;
    }

    const auto expected = kind_of(option->default_value);
    if (kind_of(value) != expected) {
        throw std::runtime_error(origin + ": '" + key + "' must be " + kind_name(expected));
    }
    if (const auto *i = std::get_if<long long>(&value);
        i && (*i < option->min || *i > option->max)) {
        throw std::runtime_error(origin + ": '" + key + "' must be between " +
                                 std::to_string(option->min) + " and " +
                                 std::to_string(option->max));
    }
    if (!option->choices.empty()) {
        const auto &s = std::get<std::string>(value);
        if (std::find(option->choices.begin(), option->choices.end(), s) == option->choices.end()) {
            std::string allowed;
            for (const auto &choice : option->choices) {
                allowed += (allowed.empty() ? "'" : ", '") + choice + "'";
            }
            throw std::runtime_error(origin + ": invalid value '" + s + "' for '" + key +
                                     "' (allowed: " + allowed + ")");
        }
    }
    values[key] = std::move(value);
}

/// @brief Convert a textual value (environment variable or command line) to the type of @p key.
Value parse_text(const std::string &key, const std::string &text, const std::string &origin) {
    const auto *option = find_option(key);
    if (option == nullptr) {
        return text;
    }
    switch (kind_of(option->default_value)) {
    case Kind::BOOL:
        if (text == "true" || text == "false") {
            return text == "true";
        }
        throw std::runtime_error(origin + ": '" + key + "' must be true or false, got '" + text +
                                 "'");
    case Kind::INTEGER: {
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

/// @brief Add the scalars of a YAML mapping to @p values, joining the names of nested mappings
void load_node(ValueMap &values, const YAML::Node &node, const std::string &origin,
               const std::string &prefix = "") {
    for (const auto &entry : node) {
        const auto name   = entry.first.as<std::string>();
        const auto key    = prefix.empty() ? name : prefix + "." + name;
        const auto &child = entry.second;
        if (child.IsMap()) {
            load_node(values, child, origin, key);
        } else if (child.IsSequence()) {
            // A list of single-name mappings: `config: [- mtcl: {...}, - mpi: {...}]`. The names
            // are the next part of the key
            for (const auto &item : child) {
                if (!item.IsMap()) {
                    throw std::runtime_error(origin + ": every item of '" + key +
                                             "' must be a mapping");
                }
                load_node(values, item, origin, key);
            }
        } else if (child.IsScalar() || child.IsNull()) {
            set_value(values, key, parse_text(key, child.IsNull() ? "" : child.Scalar(), origin),
                      origin);
        } else {
            throw std::runtime_error(origin + ": '" + key + "' must be a single value or a list");
        }
    }
}

/// @brief Add the settings of the YAML file @p file to @p values
void load_file(ValueMap &values, const std::filesystem::path &file) {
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
        load_node(values, document, file.string());
    } catch (const YAML::Exception &error) {
        throw std::runtime_error(file.string() + ": " + error.msg);
    }
}

/// @brief Add @p assignments, `key=value` strings, to @p values
void set_all(ValueMap &values, const std::vector<std::string> &assignments) {
    for (const auto &assignment : assignments) {
        const auto equal = assignment.find('=');
        if (equal == std::string::npos || equal == 0) {
            throw std::runtime_error("invalid override '" + assignment + "', expected key=value");
        }
        const auto key    = assignment.substr(0, equal);
        const auto origin = "override '" + assignment + "'";
        set_value(values, key, parse_text(key, assignment.substr(equal + 1), origin), origin);
    }
}

ValueMap resolve(const std::optional<std::filesystem::path> &file,
                 const std::vector<std::string> &overrides) {
    ValueMap values;
    for (const auto &option : options()) {
        const bool capio = section_of(option.key) == CAPIO_SECTION;
        if (capio) {
            values[option.key] = option.default_value;
        }
        // CAPIO-CL applies its own defaults to the keys that are not set
        if (option.env != nullptr) {
            if (const char *env = std::getenv(option.env); env != nullptr && *env != '\0') {
                set_value(values, option.key, parse_text(option.key, env, option.env),
                          std::string{"environment variable "} + option.env);
            }
        }
    }

    if (file) {
        load_file(values, *file);
    }
    set_all(values, overrides);
    return values;
}

std::string to_yaml(const Value &value) {
    if (const auto *s = std::get_if<std::string>(&value)) {
        std::string quoted = "\"";
        for (const char c : *s) {
            if (c == '"' || c == '\\') {
                quoted += '\\';
            }
            quoted += c;
        }
        return quoted + '"';
    }
    return to_string(value);
}

void write_comment(std::ostream &output, std::string_view comment, std::string_view prefix,
                   std::string_view indent) {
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

std::vector<std::string> split_key(const std::string &key) {
    std::vector<std::string> parts;
    std::istringstream stream(key);
    for (std::string part; std::getline(stream, part, '.');) {
        parts.push_back(part);
    }
    return parts;
}

/**
 * @brief Write the names above the last part of @p parts that are not open yet, then close the ones
 * that are no longer. A name under `config` is an item of a list: `- mtcl:`, at the indentation of
 * `config`, whose settings are indented as if the item were a mapping.
 */
void write_headers(std::ostream &output, std::string_view comment,
                   const std::vector<std::string> &parts, std::vector<std::string> &open) {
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

void write_usage(std::ostream &output) {
    output
        << "Usage: capio_server [CONFIG.yaml] [-o KEY=VALUE]...\n"
           "\n"
           "Start a CAPIO server. Settings are taken, from lowest to highest priority, from the\n"
           "built-in defaults, the CAPIO_* environment variables, CONFIG.yaml and the -o\n"
           "overrides.\n"
           "\n"
           "Options:\n"
           "  -o, --set KEY=VALUE  Override one setting, e.g. -o capio.backend.selected=mtcl.\n"
           "                       May be repeated.\n"
           "  --genconf            Print a documented configuration template and exit.\n"
           "  --print-config       Print the resolved configuration and exit.\n"
           "  --print-config-json  Print it as one JSON object, by key (for capio-tools).\n"
           "  -h, --help           Print this help and exit.\n"
           "\n"
           "Example:\n"
           "  capio_server --genconf > capio.yaml   # then edit capio.yaml\n"
           "  capio_server capio.yaml -o capiocl.config_path=workflow.json\n"
           "\n"
           "Documentation: https://github.com/High-Performance-IO/capio\n";
}

[[noreturn]] void usage_error(const std::string &message) {
    std::cerr << "capio_server: " << message << "\n\n";
    write_usage(std::cerr);
    std::exit(EXIT_FAILURE);
}

/// @brief Explain what the server is running with when no configuration file is given
void warn_running_with_defaults(const std::vector<std::string> &overrides) {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                     "No configuration file given: starting with the built-in defaults, the "
                     "CAPIO_* environment variables and the %zu -o setting(s). Run 'capio_server "
                     "--print-config' to see every value, 'capio_server --genconf' to create a "
                     "configuration file",
                     overrides.size());
}

std::optional<RuntimeConfiguration> &global_configuration() {
    static std::optional<RuntimeConfiguration> configuration;
    return configuration;
}

/// @brief The heading of each group of options, by the option that starts it
const std::map<std::string, std::string> &group_titles() {
    static const std::map<std::string, std::string> titles = {
        {"capio.root", CAPIO_SERVER_CONFIG_TITLE_FILES},
        {"capio.storage.file_initial_size", CAPIO_SERVER_CONFIG_TITLE_STORAGE},
        {"capio.cache.lines", CAPIO_SERVER_CONFIG_TITLE_CACHE},
        {"capio.discovery.selected", CAPIO_SERVER_CONFIG_TITLE_DISCOVERY},
        {"capio.backend.selected", CAPIO_SERVER_CONFIG_TITLE_BACKEND},
        {"capio.location.query_timeout_ms", CAPIO_SERVER_CONFIG_TITLE_LOCATION},
        {"capio.polling.max_interval_ms", CAPIO_SERVER_CONFIG_TITLE_POLLING},
        {"capio.continue_on_error", CAPIO_SERVER_CONFIG_TITLE_DEBUG},
        {"capiocl.config_path", CAPIO_SERVER_CONFIG_TITLE_CAPIOCL}};
    return titles;
}

/// @brief Write @p value as JSON
void write_json(JsonWriter &json, const Value &value) {
    std::visit([&json](const auto &held) { json.value(held); }, value);
}
} // namespace

RuntimeConfiguration::RuntimeConfiguration(const std::optional<std::filesystem::path> &file,
                                           const std::vector<std::string> &overrides)
    : values(resolve(file, overrides)) {
    const auto &directory = value<std::string>("capio.root");
    if (!directory.empty()) {
        std::error_code error;
        root = std::filesystem::canonical(directory, error);
        if (error || !std::filesystem::is_directory(root, error)) {
            throw std::runtime_error("capio.root '" + directory +
                                     "' must be an existing directory");
        }
    }
}

template <typename T> const T &RuntimeConfiguration::value(const std::string &key) const {
    return std::get<T>(values.at(key));
}

std::optional<RuntimeConfiguration::Value>
RuntimeConfiguration::capioClValue(const std::string &key) const {
    const auto it = values.find(key);
    return it == values.end() ? std::nullopt : std::optional<Value>{it->second};
}

const std::filesystem::path &RuntimeConfiguration::getRoot() const { return root; }

std::filesystem::path
RuntimeConfiguration::getMetadataDir(const std::filesystem::path &root) const {
    const auto &metadata_dir = value<std::string>("capio.metadata_dir");
    return metadata_dir.empty() ? root : std::filesystem::path(metadata_dir);
}

bool RuntimeConfiguration::getControlEnabled() const {
    return value<bool>("capio.control.enabled");
}

const std::string &RuntimeConfiguration::getControlSocket() const {
    return value<std::string>("capio.control.socket");
}

const std::string &RuntimeConfiguration::getControlAddress() const {
    return value<std::string>("capio.control.address");
}

unsigned int RuntimeConfiguration::getControlTailnetPort() const {
    return static_cast<unsigned int>(value<long long>("capio.control.tailnet_port"));
}

const std::string &RuntimeConfiguration::getControlToken() const {
    return value<std::string>("capio.control.token");
}

std::chrono::milliseconds RuntimeConfiguration::getControlRelayTimeout() const {
    return std::chrono::milliseconds(value<long long>("capio.control.relay_timeout_ms"));
}

bool RuntimeConfiguration::getContinueOnError() const {
    return value<bool>("capio.continue_on_error");
}

long RuntimeConfiguration::getCacheLines() const { return value<long long>("capio.cache.lines"); }

long RuntimeConfiguration::getCacheLineSize() const {
    return value<long long>("capio.cache.line_size");
}

off64_t RuntimeConfiguration::getFileInitialSize() const {
    return value<long long>("capio.storage.file_initial_size");
}

off64_t RuntimeConfiguration::getPrefetchDataSize() const {
    return value<long long>("capio.storage.prefetch_data_size");
}

const std::string &RuntimeConfiguration::getDiscoveryType() const {
    return value<std::string>("capio.discovery.selected");
}

const std::string &RuntimeConfiguration::getMulticastDiscoveryAddress() const {
    return value<std::string>("capio.discovery.config.mcast.address");
}

unsigned int RuntimeConfiguration::getMulticastDiscoveryPort() const {
    return value<long long>("capio.discovery.config.mcast.port");
}

const std::string &RuntimeConfiguration::getFsDiscoveryTokenDirectory() const {
    return value<std::string>("capio.discovery.config.fs.token_directory");
}

const std::string &RuntimeConfiguration::getHeadscaleTag() const {
    return value<std::string>("capio.discovery.config.headscale.tag");
}

const std::string &RuntimeConfiguration::getBackendName() const {
    return value<std::string>("capio.backend.selected");
}

const std::string &RuntimeConfiguration::getMtclProtocol() const {
    return value<std::string>("capio.backend.config.mtcl.protocol");
}

int RuntimeConfiguration::getMtclPort() const {
    return value<long long>("capio.backend.config.mtcl.port");
}

int RuntimeConfiguration::getMtclPollInterval() const {
    return value<long long>("capio.backend.config.mtcl.poll_interval_us");
}

const std::string &RuntimeConfiguration::getTailnetControlUrl() const {
    return value<std::string>("capio.backend.config.tailnet.control_url");
}

const std::string &RuntimeConfiguration::getTailnetAuthKey() const {
    return value<std::string>("capio.backend.config.tailnet.auth_key");
}

const std::string &RuntimeConfiguration::getTailnetHostname() const {
    return value<std::string>("capio.backend.config.tailnet.hostname");
}

int RuntimeConfiguration::getTailnetPort() const {
    return value<long long>("capio.backend.config.tailnet.port");
}

const std::string &RuntimeConfiguration::getTailnetStateDir() const {
    return value<std::string>("capio.backend.config.tailnet.state_dir");
}

std::chrono::milliseconds RuntimeConfiguration::getLocationQueryTimeout() const {
    return std::chrono::milliseconds(value<long long>("capio.location.query_timeout_ms"));
}

std::chrono::milliseconds RuntimeConfiguration::getLocationRequeryInterval() const {
    return std::chrono::milliseconds(value<long long>("capio.location.requery_interval_ms"));
}

std::chrono::milliseconds RuntimeConfiguration::getMaxPollInterval() const {
    return std::chrono::milliseconds(value<long long>("capio.polling.max_interval_ms"));
}

bool RuntimeConfiguration::hasConfig() const {
    const auto dynamic = capioClValue("capiocl.dynamic_api.enabled");
    const auto path    = capioClValue("capiocl.config_path");
    return (dynamic && std::get<bool>(*dynamic)) || (path && !std::get<std::string>(*path).empty());
}

capiocl::engine::Engine *RuntimeConfiguration::createCapioClEngine() const {
    // Paths are virtual: "/" is the CAPIO_DIR of the clients. Commits travel by multicast, and,
    // once the real directory of "/" is known (capio.root), as tokens next to the files (the file
    // system monitor), which a server that starts later still finds. Counted on_close keeps its
    // counters in the metadata directory, which the servers of a workflow must share. Without a
    // root, the file system monitor starts with the first file system streaming client (see
    // handshake). Not loadDefaults(): it would reset the metadata directory to none. Options that
    // are not in the map take their default where they are read. What the user set wins.
    std::unordered_map<std::string, std::string> options{
        {"capiocl.monitor.mcast.enabled", "true"},
        {"capiocl.monitor.filesystem.enabled", root.empty() ? "false" : "true"},
        {"capiocl.monitor.filesystem.root", root.string()},
        {"capiocl.monitor.filesystem.metadata_dir", getMetadataDir(root).string()}};
    if (hasConfig()) {
        options["capiocl.resolve_path"] = "/"; // a relative name is inside CAPIO_DIR
    }
    for (const auto &[key, value] : values) {
        if (section_of(key) == CAPIOCL_SECTION) {
            options[key] = to_string(value);
        }
    }
    const auto set_in_options = [&](const std::string &key, bool fallback) {
        const auto it = options.find(key);
        return it == options.end() ? fallback : it->second == "true";
    };
    const bool dynamic         = set_in_options("capiocl.dynamic_api.enabled", false);
    const bool store_in_memory = set_in_options("capiocl.store_all_in_memory", false);
    const auto workflow_name   = options.find("capiocl.workflow_name");

    capiocl::engine::Engine *engine;
    if (dynamic) {
        engine = new capiocl::engine::Engine(
            capiocl::configuration::CapioClConfiguration(std::move(options)));
        engine->startApiServer();
    } else if (const auto path = options.find("capiocl.config_path");
               path != options.end() && !path->second.empty()) {
        engine = capiocl::parser::Parser::parse(
            capiocl::configuration::CapioClConfiguration(std::move(options)));
    } else {
        const std::string name =
            workflow_name != options.end() ? workflow_name->second : CAPIO_DEFAULT_WORKFLOW_NAME;
        engine = new capiocl::engine::Engine(
            capiocl::configuration::CapioClConfiguration(std::move(options)));
        engine->setWorkflowName(name);
    }
    if (store_in_memory) {
        engine->setAllStoreInMemory();
    }
    return engine;
}

void RuntimeConfiguration::set(RuntimeConfiguration configuration) {
    global_configuration() = std::move(configuration);
}

const RuntimeConfiguration &RuntimeConfiguration::get() {
    const auto &configuration = global_configuration();
    if (!configuration) {
        throw std::logic_error("RuntimeConfiguration::get() called before initialization");
    }
    return *configuration;
}

void RuntimeConfiguration::writeTemplate(std::ostream &output) {
    output << CAPIO_SERVER_CONFIG_INTRO;
    std::vector<std::string> open;
    for (const auto &option : options()) {
        const auto parts = split_key(option.key);
        if (const auto title = group_titles().find(option.key); title != group_titles().end()) {
            output << "\n# " << title->second << "\n# " << std::string(title->second.size(), '-')
                   << '\n';
            if (option.key == "capiocl.config_path") {
                write_comment(output, CAPIO_SERVER_CONFIG_CAPIOCL_HELP, "", "");
            }
        }
        // Uncommenting a key means uncommenting the names above it as well
        const std::string_view comment = commented_in_template(option.key) ? "# " : "";
        write_headers(output, comment, parts, open);
        const std::string indent((parts.size() - 1) * 2, ' ');
        auto help = option.help;
        if (option.env != nullptr) {
            std::string env_help = CAPIO_SERVER_CONFIG_ENV_HELP;
            env_help.replace(env_help.find("%s"), 2, option.env);
            help += (help.empty() ? "" : " ") + env_help;
        }
        write_comment(output, help, "", indent);
        output << indent << comment << parts.back() << ": " << to_yaml(option.default_value)
               << '\n';
    }
}

void RuntimeConfiguration::write(std::ostream &output) const {
    std::vector<std::string> open;
    for (const auto &[key, value] : values) {
        const auto parts = split_key(key);
        write_headers(output, "", parts, open);
        output << std::string((parts.size() - 1) * 2, ' ') << parts.back() << ": " << to_yaml(value)
               << '\n';
    }
}

bool RuntimeConfiguration::isSecret(const std::string &key) {
    const auto &table = options();
    return std::any_of(table.begin(), table.end(),
                       [&key](const Option &option) { return option.secret && option.key == key; });
}

std::string RuntimeConfiguration::json(const bool hide_secrets) const {
    JsonWriter json;
    json.beginObject();
    for (const auto &[key, value] : values) {
        json.key(key);
        const auto *text = std::get_if<std::string>(&value);
        if (hide_secrets && text != nullptr && !text->empty() && isSecret(key)) {
            json.value("<hidden>");
        } else {
            write_json(json, value);
        }
    }
    json.endObject();
    return json.str();
}

std::string RuntimeConfiguration::optionsJson() {
    JsonWriter json;
    std::string group;
    json.beginArray();
    for (const auto &option : options()) {
        if (const auto title = group_titles().find(option.key); title != group_titles().end()) {
            group = title->second;
        }
        json.beginObject().key("key").value(option.key).key("group").value(group);
        json.key("help").value(option.help).key("default");
        write_json(json, option.default_value);
        json.key("choices").beginArray();
        for (const auto &choice : option.choices) {
            json.value(choice);
        }
        json.endArray();
        if (option.min != LLONG_MIN) {
            json.key("min").value(option.min);
        }
        if (option.max != LLONG_MAX) {
            json.key("max").value(option.max);
        }
        if (option.env != nullptr) {
            json.key("env").value(option.env);
        }
        json.key("secret").value(option.secret);
        json.key("chosen_by_server").value(commented_in_template(option.key)).endObject();
    }
    json.endArray();
    return json.str();
}

std::string RuntimeConfiguration::settingsJson(const std::filesystem::path &file) {
    ValueMap values;
    load_file(values, file);
    JsonWriter json;
    json.beginObject();
    for (const auto &[key, value] : values) {
        json.key(key);
        write_json(json, value);
    }
    json.endObject();
    return json.str();
}

std::string RuntimeConfiguration::compose(const std::vector<std::string> &settings) {
    ValueMap values;
    set_all(values, settings);
    std::ostringstream output;
    std::vector<std::string> open;
    const auto write_setting = [&](const std::string &key, const Value &value) {
        const auto parts = split_key(key);
        write_headers(output, "", parts, open);
        output << std::string((parts.size() - 1) * 2, ' ') << parts.back() << ": " << to_yaml(value)
               << '\n';
    };
    // In the order of the table, then the keys that only CAPIO-CL knows
    for (const auto &option : options()) {
        if (const auto setting = values.find(option.key); setting != values.end()) {
            write_setting(setting->first, setting->second);
            values.erase(setting);
        }
    }
    for (const auto &[key, value] : values) {
        write_setting(key, value);
    }
    return output.str();
}

void RuntimeConfiguration::initialize(int argc, char **argv) {
    std::optional<std::filesystem::path> file;
    std::vector<std::string> overrides;
    bool print_config      = false;
    bool print_config_json = false;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "-h" || argument == "--help") {
            write_usage(std::cout);
            std::exit(EXIT_SUCCESS);
        } else if (argument == "--genconf") {
            writeTemplate(std::cout);
            std::exit(EXIT_SUCCESS);
        } else if (argument == "--print-config") {
            print_config = true;
        } else if (argument == "--print-config-json") {
            print_config_json = true;
        } else if (argument == "-o" || argument == "--set") {
            if (i + 1 == argc) {
                usage_error(argument + " requires a KEY=VALUE argument");
            }
            overrides.emplace_back(argv[++i]);
        } else if (argument.rfind("--set=", 0) == 0) {
            overrides.emplace_back(argument.substr(6));
        } else if (!argument.empty() && argument.front() == '-') {
            usage_error("unknown option '" + argument + "'");
        } else if (file) {
            usage_error("only one configuration file can be given");
        } else {
            file = argument;
        }
    }

    try {
        set(RuntimeConfiguration(file, overrides));
    } catch (const std::exception &error) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Invalid configuration: %s", error.what());
        std::exit(EXIT_FAILURE);
    }
    const auto &config = get();

    if (print_config) {
        config.write(std::cout);
        std::exit(EXIT_SUCCESS);
    }
    if (print_config_json) {
        std::cout << config.json(false) << '\n';
        std::exit(EXIT_SUCCESS);
    }

    if (file) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Loaded configuration from %s",
                         file->string().c_str());
    } else {
        warn_running_with_defaults(overrides);
    }

    if (config.getContinueOnError()) {
#ifdef CAPIO_LOG
        ::continue_on_error = true;
        for (const auto line : CAPIO_LOG_SERVER_CLI_CONT_ON_ERR_WARNING) {
            CALF_PRINT("%s", line);
        }
#else
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                         "capio.continue_on_error is enabled, but logging is not compiled in. "
                         "Option is ignored.");
#endif
    }

#ifdef CAPIO_LOG
    for (const auto line : CAPIO_LOG_SERVER_CLI_LOGGING_ENABLED_WARNING) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "%s", line);
    }
    auto log = new Logger(__func__, __FILE__, __LINE__, gettid(), "Created new log file");
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "started logging to logfile %s",
                     log->getLogFileName().c_str());
#endif

    if (!config.hasConfig()) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "skipping config file parsing.");
    } else if (const auto dynamic = config.capioClValue("capiocl.dynamic_api.enabled");
               dynamic && std::get<bool>(*dynamic)) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO,
                         "Starting CAPIO-CL engine with dynamic configuration");
    }
}
