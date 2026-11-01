cmake_minimum_required(VERSION 3.11)

set(PROJECT_VERSION "0.1.0")
set(PROJECT_VERSION_UNDERSCORE "0_1_0")
set(PYSYSLINK_BASE_VERSION "0.1.0")

project(BlockTypeSupportsGHDLSupport VERSION ${PROJECT_VERSION})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    if(WIN32)
        set(CMAKE_INSTALL_PREFIX "C:/Program Files" CACHE PATH "Install path" FORCE)
    elseif(APPLE)
        set(CMAKE_INSTALL_PREFIX "/Applications" CACHE PATH "Install path" FORCE)
    else()
        set(CMAKE_INSTALL_PREFIX "/usr/local" CACHE PATH "Install path" FORCE)
    endif()
endif()

set(INSTALLED_DYNAMIC_LIB_NAME "BlockTypeSupportsGHDLSupport-${PROJECT_VERSION}")
set(PLUGIN_INSTALL_DIR
    "lib/pysyslink_plugins/block_type_supports/ghdl_support_${PROJECT_VERSION_UNDERSCORE}")

find_package(PySysLinkBase ${PYSYSLINK_BASE_VERSION} REQUIRED)
find_program(GHDL_EXECUTABLE NAMES ghdl)
if(NOT GHDL_EXECUTABLE)
    message(FATAL_ERROR
        "GHDL is required to build the VPI bridge. Install a GHDL package with VPI support.")
endif()

execute_process(
    COMMAND ${GHDL_EXECUTABLE} --vpi-include-dir
    OUTPUT_VARIABLE GHDL_VPI_INCLUDE_DIR
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE GHDL_VPI_INCLUDE_RESULT)
execute_process(
    COMMAND ${GHDL_EXECUTABLE} --vpi-library-dir-unix
    OUTPUT_VARIABLE GHDL_VPI_LIBRARY_DIR
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE GHDL_VPI_LIBRARY_RESULT)
if(NOT GHDL_VPI_INCLUDE_RESULT EQUAL 0 OR
   NOT GHDL_VPI_LIBRARY_RESULT EQUAL 0 OR
   NOT EXISTS "${GHDL_VPI_INCLUDE_DIR}/vpi_user.h")
    message(FATAL_ERROR
        "The selected GHDL installation does not provide the VPI development interface")
endif()

find_library(GHDL_VPI_LIBRARY
    NAMES ghdlvpi
    PATHS "${GHDL_VPI_LIBRARY_DIR}"
    NO_DEFAULT_PATH)
if(NOT GHDL_VPI_LIBRARY)
    message(FATAL_ERROR
        "Could not find libghdlvpi in ${GHDL_VPI_LIBRARY_DIR}")
endif()

add_subdirectory(src)

include(CTest)
if(BUILD_TESTING)
    set(GHDL_TEST_WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/ghdl_test_work")
    file(MAKE_DIRECTORY "${GHDL_TEST_WORK_DIR}")
    add_custom_target(ghdl_test_design
        COMMAND ${GHDL_EXECUTABLE} -a --std=08
            --workdir=${GHDL_TEST_WORK_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/ghdl_test_top.vhd
        COMMAND ${GHDL_EXECUTABLE} -e --std=08
            --workdir=${GHDL_TEST_WORK_DIR}
            ghdl_test_top
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/ghdl_test_top.vhd
        VERBATIM)

    add_executable(ghdl_block_test tests/ghdl_block_test.cpp)
    add_dependencies(ghdl_block_test ghdl_test_design PySysLinkGhdlVpi)
    target_include_directories(ghdl_block_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${PySysLinkBase_INCLUDE_DIRS})
    target_link_libraries(ghdl_block_test PRIVATE PySysLinkBase::PySysLinkBase)
    add_test(
        NAME ghdl_block_test
        COMMAND ghdl_block_test
            ${GHDL_EXECUTABLE}
            ${GHDL_TEST_WORK_DIR}
            $<TARGET_FILE:PySysLinkGhdlVpi>)
endif()

install(DIRECTORY src/
    DESTINATION include/BlockTypeSupports/GHDLSupport
    FILES_MATCHING PATTERN "*.h")

install(TARGETS BlockTypeSupportsGHDLSupport
    EXPORT BlockTypeSupportsGHDLSupportTargets
    ARCHIVE DESTINATION ${PLUGIN_INSTALL_DIR}
    LIBRARY DESTINATION ${PLUGIN_INSTALL_DIR}
    RUNTIME DESTINATION bin)
install(TARGETS PySysLinkGhdlVpi
    LIBRARY DESTINATION ${PLUGIN_INSTALL_DIR}
    RUNTIME DESTINATION bin)

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/ghdl_support.pslkbtsp.yaml.in
    ${CMAKE_CURRENT_BINARY_DIR}/ghdl_support.${PROJECT_VERSION_UNDERSCORE}.pslkbtsp.yaml
    @ONLY)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/ghdl_blocks.pslkblp.yaml.in
    ${CMAKE_CURRENT_BINARY_DIR}/ghdl_blocks.${PROJECT_VERSION_UNDERSCORE}.pslkblp.yaml
    @ONLY)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/ghdl_support.${PROJECT_VERSION_UNDERSCORE}.pslkbtsp.yaml
    ${CMAKE_CURRENT_BINARY_DIR}/ghdl_blocks.${PROJECT_VERSION_UNDERSCORE}.pslkblp.yaml
    DESTINATION ${PLUGIN_INSTALL_DIR})

include(CMakePackageConfigHelpers)

install(EXPORT BlockTypeSupportsGHDLSupportTargets
    FILE BlockTypeSupportsGHDLSupportTargets.cmake
    NAMESPACE BlockTypeSupports::GHDLSupport::
    DESTINATION lib/cmake/BlockTypeSupportsGHDLSupport)

set(PACKAGE_INCLUDE_DIRS "${CMAKE_INSTALL_PREFIX}/include")
set(PACKAGE_LIBRARIES "${CMAKE_INSTALL_PREFIX}/${PLUGIN_INSTALL_DIR}")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/BlockTypeSupportsGHDLSupportConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/BlockTypeSupportsGHDLSupportConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/BlockTypeSupportsGHDLSupportConfig.cmake
    INSTALL_DESTINATION lib/cmake/BlockTypeSupportsGHDLSupport)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/BlockTypeSupportsGHDLSupportConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/BlockTypeSupportsGHDLSupportConfigVersion.cmake
    DESTINATION lib/cmake/BlockTypeSupportsGHDLSupport)
