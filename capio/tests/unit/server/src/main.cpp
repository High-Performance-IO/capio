#include <csignal>
#include <gtest/gtest.h>

#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "client-manager/client_manager.hpp"
#include "common/constants.hpp"
#include "remote/discovery.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/runtime_configuration.hpp"

capiocl::engine::Engine *capio_cl_engine = nullptr;
StorageManager *storage_manager          = nullptr;
FsStorageManager *fs_storage_manager     = nullptr;
ClientManager *client_manager            = nullptr;
ControlService *control_service          = nullptr;
Backend *backend                         = nullptr;
DiscoveryService *discovery_service      = nullptr;
HomeNodeService *home_node_service       = nullptr;
RemoteReplies *remote_replies            = nullptr;

class TestDiscovery final : public DiscoveryInterface {
  public:
    void start(const std::string &, unsigned int) override {}
    void stop() override {}
};

const capiocl::engine::Engine &CapioCLEngine::get() { return *capio_cl_engine; }

class ServerUnitTestEnvironment : public testing::Environment {
  public:
    explicit ServerUnitTestEnvironment() = default;

    void SetUp() override {
        RuntimeConfiguration::set(RuntimeConfiguration());
        capio_cl_engine = new capiocl::engine::Engine(false);
        capio_cl_engine->setWorkflowName(CAPIO_DEFAULT_WORKFLOW_NAME);
        remote_replies    = new RemoteReplies();
        client_manager    = new ClientManager();
        storage_manager   = new StorageManager();
        discovery_service = new DiscoveryService(std::make_unique<TestDiscovery>());
        home_node_service =
            new HomeNodeService(RuntimeConfiguration::get().getLocationQueryTimeout(),
                                RuntimeConfiguration::get().getLocationRequeryInterval());
    }

    void TearDown() override {
        delete storage_manager;
        delete client_manager;
        delete capio_cl_engine;
        delete discovery_service;
        delete home_node_service;
        delete remote_replies;
    }
};

int main(int argc, char **argv, char **envp) {
    (void) envp;
    std::signal(SIGPIPE, SIG_IGN);
    testing::InitGoogleTest(&argc, argv);

    testing::AddGlobalTestEnvironment(new ServerUnitTestEnvironment());
    return RUN_ALL_TESTS();
}
