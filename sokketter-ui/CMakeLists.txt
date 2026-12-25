set(PROJECT_NAME "sokketter-ui")
project(${PROJECT_NAME} LANGUAGES CXX)

# spdlog compiles out log macros below the active level (default INFO). The library uses
# SPDLOG_LOGGER_DEBUG extensively, so the compile-time level must be lowered to TRACE to keep
# those calls compiled in; the runtime settings_structure::logging_level then selects which
# compiled-in levels actually reach the logging callback.
add_compile_definitions(SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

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
# Add third-party classes.
#
set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${CMAKE_CURRENT_LIST_DIR}/../third-party/ClickableLabel/ClickableLabel.h ${CMAKE_CURRENT_LIST_DIR}/../third-party/ClickableLabel/ClickableLabel.cpp)
set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${CMAKE_CURRENT_LIST_DIR}/../third-party/QLedLabel/QLedLabel.h ${CMAKE_CURRENT_LIST_DIR}/../third-party/QLedLabel/QLedLabel.cpp)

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
target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Network ${SOKKETTER_UI_PLATFORM_QT_LIBRARIES} Threads::Threads ${SOKKETTER_LIBRARIES})
foreach (SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

#
# Add tests if available.
#
if(SOKKETTER_ENABLE_TESTING)
    add_subdirectory(tests)
endif()
