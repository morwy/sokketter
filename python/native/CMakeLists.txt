set(PROJECT_NAME "_sokketter")
project(${PROJECT_NAME} LANGUAGES CXX)

#
# The native part of the Python package: pybind11 bindings of the public libsokketter API, linked
# with the static library like sokketter-cli. Python and pybind11 are found in ThirdPartyFetch.cmake.
#
file(GLOB PYTHON_NATIVE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

pybind11_add_module(${PROJECT_NAME} MODULE ${PYTHON_NATIVE_FILES})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_ROOT_PATH}/libsokketter/include
    ${PROJECT_ROOT_PATH}/third-party)

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

#
# Keeps the statically linked curl and libusb out of the module's dynamic symbol table, so they
# cannot clash with other copies loaded into the same Python process.
#
if(PLATFORM_OS_LINUX)
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,--exclude-libs,ALL")
endif()

target_link_libraries(${PROJECT_NAME} PRIVATE ${SOKKETTER_LIBRARIES})
foreach(SOKKETTER_DEPENDENCY IN LISTS SOKKETTER_DEPENDENCIES)
    add_dependencies(${PROJECT_NAME} ${SOKKETTER_DEPENDENCY})
endforeach()

#
# The module goes into its own package folder, never into libs/, whose content Build.py ships as
# the library archive. Every output kind is set, for every configuration, so that not even the
# import library of the module lands elsewhere.
#
set(SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH ${SOKKETTER_PYTHON_OUTPUT_PATH}/sokketter)

set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
    LIBRARY_OUTPUT_DIRECTORY ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
    ARCHIVE_OUTPUT_DIRECTORY ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
)

if(IS_MULTI_CONFIGURATION_GENERATOR)
    foreach(CONFIGURATION_TYPE ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER ${CONFIGURATION_TYPE} CONFIGURATION_TYPE)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${CONFIGURATION_TYPE} ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
            LIBRARY_OUTPUT_DIRECTORY_${CONFIGURATION_TYPE} ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
            ARCHIVE_OUTPUT_DIRECTORY_${CONFIGURATION_TYPE} ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
        )
    endforeach()
endif()

if(DEFINED SKBUILD)
    #
    # Wheel builds: scikit-build-core packs the pure-Python sources itself, see pyproject.toml.
    #
    install(TARGETS ${PROJECT_NAME}
        LIBRARY DESTINATION sokketter COMPONENT python
        RUNTIME DESTINATION sokketter COMPONENT python)
else()
    #
    # Build.py builds: the pure-Python sources are copied next to the module on every build, so that
    # the output folder is an importable package for the tests.
    #
    add_custom_target(sokketter-python-sources ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${PROJECT_ROOT_PATH}/python/sokketter ${SOKKETTER_PYTHON_PACKAGE_OUTPUT_PATH}
        COMMENT "Copying the sokketter Python sources next to the native module"
        VERBATIM)
    add_dependencies(sokketter-python-sources ${PROJECT_NAME})
endif()

#
# Unit tests of the parts that need no interpreter, run by ctest with the library's tests.
#
if(SOKKETTER_ENABLE_TESTING)
    add_subdirectory(tests)
endif()
