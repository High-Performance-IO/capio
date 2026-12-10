#####################################
# Target information
#####################################
set(TARGET_NAME capio_fs_streaming_tests)
file(GLOB TARGET_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

#####################################
# Target definition
#####################################
# The tests are not preloaded: they start a server, and start themselves again, preloaded, as the
# applications of a test
add_executable(${TARGET_NAME} ${TARGET_SOURCES})

#####################################
# Link libraries
#####################################
target_link_libraries(${TARGET_NAME} PRIVATE GTest::gtest Threads::Threads)

#####################################
# Install rules
#####################################
install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
