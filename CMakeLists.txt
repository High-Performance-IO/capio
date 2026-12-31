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
set(CAPIO_VERSION_SUFFIX "")
set(CAPIO_FULL_VERSION "${CMAKE_PROJECT_VERSION}${CAPIO_VERSION_SUFFIX}")

# Set required C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)

# Generate the compile_commands.json file
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Set compiler flags
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall -pedantic -O0 -Werror")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O3 -Werror")
if (APPLE)
    # Apple Clang warns about language extensions, and about sprintf, that the code and its
    # dependencies use
    add_compile_options(-Wno-unknown-warning-option -Wno-gnu-zero-variadic-macro-arguments
            -Wno-variadic-macro-arguments-omitted -Wno-c++20-extensions -Wno-deprecated-declarations)
endif ()

#####################################
# Options
#####################################
option(CAPIO_BUILD_TESTS "Build CAPIO test suite" FALSE)
option(CAPIO_LOG "Enable capio debug logging" FALSE)
option(ENABLE_COVERAGE "Enable code coverage collection" FALSE)
option(CAPIO_BUILD_SERVER "Build CAPIO server component" TRUE)

# The POSIX interception library is Linux-only (libsyscall_intercept).
IF (APPLE)
    set(_capio_build_posix_default FALSE)
ELSE ()
    set(_capio_build_posix_default TRUE)
ENDIF ()
option(CAPIO_BUILD_POSIX "Build CAPIO posix component" ${_capio_build_posix_default})
option(CAPIO_BUILD_LIBCAPIO "Build CAPIO non-interception client libraries (libcapio, libcapio_fs)" ${_capio_build_posix_default})
option(CAPIO_ENABLE_TAILNET "Build the tailnet backend and the Headscale discovery" OFF)
option(CAPIO_TAILNET_LIBTAILSCALE "With CAPIO_ENABLE_TAILNET: also build the libtailscale transport (needs libtailscale, or Go to build it)" ON)

set(CAPIO_MEMORY_CHECKS "full" CACHE STRING
        "Memory checks for CapioFile buffers: full (MemAvailable from /proc/meminfo; fast on macOS), fast (free memory via sysconf), none")
set_property(CACHE CAPIO_MEMORY_CHECKS PROPERTY STRINGS full fast none)

set(CAPIO_SANITIZERS "" CACHE STRING
        "Sanitizers for the server, the non-interception client libraries, and the unit tests, as -fsanitize takes them (e.g. address,undefined). Preloaded client libraries still need their sanitizer runtime to be loaded first")

set(CAPIO_CLANG_FORMAT "" CACHE FILEPATH
        "Path to clang-format executable for format/format-check/pre-push targets (auto-detected if empty; CI requires 23.1.5)")
set(CAPIO_CODESPELL "" CACHE FILEPATH
        "Path to codespell executable for codespell-check/codespell-fix/pre-push targets (auto-detected if empty)")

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

if (CAPIO_ENABLE_TAILNET)
    message(STATUS "Tailnet backend and Headscale discovery enabled")
else ()
    message(STATUS "Tailnet backend and Headscale discovery disabled")
endif ()

#####################################
# Definitions
#####################################
add_compile_definitions(CAPIO_VERSION="${CAPIO_FULL_VERSION}")

# The size of the syscall table of the posix component: one past the largest system call number of
# the kernel headers that CAPIO is built with, which are those the SYS_* constants come from.
# PyCAPIO needs it too, and does not set CAPIO_BUILD_POSIX
IF (NOT APPLE)
    execute_process(
            COMMAND ${CMAKE_CXX_COMPILER} -E -dM -include asm/unistd.h -x c++ /dev/null
            OUTPUT_VARIABLE CAPIO_UNISTD_MACROS
            RESULT_VARIABLE CAPIO_UNISTD_RESULT
    )
    IF (NOT CAPIO_UNISTD_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot read the system call numbers of asm/unistd.h")
    ENDIF ()
    # __NR_syscalls, that some architectures define, is a count and not a system call
    string(REGEX MATCHALL "#define __NR_[a-z0-9_]+ [0-9]+" CAPIO_SYSCALL_DEFINES "${CAPIO_UNISTD_MACROS}")
    list(FILTER CAPIO_SYSCALL_DEFINES EXCLUDE REGEX "__NR_syscalls ")
    set(CAPIO_SYSCALL_TABLE_SIZE 0)
    foreach (CAPIO_SYSCALL_DEFINE IN LISTS CAPIO_SYSCALL_DEFINES)
        string(REGEX REPLACE ".* " "" CAPIO_SYSCALL_NUMBER "${CAPIO_SYSCALL_DEFINE}")
        IF (CAPIO_SYSCALL_NUMBER GREATER_EQUAL CAPIO_SYSCALL_TABLE_SIZE)
            math(EXPR CAPIO_SYSCALL_TABLE_SIZE "${CAPIO_SYSCALL_NUMBER} + 1")
        ENDIF ()
    endforeach ()
    IF (CAPIO_SYSCALL_TABLE_SIZE EQUAL 0)
        message(FATAL_ERROR "No system call number found in asm/unistd.h")
    ENDIF ()
    message(STATUS "Size of the syscall table: ${CAPIO_SYSCALL_TABLE_SIZE}")
    add_compile_definitions(CAPIO_SYSCALL_TABLE_SIZE=${CAPIO_SYSCALL_TABLE_SIZE})
ENDIF ()

set(CAPIO_LOG_ENABLED FALSE)
IF (CAPIO_LOG AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(CAPIO_LOG_ENABLED TRUE)
    message(STATUS "Enabling CAPIO logger")
    add_compile_definitions(CAPIO_LOG)
    IF (CAPIO_BUILD_POSIX)
        execute_process(
                COMMAND bash "${PROJECT_SOURCE_DIR}/scripts/gen_syscallnames.sh"
                "${PROJECT_BINARY_DIR}/include/syscall/syscallnames.h"
                ${CMAKE_CXX_COMPILER}
        )
    ENDIF ()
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

# capio_enable_tailnet(target): define and link what the tailnet sources of target need, if
# CAPIO_ENABLE_TAILNET is set
function(capio_enable_tailnet target)
    IF (CAPIO_ENABLE_TAILNET)
        target_compile_definitions(${target} PRIVATE CAPIO_HAS_TAILNET)
        IF (CAPIO_TAILNET_LIBTAILSCALE)
            target_compile_definitions(${target} PRIVATE CAPIO_HAS_LIBTAILSCALE)
            target_link_libraries(${target} PRIVATE ${CAPIO_TAILSCALE_TARGET})
        ENDIF ()
    ENDIF ()
endfunction()

# capio_filter_tailnet_files(list): remove from list the server sources and headers of the tailnet
# parts that are not built
function(capio_filter_tailnet_files files)
    IF (NOT CAPIO_ENABLE_TAILNET)
        list(FILTER ${files} EXCLUDE REGEX
                "/src/(tailnet_[a-z]+|headscale_discovery_service)\\.cpp$")
        list(FILTER ${files} EXCLUDE REGEX
                "/remote/(backend/tailnet(/[a-z]+)?|discovery/headscale)\\.hpp$")
    ELSEIF (NOT CAPIO_TAILNET_LIBTAILSCALE)
        list(FILTER ${files} EXCLUDE REGEX "/src/tailnet_(libtailscale|node)\\.cpp$")
    ENDIF ()
    set(${files} "${${files}}" PARENT_SCOPE)
endfunction()

#####################################
# Include files and directories
#####################################
file(GLOB_RECURSE CAPIO_COMMON_HEADERS "capio/common/*.hpp")
include_directories(capio)

IF (CAPIO_LOG_ENABLED)
    include_directories("${PROJECT_BINARY_DIR}/include/syscall")
ENDIF ()


#####################################
# External dependency versions
#####################################
# Every FetchContent dependency is declared here, so that repositories and tags are updated in one
# place. A declaration downloads nothing: only FetchContent_MakeAvailable does, and it is called
# only for the dependencies that are not found pre-installed.
FetchContent_Declare(
        calf
        GIT_REPOSITORY https://github.com/High-Performance-IO/calf.git
        GIT_TAG v0.3.2
)

FetchContent_Declare(
        capio_cl
        GIT_REPOSITORY https://github.com/High-Performance-IO/CAPIO-CL.git
        GIT_TAG v2.3.2
)

FetchContent_Declare(
        mtcl
        GIT_REPOSITORY https://github.com/ParaGroup/MTCL
        GIT_TAG 2d534f7c1d594717e7081d88f1ac90c8b30758b1
)

# No CMakeLists.txt upstream: FetchContent only downloads it, and it is built with its Makefile
FetchContent_Declare(
        libtailscale
        GIT_REPOSITORY https://github.com/tailscale/libtailscale.git
        GIT_TAG 6e39932dde8ba75d13a79281cb0792d78e74e79f
)

FetchContent_Declare(
        yaml-cpp
        GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
        GIT_TAG yaml-cpp-0.9.0
)
set(YAML_CPP_BUILD_TESTS OFF CACHE INTERNAL "")
set(YAML_CPP_BUILD_TOOLS OFF CACHE INTERNAL "")
set(YAML_CPP_BUILD_CONTRIB OFF CACHE INTERNAL "")
set(YAML_CPP_INSTALL OFF CACHE INTERNAL "")

FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.14.0
)

#####################################
# Global required dependencies
#####################################
set(CAPIO_USE_EXTERNAL_CALF FALSE)
find_package(CALF CONFIG QUIET)
if (CALF_FOUND AND COMMAND calf_enable_log)
    set(CAPIO_USE_EXTERNAL_CALF TRUE)
    message(STATUS "Using pre-installed CALF")
else ()
    # Protobuf backs the CALF logger, which is only active in Debug builds. In Release it is
    # neither used nor needed, so it is not looked for, fetched or compiled. CALF declares the
    # option first when it is fetched: the default must be set here. -DCALF_PROTOBUF=ON|OFF
    # overrides it.
    set(_CAPIO_CALF_PROTOBUF_DEFAULT ON)
    if (CMAKE_BUILD_TYPE STREQUAL "Release")
        set(_CAPIO_CALF_PROTOBUF_DEFAULT OFF)
    endif ()
    option(CALF_PROTOBUF "Build the Google Protobuf C++ logging component. Fallback to JSON logging when turned OFF" ${_CAPIO_CALF_PROTOBUF_DEFAULT})
    unset(_CAPIO_CALF_PROTOBUF_DEFAULT)
    FetchContent_MakeAvailable(calf)
endif ()

set(CAPIO_USE_EXTERNAL_CAPIOCL FALSE)
set(CAPIO_CL_TARGET libcapio_cl)
find_package(CAPIO-CL CONFIG QUIET)
if (TARGET CAPIO-CL::libcapio_cl)
    set(CAPIO_USE_EXTERNAL_CAPIOCL TRUE)
    set(CAPIO_CL_TARGET CAPIO-CL::libcapio_cl)
elseif (TARGET libcapio_cl)
    set(CAPIO_USE_EXTERNAL_CAPIOCL TRUE)
    set(CAPIO_CL_TARGET libcapio_cl)
endif ()
if (CAPIO_USE_EXTERNAL_CAPIOCL)
    message(STATUS "Using pre-installed CAPIO-CL (${CAPIO_CL_TARGET})")
endif ()

set(CAPIO_USE_EXTERNAL_MTCL FALSE)
find_path(MTCL_INCLUDE_DIR NAMES mtcl.hpp PATH_SUFFIXES include)
if (MTCL_INCLUDE_DIR)
    set(CAPIO_USE_EXTERNAL_MTCL TRUE)
    set(CAPIO_MTCL_INCLUDE_DIR "${MTCL_INCLUDE_DIR}")
    message(STATUS "Using pre-installed MTCL (${CAPIO_MTCL_INCLUDE_DIR})")
endif ()

set(CAPIO_USE_EXTERNAL_YAML_CPP FALSE)
set(CAPIO_YAML_CPP_TARGET yaml-cpp::yaml-cpp)
find_package(yaml-cpp QUIET)
if (TARGET yaml-cpp::yaml-cpp)
    set(CAPIO_USE_EXTERNAL_YAML_CPP TRUE)
elseif (TARGET yaml-cpp)
    set(CAPIO_USE_EXTERNAL_YAML_CPP TRUE)
    set(CAPIO_YAML_CPP_TARGET yaml-cpp)
endif ()
if (CAPIO_USE_EXTERNAL_YAML_CPP)
    message(STATUS "Using pre-installed yaml-cpp (${CAPIO_YAML_CPP_TARGET})")
endif ()

set(CAPIO_USE_EXTERNAL_LIBTAILSCALE FALSE)
set(CAPIO_TAILSCALE_TARGET "")
if (CAPIO_ENABLE_TAILNET AND CAPIO_TAILNET_LIBTAILSCALE)
    set(CAPIO_TAILSCALE_TARGET capio_tailscale)
    find_path(TAILSCALE_INCLUDE_DIR NAMES tailscale.h)
    find_library(TAILSCALE_LIBRARY NAMES tailscale libtailscale)
    if (TAILSCALE_INCLUDE_DIR AND TAILSCALE_LIBRARY)
        set(CAPIO_USE_EXTERNAL_LIBTAILSCALE TRUE)
        message(STATUS "Using pre-installed libtailscale (${TAILSCALE_LIBRARY})")
        add_library(${CAPIO_TAILSCALE_TARGET} UNKNOWN IMPORTED)
        set_target_properties(${CAPIO_TAILSCALE_TARGET} PROPERTIES
                IMPORTED_LOCATION "${TAILSCALE_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${TAILSCALE_INCLUDE_DIR}")
    else ()
        find_program(CAPIO_GO_EXECUTABLE go)
        if (NOT CAPIO_GO_EXECUTABLE)
            message(FATAL_ERROR "CAPIO_TAILNET_LIBTAILSCALE needs an installed libtailscale, or Go to build it (or set it OFF)")
        endif ()
        FetchContent_MakeAvailable(libtailscale)
        set(CAPIO_LIBTAILSCALE_ARCHIVE "${libtailscale_SOURCE_DIR}/libtailscale.a")
        add_custom_command(
                OUTPUT "${CAPIO_LIBTAILSCALE_ARCHIVE}"
                COMMAND make c-archive
                DEPENDS "${libtailscale_SOURCE_DIR}/go.mod"
                WORKING_DIRECTORY "${libtailscale_SOURCE_DIR}"
                COMMENT "Building libtailscale"
                VERBATIM
        )
        add_custom_target(libtailscale_build DEPENDS "${CAPIO_LIBTAILSCALE_ARCHIVE}")
        add_library(${CAPIO_TAILSCALE_TARGET} STATIC IMPORTED)
        set_target_properties(${CAPIO_TAILSCALE_TARGET} PROPERTIES
                IMPORTED_LOCATION "${CAPIO_LIBTAILSCALE_ARCHIVE}"
                INTERFACE_INCLUDE_DIRECTORIES "${libtailscale_SOURCE_DIR}"
                INTERFACE_LINK_LIBRARIES "Threads::Threads;${CMAKE_DL_LIBS}")
        add_dependencies(${CAPIO_TAILSCALE_TARGET} libtailscale_build)
    endif ()
endif ()

macro(capio_fetch_server_deps)
    set(_capio_server_fetch_deps)
    if (NOT CAPIO_USE_EXTERNAL_YAML_CPP)
        list(APPEND _capio_server_fetch_deps yaml-cpp)
    endif ()
    if (NOT CAPIO_USE_EXTERNAL_CAPIOCL)
        list(APPEND _capio_server_fetch_deps capio_cl)
    endif ()
    if (NOT CAPIO_USE_EXTERNAL_MTCL)
        list(APPEND _capio_server_fetch_deps mtcl)
    endif ()
    if (_capio_server_fetch_deps)
        FetchContent_MakeAvailable(${_capio_server_fetch_deps})
    endif ()
    if (APPLE AND NOT CAPIO_USE_EXTERNAL_CAPIOCL)
        # It turns on the warnings about extensions again
        target_compile_options(libcapio_cl PRIVATE -Wno-error)
    endif ()
    if (NOT CAPIO_USE_EXTERNAL_MTCL AND DEFINED mtcl_SOURCE_DIR)
        set(CAPIO_MTCL_INCLUDE_DIR "${mtcl_SOURCE_DIR}/include")
    endif ()
endmacro()
#####################################
# Targets
#####################################

IF(CAPIO_BUILD_POSIX)
	message(STATUS "Adding CAPIO posix component")
	add_subdirectory(capio/posix)
ENDIF()

IF(CAPIO_BUILD_LIBCAPIO)
	message(STATUS "Adding CAPIO libcapio component")
	add_subdirectory(capio/libcapio)
ENDIF()

IF(CAPIO_BUILD_SERVER)
	message(STATUS "Adding CAPIO server component")
	add_subdirectory(capio/server)
ENDIF()

IF (CAPIO_BUILD_TESTS)
    message(STATUS "Building CAPIO test suite")
    add_subdirectory(capio/tests)
ENDIF (CAPIO_BUILD_TESTS)

#####################################
# Conformance targets
#####################################
if (CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(_capio_conformance_cmd bash "${PROJECT_SOURCE_DIR}/scripts/conformance.sh")
    if (CAPIO_CLANG_FORMAT OR CAPIO_CODESPELL)
        set(_capio_conformance_env "${CMAKE_COMMAND}" -E env)
        if (CAPIO_CLANG_FORMAT)
            list(APPEND _capio_conformance_env "CAPIO_CLANG_FORMAT=${CAPIO_CLANG_FORMAT}")
        endif ()
        if (CAPIO_CODESPELL)
            list(APPEND _capio_conformance_env "CAPIO_CODESPELL=${CAPIO_CODESPELL}")
        endif ()
        set(_capio_conformance_cmd ${_capio_conformance_env} ${_capio_conformance_cmd})
    endif ()

    add_custom_target(format
            COMMAND ${_capio_conformance_cmd} format
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            COMMENT "Formatting CAPIO C/C++ sources with clang-format"
            USES_TERMINAL
            VERBATIM
    )
    add_custom_target(format-check
            COMMAND ${_capio_conformance_cmd} format-check
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            COMMENT "Checking CAPIO C/C++ formatting with clang-format"
            USES_TERMINAL
            VERBATIM
    )
    add_custom_target(codespell-check
            COMMAND ${_capio_conformance_cmd} codespell-check
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            COMMENT "Checking spelling with codespell"
            USES_TERMINAL
            VERBATIM
    )
    add_custom_target(codespell-fix
            COMMAND ${_capio_conformance_cmd} codespell-fix
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            COMMENT "Fixing spelling with codespell"
            USES_TERMINAL
            VERBATIM
    )
    add_custom_target(pre-push
            COMMAND ${_capio_conformance_cmd} pre-push
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            COMMENT "Running pre-push conformance checks (clang-format and codespell)"
            USES_TERMINAL
            VERBATIM
    )
endif ()
