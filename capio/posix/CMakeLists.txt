#####################################
# Target information
#####################################
set(TARGET_INCLUDE_FOLDER ${CMAKE_CURRENT_SOURCE_DIR})
# The classes of the client: every .cpp file in src/, also for the unit tests
file(GLOB CAPIO_POSIX_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
set(TARGET_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/libcapio_posix.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/syscall/interceptor.cpp
        ${CAPIO_POSIX_SOURCES}
)

#####################################
# CMake module imports
#####################################
include(ProcessorCount)

#####################################
# External projects (built once, shared by both variants)
#####################################
set(CAPIO_USE_EXTERNAL_SYSCALL_INTERCEPT FALSE)
find_path(SYSCALL_INTERCEPT_INCLUDE_DIR NAMES libsyscall_intercept_hook_point.h)
find_library(SYSCALL_INTERCEPT_LIBRARY NAMES syscall_intercept)
if (SYSCALL_INTERCEPT_INCLUDE_DIR AND SYSCALL_INTERCEPT_LIBRARY)
    set(CAPIO_USE_EXTERNAL_SYSCALL_INTERCEPT TRUE)
    set(SYSCALL_INTERCEPT_INCLUDE_FOLDER "${SYSCALL_INTERCEPT_INCLUDE_DIR}")
    set(SYSCALL_INTERCEPT_LINK_TARGET "${SYSCALL_INTERCEPT_LIBRARY}")
    message(STATUS "Using pre-installed syscall_intercept (${SYSCALL_INTERCEPT_LIBRARY})")
else ()
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/syscall_intercept)

    set(SYSCALL_INTERCEPT_INCLUDE_FOLDER "${CMAKE_CURRENT_BINARY_DIR}/syscall_intercept/${CMAKE_INSTALL_INCLUDEDIR}")
    set(SYSCALL_INTERCEPT_LIB_FOLDER "${CMAKE_CURRENT_BINARY_DIR}/syscall_intercept/${CMAKE_INSTALL_LIBDIR}")
    set(SYSCALL_INTERCEPT_LINK_TARGET syscall_intercept)

    execute_process(
            COMMAND ${CMAKE_COMMAND}
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            "${CMAKE_CURRENT_SOURCE_DIR}/syscall"
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/syscall_intercept"
    )

    IF (UNIX)
        ProcessorCount(NPROC)
        execute_process(
                COMMAND ${CMAKE_COMMAND} --build
                "${CMAKE_CURRENT_BINARY_DIR}/syscall_intercept"
                --parallel "${NPROC}"
        )

        file(GLOB SYSCALL_INTERCEPT_HEADERS "${SYSCALL_INTERCEPT_INCLUDE_FOLDER}/*.h")
        file(GLOB SYSCALL_INTERCEPT_LIBS "${SYSCALL_INTERCEPT_LIB_FOLDER}/*.a" "${SYSCALL_INTERCEPT_LIB_FOLDER}/*.so*")
        file(GLOB SYSCALL_INTERCEPT_PKGCONFIGS "${SYSCALL_INTERCEPT_LIB_FOLDER}/pkgconfig/*.pc")

        install(FILES ${SYSCALL_INTERCEPT_HEADERS} DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
        install(FILES ${SYSCALL_INTERCEPT_LIBS} DESTINATION "${CMAKE_INSTALL_LIBDIR}")
        install(FILES ${SYSCALL_INTERCEPT_PKGCONFIGS} DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
    ELSE (UNIX)
        message(WARNING, "The syscall_intercept library only supports Unix OS.")
    ENDIF (UNIX)
endif ()

#####################################
# Headers (collected once)
#####################################
file(GLOB_RECURSE CAPIO_POSIX_HEADERS "*.hpp")
if (CAPIO_USE_EXTERNAL_SYSCALL_INTERCEPT)
    set(SYSCALL_INTERCEPT_HEADERS "${SYSCALL_INTERCEPT_INCLUDE_FOLDER}/libsyscall_intercept_hook_point.h")
else ()
    file(GLOB_RECURSE SYSCALL_INTERCEPT_HEADERS "${SYSCALL_INTERCEPT_INCLUDE_FOLDER}/*.h")
endif ()

#####################################
# Variant definition
#   capio_posix_add_variant(<target name> <mem stream: 1|0>)
#####################################
function(capio_posix_add_variant TARGET_NAME MEM_STREAM)
    add_library(${TARGET_NAME} SHARED ${TARGET_SOURCES})

    # Definitions
    target_compile_definitions(${TARGET_NAME} PRIVATE
            __CAPIO_POSIX
            CAPIO_MEM_STREAM=${MEM_STREAM}
    )

    if (CAPIO_LOG)
        # The syscall hook may access CALF thread-local state while resolving TLS itself.
        # LD_PRELOAD libraries therefore require direct, loader-allocated TLS access.
        target_compile_options(${TARGET_NAME} PRIVATE -ftls-model=initial-exec)
    endif ()

    # Include files and directories
    target_sources(${TARGET_NAME} PRIVATE
            "${CAPIO_COMMON_HEADERS}"
            "${CAPIO_POSIX_HEADERS}"
            "${SYSCALL_INTERCEPT_HEADERS}"
    )
    target_include_directories(${TARGET_NAME} PRIVATE
            "${TARGET_INCLUDE_FOLDER}"
            "${SYSCALL_INTERCEPT_INCLUDE_FOLDER}"
    )

    # CALF logger component name
    calf_enable_log(${TARGET_NAME} ${CAPIO_LOG_ENABLED})
    calf_set_component(${TARGET_NAME} "posix")
    calf_set_default_log_dir(${TARGET_NAME} "./capio_logs")

    # Target properties
    set_target_properties(${TARGET_NAME} PROPERTIES
            VERSION "${CMAKE_PROJECT_VERSION}"
            SOVERSION "${CMAKE_PROJECT_VERSION_MAJOR}"
    )

    # Link libraries
    if (NOT CAPIO_USE_EXTERNAL_SYSCALL_INTERCEPT)
        target_link_directories(${TARGET_NAME} PRIVATE ${SYSCALL_INTERCEPT_LIB_FOLDER})
    endif ()
    target_link_libraries(${TARGET_NAME} PRIVATE rt ${SYSCALL_INTERCEPT_LINK_TARGET})

    # Install rules
    install(TARGETS ${TARGET_NAME}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )

    # Code coverage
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
capio_posix_add_variant(capio_posix    1)   # libcapio_posix.so    -> memory calls
capio_posix_add_variant(capio_posix_fs 0)   # libcapio_posix_fs.so -> file-system calls