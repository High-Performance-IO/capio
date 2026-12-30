/**
 * @file runtime_configuration.cpp
 * @brief Implementation of RuntimeConfiguration accessors, CLI startup, and CAPIO-CL engine setup.
 */
#include "utils/runtime_configuration.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "capiocl/configuration.h"
#include "capiocl/parser.h"
#include "common/constants.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration/loader.hpp"
#include "utils/runtime_configuration/renderer.hpp"
#include "utils/runtime_configuration/validator.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

/**
 * @brief Get the process-wide runtime configuration slot.
 * @return The optional global configuration.
 */
std::optional<RuntimeConfiguration> &global_configuration() {
    static std::optional<RuntimeConfiguration> configuration;
    return configuration;
}

/**
 * @brief Write the command-line usage text.
 * @param output Destination stream.
 */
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
           "  -h, --help           Print this help and exit.\n"
           "\n"
           "Example:\n"
           "  capio_server --genconf > capio.yaml   # then edit capio.yaml\n"
           "  capio_server capio.yaml -o capiocl.config_path=workflow.json\n"
           "\n"
           "Documentation: https://github.com/High-Performance-IO/capio\n";
}

/**
 * @brief Print a command-line error and exit unsuccessfully.
 * @param message Error message.
 */
[[noreturn]] void usage_error(const std::string &message) {
    std::cerr << "capio_server: " << message << "\n\n";
    write_usage(std::cerr);
    std::exit(EXIT_FAILURE);
}

/**
 * @brief Explain that the server is starting without a configuration file.
 * @param overrides CLI overrides that were supplied.
 */
void warn_running_with_defaults(const std::vector<std::string> &overrides) {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                     "No configuration file given: starting with the built-in defaults, the "
                     "CAPIO_* environment variables and the %zu -o setting(s). Run 'capio_server "
                     "--print-config' to see every value, 'capio_server --genconf' to create a "
                     "configuration file",
                     overrides.size());
}

} // namespace

RuntimeConfiguration::RuntimeConfiguration(const std::optional<std::filesystem::path> &file,
                                           const std::vector<std::string> &overrides) {
    RuntimeConfigurationSchema schema;
    RuntimeConfigurationValidator validator(schema);
    RuntimeConfigurationLoader loader(schema, validator);
    _values = loader.load(file, overrides);
    _root   = validator.validateRoot(_values);
}

template <typename T> const T &RuntimeConfiguration::value(const std::string &key) const {
    return std::get<T>(_values.at(key));
}

std::optional<RuntimeConfiguration::Value>
RuntimeConfiguration::capioClValue(const std::string &key) const {
    const auto it = _values.find(key);
    return it == _values.end() ? std::nullopt : std::optional<Value>{it->second};
}

const std::filesystem::path &RuntimeConfiguration::getRoot() const { return _root; }

std::filesystem::path
RuntimeConfiguration::getMetadataDir(const std::filesystem::path &root) const {
    const auto &metadata_dir = value<std::string>("capio.metadata_dir");
    return metadata_dir.empty() ? root : std::filesystem::path(metadata_dir);
}

bool RuntimeConfiguration::getControlEnabled() const {
    return value<bool>("capio.control.enabled");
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
    RuntimeConfigurationSchema schema;
    // Paths are virtual: "/" is the CAPIO_DIR of the clients. Commits travel by multicast, and,
    // once the real directory of "/" is known (capio.root), as tokens next to the files (the file
    // system monitor), which a server that starts later still finds. Counted on_close keeps its
    // counters in the metadata directory, which the servers of a workflow must share. Without a
    // root, the file system monitor starts with the first file system streaming client (see
    // handshake). Not loadDefaults(): it would reset the metadata directory to none. Options that
    // are not in the map take their default where they are read. What the user set wins.
    std::unordered_map<std::string, std::string> options{
        {"capiocl.monitor.mcast.enabled", "true"},
        {"capiocl.monitor.filesystem.enabled", _root.empty() ? "false" : "true"},
        {"capiocl.monitor.filesystem.root", _root.string()},
        {"capiocl.monitor.filesystem.metadata_dir", getMetadataDir(_root).string()}};
    if (hasConfig()) {
        options["capiocl.resolve_path"] = "/"; // a relative name is inside CAPIO_DIR
    }
    for (const auto &[key, value] : _values) {
        if (schema.section(key) == "capiocl") {
            options[key] = schema.toString(value);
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
    RuntimeConfigurationSchema schema;
    RuntimeConfigurationRenderer renderer(schema);
    renderer.writeTemplate(output);
}

void RuntimeConfiguration::write(std::ostream &output) const {
    RuntimeConfigurationSchema schema;
    RuntimeConfigurationRenderer renderer(schema);
    renderer.write(_values, output);
}

void RuntimeConfiguration::initialize(int argc, char **argv) {
    std::optional<std::filesystem::path> file;
    std::vector<std::string> overrides;
    bool print_config = false;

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
