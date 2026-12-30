/**
 * @file runtime_configuration_schema.cpp
 * @brief Implementation of RuntimeConfigurationSchema option table and metadata helpers.
 */
#include "utils/runtime_configuration/schema.hpp"

#include "common/constants.hpp"

#include <algorithm>
#include <climits>

const std::vector<RuntimeConfigurationSchema::Option> &RuntimeConfigurationSchema::options() const {
    static const std::vector<Option> table = {
        // CAPIO server
        {"capio.root", std::string{""}, CAPIO_SERVER_CONFIG_ROOT_HELP},
        {"capio.metadata_dir", std::string{""}, CAPIO_SERVER_CONFIG_METADATA_DIR_HELP,
         "CAPIO_METADATA_DIR"},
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
        {"capio.backend.config.tailnet.auth_key", std::string{},
         CAPIO_SERVER_CONFIG_TAILNET_AUTH_KEY_HELP, "CAPIO_TAILNET_AUTHKEY"},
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
        {"capio.control.tailnet_port",
         static_cast<long long>(CAPIO_CONTROL_TAILNET_DEFAULT_PORT),
         CAPIO_SERVER_CONFIG_CONTROL_TAILNET_PORT_HELP,
         nullptr,
         {},
         1,
         65535},
        {"capio.control.token", std::string{}, CAPIO_SERVER_CONFIG_CONTROL_TOKEN_HELP,
         "CAPIO_CONTROL_TOKEN"},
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
}

const RuntimeConfigurationSchema::Option *
RuntimeConfigurationSchema::find(const std::string &key) const {
    const auto &table = options();
    const auto it     = std::find_if(table.begin(), table.end(),
                                     [&](const Option &option) { return option.key == key; });
    return it == table.end() ? nullptr : &*it;
}

std::string RuntimeConfigurationSchema::section(const std::string &key) const {
    return key.substr(0, key.find('.'));
}

RuntimeConfigurationSchema::Kind RuntimeConfigurationSchema::kindOf(const Value &value) const {
    return static_cast<Kind>(value.index());
}

std::string RuntimeConfigurationSchema::kindName(const Kind kind) const {
    switch (kind) {
    case Kind::BOOL:
        return "a boolean";
    case Kind::INTEGER:
        return "an integer";
    default:
        return "a string";
    }
}

bool RuntimeConfigurationSchema::commentedInTemplate(const std::string &key) const {
    // The server chooses these values from CAPIO-CL or capio.root. Writing them in a file would
    // override that choice.
    return key == "capiocl.workflow_name" || key == "capiocl.monitor.filesystem.enabled" ||
           key == "capiocl.monitor.filesystem.root" ||
           key == "capiocl.monitor.filesystem.metadata_dir";
}

const std::map<std::string, std::string> &RuntimeConfigurationSchema::groupTitles() const {
    static const std::map<std::string, std::string> titles = {
        {"capio.root", CAPIO_SERVER_CONFIG_TITLE_FILES},
        {"capio.storage.prefetch_data_size", CAPIO_SERVER_CONFIG_TITLE_STORAGE},
        {"capio.cache.lines", CAPIO_SERVER_CONFIG_TITLE_CACHE},
        {"capio.discovery.selected", CAPIO_SERVER_CONFIG_TITLE_DISCOVERY},
        {"capio.backend.selected", CAPIO_SERVER_CONFIG_TITLE_BACKEND},
        {"capio.location.query_timeout_ms", CAPIO_SERVER_CONFIG_TITLE_LOCATION},
        {"capio.polling.max_interval_ms", CAPIO_SERVER_CONFIG_TITLE_POLLING},
        {"capio.control.enabled", CAPIO_SERVER_CONFIG_TITLE_CONTROL},
        {"capio.continue_on_error", CAPIO_SERVER_CONFIG_TITLE_DEBUG},
        {"capiocl.config_path", CAPIO_SERVER_CONFIG_TITLE_CAPIOCL}};
    return titles;
}

std::string RuntimeConfigurationSchema::toString(const Value &value) const {
    if (const auto *boolean = std::get_if<bool>(&value)) {
        return *boolean ? "true" : "false";
    }
    if (const auto *integer = std::get_if<long long>(&value)) {
        return std::to_string(*integer);
    }
    return std::get<std::string>(value);
}
