#####################################
# Target information
#####################################
set(LIBCAPIO_POSIX_DIR "${PROJECT_SOURCE_DIR}/capio/posix")
file(GLOB LIBCAPIO_POSIX_SOURCES CONFIGURE_DEPENDS "${LIBCAPIO_POSIX_DIR}/src/*.cpp")
# libcapio uses its own libc-backed Kernel implementation (src/kernel_libc.cpp) so it needs
# nothing from libsyscall_intercept.
list(FILTER LIBCAPIO_POSIX_SOURCES EXCLUDE REGEX "/kernel\\.cpp$")

file(GLOB LIBCAPIO_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE LIBCAPIO_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")

#####################################
# Variant definition
#   capio_libcapio_add_variant(<target name> <mem stream: 1|0>)
#####################################
function(capio_libcapio_add_variant TARGET_NAME MEM_STREAM)
    add_library(${TARGET_NAME} SHARED ${LIBCAPIO_SOURCES} ${LIBCAPIO_POSIX_SOURCES})

    target_compile_definitions(${TARGET_NAME} PRIVATE
            __CAPIO_POSIX
            CAPIO_MEM_STREAM=${MEM_STREAM}
    )

    target_sources(${TARGET_NAME} PRIVATE
            "${CAPIO_COMMON_HEADERS}"
            "${LIBCAPIO_HEADERS}"
    )

    target_include_directories(${TARGET_NAME}
            PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
            PRIVATE
            "${PROJECT_SOURCE_DIR}/capio"
            "${LIBCAPIO_POSIX_DIR}"
    )

    calf_enable_log(${TARGET_NAME} ${CAPIO_LOG_ENABLED})
    calf_set_component(${TARGET_NAME} "libcapio")
    calf_set_default_log_dir(${TARGET_NAME} "./capio_logs")

    set_target_properties(${TARGET_NAME} PROPERTIES
            VERSION "${CMAKE_PROJECT_VERSION}"
            SOVERSION "${CMAKE_PROJECT_VERSION_MAJOR}"
    )

    target_link_libraries(${TARGET_NAME} PRIVATE rt)

    install(TARGETS ${TARGET_NAME}
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    )

    IF (ENABLE_COVERAGE)
        IF (CMAKE_BUILD_TYPE STREQUAL "Debug")
            target_compile_options(${TARGET_NAME} PRIVATE --coverage -fprofile-arcs -ftest-coverage)
            target_link_options(${TARGET_NAME} PRIVATE --coverage -fprofile-arcs -ftest-coverage)
            IF (CMAKE_C_COMPILER_ID MATCHES "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
                target_link_libraries(${TARGET_NAME} PRIVATE gcov)
            ENDIF (CMAKE_C_COMPILER_ID MATCHES "GNU" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        ELSE (CMAKE_BUILD_TYPE STREQUAL "Debug")
            message(WARNING "Code coverage is disabled in release mode.")
        ENDIF (CMAKE_BUILD_TYPE STREQUAL "Debug")
    ENDIF (ENABLE_COVERAGE)
endfunction()

#####################################
# Targets
#####################################
capio_libcapio_add_variant(capio    1) # libcapio.so    -> memory streaming
capio_libcapio_add_variant(capio_fs 0) # libcapio_fs.so -> file-system streaming

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/capio"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
