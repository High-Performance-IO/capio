/**
 * @file runtime_configuration.hpp
 * @brief Resolved runtime configuration, typed accessors, CLI startup, and CAPIO-CL engine factory.
 */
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
 * Exposes the resolved server settings, typed getters, command-line startup (`initialize()`), and
 * CAPIO-CL engine construction (`createCapioClEngine()`). The configuration subsystem is split
 * into four explicit collaborators:
 * - RuntimeConfigurationSchema declares every `capio.*` and known `capiocl.*` option, its
 *   built-in default, environment variable mapping, bounds/choices, and help metadata.
 * - RuntimeConfigurationLoader resolves values in increasing precedence: built-in defaults,
 *   `CAPIO_*` environment variables, optional YAML file, and `-o`/`--set` CLI overrides.
 * - RuntimeConfigurationValidator validates assignments (rejecting unknown `capio.*` keys while
 *   forwarding unknown `capiocl.*` keys), canonicalizes `capio.root`, and enforces secret masking.
 * - RuntimeConfigurationRenderer formats the documented YAML template (`--genconf`) and resolved
 *   YAML output (`--print-config`).
 *
 * The rest of the server queries the global instance through RuntimeConfiguration::get(), so
 * changes to how settings are provided do not affect callers. The server never reads `CAPIO_DIR`.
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
     * @brief Parse the command line and initialize the global configuration.
     *
     * Handles `-h`/`--help`, `--genconf`, `--print-config`, `-o`/`--set KEY=VALUE`, and an
     * optional positional YAML path. Exits immediately after printing help, the template, or the
     * resolved configuration, and exits with `EXIT_FAILURE` on invalid arguments or configuration.
     *
     * @param argc Number of command-line arguments.
     * @param argv Command-line argument array.
     */
    static void initialize(int argc, char **argv);

    /**
     * @brief Replace the process-wide global configuration instance.
     * @param configuration Resolved configuration to store globally.
     */
    static void set(RuntimeConfiguration configuration);

    /**
     * @brief Get the process-wide global configuration.
     * @return Immutable reference to the active configuration.
     * @throws std::logic_error If called before initialize() or set().
     */
    static const RuntimeConfiguration &get();

    /**
     * @brief Write a commented YAML template listing every option with its default value.
     * @param output Destination stream.
     */
    static void writeTemplate(std::ostream &output);

    /**
     * @brief Write the resolved configuration values as YAML.
     * @param output Destination stream.
     */
    void write(std::ostream &output) const;

    /**
     * @brief Get whether debug error logging continues after non-fatal errors.
     * @return Value of `capio.continue_on_error`.
     */
    [[nodiscard]] bool getContinueOnError() const;

    /**
     * @brief Get the number of cache lines per client cache.
     * @return Value of `capio.cache.lines`.
     */
    [[nodiscard]] long getCacheLines() const;

    /**
     * @brief Get the size in bytes of each cache line.
     * @return Value of `capio.cache.line_size`.
     */
    [[nodiscard]] long getCacheLineSize() const;

    /**
     * @brief Get the maximum byte count prefetched on remote reads.
     * @return Value of `capio.storage.prefetch_data_size`.
     */
    [[nodiscard]] off64_t getPrefetchDataSize() const;

    /**
     * @brief Get the selected peer discovery backend name.
     * @return Value of `capio.discovery.selected`.
     */
    [[nodiscard]] const std::string &getDiscoveryType() const;

    /**
     * @brief Get the multicast group address used by multicast discovery.
     * @return Value of `capio.discovery.config.mcast.address`.
     */
    [[nodiscard]] const std::string &getMulticastDiscoveryAddress() const;

    /**
     * @brief Get the UDP port used by multicast discovery.
     * @return Value of `capio.discovery.config.mcast.port`.
     */
    [[nodiscard]] unsigned int getMulticastDiscoveryPort() const;

    /**
     * @brief Get the shared directory used by file-system discovery tokens.
     * @return Value of `capio.discovery.config.fs.token_directory`.
     */
    [[nodiscard]] const std::string &getFsDiscoveryTokenDirectory() const;

    /**
     * @brief Get the optional Headscale tag filter for peer servers.
     * @return Value of `capio.discovery.config.headscale.tag`; empty disables tag filtering.
     */
    [[nodiscard]] const std::string &getHeadscaleTag() const;

    /**
     * @brief Get the selected inter-server communication backend name.
     * @return Value of `capio.backend.selected`.
     */
    [[nodiscard]] const std::string &getBackendName() const;

    /**
     * @brief Get the transport protocol used by the MTCL backend.
     * @return Value of `capio.backend.config.mtcl.protocol`.
     */
    [[nodiscard]] const std::string &getMtclProtocol() const;

    /**
     * @brief Get the listening port used by the MTCL backend.
     * @return Value of `capio.backend.config.mtcl.port`.
     */
    [[nodiscard]] int getMtclPort() const;

    /**
     * @brief Get the polling interval in microseconds for the MTCL backend.
     * @return Value of `capio.backend.config.mtcl.poll_interval_us`.
     */
    [[nodiscard]] int getMtclPollInterval() const;

    /**
     * @brief Get the Headscale/Tailscale control server URL for the tailnet backend.
     * @return Value of `capio.backend.config.tailnet.control_url`.
     */
    [[nodiscard]] const std::string &getTailnetControlUrl() const;

    /**
     * @brief Get the authentication key for joining the tailnet.
     * @return Value of `capio.backend.config.tailnet.auth_key`.
     */
    [[nodiscard]] const std::string &getTailnetAuthKey() const;

    /**
     * @brief Get the configured hostname for this node in the tailnet.
     * @return Value of `capio.backend.config.tailnet.hostname`.
     */
    [[nodiscard]] const std::string &getTailnetHostname() const;

    /**
     * @brief Get the server-to-server listening port in the tailnet.
     * @return Value of `capio.backend.config.tailnet.port`.
     */
    [[nodiscard]] int getTailnetPort() const;

    /**
     * @brief Get the directory storing per-server tailnet identity state.
     * @return Value of `capio.backend.config.tailnet.state_dir`.
     */
    [[nodiscard]] const std::string &getTailnetStateDir() const;

    /**
     * @brief Get how long a home-node lookup waits for peer servers to answer.
     * @return Value of `capio.location.query_timeout_ms`.
     */
    [[nodiscard]] std::chrono::milliseconds getLocationQueryTimeout() const;

    /**
     * @brief Get how often a server waiting for file creation re-queries peers.
     * @return Value of `capio.location.requery_interval_ms`.
     */
    [[nodiscard]] std::chrono::milliseconds getLocationRequeryInterval() const;

    /**
     * @brief Get the maximum backoff interval between checks while polling for a condition.
     * @return Value of `capio.polling.max_interval_ms`.
     */
    [[nodiscard]] std::chrono::milliseconds getMaxPollInterval() const;

    /**
     * @brief Get whether the optional control service is enabled.
     * @return Value of `capio.control.enabled`.
     */
    [[nodiscard]] bool getControlEnabled() const;

    /**
     * @brief Get the listening port of the control service in the tailnet.
     * @return Value of `capio.control.tailnet_port`.
     */
    [[nodiscard]] unsigned int getControlTailnetPort() const;

    /**
     * @brief Get the authentication token monitors must present in `HELLO`.
     * @return Value of `capio.control.token`.
     */
    [[nodiscard]] const std::string &getControlToken() const;

    /**
     * @brief Get the base timeout for relayed control requests to peer servers.
     * @return Value of `capio.control.relay_timeout_ms`.
     */
    [[nodiscard]] std::chrono::milliseconds getControlRelayTimeout() const;

    /**
     * @brief Get all resolved configuration values by key, including unmasked secrets.
     * @return Map of full option keys to resolved values, as written by write().
     */
    [[nodiscard]] const Values &getValues() const { return _values; }

    /**
     * @brief Check whether CAPIO-CL rules are supplied via a config file or the dynamic API.
     * @return True if `capiocl.dynamic_api.enabled` is true or `capiocl.config_path` is non-empty.
     */
    [[nodiscard]] bool hasConfig() const;

    /**
     * @brief Construct and configure the CAPIO-CL engine described by this configuration.
     *
     * Enables multicast commit monitoring, enables file-system monitoring when `capio.root` is
     * configured, sets `capiocl.resolve_path` to `/` when rules are configured, and overlays all
     * user-specified `capiocl.*` keys.
     *
     * @return Newly heap-allocated CAPIO-CL engine owned by the caller.
     */
    [[nodiscard]] capiocl::engine::Engine *createCapioClEngine() const;

    /**
     * @brief Get the canonical real directory behind virtual `/`.
     * @return Canonical path from `capio.root`, or an empty path when not configured.
     */
    [[nodiscard]] const std::filesystem::path &getRoot() const;

    /**
     * @brief Get the shared directory where CAPIO-CL stores `on_close:N` commit counters.
     * @param root Fallback directory used when `capio.metadata_dir` is empty.
     * @return Configured `capio.metadata_dir` path, or @p root if unset.
     */
    [[nodiscard]] std::filesystem::path getMetadataDir(const std::filesystem::path &root) const;

  private:
    /// @brief Every `capio.*` option, plus the `capiocl.*` ones set by the user.
    Values _values;
    /// @brief Canonical real directory of the virtual root, or empty when not configured.
    std::filesystem::path _root;

    /**
     * @brief Get a typed value from the resolved map.
     * @tparam T Expected scalar type (`bool`, `long long`, or `std::string`).
     * @param key Full dotted option key.
     * @return Immutable reference to the stored value of type @p T.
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
