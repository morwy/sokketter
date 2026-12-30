set(PROJECT_NAME "sokketter-ui")
project(${PROJECT_NAME} LANGUAGES CXX)

# spdlog compiles out log macros below the active level (default INFO). The library uses
# SPDLOG_LOGGER_DEBUG extensively, so the compile-time level must be lowered to TRACE to keep
# those calls compiled in; the runtime settings_structure::logging_level then selects which
# compiled-in levels actually reach the logging callback.
add_compile_definitions(SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

#
# moc and uic only read this target's own files, so they need not wait for the libraries the
# target depends on to be built (which would delay every compile of the application and its tests).
#
# For the same reason the resources are compiled by qt_add_resources() below rather than AUTORCC,
# whose rcc step always waits for all the target's dependencies.
#
set(CMAKE_AUTOGEN_ORIGIN_DEPENDS OFF)

if(PLATFORM_OS_MACOS)
    set(MACOSX_BUNDLE TRUE)
endif()

find_package(Threads REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets Concurrent Network)

#
# Linux: the OS light/dark preference is followed through the XDG desktop portal on D-Bus.
#
if(PLATFORM_OS_LINUX)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    set(SOKKETTER_UI_PLATFORM_QT_LIBRARIES Qt6::DBus)
endif()

include_directories(${CMAKE_CURRENT_LIST_DIR}/sources)
include_directories(${CMAKE_CURRENT_LIST_DIR}/sources/Qt)
include_directories(${CMAKE_CURRENT_LIST_DIR}/sources/MCP)
include_directories(${CMAKE_CURRENT_LIST_DIR}/../libsokketter/include)
include_directories(${CMAKE_CURRENT_LIST_DIR}/../third-party)
include_directories(${CMAKE_CURRENT_LIST_DIR}/../third-party/ClickableLabel)
include_directories(${CMAKE_CURRENT_LIST_DIR}/../third-party/QLedLabel)
include_directories(${CMAKE_CURRENT_LIST_DIR}/../third-party/SlidingStackedWidget)

#
# Stating common details.
#
# @attention BUILD_YEAR is captured at configure time, so identical sources produce different
# copyright metadata (and therefore different binaries) across days. This is acceptable for a
# desktop tool, but it means CI caches may miss and strict reproducible-build checks will fail.
string(TIMESTAMP BUILD_YEAR "%Y")

set(SOKKETTER_COMPANY "Paul Ergård")
set(SOKKETTER_DESCRIPTION "sokketter")

set(SOKKETTER_NAME "sokketter")

set(SOKKETTER_COPYRIGHT "${BUILD_YEAR} Paul Ergård")

if(PLATFORM_OS_WINDOWS)
set(SOKKETTER_EXECUTABLE "sokketter.exe")
else()
set(SOKKETTER_EXECUTABLE "sokketter")
endif()

# FILEFLAGSMASK value for version.rc, i.e. VS_FFI_FILEFLAGSMASK from winver.h (mask of valid FILEFLAGS bits).
set(SOKKETTER_BINARY_TYPE 0x3f)

configure_file(${PROJECT_ROOT_PATH}/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/version.rc @ONLY)

#
# Add source files recursively.
#
set(FILE_EXTENSIONS *.h *.hpp *.c *.cpp *.ui *.qrc)

if(PLATFORM_OS_MACOS)
    #
    # Add Objective-C files for MacOS separately.
    #
    list(APPEND FILE_EXTENSIONS *.mm)
elseif(PLATFORM_OS_WINDOWS)
    #
    # Add .rc files for Windows separately.
    #
    list(APPEND FILE_EXTENSIONS *.rc)
endif()

#
# Only sources/ and resources/ are collected, so that the sources of tests/ do not end up in the
# application.
#
foreach(FILE_EXTENSION IN LISTS FILE_EXTENSIONS)
    file (GLOB_RECURSE FOUND_FILES ${CMAKE_CURRENT_SOURCE_DIR}/sources/${FILE_EXTENSION})
    set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${FOUND_FILES})
    file (GLOB_RECURSE FOUND_FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/${FILE_EXTENSION})
    set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${FOUND_FILES})
endforeach()

#
# The generated version.rc lives in the build tree, so it is not covered by the source-tree globs
# above and must be added explicitly.
#
if(PLATFORM_OS_WINDOWS)
    list(APPEND PROJECT_FOLDER_FILES ${CMAKE_CURRENT_BINARY_DIR}/version.rc)
endif()

#
# The sources that the tests use too, the MCP server and the list row widgets with the custom
# widgets they bring (including the third-party ones), are compiled once: into an object library
# that both the application and its tests are linked with.
#
set(UI_SOURCES ${CMAKE_CURRENT_LIST_DIR}/sources)
set(THIRD_PARTY ${PROJECT_ROOT_PATH}/third-party)
set(SOKKETTER_UI_SHARED_FILES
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
list(REMOVE_ITEM PROJECT_FOLDER_FILES ${SOKKETTER_UI_SHARED_FILES})

#
# rcc only reads the resources: it need not wait for the target's dependencies, which CMake (3.27 and
# later) otherwise makes every custom command of a target wait for.
#
set(CMAKE_ADD_CUSTOM_COMMAND_DEPENDS_EXPLICIT_ONLY ON)
qt_add_resources(SOKKETTER_UI_RESOURCE_SOURCES ${CMAKE_CURRENT_LIST_DIR}/resources/resources.qrc)
unset(CMAKE_ADD_CUSTOM_COMMAND_DEPENDS_EXPLICIT_ONLY)
list(APPEND PROJECT_FOLDER_FILES ${SOKKETTER_UI_RESOURCE_SOURCES})

set(SOKKETTER_UI_OBJECTS sokketter-ui-objects)
add_library(${SOKKETTER_UI_OBJECTS} OBJECT ${SOKKETTER_UI_SHARED_FILES})
target_link_libraries(${SOKKETTER_UI_OBJECTS} PUBLIC Qt6::Widgets Qt6::Concurrent Qt6::Network ${SOKKETTER_UI_PLATFORM_QT_LIBRARIES} Threads::Threads)

if(SOKKETTER_ENABLE_COVERAGE AND NOT PLATFORM_OS_WINDOWS)
    target_compile_options(${SOKKETTER_UI_OBJECTS} PRIVATE --coverage)
    target_link_libraries(${SOKKETTER_UI_OBJECTS} PUBLIC --coverage)
endif()

#
# Precompiled headers, see SOKKETTER_ENABLE_PCH. Kept for the tests, whose own sources use them too.
#
set(SOKKETTER_UI_PCH_HEADERS
    <QApplication>
    <QLabel>
    <QListWidget>
    <QMainWindow>
    <QObject>
    <QPointer>
    <QString>
    <QTimer>
    <QWidget>
    <spdlog/spdlog.h>
    <json/json.hpp>
    <chrono>
    <functional>
    <memory>
    <optional>
    <string>
    <vector>
)
sokketter_precompile_headers(${SOKKETTER_UI_OBJECTS} ${SOKKETTER_UI_PCH_HEADERS})

#
# QLedLabel declares its own SIZE, which clashes with the one of <windows.h> that spdlog brings in.
#
set_source_files_properties(${THIRD_PARTY}/QLedLabel/QLedLabel.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

#
# macOS: the Objective-C++ sources cannot use the precompiled header, which is built as C++ only.
#
set(SOKKETTER_UI_OBJCXX_FILES ${PROJECT_FOLDER_FILES})
list(FILTER SOKKETTER_UI_OBJCXX_FILES INCLUDE REGEX "\\.mm$")
if(SOKKETTER_UI_OBJCXX_FILES)
    set_source_files_properties(${SOKKETTER_UI_OBJCXX_FILES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

if(PLATFORM_OS_MACOS)
    #
    # MacOS: state that application has an icon.
    #
    set(MACOSX_BUNDLE_ICON_FILE socket-icon.icns)
    set(APP_ICON_MACOS "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/socket-icon.icns")
    set_source_files_properties(${APP_ICON_MACOS} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${APP_ICON_MACOS})

    configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist.in
        ${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist
    )

    add_executable(${PROJECT_NAME} MACOSX_BUNDLE ${PROJECT_FOLDER_FILES})
else()
    add_executable(${PROJECT_NAME} ${PROJECT_FOLDER_FILES})
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "sokketter")

sokketter_precompile_headers(${PROJECT_NAME} ${SOKKETTER_UI_PCH_HEADERS})

if(PLATFORM_OS_MACOS)
    #
    # MacOS: state that application has an icon.
    #
    set_target_properties(${PROJECT_NAME} PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist"
    )

elseif(PLATFORM_OS_WINDOWS)
    #
    # Windows OS: state that this is a GUI application to avoid terminal pop-up.
    #
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

sokketter_set_output_directories(${PROJECT_NAME})

#
# Link with sokketter dependencies.
#
target_link_libraries(${PROJECT_NAME} PRIVATE ${SOKKETTER_UI_OBJECTS} Qt6::Widgets Qt6::Concurrent Qt6::Network ${SOKKETTER_UI_PLATFORM_QT_LIBRARIES} Threads::Threads ${SOKKETTER_LIBRARIES})
foreach (SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

#
# Add tests if available.
#
if(SOKKETTER_ENABLE_TESTING)
    add_subdirectory(tests)
endif()
