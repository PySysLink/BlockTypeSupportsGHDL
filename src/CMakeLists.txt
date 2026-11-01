add_library(BlockTypeSupportsGHDLSupport SHARED
    RegisterBlockFactories.cpp
    LoggerInstance.cpp)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)



find_package(spdlog REQUIRED)
find_package(yaml-cpp REQUIRED)

add_library(yaml-cpp-static STATIC IMPORTED)

set_target_properties(yaml-cpp-static PROPERTIES
    IMPORTED_LOCATION "/usr/lib64/libyaml-cpp.a"
    INTERFACE_INCLUDE_DIRECTORIES "/usr/include"
)

find_package(fmt REQUIRED)


find_package(Eigen3 REQUIRED NO_MODULE)

# -------------------------------------------------------------------
# Filesystem
# -------------------------------------------------------------------

# only if GCC version is 8 or lower, we need to link with stdc++fs for filesystem support

IF (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    EXECUTE_PROCESS(
        COMMAND ${CMAKE_CXX_COMPILER} -dumpversion
        OUTPUT_VARIABLE GCC_VERSION
    )
    if (GCC_VERSION VERSION_LESS 9)
        target_link_libraries(BlockTypeSupportsGHDLSupport PRIVATE stdc++fs)
    endif()
endif()

# Include directories for header files
target_include_directories(BlockTypeSupportsGHDLSupport PUBLIC ${PySysLinkBase_INCLUDE_DIRS})




target_link_libraries(BlockTypeSupportsGHDLSupport
    PRIVATE
        PySysLinkBase::PySysLinkBase
        yaml-cpp-static
        spdlog::spdlog_header_only
        fmt::fmt
        Eigen3::Eigen
        ${CMAKE_DL_LIBS}
)


set_target_properties(BlockTypeSupportsGHDLSupport PROPERTIES 
    POSITION_INDEPENDENT_CODE ON
    VERSION ${PROJECT_VERSION}
    IMPORTED_LOCATION "${CMAKE_INSTALL_PREFIX}${INSTALLED_DYNAMIC_LIB_NAME}.so"
    OUTPUT_NAME "${INSTALLED_DYNAMIC_LIB_NAME}"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_include_directories(BlockTypeSupportsGHDLSupport
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>  # Include path for the build tree
        $<INSTALL_INTERFACE:include>                   # Include path for the installed tree
)

target_link_options(BlockTypeSupportsGHDLSupport PRIVATE
    -static-libstdc++
    -static-libgcc
)


add_library(PySysLinkGhdlVpi MODULE GhdlVpiBridge.cpp)
target_include_directories(PySysLinkGhdlVpi PRIVATE ${GHDL_VPI_INCLUDE_DIR})
target_link_libraries(PySysLinkGhdlVpi PRIVATE ${GHDL_VPI_LIBRARY})
set_target_properties(PySysLinkGhdlVpi PROPERTIES
    PREFIX ""
    SUFFIX ".vpi"
    OUTPUT_NAME "pysyslink_ghdl_bridge")
