#include <gtest/gtest.h>

#include "common/constants.hpp"
#include "utils/runtime_configuration_loader.hpp"
#include "utils/runtime_configuration_renderer.hpp"
#include "utils/runtime_configuration_schema.hpp"
#include "utils/runtime_configuration_validator.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

/// @brief Fixture with schema, loader, validator and a temporary YAML file.
class RuntimeConfigurationDecompositionTest : public testing::Test {
  protected:
    RuntimeConfigurationSchema schema; ///< Option metadata shared by the other components.
    RuntimeConfigurationValidator validator{schema};      ///< Assignment validation and masking.
    RuntimeConfigurationLoader loader{schema, validator}; ///< Environment, YAML and CLI loading.
    std::map<std::string, std::optional<std::string>> saved_environment; ///< Original environment.
    std::filesystem::path file; ///< Temporary YAML input for this test.

    /// @brief Clear the environment variables used by the loader and choose a temporary file.
    void SetUp() override {
        for (const auto *name :
             {"CAPIO_CACHE_LINES", "CAPIO_CACHE_LINE_SIZE", "CAPIO_PREFETCH_DATA_SIZE",
              "CAPIO_METADATA_DIR", "CAPIO_WORKFLOW_NAME", "CAPIO_TAILNET_AUTHKEY",
              "CAPIO_CONTROL_TOKEN"}) {
            const char *value       = std::getenv(name);
            saved_environment[name] = value ? std::optional<std::string>{value} : std::nullopt;
            unsetenv(name);
        }
        file = std::filesystem::temp_directory_path() /
               ("capio_runtime_configuration_decomposition_" + std::to_string(getpid()) + ".yaml");
    }

    /// @brief Remove the temporary file and restore the original environment.
    void TearDown() override {
        std::filesystem::remove(file);
        for (const auto &[name, value] : saved_environment) {
            value ? setenv(name.c_str(), value->c_str(), 1) : unsetenv(name.c_str());
        }
    }

    /// @brief Write YAML content to the test file.
    /// @param content YAML document to write.
    void writeFile(const std::string &content) { std::ofstream(file) << content; }
};

} // namespace

TEST_F(RuntimeConfigurationDecompositionTest, SchemaOwnsOptionMetadata) {
    const auto *cache = schema.find("capio.cache.lines");
    ASSERT_NE(cache, nullptr);
    EXPECT_EQ(std::get<long long>(cache->defaultValue), CAPIO_CACHE_LINES_DEFAULT);
    EXPECT_EQ(cache->environment, std::string{"CAPIO_CACHE_LINES"});

    const auto *discovery = schema.find("capio.discovery.selected");
    ASSERT_NE(discovery, nullptr);
    EXPECT_EQ(discovery->choices,
              (std::vector<std::string>{CAPIO_MCAST_PROTO_FLAG, CAPIO_FS_PROTO_FLAG,
                                        CAPIO_HEADSCALE_PROTO_FLAG}));
    EXPECT_EQ(schema.section("capiocl.workflow_name"), "capiocl");
    EXPECT_TRUE(schema.commentedInTemplate("capiocl.workflow_name"));
    EXPECT_FALSE(schema.commentedInTemplate("capio.cache.lines"));
    EXPECT_EQ(schema.find("capio.not_an_option"), nullptr);
}

TEST_F(RuntimeConfigurationDecompositionTest, LoaderAppliesEverySourceInPrecedenceOrder) {
    setenv("CAPIO_CACHE_LINES", "20", 1);
    setenv("CAPIO_CACHE_LINE_SIZE", "8192", 1);
    setenv("CAPIO_WORKFLOW_NAME", "from_environment", 1);
    writeFile("capio:\n  cache:\n    lines: 30\n    line_size: 4096\n"
              "capiocl:\n  workflow_name: from_yaml\n");

    const auto values =
        loader.load(file, {"capio.cache.line_size=2048", "capiocl.workflow_name=from_cli",
                           "capiocl.future_key=forwarded"});

    EXPECT_EQ(std::get<long long>(values.at("capio.cache.lines")), 30);
    EXPECT_EQ(std::get<long long>(values.at("capio.cache.line_size")), 2048);
    EXPECT_EQ(std::get<std::string>(values.at("capiocl.workflow_name")), "from_cli");
    EXPECT_EQ(std::get<std::string>(values.at("capiocl.future_key")), "forwarded");
    EXPECT_EQ(std::get<std::string>(values.at("capio.root")), "");
}

TEST_F(RuntimeConfigurationDecompositionTest, LoaderKeepsEnvironmentErrorOrigins) {
    setenv("CAPIO_CACHE_LINES", "many", 1);
    try {
        static_cast<void>(loader.load(std::nullopt, {}));
        FAIL() << "an invalid environment value was accepted";
    } catch (const std::runtime_error &error) {
        EXPECT_STREQ(error.what(),
                     "CAPIO_CACHE_LINES: 'capio.cache.lines' must be an integer, got 'many'");
    }
}

TEST_F(RuntimeConfigurationDecompositionTest, ValidatorRejectsUnknownKeysAndMasksSecrets) {
    RuntimeConfigurationSchema::Values values;
    EXPECT_THROW(validator.set(values, "capio.unknown", 1LL, "test"), std::runtime_error);
    EXPECT_THROW(validator.set(values, "other.key", std::string{"value"}, "test"),
                 std::runtime_error);

    validator.set(values, "capio.control.token", std::string{"secret"}, "test");
    validator.set(values, "capiocl.api_key", std::string{"also secret"}, "test");
    validator.set(values, "capiocl.empty_token", std::string{}, "test");
    validator.set(values, "capio.cache.lines", 12LL, "test");
    const auto masked = validator.maskSecrets(values);

    EXPECT_EQ(std::get<std::string>(masked.at("capio.control.token")), "<hidden>");
    EXPECT_EQ(std::get<std::string>(masked.at("capiocl.api_key")), "<hidden>");
    EXPECT_EQ(std::get<std::string>(masked.at("capiocl.empty_token")), "");
    EXPECT_EQ(std::get<long long>(masked.at("capio.cache.lines")), 12);
    EXPECT_EQ(std::get<std::string>(values.at("capio.control.token")), "secret");
    EXPECT_FALSE(validator.isSecret("capio.discovery.config.fs.token_directory"));
}

TEST_F(RuntimeConfigurationDecompositionTest, RendererWritesTemplatesAndEscapedYaml) {
    RuntimeConfigurationRenderer renderer(schema);
    std::ostringstream template_output;
    renderer.writeTemplate(template_output);
    EXPECT_NE(template_output.str().find("\ncapiocl:\n"), std::string::npos);
    EXPECT_NE(template_output.str().find("# workflow_name:"), std::string::npos);

    const RuntimeConfigurationSchema::Values values{
        {"capio.cache.lines", 3LL},
        {"capio.backend.selected", std::string{"mtcl"}},
        {"capiocl.workflow_name", std::string{"a \"b\""}}};
    std::ostringstream output;
    renderer.write(values, output);
    EXPECT_EQ(output.str(), "capio:\n"
                            "  backend:\n"
                            "    selected: \"mtcl\"\n"
                            "  cache:\n"
                            "    lines: 3\n"
                            "capiocl:\n"
                            "  workflow_name: \"a \\\"b\\\"\"\n");

    writeFile(output.str());
    const auto loaded = loader.load(file, {});
    EXPECT_EQ(std::get<long long>(loaded.at("capio.cache.lines")), 3);
    EXPECT_EQ(std::get<std::string>(loaded.at("capio.backend.selected")), "mtcl");
    EXPECT_EQ(std::get<std::string>(loaded.at("capiocl.workflow_name")), "a \"b\"");
}
