#####################################
# External projects
#####################################
find_package(GTest CONFIG QUIET)
if (NOT GTest_FOUND)
    find_package(GTest QUIET)
endif ()
if (TARGET GTest::gtest_main)
    message(STATUS "Using pre-installed GTest")
else ()
    FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.14.0
    )
    FetchContent_MakeAvailable(GoogleTest)
endif ()

#####################################
# CMake module imports
#####################################
include(CTest)
include(GoogleTest)

#####################################
# Targets
#####################################
add_subdirectory(unit/posix)
add_subdirectory(unit/server)
add_subdirectory(unit/syscall)
add_subdirectory(fs_streaming)
add_subdirectory(integration)
add_subdirectory(benchmark)
