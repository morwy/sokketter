set(PROJECT_NAME "sokketter-python-native-tests")
project(${PROJECT_NAME} LANGUAGES CXX)

find_package(Threads REQUIRED)

#
# Unit tests of the native module's parts that need no Python interpreter.
#
add_executable(${PROJECT_NAME}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_log_queue.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../log_queue.cpp)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${PROJECT_ROOT_PATH}/libsokketter/include)

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
        target_compile_options(${PROJECT_NAME} PRIVATE /MDd)
    else()
        target_compile_options(${PROJECT_NAME} PRIVATE /MD)
    endif()
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE gtest gtest_main Threads::Threads)

sokketter_set_output_directories(${PROJECT_NAME})

include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME} PROPERTIES LABELS "unit" DISCOVERY_TIMEOUT 240)
