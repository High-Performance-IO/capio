#####################################
# Project-wide settings
#####################################
cmake_minimum_required(VERSION 3.15)

# Define project name and description
project(capio
        LANGUAGES CXX
        DESCRIPTION "Cross-Application Programmable I/O"
        VERSION 2.0.0
)

# Pre-release suffix of the version; empty for a release. CMake versions are only
# numbers, so the suffix lives here. A suffix makes release.yml publish a pre-release on GitHub, and
# no Docker image.
set(CAPIO_VERSION_SUFFIX "-alpha.1")
set(CAPIO_FULL_VERSION "${CMAKE_PROJECT_VERSION}${CAPIO_VERSION_SUFFIX}")

# Set required C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)

# Generate the compile_commands.json file
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Set compiler flags
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall -pedantic -O0 -Werror")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O3 -Werror")

#####################################
# Options
#####################################
option(CAPIO_BUILD_TESTS "Build CAPIO test suite" FALSE)
option(CAPIO_LOG "Enable capio debug logging" FALSE)
option(ENABLE_COVERAGE "Enable code coverage collection" FALSE)
option(CAPIO_BUILD_SERVER "Build CAPIO server component" TRUE)
option(CAPIO_BUILD_POSIX  "Build CAPIO posix component" TRUE)

set(CAPIO_MEMORY_CHECKS "full" CACHE STRING
        "Memory checks for CapioFile buffers: full (MemAvailable from /proc/meminfo), fast (free memory via sysconf), none")
set_property(CACHE CAPIO_MEMORY_CHECKS PROPERTY STRINGS full fast none)

set(CAPIO_SANITIZERS "" CACHE STRING
        "Sanitizers for the server and the unit tests, as -fsanitize takes them (e.g. address,undefined). The client libraries are left out: they are preloaded, and a sanitizer runtime must be loaded first")

#####################################
# CMake module imports
#####################################
include(FetchContent)
include(GNUInstallDirs)

#####################################
# Dependencies
#####################################
find_package(MPI QUIET COMPONENTS CXX)
if (MPI_CXX_FOUND)
    message(STATUS "MPI backends enabled")
else ()
    message(STATUS "MPI backends disabled (MPI CXX not found)")
endif ()
find_package(Threads REQUIRED)

#####################################
# Definitions
#####################################
add_compile_definitions(CAPIO_VERSION="${CAPIO_FULL_VERSION}")

set(CAPIO_LOG_ENABLED FALSE)
IF (CAPIO_LOG AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CAPIO_LOG_ENABLED TRUE)
    message(STATUS "Enabling CAPIO logger")
    add_compile_definitions(CAPIO_LOG)
    execute_process(
            COMMAND bash "${PROJECT_SOURCE_DIR}/scripts/gen_syscallnames.sh"
            "${PROJECT_BINARY_DIR}/include/syscall/syscallnames.h"
            ${CMAKE_CXX_COMPILER}
    )
ELSEIF (CAPIO_LOG)
    message(WARNING "CAPIO logger is only available in Debug builds; logging is disabled")
ENDIF ()

# capio_enable_sanitizers(target): build and link target with CAPIO_SANITIZERS, if any. Any error
# they find ends the program, so that a test that finds one fails.
function(capio_enable_sanitizers target)
    IF (CAPIO_SANITIZERS)
        target_compile_options(${target} PRIVATE
                -fsanitize=${CAPIO_SANITIZERS} -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=${CAPIO_SANITIZERS})
    ENDIF ()
endfunction()
IF (CAPIO_SANITIZERS)
    message(STATUS "Sanitizers for the server and the unit tests: ${CAPIO_SANITIZERS}")
ENDIF ()

#####################################
# Include files and directories
#####################################
file(GLOB_RECURSE CAPIO_COMMON_HEADERS "capio/common/*.hpp")
include_directories(capio)

IF (CAPIO_LOG_ENABLED)
    include_directories("${PROJECT_BINARY_DIR}/include/syscall")
ENDIF ()


#####################################
# Global required dependencies
#####################################
FetchContent_Declare(
        capio_cl
        GIT_REPOSITORY https://github.com/High-Performance-IO/CAPIO-CL.git
        GIT_TAG v2.1.0
)

FetchContent_Declare(
        calf
        GIT_REPOSITORY https://github.com/High-Performance-IO/calf.git
        GIT_TAG v0.3.1
)

FetchContent_Declare(
        mtcl
        GIT_REPOSITORY https://github.com/ParaGroup/MTCL
        GIT_TAG 2d534f7c1d594717e7081d88f1ac90c8b30758b1
)

FetchContent_MakeAvailable(calf)
#####################################
# Targets
#####################################

IF(CAPIO_BUILD_POSIX)
	message(STATUS "Adding CAPIO posix component")
	add_subdirectory(capio/posix)
ENDIF()

IF(CAPIO_BUILD_SERVER)
	message(STATUS "Adding CAPIO server component")
	add_subdirectory(capio/server)
ENDIF()

IF (CAPIO_BUILD_TESTS)
    message(STATUS "Building CAPIO test suite")
    add_subdirectory(capio/tests)
ENDIF (CAPIO_BUILD_TESTS)
