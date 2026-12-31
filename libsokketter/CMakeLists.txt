set(PROJECT_NAME "sokketter")
project(${PROJECT_NAME} LANGUAGES CXX C)

# spdlog compiles out log macros below the active level (default INFO). The library uses
# SPDLOG_LOGGER_DEBUG extensively, so the compile-time level must be lowered to TRACE to keep
# those calls compiled in; the runtime settings_structure::logging_level then selects which
# compiled-in levels actually reach the logging callback.
add_compile_definitions(SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_TRACE)

#
# Set include libraries.
#
set(CMAKE_INCLUDE_CURRENT_DIR ON)
include_directories(${CMAKE_CURRENT_LIST_DIR})
include_directories(${CMAKE_CURRENT_LIST_DIR}/include)
include_directories(${CMAKE_CURRENT_LIST_DIR}/sources)
include_directories(${PROJECT_ROOT_PATH})

#
# Add source files recursively.
#
set(FILE_EXTENSIONS *.h *.hpp *.c *.cpp)
foreach(FILE_EXTENSION IN LISTS FILE_EXTENSIONS)
    file (GLOB_RECURSE FOUND_FILES ${CMAKE_CURRENT_SOURCE_DIR}/${FILE_EXTENSION})
    set(PROJECT_FOLDER_FILES ${PROJECT_FOLDER_FILES} ${FOUND_FILES})
endforeach()

#
# The library's own tests are a separate target.
#
list(FILTER PROJECT_FOLDER_FILES EXCLUDE REGEX "${CMAKE_CURRENT_SOURCE_DIR}/tests/.*")

#
# Add dependencies.
# Create list of built dependencies and their include directories.
#
if(IS_COMPILING_STATIC)
    set(LIBRARY_TYPE STATIC)
else()
    set(LIBRARY_TYPE SHARED)
endif()

if(PLATFORM_OS_MACOS)
    if(IS_COMPILING_SHARED)
        set(MACOSX_RPATH false)
        set(CMAKE_MACOSX_RPATH false)
        set(CMAKE_SKIP_RPATH false)
    endif()
endif()

if (MSVC)
    add_compile_options("/utf-8")
endif()

set(SOKKETTER_LIBRARIES "")
set(SOKKETTER_DEPENDENCIES sokketter)

if(IS_COMPILING_SHARED)
    if(PLATFORM_OS_LINUX)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/libsokketter.so)
    elseif(PLATFORM_OS_MACOS)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/libsokketter.dylib)
    elseif(PLATFORM_OS_WINDOWS)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/sokketter.lib)
    endif()
else()
    if(PLATFORM_OS_LINUX)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/libsokketter.a)
    elseif(PLATFORM_OS_MACOS)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/libsokketter.a)
    elseif(PLATFORM_OS_WINDOWS)
        set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${SOKKETTER_LIBRARY_OUTPUT_PATH}/sokketter.lib)
    endif()
endif()

#
# The library sources are compiled once, into an object library that both the library and its tests
# are made of: the tests need the internal classes, which a shared library does not export.
#
set(LIBSOKKETTER_OBJECTS libsokketter-objects)
add_library(${LIBSOKKETTER_OBJECTS} OBJECT ${PROJECT_FOLDER_FILES})

#
# A Python extension module is a shared library, so the objects linked into it must be
# position-independent too; the static library built alongside then is as well.
#
if(IS_COMPILING_SHARED OR SOKKETTER_BUILD_PYTHON)
    set_target_properties(${LIBSOKKETTER_OBJECTS} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

add_library(${PROJECT_NAME} ${LIBRARY_TYPE} $<TARGET_OBJECTS:${LIBSOKKETTER_OBJECTS}>)

#
# Kept for the tests, whose own sources use them too.
#
set(LIBSOKKETTER_PCH_HEADERS
    <spdlog/spdlog.h>
    <json/json.hpp>
    <chrono>
    <filesystem>
    <functional>
    <memory>
    <mutex>
    <optional>
    <string>
    <vector>
)
sokketter_precompile_headers(${LIBSOKKETTER_OBJECTS} ${LIBSOKKETTER_PCH_HEADERS})

sokketter_set_output_directories(${PROJECT_NAME})

file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/include/libsokketter.h DESTINATION ${SOKKETTER_INCLUDE_OUTPUT_PATH})
file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/include/export_definitions.h DESTINATION ${SOKKETTER_INCLUDE_OUTPUT_PATH})

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_definitions(${LIBSOKKETTER_OBJECTS} PRIVATE WIN_EXPORT)

    if("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
        target_compile_options(${LIBSOKKETTER_OBJECTS} PRIVATE /MDd)
    else()
        target_compile_options(${LIBSOKKETTER_OBJECTS} PRIVATE /MD)
    endif()
endif()

#
# Link with kommpot dependencies.
#
set(KOMMPOT_INCLUDE_OUTPUT_PATH ${SOKKETTER_INCLUDE_OUTPUT_PATH})
set(KOMMPOT_BINARY_OUTPUT_PATH ${SOKKETTER_LIBRARY_OUTPUT_PATH})

#
# Clear the recursively-globbed source list so it does not leak into kommpot's
# own file(GLOB ${PROJECT_FOLDER_FILES} ...) calls and pull sokketter sources
# into the kommpot target.
#
set(PROJECT_FOLDER_FILES "")

#
# kommpot's CMake build files go into its source folder, as they always did, except in builds driven
# by scikit-build-core, which keep everything in their own build directory.
#
if(DEFINED SKBUILD)
    set(KOMMPOT_CMAKE_BINARY_PATH ${CMAKE_BINARY_DIR}/third-party/kommpot)
else()
    set(KOMMPOT_CMAKE_BINARY_PATH ${PROJECT_ROOT_PATH}/third-party/kommpot)
endif()

add_subdirectory(${PROJECT_ROOT_PATH}/third-party/kommpot ${KOMMPOT_CMAKE_BINARY_PATH})

target_link_libraries(${LIBSOKKETTER_OBJECTS} PRIVATE ${KOMMPOT_LIBRARIES})
target_link_libraries(${PROJECT_NAME} PRIVATE ${KOMMPOT_LIBRARIES})
foreach (KOMMPOT_DEPENDENCY IN LISTS KOMMPOT_DEPENDENCIES)
    add_dependencies(${LIBSOKKETTER_OBJECTS} ${KOMMPOT_DEPENDENCY})
    add_dependencies(${PROJECT_NAME} ${KOMMPOT_DEPENDENCY})
endforeach()

#
# Add kommpot dependencies to in addition the sokketter ones.
#
set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} ${KOMMPOT_LIBRARIES})
set(SOKKETTER_DEPENDENCIES ${SOKKETTER_DEPENDENCIES} ${KOMMPOT_DEPENDENCIES})

#
# Add tests if available.
#
if(SOKKETTER_ENABLE_TESTING)
    add_subdirectory(tests)
endif()

#
# Push variables that are local to this file into parent scope.
#
set(SOKKETTER_DEPENDENCIES ${SOKKETTER_DEPENDENCIES} PARENT_SCOPE)
set(SOKKETTER_LIBRARIES ${SOKKETTER_LIBRARIES} PARENT_SCOPE)

message("SOKKETTER_DEPENDENCIES: ${SOKKETTER_DEPENDENCIES}")
message("SOKKETTER_LIBRARIES: ${SOKKETTER_LIBRARIES}")

message("")
