#####################################
# Target information
#####################################
set(TARGET_NAME capio_server)
file(GLOB_RECURSE TARGET_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/**/*.cpp"
        "capio_server.cpp"
)
if (NOT MPI_CXX_FOUND)
    list(FILTER TARGET_SOURCES EXCLUDE REGEX "/src/mpi_backend\\.cpp$")
endif ()
if (NOT CAPIO_ENABLE_TAILNET)
    list(FILTER TARGET_SOURCES EXCLUDE REGEX "/src/(tailnet_backend|tailnet_libtailscale|headscale_discovery_service)\\.cpp$")
elseif (NOT CAPIO_TAILNET_LIBTAILSCALE)
    list(FILTER TARGET_SOURCES EXCLUDE REGEX "/src/tailnet_libtailscale\\.cpp$")
endif ()

#####################################
# External projects
#####################################
capio_fetch_server_deps()


#####################################
# CAPIOCL dependency compatibility
#####################################
if (TARGET libcapio_cl)
    get_target_property(_capio_cl_imported libcapio_cl IMPORTED)
    if (NOT _capio_cl_imported)
        target_compile_options(libcapio_cl PRIVATE $<$<NOT:$<CONFIG:Debug>>:-UCALF_LOG>)
    endif ()
endif ()

#####################################
# Target definition
#####################################
add_executable(${TARGET_NAME} ${TARGET_SOURCES})
capio_enable_sanitizers(${TARGET_NAME})

#####################################
# Memory checks Options
#####################################

string(TOLOWER "${CAPIO_MEMORY_CHECKS}" _capio_memory_checks)
set(_capio_memory_checks_values full fast none)
if (NOT _capio_memory_checks IN_LIST _capio_memory_checks_values)
    message(FATAL_ERROR "CAPIO_MEMORY_CHECKS must be one of: full, fast, none (got '${CAPIO_MEMORY_CHECKS}')")
endif ()
string(TOUPPER "${_capio_memory_checks}" _capio_memory_checks)
target_compile_definitions(${TARGET_NAME} PRIVATE CAPIO_MEMORY_CHECKS_${_capio_memory_checks})

#####################################
# Include files and directories
#####################################
file(GLOB_RECURSE CAPIO_SERVER_HEADERS "${CMAKE_CURRENT_SOURCE_DIR}/include/**/*.hpp")
if (NOT MPI_CXX_FOUND)
    list(FILTER CAPIO_SERVER_HEADERS EXCLUDE REGEX "/remote/backend/mpi\\.hpp$")
endif ()
if (NOT CAPIO_ENABLE_TAILNET)
    list(FILTER CAPIO_SERVER_HEADERS EXCLUDE REGEX "/remote/(backend/tailnet|discovery/headscale)\\.hpp$")
endif ()
target_sources(${TARGET_NAME} PRIVATE
        "${CAPIO_COMMON_HEADERS}"
        "${CAPIO_SERVER_HEADERS}"
)
target_include_directories(${TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if (DEFINED capio_cl_SOURCE_DIR)
    target_include_directories(${TARGET_NAME} PRIVATE ${capio_cl_SOURCE_DIR})
endif ()
target_include_directories(${TARGET_NAME} SYSTEM PRIVATE ${CAPIO_MTCL_INCLUDE_DIR})

#####################################
# set CALF logger component name
#####################################
calf_enable_log(${TARGET_NAME} ${CAPIO_LOG_ENABLED})
calf_set_component(${TARGET_NAME} "server")
calf_set_default_log_dir(${TARGET_NAME} "./capio_logs")

#####################################
# Link libraries
#####################################
target_link_libraries(${TARGET_NAME} PRIVATE pthread rt stdc++fs ${CAPIO_CL_TARGET} ${CAPIO_YAML_CPP_TARGET})
if (CAPIO_ENABLE_TAILNET)
    target_compile_definitions(${TARGET_NAME} PRIVATE CAPIO_HAS_TAILNET)
    target_link_libraries(${TARGET_NAME} PRIVATE CURL::libcurl)
    if (CAPIO_TAILNET_LIBTAILSCALE)
        target_compile_definitions(${TARGET_NAME} PRIVATE CAPIO_HAS_LIBTAILSCALE)
        target_link_libraries(${TARGET_NAME} PRIVATE ${CAPIO_TAILSCALE_TARGET})
    endif ()
endif ()
if (MPI_CXX_FOUND)
    target_compile_definitions(${TARGET_NAME} PRIVATE CAPIO_HAS_MPI)
    target_link_libraries(${TARGET_NAME} PRIVATE MPI::MPI_CXX)
endif ()

#####################################
# Install rules
#####################################
install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

#####################################
# Code coverage
#####################################
IF (ENABLE_COVERAGE)
    IF (CMAKE_BUILD_TYPE STREQUAL "Debug")
        target_compile_definitions(${TARGET_NAME} PRIVATE CAPIO_COVERAGE)
        target_compile_options(${TARGET_NAME} PRIVATE --coverage -fprofile-arcs -ftest-coverage)
        target_link_options(${TARGET_NAME} PRIVATE --coverage -fprofile-arcs -ftest-coverage)
        IF (CMAKE_C_COMPILER_ID MATCHES "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
            target_link_libraries(${TARGET_NAME} PRIVATE gcov)
        ENDIF (CMAKE_C_COMPILER_ID MATCHES "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    ELSE (CMAKE_BUILD_TYPE STREQUAL "Debug")
        message(WARNING "Code coverage is disabled in release mode.")
    ENDIF (CMAKE_BUILD_TYPE STREQUAL "Debug")
ENDIF (ENABLE_COVERAGE)
