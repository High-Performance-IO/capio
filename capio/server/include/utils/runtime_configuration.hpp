#ifndef CAPIO_SERVER_UTILS_RUNTIME_CONFIG_CONFIG_HPP
#define CAPIO_SERVER_UTILS_RUNTIME_CONFIG_CONFIG_HPP
#include "capiocl.hpp"
#include "capiocl/engine.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <sys/types.h>
#include <variant>
#include <vector>

#include "common/platform.hpp"
#include "utils/runtime_configuration/schema.hpp"

/**
 * @brief Runtime configuration of the CAPIO server.
 *
 * This class exposes the resolved server settings. RuntimeConfigurationLoader resolves values,
 * from lowest to highest priority, from built-in defaults, the CAPIO_* environment variables, the
 * YAML configuration file and the `-o key=value` command line overrides. The option table in
 * RuntimeConfigurationSchema is the single source for defaults, validation metadata and the
 * documented template printed by `capio_server --genconf`.
 *
 * The rest of the server only queries the global instance through RuntimeConfiguration::get(), so
 * changes to the way the settings are provided do not affect it. The server never knows CAPIO_DIR.
 */
class RuntimeConfiguration final {
  public:
    /// @brief The value of an option.
    using Value = RuntimeConfigurationSchema::Value;

    /// @brief Configuration values indexed by their full option key.
    using Values = RuntimeConfigurationSchema::Values;

    /**
     * @brief Resolve a configuration.
     * @param file Optional YAML configuration file.
     * @param overrides `key=value` strings, applied after the file, in order.
     * @throws std::runtime_error on unknown keys, wrongly typed values or invalid values.
     */
    explicit RuntimeConfiguration(const std::optional<std::filesystem::path> &file = std::nullopt,
                                  const std::vector<std::string> &overrides        = {});

    /**
     * @brief Parse the command line and set the global configuration. Exits after printing the
     * help, the template or the resolved configuration, and on invalid arguments or configuration.
     */
    static void initialize(int argc, char **argv);

    /// @brief Replace the global configuration
    static void set(RuntimeConfiguration configuration);

    /**
     * @brief Get the global configuration
     * @throws std::logic_error if called before initialize() or set()
     */
    static const RuntimeConfiguration &get();

    /// @brief Write a commented YAML template listing every option with its default value
    static void writeTemplate(std::ostream &output);

    /// @brief Write the resolved values as YAML
    void write(std::ostream &output) const;

    [[nodiscard]] bool getContinueOnError() const;

    [[nodiscard]] long getCacheLines() const;
    [[nodiscard]] long getCacheLineSize() const;
    [[nodiscard]] off64_t getPrefetchDataSize() const;

    [[nodiscard]] const std::string &getDiscoveryType() const;
    [[nodiscard]] const std::string &getMulticastDiscoveryAddress() const;
    [[nodiscard]] unsigned int getMulticastDiscoveryPort() const;
    [[nodiscard]] const std::string &getFsDiscoveryTokenDirectory() const;
    /// @brief The tag that the CAPIO servers have in Headscale; empty: they need none
    [[nodiscard]] const std::string &getHeadscaleTag() const;

    [[nodiscard]] const std::string &getBackendName() const;
    [[nodiscard]] const std::string &getMtclProtocol() const;
    [[nodiscard]] int getMtclPort() const;
    [[nodiscard]] int getMtclPollInterval() const;
    [[nodiscard]] const std::string &getTailnetControlUrl() const;
    [[nodiscard]] const std::string &getTailnetAuthKey() const;
    [[nodiscard]] const std::string &getTailnetHostname() const;
    [[nodiscard]] int getTailnetPort() const;
    [[nodiscard]] const std::string &getTailnetStateDir() const;

    /// @brief How long a lookup of a file's home waits for the other servers to answer
    [[nodiscard]] std::chrono::milliseconds getLocationQueryTimeout() const;
    /// @brief How often a server waiting for a file to be created asks the other servers again
    [[nodiscard]] std::chrono::milliseconds getLocationRequeryInterval() const;

    /// @brief The longest pause between two checks of a server that waits for a file
    [[nodiscard]] std::chrono::milliseconds getMaxPollInterval() const;

    /// @brief Whether the control service starts (capio.control.enabled)
    [[nodiscard]] bool getControlEnabled() const;
    /// @brief The port of the control service in the tailnet
    [[nodiscard]] unsigned int getControlTailnetPort() const;
    /// @brief The token that a monitor sends first
    [[nodiscard]] const std::string &getControlToken() const;
    /// @brief How long the control service waits for the reply of another server
    [[nodiscard]] std::chrono::milliseconds getControlRelayTimeout() const;

    /// @brief Every value by key, secrets included, as write() writes them.
    [[nodiscard]] const Values &getValues() const { return _values; }

    /// @brief Whether there are CAPIO-CL rules: a config file, or the dynamic API
    [[nodiscard]] bool hasConfig() const;

    /// @brief Create the CAPIO-CL engine described by the configuration
    [[nodiscard]] capiocl::engine::Engine *createCapioClEngine() const;

    /// @brief The real directory of the virtual "/" (capio.root), empty if not given
    [[nodiscard]] const std::filesystem::path &getRoot() const;

    /// @brief Where CAPIO-CL keeps the counters of on_close:N: capio.metadata_dir, or @p root
    [[nodiscard]] std::filesystem::path getMetadataDir(const std::filesystem::path &root) const;

  private:
    /// @brief Every `capio.*` option, plus the `capiocl.*` ones set by the user.
    Values _values;
    /// @brief Canonical real directory of the virtual root, or empty when not configured.
    std::filesystem::path _root;

    /**
     * @brief Get a typed value from the resolved map.
     * @param key Full dotted option key.
     * @return The value converted to the requested scalar type.
     */
    template <typename T> [[nodiscard]] const T &value(const std::string &key) const;

    /**
     * @brief Get a CAPIO-CL value set by the user, if present.
     * @param key Full dotted CAPIO-CL option key.
     * @return The value, or nothing when the key was not set.
     */
    [[nodiscard]] std::optional<Value> capioClValue(const std::string &key) const;
};

#endif // CAPIO_SERVER_UTILS_RUNTIME_CONFIG_CONFIG_HPP
