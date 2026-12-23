#ifndef CAPIO_RUNTIME_CONFIGURATION_HPP
#define CAPIO_RUNTIME_CONFIGURATION_HPP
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

/**
 * @brief Runtime configuration of the CAPIO server.
 *
 * This class is the only component that knows how the server settings are provided. Values are
 * resolved, from lowest to highest priority, from: built-in defaults, the CAPIO_* environment
 * variables, the YAML configuration file and the `-o key=value` command line overrides. Every
 * option is described by a single table in runtime_configuration.cpp, which is also used to
 * validate the input and to generate the documented template printed by `capio_server --genconf`.
 *
 * The rest of the server only queries the global instance through RuntimeConfiguration::get(), so
 * changes to the way the settings are provided do not affect it. The server never knows CAPIO_DIR.
 */
class RuntimeConfiguration final {
  public:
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
    [[nodiscard]] off64_t getFileInitialSize() const;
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
    /// @brief The Unix socket of the control service, empty for the default of the workflow
    [[nodiscard]] const std::string &getControlSocket() const;
    /// @brief The host:port of the TCP listener of the control service, empty if none
    [[nodiscard]] const std::string &getControlAddress() const;
    /// @brief The port of the control service in the tailnet, 0 if none
    [[nodiscard]] unsigned int getControlTailnetPort() const;
    /// @brief The token that a monitor sends first, empty if none
    [[nodiscard]] const std::string &getControlToken() const;
    /// @brief How long the control service waits for a request relayed to another server
    [[nodiscard]] std::chrono::milliseconds getControlRelayTimeout() const;

    /**
     * @brief The resolved configuration as one JSON object, by key: what --print-config-json
     * prints, and CONFIG of the control service answers
     * @param hide_secrets whether the secrets (keys, tokens) are replaced by "<hidden>"
     * @return the JSON
     */
    [[nodiscard]] std::string json(bool hide_secrets) const;

    // For an editor of configurations, such as the one of capio-tools, which compiles this class

    /**
     * @brief Every option, as a JSON array of objects: `key`, `group`, `help`, `default`,
     * `choices`, `secret`, `chosen_by_server` (the server chooses its value if it is not set) and,
     * when there is one, `min`, `max` and `env`
     * @return the JSON
     */
    static std::string optionsJson();

    /**
     * @brief The settings that a file has, and only those, as one JSON object by key
     * @param file the YAML configuration file
     * @return the JSON
     * @throws std::runtime_error on a file, a key or a value that is not valid
     */
    static std::string settingsJson(const std::filesystem::path &file);

    /**
     * @brief Write a configuration file with some settings, which are checked. What depends on the
     * machine of the server, such as whether capio.root exists, is not.
     * @param settings `key=value` strings
     * @return the file, as YAML
     * @throws std::runtime_error on a key or a value that is not valid
     */
    static std::string compose(const std::vector<std::string> &settings);

    /// @brief Whether the option @p key is a secret @param key the key @return whether it is
    [[nodiscard]] static bool isSecret(const std::string &key);

    /// @brief Whether there are CAPIO-CL rules: a config file, or the dynamic API
    [[nodiscard]] bool hasConfig() const;

    /// @brief Create the CAPIO-CL engine described by the configuration
    [[nodiscard]] capiocl::engine::Engine *createCapioClEngine() const;

    /// @brief The real directory of the virtual "/" (capio.root), empty if not given
    [[nodiscard]] const std::filesystem::path &getRoot() const;

    /// @brief Where CAPIO-CL keeps the counters of on_close:N: capio.metadata_dir, or @p root
    [[nodiscard]] std::filesystem::path getMetadataDir(const std::filesystem::path &root) const;

  private:
    using Value = std::variant<bool, long long, std::string>;

    /// @brief Every `capio.*` option, plus the `capiocl.*` ones set by the user
    std::map<std::string, Value> values;
    std::filesystem::path root;

    template <typename T> [[nodiscard]] const T &value(const std::string &key) const;
    /// @brief The value of a `capiocl.*` option set by the user, if any
    [[nodiscard]] std::optional<Value> capioClValue(const std::string &key) const;
};

#endif // CAPIO_RUNTIME_CONFIGURATION_HPP
