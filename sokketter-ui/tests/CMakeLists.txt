set(PROJECT_NAME "sokketter-ui-tests")
project(${PROJECT_NAME} LANGUAGES CXX)

#
# The tests cover the MCP server and the UI tools on top of it. The tools drive real widgets: a test
# window is built from the application's own list row widgets, which bring their .ui forms and the
# custom widgets those use; it runs on Qt's offscreen platform, without a display.
#
file(GLOB_RECURSE TEST_FOLDER_FILES ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
set(UI_SOURCES ${CMAKE_CURRENT_LIST_DIR}/../sources)
set(THIRD_PARTY ${PROJECT_ROOT_PATH}/third-party)
set(TESTED_FILES
    ${UI_SOURCES}/MCP/http_server.h
    ${UI_SOURCES}/MCP/http_server.cpp
    ${UI_SOURCES}/MCP/mcp_server.h
    ${UI_SOURCES}/MCP/mcp_server.cpp
    ${UI_SOURCES}/MCP/mcp_server_controller.h
    ${UI_SOURCES}/MCP/mcp_server_controller.cpp
    ${UI_SOURCES}/MCP/mcp_ui_tools.h
    ${UI_SOURCES}/MCP/mcp_ui_tools.cpp
    ${UI_SOURCES}/MCP/mcp_ui_actions.h
    ${UI_SOURCES}/MCP/mcp_ui_actions.cpp
    ${UI_SOURCES}/MCP/mcp_ui_common.h
    ${UI_SOURCES}/MCP/mcp_ui_common.cpp
    ${UI_SOURCES}/MCP/mcp_ui_describe.h
    ${UI_SOURCES}/MCP/mcp_ui_describe.cpp
    ${UI_SOURCES}/MCP/mcp_ui_observe.h
    ${UI_SOURCES}/MCP/mcp_ui_observe.cpp
    ${UI_SOURCES}/MCP/mcp_ui_targets.h
    ${UI_SOURCES}/MCP/mcp_ui_targets.cpp
    ${UI_SOURCES}/linux_theme_change_detection.h
    ${UI_SOURCES}/linux_theme_change_detection.cpp
    ${UI_SOURCES}/app_settings.h
    ${UI_SOURCES}/app_settings.cpp
    ${UI_SOURCES}/app_settings_storage.h
    ${UI_SOURCES}/app_settings_storage.cpp
    ${UI_SOURCES}/MCP/activity.h
    ${UI_SOURCES}/MCP/activity_tracker.h
    ${UI_SOURCES}/MCP/activity_tracker.cpp
    ${UI_SOURCES}/Qt/ElidingLabel.h
    ${UI_SOURCES}/Qt/ElidingLabel.cpp
    ${UI_SOURCES}/Qt/EmptyPowerStripListItem.h
    ${UI_SOURCES}/Qt/EmptyPowerStripListItem.cpp
    ${UI_SOURCES}/Qt/EmptyPowerStripListItem.ui
    ${UI_SOURCES}/Qt/Header2Label.h
    ${UI_SOURCES}/Qt/Header2Label.cpp
    ${UI_SOURCES}/Qt/HeaderLabel.h
    ${UI_SOURCES}/Qt/HeaderLabel.cpp
    ${UI_SOURCES}/Qt/PowerStripListItem.h
    ${UI_SOURCES}/Qt/PowerStripListItem.cpp
    ${UI_SOURCES}/Qt/PowerStripListItem.ui
    ${UI_SOURCES}/Qt/SocketListItem.h
    ${UI_SOURCES}/Qt/SocketListItem.cpp
    ${UI_SOURCES}/Qt/SocketListItem.ui
    ${UI_SOURCES}/Qt/SubheaderLabel.h
    ${UI_SOURCES}/Qt/SubheaderLabel.cpp
    ${UI_SOURCES}/Qt/SubLabel.h
    ${UI_SOURCES}/Qt/SubLabel.cpp
    ${THIRD_PARTY}/ClickableLabel/ClickableLabel.h
    ${THIRD_PARTY}/ClickableLabel/ClickableLabel.cpp
    ${THIRD_PARTY}/QLedLabel/QLedLabel.h
    ${THIRD_PARTY}/QLedLabel/QLedLabel.cpp
)

add_executable(${PROJECT_NAME} ${TEST_FOLDER_FILES} ${TESTED_FILES})
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})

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
target_link_libraries(${PROJECT_NAME} PRIVATE gtest Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network ${SOKKETTER_UI_PLATFORM_QT_LIBRARIES} Threads::Threads ${SOKKETTER_LIBRARIES})
foreach (SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

if(PLATFORM_OS_WINDOWS)
    #
    # Qt is only deployed next to the application by the PACKAGE stage, while test discovery runs
    # the executable right after the build; without its Qt libraries it would not start. Must be
    # added before gtest_discover_tests(), whose discovery step is a later POST_BUILD command.
    #
    # The offscreen platform plugin goes to platforms/, where Qt looks for it next to the
    # executable.
    #
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>
            $<TARGET_FILE:Qt6::Network> $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${PROJECT_NAME}>/platforms
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>/platforms
    )
endif()

if(SOKKETTER_ENABLE_COVERAGE AND NOT PLATFORM_OS_WINDOWS)
    message(STATUS "Enabling coverage flags")

    target_compile_options(${PROJECT_NAME} PRIVATE --coverage)
    target_link_libraries(${PROJECT_NAME} PRIVATE --coverage)
endif()

include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME} PROPERTIES LABELS "unit" DISCOVERY_TIMEOUT 240)
