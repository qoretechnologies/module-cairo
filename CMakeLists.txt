cmake_minimum_required(VERSION 3.5...3.31)

project(qore-cairo-module)

set(VERSION_MAJOR 1)
set(VERSION_MINOR 1)
set(VERSION_PATCH 0)

set(PROJECT_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

if (${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.12.0")
    cmake_policy(SET CMP0074 NEW)

    if (${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.18.0")
        cmake_policy(SET CMP0053 NEW)
    endif()
endif()

cmake_policy(SET CMP0042 NEW)

if (UNIX AND NOT APPLE)
    set(LINUX TRUE)
endif()

find_package(Qore 2.0 REQUIRED)
find_package(PkgConfig REQUIRED)

pkg_check_modules(LIBCAIRO REQUIRED cairo)
# Use IMPORTED_TARGET to avoid name collision with our module target
if (pkgcfg_lib_LIBCAIRO_cairo)
    set(LIBCAIRO_LINK ${pkgcfg_lib_LIBCAIRO_cairo})
else()
    set(LIBCAIRO_LINK ${LIBCAIRO_LINK_LIBRARIES})
endif()

option(ENABLE_RSVG "Enable librsvg for SVG input/rendering" ON)
set(RSVG_FOUND OFF)

if (ENABLE_RSVG)
    pkg_check_modules(RSVG librsvg-2.0)
    # for the program that uses SVG documents under a sandbox; librsvg itself needs it
    pkg_check_modules(FONTCONFIG fontconfig)
    if (RSVG_FOUND)
        message(STATUS "librsvg found: SVG input/rendering enabled")
    else()
        message(STATUS "librsvg not found; SVG input/rendering disabled")
    endif()
endif()

include(CheckIncludeFileCXX)
set(CMAKE_REQUIRED_INCLUDES ${LIBCAIRO_INCLUDE_DIRS})
check_include_file_cxx("cairo-pdf.h" HAVE_CAIRO_PDF_H)
unset(CMAKE_REQUIRED_INCLUDES)
if (HAVE_CAIRO_PDF_H)
    message(STATUS "cairo-pdf.h found: PDF surface support enabled")
    set(CAIRO_PDF_ENABLED TRUE)
else()
    message(STATUS "cairo-pdf.h not found; PDF surface support disabled")
    set(CAIRO_PDF_ENABLED FALSE)
endif()

include(CheckCXXCompilerFlag)
CHECK_CXX_COMPILER_FLAG("-std=c++17" COMPILER_SUPPORTS_CXX17)
if(COMPILER_SUPPORTS_CXX17)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")
else()
    message(FATAL_ERROR "The compiler ${CMAKE_CXX_COMPILER} has no C++17 support.")
endif()

# Keep the reader API available without librsvg so user modules can query
# CairoSvgReader::isAvailable() and disable the dependent providers.
set(QPP_SRC
    src/QC_CairoSurface.qpp
    src/QC_CairoContext.qpp
    src/QC_CairoPattern.qpp
    src/QC_CairoSvgReader.qpp
)

set(CPP_SRC
    src/cairo-module.cpp
    src/CairoSurface.cpp
    src/CairoMemory.cpp
    src/CairoPng.cpp
    src/CairoContext.cpp
    src/CairoDrawing.cpp
    src/CairoPattern.cpp
    src/CairoSvgReader.cpp
    src/CairoSvgChild.cpp
)

qore_wrap_qpp_value(QPP_SOURCES METALIST QPP_META_SRC ${QPP_SRC})

foreach (it ${QPP_SOURCES})
    GET_FILENAME_COMPONENT(_outfile ${it} NAME_WE)
    set(QPP_DOX ${QPP_DOX} ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.dox.h)
endforeach()

set(module_name "cairo")

set(QMOD
    qlib/CairoDataProvider
)

set(QORE_DOX_TMPL_SRC
  docs/mainpage.dox.tmpl
    docs/guide-cairoclasses.dox.tmpl
    docs/guide-cairodataprov.dox.tmpl
    docs/guide-cairodeps.dox.tmpl
    docs/guide-cairofeatures.dox.tmpl
    docs/guide-cairohashdecls.dox.tmpl
    docs/guide-cairolimits.dox.tmpl
    docs/guide-cairopackages.dox.tmpl
    docs/guide-cairoreleasenotes.dox.tmpl
)

add_library(${module_name} MODULE ${CPP_SRC} ${QPP_SOURCES})

include_directories(${CMAKE_SOURCE_DIR}/src)
include_directories(${LIBCAIRO_INCLUDE_DIRS})
if (LIBCAIRO_LIBRARY_DIRS)
    link_directories(${LIBCAIRO_LIBRARY_DIRS})
endif()

target_include_directories(${module_name} PRIVATE $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>)

add_custom_target(QORE_INC_FILES DEPENDS ${QORE_INC_SRC})
add_dependencies(${module_name} QORE_INC_FILES)

# Link using full library paths to avoid target name collision with our "cairo" module target
# and to ensure proper DT_NEEDED entries (target_link_options would place -l flags before object
# files, causing --as-needed to drop them)
target_link_libraries(${module_name} ${QORE_LIBRARY} ${LIBCAIRO_LINK})

if (RSVG_FOUND)
    include_directories(${RSVG_INCLUDE_DIRS})
    if (RSVG_LIBRARY_DIRS)
        link_directories(${RSVG_LIBRARY_DIRS})
    endif()
    target_link_libraries(${module_name} ${RSVG_LINK_LIBRARIES})
    target_compile_definitions(${module_name} PRIVATE HAVE_RSVG=1)
endif()

target_compile_definitions(${module_name} PRIVATE QORE_CAIRO_VERSION="${PROJECT_VERSION}")

# SVG documents that are used under a sandbox are read and drawn by a program of its own with limits; the module finds it
# beside itself, in the build directory as well as where it is installed
if (RSVG_FOUND AND FONTCONFIG_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(qore-cairo-svg src/qore-cairo-svg.cpp src/CairoSvgFences.cpp src/CairoSvgMemory.cpp)
    target_include_directories(qore-cairo-svg PRIVATE ${LIBCAIRO_INCLUDE_DIRS} ${RSVG_INCLUDE_DIRS}
        ${FONTCONFIG_INCLUDE_DIRS})
    target_compile_definitions(qore-cairo-svg PRIVATE QORE_CAIRO_VERSION="${PROJECT_VERSION}")
    target_link_libraries(qore-cairo-svg ${LIBCAIRO_LINK} ${RSVG_LINK_LIBRARIES} ${FONTCONFIG_LINK_LIBRARIES}
        ${CMAKE_DL_LIBS})
    target_compile_definitions(${module_name} PRIVATE HAVE_CAIRO_SVG_PROGRAM=1)
    add_dependencies(${module_name} qore-cairo-svg)
endif()

if (CAIRO_PDF_ENABLED)
    target_compile_definitions(${module_name} PRIVATE HAVE_CAIRO_PDF=1)
endif()

string(REPLACE ";" " " LIBCAIRO_CFLAGS_STR "${LIBCAIRO_CFLAGS}")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${LIBCAIRO_CFLAGS_STR}")

if (RSVG_FOUND)
    string(REPLACE ";" " " RSVG_CFLAGS "${RSVG_CFLAGS}")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${RSVG_CFLAGS}")
endif()

set(QORE_DOXYGEN_IMAGES
    "${CMAKE_SOURCE_DIR}/qlib/CairoDataProvider/cairo-logo.svg"
)
qore_external_binary_module(${module_name} ${PROJECT_VERSION})
if (TARGET qore-cairo-svg)
    install(TARGETS qore-cairo-svg RUNTIME DESTINATION ${QORE_MODULES_DIR})
endif()

qore_dist(${PROJECT_VERSION})

qore_user_modules("${QMOD}")
qore_external_user_module("qlib/CairoDataProvider" "")

# Reconcile the installed i18n catalog root against the fragments these modules
# currently own.  Installing catalogs is otherwise additive: a fragment installed by
# an earlier generation of these sources survives every later install, is still
# discovered, and makes catalog composition fail as soon as the current generation
# describes the same app differently.
#
# This must come after every call above that installs catalogs, both because those
# calls record the fragment set and because install() rules run in declaration order,
# which is what publishes the manifest after the fragments it describes.  Removals are
# scoped to this project, so fragments Qore and other products install into the same
# shared catalog root are untouched.  Guarded because the helper arrived in Qore 2.3.
if (COMMAND qore_finalize_catalog_install)
    qore_finalize_catalog_install()
endif()

# Install CLI script
include(GNUInstallDirs)
install(PROGRAMS bin/qsvg
        DESTINATION ${CMAKE_INSTALL_BINDIR})

# install qpp metadata files
if (COMMAND qore_install_qpp_metadata)
    qore_install_qpp_metadata(${module_name} ${QPP_META_SRC})
else()
    install(FILES ${QPP_META_SRC}
            DESTINATION ${CMAKE_INSTALL_DATADIR}/qore/metadata)
endif()

qore_config_info()

if (DOXYGEN_FOUND)
    qore_wrap_dox(QORE_DOX_SRC ${QORE_DOX_TMPL_SRC})
    add_custom_target(QORE_MOD_DOX_FILES DEPENDS ${QORE_DOX_SRC})
    add_dependencies(docs-module QORE_MOD_DOX_FILES)

    qore_binary_module_two_phase_docs(${module_name} "CairoDataProvider")
endif()
