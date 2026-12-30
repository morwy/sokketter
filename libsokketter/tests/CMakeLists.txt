set(PROJECT_NAME "libsokketter-tests")
project(${PROJECT_NAME} LANGUAGES CXX)

#
# The tests are linked with the library objects, see LIBSOKKETTER_OBJECTS, and kommpot. They run
# without hardware: devices are reached through fakes of kommpot's search and connections.
#
file(GLOB_RECURSE TEST_FOLDER_FILES ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

add_executable(${PROJECT_NAME} ${TEST_FOLDER_FILES} $<TARGET_OBJECTS:${LIBSOKKETTER_OBJECTS}>)

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

sokketter_precompile_headers(${PROJECT_NAME} ${LIBSOKKETTER_PCH_HEADERS} <gtest/gtest.h>)

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
        target_compile_options(${PROJECT_NAME} PRIVATE /MDd)
    else()
        target_compile_options(${PROJECT_NAME} PRIVATE /MD)
    endif()
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE gtest gtest_main ${KOMMPOT_LIBRARIES})
foreach (KOMMPOT_DEPENDENCY IN LISTS KOMMPOT_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${KOMMPOT_DEPENDENCY})
endforeach()

sokketter_set_output_directories(${PROJECT_NAME})

include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME} PROPERTIES LABELS "unit" DISCOVERY_TIMEOUT 240)
