#include <gtest/gtest.h>

#include "child.hpp"
#include "common/constants.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/runtime_configuration/validator.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

class RuntimeConfigurationTest : public testing::Test {
  protected:
    std::map<std::string, std::optional<std::string>> saved_environment;
    std::filesystem::path working_dir;

    void SetUp() override {
        for (const auto env :
             {"CAPIO_CACHE_LINES", "CAPIO_CACHE_LINE_SIZE", "CAPIO_PREFETCH_DATA_SIZE",
              "CAPIO_METADATA_DIR", "CAPIO_WORKFLOW_NAME", "CAPIO_TAILNET_AUTHKEY",
              "CAPIO_CONTROL_TOKEN", "CAPIO_TEST_AUTH_KEY", "CAPIO_TEST_CONTROL_TOKEN",
              "CAPIO_TEST_HOST", "CAPIO_TEST_PORT", "CAPIO_TEST_BOOL", "CAPIO_TEST_EMPTY",
              "CAPIO_TEST_UNSET", "CAPIO_TEST_UNCLOSED", "CAPIO_TEST_A", "CAPIO_TEST_B",
              "CAPIO_TEST_CL_VALUE"}) {
            const char *value      = std::getenv(env);
            saved_environment[env] = value ? std::optional<std::string>{value} : std::nullopt;
            unsetenv(env);
        }
        working_dir = std::filesystem::current_path();
    }

    void TearDown() override {
        std::filesystem::current_path(working_dir);
        for (const auto &[env, value] : saved_environment) {
            value ? setenv(env.c_str(), value->c_str(), 1) : unsetenv(env.c_str());
        }
    }

    /// @brief A configuration from @p overrides (key=value), no file
    static RuntimeConfiguration parse(const std::vector<std::string> &overrides = {}) {
        return RuntimeConfiguration(std::nullopt, overrides);
    }

    /// @brief A configuration from a YAML file with @p content, then @p overrides
    RuntimeConfiguration parseFile(const std::string &content,
                                   const std::vector<std::string> &overrides = {}) {
        const auto file = std::filesystem::temp_directory_path() /
                          ("capio_config_" + std::to_string(getpid()) + ".yaml");
        std::ofstream(file) << content;
        try {
            auto config = RuntimeConfiguration(file, overrides);
            std::filesystem::remove(file);
            return config;
        } catch (...) {
            std::filesystem::remove(file);
            throw;
        }
    }
};

} // namespace

TEST_F(RuntimeConfigurationTest, UsesDefaultsWithNoConfig) {
    const auto config = parse();

    EXPECT_TRUE(config.getRoot().empty());
    EXPECT_FALSE(config.getContinueOnError());
    EXPECT_EQ(config.getDiscoveryType(), CAPIO_MCAST_PROTO_FLAG);
    EXPECT_EQ(config.getMulticastDiscoveryAddress(), CAPIO_MCAST_ADV_DEFAULT_ADDR);
    EXPECT_EQ(config.getMulticastDiscoveryPort(), CAPIO_MCAST_ADV_DEFAULT_PORT);
    EXPECT_EQ(config.getFsDiscoveryTokenDirectory(), CAPIO_FS_DEFAULT_TOKEN_DIRECTORY);
    EXPECT_EQ(config.getBackendName(), "none");
    EXPECT_EQ(config.getMtclProtocol(), CAPIO_MTCL_DEFAULT_PROTOCOL);
    EXPECT_EQ(config.getMtclPort(), CAPIO_MTCL_DEFAULT_PORT);
    EXPECT_EQ(config.getMtclPollInterval(), CAPIO_MTCL_DEFAULT_POLL_INTERVAL);
    EXPECT_EQ(config.getCacheLines(), CAPIO_CACHE_LINES_DEFAULT);
    EXPECT_EQ(config.getCacheLineSize(), CAPIO_CACHE_LINE_SIZE_DEFAULT);
    EXPECT_EQ(config.getPrefetchDataSize(), 0);
    EXPECT_EQ(config.getLocationQueryTimeout().count(), CAPIO_LOCATION_QUERY_TIMEOUT_DEFAULT_MS);
    EXPECT_EQ(config.getLocationRequeryInterval().count(),
              CAPIO_LOCATION_REQUERY_INTERVAL_DEFAULT_MS);
    EXPECT_EQ(config.getMaxPollInterval().count(), CAPIO_POLL_MAX_INTERVAL_DEFAULT_MS);
}

TEST_F(RuntimeConfigurationTest, ParsesExplicitOptions) {
    const auto config = parseFile(R"(
capio:
  continue_on_error: true
  backend:
    selected: mtcl
    config:
    - mtcl:
        protocol: TCP
        port: 7601
        poll_interval_us: 50
  discovery:
    selected: fs
    config:
    - mcast:
        address: 239.1.2.3
        port: 12345
    - fs:
        token_directory: /tokens
  location:
    query_timeout_ms: 750
  polling:
    max_interval_ms: 2000
)",
                                  {"capio.location.requery_interval_ms=25"});

    EXPECT_EQ(config.getBackendName(), "mtcl");
    EXPECT_EQ(config.getMtclProtocol(), "TCP");
    EXPECT_EQ(config.getMtclPort(), 7601);
    EXPECT_EQ(config.getMtclPollInterval(), 50);
    EXPECT_EQ(config.getDiscoveryType(), CAPIO_FS_PROTO_FLAG);
    EXPECT_THROW(parse({"capio.discovery.selected=all"}), std::runtime_error);
    EXPECT_EQ(config.getMulticastDiscoveryAddress(), "239.1.2.3");
    EXPECT_EQ(config.getMulticastDiscoveryPort(), 12345);
    EXPECT_EQ(config.getFsDiscoveryTokenDirectory(), "/tokens");
    EXPECT_TRUE(config.getContinueOnError());
    EXPECT_EQ(config.getLocationQueryTimeout(), std::chrono::milliseconds(750));
    EXPECT_EQ(config.getLocationRequeryInterval(), std::chrono::milliseconds(25));
    EXPECT_EQ(config.getMaxPollInterval(), std::chrono::milliseconds(2000));
    EXPECT_THROW(parse({"capio.polling.max_interval_ms=0"}), std::runtime_error);
}

TEST_F(RuntimeConfigurationTest, ExposesTailnetHeadscaleSettingsAndKindNames) {
    const auto config = parse({"capio.discovery.config.headscale.tag=tag",
                               "capio.backend.config.tailnet.hostname=tailnet.example",
                               "capio.backend.config.tailnet.port=7602",
                               "capio.backend.config.tailnet.state_dir=/tmp/capio-tailnet-state"});
    EXPECT_EQ(config.getHeadscaleTag(), "tag");
    EXPECT_EQ(config.getTailnetHostname(), "tailnet.example");
    EXPECT_EQ(config.getTailnetPort(), 7602);
    EXPECT_EQ(config.getTailnetStateDir(), "/tmp/capio-tailnet-state");

    RuntimeConfigurationSchema schema;
    EXPECT_EQ(schema.kindName(RuntimeConfigurationSchema::Kind::BOOL), "a boolean");
    EXPECT_EQ(schema.kindName(RuntimeConfigurationSchema::Kind::INTEGER), "an integer");
    EXPECT_EQ(schema.kindName(RuntimeConfigurationSchema::Kind::STRING), "a string");
}

TEST_F(RuntimeConfigurationTest, RejectsMismatchedValueTypes) {
    RuntimeConfigurationSchema schema;
    RuntimeConfigurationValidator validator(schema);
    RuntimeConfigurationSchema::Values values;

    EXPECT_THROW(validator.set(values, "capio.backend.config.mtcl.port", true, "test"),
                 std::runtime_error);
    EXPECT_TRUE(values.empty());
}

TEST_F(RuntimeConfigurationTest, ReadsEnvironment) {
    setenv("CAPIO_CACHE_LINES", "20", 1);
    setenv("CAPIO_CACHE_LINE_SIZE", "8192", 1);
    setenv("CAPIO_PREFETCH_DATA_SIZE", "1024", 1);

    const auto config = parse();

    EXPECT_EQ(config.getCacheLines(), 20);
    EXPECT_EQ(config.getCacheLineSize(), 8192);
    EXPECT_EQ(config.getPrefetchDataSize(), 1024);
}

TEST_F(RuntimeConfigurationTest, ExpandsEnvironmentVariablesInYamlScalars) {
    setenv("CAPIO_TEST_AUTH_KEY", "tailnet-secret", 1);
    setenv("CAPIO_TEST_CONTROL_TOKEN", "control-secret", 1);
    setenv("CAPIO_TEST_HOST", "headscale.example", 1);
    setenv("CAPIO_TEST_PORT", "7601", 1);

    const auto config = parseFile(R"(
capio:
  backend:
    selected: tailnet
    config:
    - tailnet:
        control_url: "https://${CAPIO_TEST_HOST}:${CAPIO_TEST_PORT}"
        auth_key: ${CAPIO_TEST_AUTH_KEY}
  control:
    token: "${CAPIO_TEST_CONTROL_TOKEN}"
)");

    EXPECT_EQ(config.getTailnetControlUrl(), "https://headscale.example:7601");
    EXPECT_EQ(config.getTailnetAuthKey(), "tailnet-secret");
    EXPECT_EQ(config.getControlToken(), "control-secret");

    RuntimeConfigurationSchema schema;
    RuntimeConfigurationValidator validator(schema);
    const auto masked = validator.maskSecrets(config.getValues());
    EXPECT_EQ(std::get<std::string>(masked.at("capio.backend.config.tailnet.auth_key")),
              "<hidden>");
    EXPECT_EQ(std::get<std::string>(masked.at("capio.control.token")), "<hidden>");
}

TEST_F(RuntimeConfigurationTest, ExpandsEnvironmentVariablesBeforeTypeParsing) {
    setenv("CAPIO_TEST_PORT", "7602", 1);
    setenv("CAPIO_TEST_BOOL", "true", 1);
    setenv("CAPIO_TEST_CL_VALUE", "forwarded", 1);

    const auto config = parseFile(R"(
capio:
  backend:
    config:
    - mtcl:
        port: "${CAPIO_TEST_PORT}"
  continue_on_error: "${CAPIO_TEST_BOOL}"
capiocl:
  future_key: "${CAPIO_TEST_CL_VALUE}"
)");

    EXPECT_EQ(config.getMtclPort(), 7602);
    EXPECT_TRUE(config.getContinueOnError());
    EXPECT_EQ(std::get<std::string>(config.getValues().at("capiocl.future_key")), "forwarded");
}

TEST_F(RuntimeConfigurationTest, RejectsInvalidExpandedValues) {
    setenv("CAPIO_TEST_PORT", "0", 1);
    EXPECT_THROW(parseFile("capio:\n  backend:\n    config:\n    - mtcl:\n        port: "
                           "\"${CAPIO_TEST_PORT}\"\n"),
                 std::runtime_error);
    setenv("CAPIO_TEST_PORT", "70000", 1);
    EXPECT_THROW(parseFile("capio:\n  backend:\n    config:\n    - mtcl:\n        port: "
                           "\"${CAPIO_TEST_PORT}\"\n"),
                 std::runtime_error);
    setenv("CAPIO_TEST_PORT", "not-a-number", 1);
    EXPECT_THROW(parseFile("capio:\n  backend:\n    config:\n    - mtcl:\n        port: "
                           "\"${CAPIO_TEST_PORT}\"\n"),
                 std::runtime_error);
    setenv("CAPIO_TEST_BOOL", "maybe", 1);
    EXPECT_THROW(parseFile("capio:\n  continue_on_error: \"${CAPIO_TEST_BOOL}\"\n"),
                 std::runtime_error);
}

TEST_F(RuntimeConfigurationTest, HandlesEmptyNullAndUnsetEnvironmentReferences) {
    setenv("CAPIO_TEST_EMPTY", "", 1);
    unsetenv("CAPIO_TEST_UNSET");

    const auto config = parseFile(R"(
capio:
  control:
    token: "${CAPIO_TEST_EMPTY}"
  backend:
    config:
    - tailnet:
        auth_key:
)");
    EXPECT_EQ(config.getControlToken(), "");
    EXPECT_EQ(config.getTailnetAuthKey(), "");

    try {
        static_cast<void>(parseFile("capio:\n  control:\n    token: \"${CAPIO_TEST_UNSET}\"\n"));
        FAIL() << "an unset environment variable was accepted";
    } catch (const std::runtime_error &error) {
        const std::string message = error.what();
        EXPECT_NE(message.find(".yaml"), std::string::npos);
        EXPECT_NE(message.find("'capio.control.token'"), std::string::npos);
        EXPECT_NE(message.find("CAPIO_TEST_UNSET"), std::string::npos);
    }
}

TEST_F(RuntimeConfigurationTest, RejectsMalformedEnvironmentReferences) {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"${CAPIO_TEST_UNCLOSED", "unclosed environment variable reference"},
        {"${}", "invalid environment variable name ''"},
        {"${123ABC}", "invalid environment variable name '123ABC'"},
        {"${BAD-NAME}", "invalid environment variable name 'BAD-NAME'"},
        {"${FOO BAR}", "invalid environment variable name 'FOO BAR'"}};
    for (const auto &[reference, expected] : cases) {
        try {
            static_cast<void>(parseFile("capio:\n  control:\n    token: \"" + reference + "\"\n"));
            FAIL() << reference;
        } catch (const std::runtime_error &error) {
            const std::string message = error.what();
            EXPECT_NE(message.find("'capio.control.token'"), std::string::npos) << reference;
            EXPECT_NE(message.find(expected), std::string::npos) << reference;
        }
    }
}

TEST_F(RuntimeConfigurationTest, PreservesEscapedLoneAndNonRecursiveReferences) {
    unsetenv("CAPIO_TEST_UNSET");
    setenv("CAPIO_TEST_A", "${CAPIO_TEST_B}", 1);
    setenv("CAPIO_TEST_B", "secret", 1);

    const auto config = parseFile(R"(
capio:
  control:
    token: "$${CAPIO_TEST_UNSET}"
  backend:
    config:
    - tailnet:
        auth_key: 'p$ssword$'
        control_url: "${CAPIO_TEST_A}"
)");

    EXPECT_EQ(config.getControlToken(), "${CAPIO_TEST_UNSET}");
    EXPECT_EQ(config.getTailnetAuthKey(), "p$ssword$");
    EXPECT_EQ(config.getTailnetControlUrl(), "${CAPIO_TEST_B}");
}

TEST_F(RuntimeConfigurationTest, DoesNotExpandCliOrDirectEnvironmentValues) {
    setenv("CAPIO_TEST_CONTROL_TOKEN", "from_environment", 1);
    const auto cli = parse({"capio.control.token=${CAPIO_TEST_CONTROL_TOKEN}"});
    EXPECT_EQ(cli.getControlToken(), "${CAPIO_TEST_CONTROL_TOKEN}");

    setenv("CAPIO_CONTROL_TOKEN", "${CAPIO_TEST_CONTROL_TOKEN}", 1);
    const auto environment = parse();
    EXPECT_EQ(environment.getControlToken(), "${CAPIO_TEST_CONTROL_TOKEN}");
}

TEST_F(RuntimeConfigurationTest, CreatesCapioClEngineWithoutConfigFile) {
    const auto config = parse({"capiocl.store_all_in_memory=true"});
    const auto engine = config.createCapioClEngine();
    EXPECT_EQ(engine->getWorkflowName(), CAPIO_DEFAULT_WORKFLOW_NAME);
    delete engine;
}

TEST_F(RuntimeConfigurationTest, CreatedEnginesCountClosesAndLeaveTokensUnderTheRoot) {
    char dir[] = "/tmp/capio_close_count_XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const auto root = std::filesystem::canonical(dir);
    std::ofstream(root / "config.json") << R"({"name": "CAPIO", "IO_Graph": []})";

    const std::vector<std::vector<std::string>> servers = {
        {"capio.root=" + root.string()},
        {"capio.root=" + root.string(), "capiocl.config_path=" + (root / "config.json").string()}};
    for (size_t i = 0; i < servers.size(); ++i) {
        const auto config = parse(servers[i]);
        EXPECT_EQ(config.getRoot(), root);
        const std::unique_ptr<capiocl::engine::Engine> engine(config.createCapioClEngine());
        // A virtual path: "/" is the clients' CAPIO_DIR, whose real directory is the root
        const std::filesystem::path file = "/file" + std::to_string(i);
        engine->setCommitRule(file, capiocl::commitRules::ON_CLOSE);
        engine->setCommitedCloseNumber(file, 2);

        EXPECT_FALSE(engine->increaseCloseCount(file));
        EXPECT_TRUE(engine->increaseCloseCount(file));
        // Found by servers that start later; the counters are under the root, the default
        EXPECT_TRUE(std::filesystem::exists(root / (".file" + std::to_string(i) + ".commit")));
        EXPECT_TRUE(std::filesystem::is_directory(root / "capiocl" / "close-counts"));
    }
    std::filesystem::remove_all(root);
}

TEST_F(RuntimeConfigurationTest, WithoutRootNoTokensAreWritten) {
    char dir[] = "/tmp/capio_no_root_XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const auto working_dir = std::filesystem::canonical(dir);
    std::filesystem::current_path(working_dir);

    const auto config = parse();
    EXPECT_TRUE(config.getRoot().empty());
    const std::unique_ptr<capiocl::engine::Engine> engine(config.createCapioClEngine());
    engine->setCommitted("/f");
    EXPECT_TRUE(engine->isCommitted("/f")); // by multicast
    EXPECT_TRUE(std::filesystem::is_empty(working_dir));
    std::filesystem::remove_all(working_dir);
}

TEST_F(RuntimeConfigurationTest, RejectsInvalidConfigurations) {
    EXPECT_THROW(parse({"capio.unknown=1"}), std::runtime_error);
    EXPECT_THROW(parse({"unknown.key=1"}), std::runtime_error);
    EXPECT_THROW(parse({"no-equal-sign"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.discovery.selected=dns"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.backend.config.mtcl.port=0"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.backend.config.mtcl.port=70000"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.backend.config.mtcl.port=76x"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.backend.config.mtcl.poll_interval_us=0"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.location.query_timeout_ms=0"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.location.requery_interval_ms=-5"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.location.query_timeout_ms=soon"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.continue_on_error=maybe"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.root=/does/not/exist"}), std::runtime_error);
    EXPECT_THROW(parse({"capio.root=/proc/self/status"}), std::runtime_error);
}

TEST_F(RuntimeConfigurationTest, ReadsAYamlFile) {
    const auto config = parseFile("# a comment\ncapio:\n  cache:\n    lines: 7\n"
                                  "capio.cache.line_size: 4096\n");
    EXPECT_EQ(config.getCacheLines(), 7);
    EXPECT_EQ(config.getCacheLineSize(), 4096);
    EXPECT_NO_THROW(parseFile("")); // an empty file is the defaults
}

TEST_F(RuntimeConfigurationTest, RejectsInvalidYamlFiles) {
    EXPECT_THROW(RuntimeConfiguration(std::filesystem::path("/does/not/exist.yaml")),
                 std::runtime_error);
    EXPECT_THROW(parseFile("capio: [unclosed"), std::runtime_error);
    EXPECT_THROW(parseFile("- a\n- list\n"), std::runtime_error);
    EXPECT_THROW(parseFile("capio:\n  cache:\n    lines: [1, 2]\n"), std::runtime_error);
    EXPECT_THROW(parseFile("capio:\n  cache:\n    lines: many\n"), std::runtime_error);
    EXPECT_THROW(parseFile("capio:\n  nonsense: 1\n"), std::runtime_error);
    EXPECT_THROW(parseFile("capio:\n  backend:\n    config:\n    - mtcl\n"), std::runtime_error);
    EXPECT_THROW(parseFile("capio:\n  backend:\n    config:\n    - mtcl:\n        port: 0\n"),
                 std::runtime_error);
}

TEST_F(RuntimeConfigurationTest, TheOverridesBeatTheFileAndTheFileBeatsTheEnvironment) {
    setenv("CAPIO_CACHE_LINES", "20", 1);
    setenv("CAPIO_CACHE_LINE_SIZE", "8192", 1);
    const auto config = parseFile("capio.cache.lines: 30\ncapio.cache.line_size: 4096\n",
                                  {"capio.cache.line_size=2048"});
    EXPECT_EQ(config.getCacheLines(), 30);
    EXPECT_EQ(config.getCacheLineSize(), 2048);
}

TEST_F(RuntimeConfigurationTest, TheTemplateIsAValidConfiguration) {
    std::ostringstream output;
    RuntimeConfiguration::writeTemplate(output);
    // The template is the defaults, so it changes nothing
    const auto defaults = parse();
    const auto config   = parseFile(output.str());
    EXPECT_EQ(config.getBackendName(), defaults.getBackendName());
    EXPECT_EQ(config.getCacheLines(), defaults.getCacheLines());
    EXPECT_EQ(config.getMtclPort(), defaults.getMtclPort());
    EXPECT_FALSE(config.hasConfig());
    EXPECT_NE(output.str().find("\ncapiocl:\n"), std::string::npos);
    EXPECT_NE(output.str().find("# workflow_name:"), std::string::npos); // the server chooses it
}

TEST_F(RuntimeConfigurationTest, TheTemplateKeepsWhatTheServerChooses) {
    char dir[] = "/tmp/capio_template_XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const auto root = std::filesystem::canonical(dir);
    std::ofstream(root / "config.json") << R"({"name": "from_json", "IO_Graph": []})";
    std::ostringstream output;
    RuntimeConfiguration::writeTemplate(output);

    // The template gives CAPIO-CL what the server gives it: the name stays the one of the JSON
    // file, and capio.root still starts the file system monitor
    const auto config =
        parseFile(output.str(), {"capio.root=" + root.string(),
                                 "capiocl.config_path=" + (root / "config.json").string()});
    const std::unique_ptr<capiocl::engine::Engine> engine(config.createCapioClEngine());
    EXPECT_EQ(engine->getWorkflowName(), "from_json");
    engine->setCommitRule("/f", capiocl::commitRules::ON_CLOSE);
    engine->setCommitedCloseNumber("/f", 1);
    EXPECT_TRUE(engine->increaseCloseCount("/f"));
    EXPECT_TRUE(std::filesystem::exists(root / ".f.commit"));
    std::filesystem::remove_all(root);
}

TEST_F(RuntimeConfigurationTest, TheResolvedConfigurationIsAValidConfiguration) {
    std::ostringstream output;
    parse({"capio.cache.lines=3", "capiocl.workflow_name=wf"}).write(output);
    const auto config = parseFile(output.str());
    EXPECT_EQ(config.getCacheLines(), 3);
    const std::unique_ptr<capiocl::engine::Engine> engine(config.createCapioClEngine());
    EXPECT_EQ(engine->getWorkflowName(), "wf");
}

TEST_F(RuntimeConfigurationTest, NamesInTheConfigurationAreVirtual) {
    char dir[] = "/tmp/capio_relative_XXXXXX";
    ASSERT_NE(mkdtemp(dir), nullptr);
    const auto root = std::filesystem::canonical(dir);
    std::ofstream(root / "config.json")
        << R"({"name": "CAPIO", "IO_Graph": [)"
        << R"({"name": "writer", "input_stream": [], "output_stream": ["out.dat", "/d/abs.dat"],)"
        << R"( "streaming": [{"name": ["out.dat"], "committed": "on_close"}]},)"
        << R"({"name": "reader", "input_stream": ["out.dat"], "output_stream": []}]})";

    // Wherever the server runs and whatever -r says, a name is a path inside CAPIO_DIR
    for (const auto &extra :
         std::vector<std::vector<std::string>>{{}, {"capio.root=" + root.string()}}) {
        std::vector<std::string> arguments{"capiocl.config_path=" +
                                           (root / "config.json").string()};
        arguments.insert(arguments.end(), extra.begin(), extra.end());
        const std::unique_ptr<capiocl::engine::Engine> engine(
            parse(arguments).createCapioClEngine());
        EXPECT_EQ(engine->getCommitRule("/out.dat"), capiocl::commitRules::ON_CLOSE);
        EXPECT_TRUE(engine->isConsumer("/out.dat", "reader"));
        EXPECT_TRUE(engine->isProducer("/d/abs.dat", "writer"));
        EXPECT_FALSE(engine->isConsumer(root / "out.dat", "reader"));
    }
    std::filesystem::remove_all(root);
}

TEST_F(RuntimeConfigurationTest, ADynamicConfigurationIsAConfiguration) {
    EXPECT_TRUE(parse({"capiocl.dynamic_api.enabled=true"}).hasConfig());
    EXPECT_TRUE(parse({"capiocl.config_path=config.json"}).hasConfig());
    EXPECT_FALSE(parse({"capiocl.dynamic_api.enabled=false"}).hasConfig());
    EXPECT_FALSE(parse().hasConfig());
}

TEST_F(RuntimeConfigurationTest, TheWorkflowNameComesFromTheEnvironmentOrTheConfiguration) {
    setenv("CAPIO_WORKFLOW_NAME", "from_env", 1);
    {
        const std::unique_ptr<capiocl::engine::Engine> engine(parse().createCapioClEngine());
        EXPECT_EQ(engine->getWorkflowName(), "from_env");
    }
    const std::unique_ptr<capiocl::engine::Engine> engine(
        parse({"capiocl.workflow_name=from_config"}).createCapioClEngine());
    EXPECT_EQ(engine->getWorkflowName(), "from_config");
}

TEST_F(RuntimeConfigurationTest, TheMetadataDirectoryIsTheRootUnlessSet) {
    unsetenv("CAPIO_METADATA_DIR");
    EXPECT_EQ(parse().getMetadataDir("/root"), "/root");
    setenv("CAPIO_METADATA_DIR", "/metadata", 1);
    EXPECT_EQ(parse().getMetadataDir("/root"), "/metadata");
    unsetenv("CAPIO_METADATA_DIR");
}

/*
 * initialize() is what the server's main calls: it sets the configuration that get() returns, or
 * exits. In children, as it changes the global configuration and the logger.
 */
namespace {
int initialize_with(std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(), "capio_server");
    std::vector<char *> argv;
    for (auto &argument : arguments) {
        argv.push_back(argument.data());
    }
    RuntimeConfiguration::initialize(static_cast<int>(argv.size()), argv.data());
    return 99; // reached only if initialize() returns
}
} // namespace

TEST_F(RuntimeConfigurationTest, InitializeSetsTheConfigurationOrExits) {
    EXPECT_EQ(run_in_child([] {
                  initialize_with({"-o", "capio.backend.selected=mpi", "--set",
                                   "capio.continue_on_error=true", "--set=capio.cache.lines=4"});
                  EXPECT_EQ(RuntimeConfiguration::get().getBackendName(), "mpi");
                  EXPECT_TRUE(RuntimeConfiguration::get().getContinueOnError());
                  EXPECT_EQ(RuntimeConfiguration::get().getCacheLines(), 4);
              }),
              0);
    EXPECT_EQ(run_in_child([] {
                  initialize_with({}); // no file: the defaults
                  EXPECT_EQ(RuntimeConfiguration::get().getBackendName(), "none");
              }),
              0);

    for (const auto &[arguments, status] : std::vector<std::pair<std::vector<std::string>, int>>{
             {{"--unknown"}, EXIT_FAILURE},
             {{"-o"}, EXIT_FAILURE},
             {{"a.yaml", "b.yaml"}, EXIT_FAILURE},
             {{"/does/not/exist.yaml"}, EXIT_FAILURE},
             {{"-o", "capio.unknown=1"}, EXIT_FAILURE},
             {{"--help"}, EXIT_SUCCESS},    // the usage, and nothing else
             {{"--genconf"}, EXIT_SUCCESS}, // the template, and nothing else
             {{"--print-config"}, EXIT_SUCCESS}}) {
        EXPECT_EQ(run_in_child([arguments] { _exit(initialize_with(arguments)); }), status)
            << arguments.back();
    }
}
