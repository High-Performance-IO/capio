#####################################
# Non-interception libcapio tests (memory and FS variants, no LD_PRELOAD)
#####################################
function(capio_add_libcapio_unit_test TARGET_NAME CLIENT_LIB)
    add_executable(${TARGET_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
    target_include_directories(${TARGET_NAME} PRIVATE "${PROJECT_SOURCE_DIR}/capio")
    target_link_libraries(${TARGET_NAME} PRIVATE ${CLIENT_LIB} GTest::gtest_main)
    capio_enable_sanitizers(${TARGET_NAME})
    target_compile_definitions(${TARGET_NAME} PRIVATE
            CAPIO_SERVER_EXECUTABLE="$<TARGET_FILE:capio_server>"
    )
    add_dependencies(${TARGET_NAME} capio_server)

    gtest_discover_tests(${TARGET_NAME}
            WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    )

    install(TARGETS ${TARGET_NAME}
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endfunction()

capio_add_libcapio_unit_test(capio_libcapio_unit_tests    capio)
capio_add_libcapio_unit_test(capio_libcapio_fs_unit_tests capio_fs)
