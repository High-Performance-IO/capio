#####################################
# External projects
#####################################
find_package(GTest QUIET)
if (TARGET GTest::gtest_main)
    message(STATUS "Using pre-installed GTest")
else ()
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
IF (CAPIO_BUILD_POSIX)
    add_subdirectory(unit/posix)
    add_subdirectory(unit/syscall)
    add_subdirectory(fs_streaming)
    add_subdirectory(integration)
ENDIF ()
IF (CAPIO_BUILD_LIBCAPIO AND CAPIO_BUILD_SERVER)
    add_subdirectory(unit/libcapio)
ENDIF ()
IF (CAPIO_BUILD_SERVER)
    add_subdirectory(unit/server)
    add_subdirectory(benchmark)
ENDIF ()
