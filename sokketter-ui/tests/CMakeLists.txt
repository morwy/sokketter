set(PROJECT_NAME "sokketter-ui-tests")
project(${PROJECT_NAME} LANGUAGES CXX)

#
# The tests cover the MCP server, which needs Qt Core and Network only: the UI tools on top of it
# drive real widgets and are exercised against the running application (see TESTING.md).
#
file(GLOB_RECURSE TEST_FOLDER_FILES ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
set(TESTED_FILES
    ${CMAKE_CURRENT_LIST_DIR}/../sources/mcp_server.h
    ${CMAKE_CURRENT_LIST_DIR}/../sources/mcp_server.cpp
)

add_executable(${PROJECT_NAME} ${TEST_FOLDER_FILES} ${TESTED_FILES})

#
# Kept in the build tree rather than the shared bin/ folder: on Windows the Qt libraries are
# copied next to the test executable below, and they must not leak into the packaged binaries.
#
set_target_properties(${PROJECT_NAME} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
if (IS_MULTI_CONFIGURATION_GENERATOR)
    foreach(CONFIGURATION_TYPE ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER ${CONFIGURATION_TYPE} CONFIGURATION_TYPE)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${CONFIGURATION_TYPE} ${CMAKE_CURRENT_BINARY_DIR})
    endforeach()
endif()

#
# Link with sokketter dependencies.
#
target_link_libraries(${PROJECT_NAME} PRIVATE gtest Qt6::Core Qt6::Network Threads::Threads ${SOKKETTER_LIBRARIES})
foreach (SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

if(PLATFORM_OS_WINDOWS)
    #
    # Qt is only deployed next to the application by the PACKAGE stage, while test discovery runs
    # the executable right after the build; without its Qt libraries it would not start. Must be
    # added before gtest_discover_tests(), whose discovery step is a later POST_BUILD command.
    #
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Network> $<TARGET_FILE_DIR:${PROJECT_NAME}>
    )
endif()

if(SOKKETTER_ENABLE_COVERAGE AND NOT PLATFORM_OS_WINDOWS)
    message(STATUS "Enabling coverage flags")

    target_compile_options(${PROJECT_NAME} PRIVATE --coverage)
    target_link_libraries(${PROJECT_NAME} PRIVATE --coverage)
endif()

include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME} PROPERTIES LABELS "unit" DISCOVERY_TIMEOUT 240)
