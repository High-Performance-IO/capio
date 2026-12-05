#include <string>

#include "harness.hpp"

// The tests, or one application of a test: see AppBody
int main(int argc, char **argv) {
    if (argc == 3 && std::string_view(argv[1]) == APP_FLAG) {
        app_at(std::stoll(argv[2]))();
        return testing::Test::HasFailure() ? 1 : 0;
    }
    testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
