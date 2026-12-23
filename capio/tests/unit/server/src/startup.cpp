#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <unistd.h>

#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "child.hpp"
#include "client-manager/client_manager.hpp"
#include "remote/discovery.hpp"
#include "remote/home_node_service.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

extern capiocl::engine::Engine *capio_cl_engine;

TEST(StartupFactoriesTest, MakeAssignsTheStartupManagers) {
    // A private workflow keeps the child's objects away from the fixture's shared memory.
    EXPECT_EQ(run_in_child([] {
                  capio_cl_engine->setWorkflowName("capio_server_unit_tests_managers_" +
                                                   std::to_string(getpid()));
                  auto destroy = [](auto *&global) {
                      delete global;
                      global = nullptr;
                  };

                  client_manager = nullptr;
                  ClientManager::make();
                  ASSERT_NE(client_manager, nullptr);
                  destroy(client_manager);

                  storage_manager = nullptr;
                  StorageManager::make();
                  ASSERT_NE(storage_manager, nullptr);
                  destroy(storage_manager);

                  fs_storage_manager = nullptr;
                  FsStorageManager::make();
                  ASSERT_NE(fs_storage_manager, nullptr);
                  destroy(fs_storage_manager);

                  home_node_service = nullptr;
                  HomeNodeService::make(RuntimeConfiguration::get());
                  ASSERT_NE(home_node_service, nullptr);
                  destroy(home_node_service);
              }),
              0);
}

TEST(StartupFactoriesTest, MakeSelectsTheConfiguredDiscoveryInterface) {
    const auto token_directory = std::filesystem::temp_directory_path() /
                                 ("capio_startup_discovery_" + std::to_string(getpid()));
    std::filesystem::remove_all(token_directory);

    const int status = run_in_child([&] {
        capio_cl_engine->setWorkflowName("capio_server_unit_tests_discovery_" +
                                         std::to_string(getpid()));
        auto destroy = [](auto *&global) {
            delete global;
            global = nullptr;
        };

        RuntimeConfiguration::set(RuntimeConfiguration(
            std::nullopt,
            {"capio.discovery.selected=fs",
             "capio.discovery.config.fs.token_directory=" + token_directory.string()}));
        discovery_service = nullptr;
        select_discovery_service();
        ASSERT_NE(discovery_service, nullptr);
        destroy(discovery_service);

        RuntimeConfiguration::set(
            RuntimeConfiguration(std::nullopt, {"capio.discovery.selected=mcast"}));
        select_discovery_service();
        ASSERT_NE(discovery_service, nullptr);
        destroy(discovery_service);
    });

    std::filesystem::remove_all(token_directory);
    EXPECT_EQ(status, 0);
}
