include(FetchContent)
FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/release-1.12.1.zip
)
# For Windows: prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

find_package(Eigen3 REQUIRED NO_MODULE)
find_package(fmt REQUIRED)
find_package(spdlog REQUIRED)

# The executables are not created if GHDL has the mcode backend, then the tests use the ghdl command
set(DESIGNS_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/designs")
file(MAKE_DIRECTORY "${DESIGNS_BUILD_DIR}")
set(DESIGN_STAMPS "")
foreach(design register_bank accumulator pipeline messages)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/designs/${design}.vhd")
    set(stamp "${DESIGNS_BUILD_DIR}/${design}.stamp")
    file(MAKE_DIRECTORY "${DESIGNS_BUILD_DIR}/${design}")
    add_custom_command(
        OUTPUT ${stamp}
        COMMAND ${GHDL_EXECUTABLE} -a --std=08 --workdir=${design} ${source}
        COMMAND ${GHDL_EXECUTABLE} -e --std=08 --workdir=${design} -o ${DESIGNS_BUILD_DIR}/${design}/${design} ${design}
        COMMAND ${CMAKE_COMMAND} -E touch ${stamp}
        DEPENDS ${source}
        WORKING_DIRECTORY ${DESIGNS_BUILD_DIR}
        VERBATIM)
    list(APPEND DESIGN_STAMPS ${stamp})
endforeach()
add_custom_target(ghdl_test_designs DEPENDS ${DESIGN_STAMPS})

add_executable(GhdlTests
    Ghdl_test.cpp
    ${PROJECT_SOURCE_DIR}/src/LoggerInstance.cpp
)
target_include_directories(GhdlTests PRIVATE ${PROJECT_SOURCE_DIR}/src ${PySysLinkBase_INCLUDE_DIRS})
target_compile_definitions(GhdlTests PRIVATE
    GHDL_EXECUTABLE="${GHDL_EXECUTABLE}"
    DESIGNS_DIR="${DESIGNS_BUILD_DIR}"
    VPI_LIBRARY_PATH="$<TARGET_FILE:PySysLinkGhdlVpi>"
)
target_link_libraries(GhdlTests PRIVATE
    PySysLinkBase::PySysLinkBase gtest_main spdlog::spdlog_header_only Eigen3::Eigen yaml-cpp fmt::fmt ${CMAKE_DL_LIBS})
add_dependencies(GhdlTests ghdl_test_designs PySysLinkGhdlVpi)

include(GoogleTest)
gtest_discover_tests(GhdlTests PROPERTIES TIMEOUT 60)

find_package(Python3 COMPONENTS Interpreter)
execute_process(COMMAND ${Python3_EXECUTABLE} -c "import pytest, pysyslink_toolkit" RESULT_VARIABLE PYTHON_TESTS_ERROR ERROR_QUIET)
if(PYTHON_TESTS_ERROR EQUAL 0)
    add_test(NAME toolkit_plugin COMMAND ${Python3_EXECUTABLE} -m pytest -q -p no:cacheprovider ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(toolkit_plugin PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
else()
    message(STATUS "The tests of the toolkit plugin will not run, they need the Python packages pytest and pysyslink_toolkit")
endif()
