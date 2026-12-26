set(PROJECT_NAME "sokketter-cli")
project(${PROJECT_NAME} LANGUAGES CXX)

# spdlog compiles out log macros below the active level (default INFO). The library uses
# SPDLOG_LOGGER_DEBUG extensively, so the compile-time level must be lowered to TRACE to keep
# those calls compiled in; the runtime settings_structure::logging_level then selects which
# compiled-in levels actually reach the logging callback.
add_compile_definitions(SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE)

find_package(Threads REQUIRED)

set(CLI_INCLUDE_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/sources
    ${CMAKE_CURRENT_LIST_DIR}/../libsokketter/include
    ${CMAKE_CURRENT_LIST_DIR}/../third-party)

#
# Stating common details.
#
# @attention BUILD_YEAR is captured at configure time, so identical sources produce different
# copyright metadata (and therefore different binaries) across days. This is acceptable for a
# desktop tool, but it means CI caches may miss and strict reproducible-build checks will fail.
string(TIMESTAMP BUILD_YEAR "%Y")

set(SOKKETTER_COMPANY "Paul Ergård")
set(SOKKETTER_DESCRIPTION "sokketter-cli")

set(SOKKETTER_NAME "sokketter-cli")

set(SOKKETTER_COPYRIGHT "${BUILD_YEAR} Paul Ergård")

if(PLATFORM_OS_WINDOWS)
set(SOKKETTER_EXECUTABLE "sokketter-cli.exe")
else()
set(SOKKETTER_EXECUTABLE "sokketter-cli")
endif()

# FILEFLAGSMASK value for version.rc, i.e. VS_FFI_FILEFLAGSMASK from winver.h (mask of valid FILEFLAGS bits).
set(SOKKETTER_BINARY_TYPE 0x3f)

configure_file(${PROJECT_ROOT_PATH}/version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/version.rc @ONLY)

#
# Add source files recursively.
#
set(FILE_EXTENSIONS *.h *.hpp *.c *.cpp)

if(PLATFORM_OS_WINDOWS)
    #
    # Add .rc files for Windows separately.
    #
    list(APPEND FILE_EXTENSIONS *.rc)
endif()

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

add_executable(${PROJECT_NAME} ${PROJECT_FOLDER_FILES})

target_include_directories(${PROJECT_NAME} PRIVATE ${CLI_INCLUDE_DIRS})

sokketter_set_output_directories(${PROJECT_NAME})

#
# Sign the CLI with a reverse-DNS identifier on macOS.
#
# @attention macOS 27 hides other hosts' MAC addresses (empty ARP table, 02:00:00:00:00:00 from a
# routing-socket lookup) from binaries whose code signature has no reverse-DNS identifier. The
# linker's ad-hoc signature uses "<file name>-<hash>", so without this step the CLI cannot identify
# LAN power strips. The GUI gets its identifier from its bundle's Info.plist.
#
if(PLATFORM_OS_MACOS)
    set(SOKKETTER_CLI_SIGNING_IDENTIFIER "io.github.morwy.sokketter-cli")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND codesign --force --sign - --timestamp=none
                --identifier ${SOKKETTER_CLI_SIGNING_IDENTIFIER} $<TARGET_FILE:${PROJECT_NAME}>
        COMMENT "Signing ${PROJECT_NAME} as ${SOKKETTER_CLI_SIGNING_IDENTIFIER}"
        VERBATIM)
endif()

#
# Link with sokketter dependencies.
#
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads ${SOKKETTER_LIBRARIES})
foreach (SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

#
# Add tests if available.
#
if(SOKKETTER_ENABLE_TESTING)
    add_subdirectory(tests)
endif()
