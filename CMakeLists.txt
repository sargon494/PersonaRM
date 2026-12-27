cmake_minimum_required(VERSION 3.20)

project(PersonaRM
    VERSION 0.1.2
    DESCRIPTION "PersonaRM - Native Launcher & Port Engine (Persona 2: Eternal Punishment)"
    LANGUAGES CXX C
)

# ───────────────────────────────────────────────────────────────────────
# Project-wide settings
# ───────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Set default build type
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    message(STATUS "Setting build type to 'Release' as none was specified.")
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# Set output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Release)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Release)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/Release)
# Linux: binaries find libSDL3.so / libtcc.so next to themselves ($ORIGIN), so the release folder
# runs from wherever it is unpacked.
set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)

# ───────────────────────────────────────────────────────────────────────
# Build options
# ───────────────────────────────────────────────────────────────────────

option(BUILD_TESTS "Build tests" OFF)
option(BUILD_DOCS "Build documentation" OFF)
option(BUILD_SHARED_LIBS "Build shared libraries" OFF)
option(PRM_WITH_SDL3 "Build the personarm_sdl window/input/audio host (SDL3)" OFF)

# ───────────────────────────────────────────────────────────────────────
# Subdirectories
# ───────────────────────────────────────────────────────────────────────

add_subdirectory(src)
add_subdirectory(tools)

# Windows: version info in every shipped executable (Explorer > Properties > Details; files without it
# look more suspicious to antivirus heuristics). release.yml passes -DPRM_VERSION from the tag.
set(PRM_VERSION "${PROJECT_VERSION}" CACHE STRING "Version stamped into the Windows executables (e.g. 0.4.2)")
if(WIN32)
    enable_language(RC)
    string(REGEX MATCHALL "[0-9]+" _prm_v "${PRM_VERSION}.0.0.0")
    list(SUBLIST _prm_v 0 4 _prm_v)
    list(JOIN _prm_v "," PRM_VERSION_COMMAS)
    foreach(_prm_pair "personarm_sdl|PersonaRM game" "personarm_native|PersonaRM native code builder"
                      "personarm_ctr|PersonaRM 3DS code builder" "personarm|PersonaRM developer harness")
        string(REPLACE "|" ";" _prm_pair "${_prm_pair}")
        list(GET _prm_pair 0 PRM_EXE)
        list(GET _prm_pair 1 PRM_EXE_DESC)
        if(TARGET ${PRM_EXE})
            configure_file(packaging/windows/version.rc.in ${CMAKE_BINARY_DIR}/version/${PRM_EXE}.rc @ONLY)
            target_sources(${PRM_EXE} PRIVATE ${CMAKE_BINARY_DIR}/version/${PRM_EXE}.rc)
        endif()
    endforeach()
endif()

if(BUILD_TESTS)
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        add_subdirectory(tests)
    endif()
endif()

# ───────────────────────────────────────────────────────────────────────
# Install rules
# ───────────────────────────────────────────────────────────────────────

include(GNUInstallDirs)

install(FILES
    README.md
    LICENSE
    THIRD_PARTY_NOTICES.md
    CONTRIBUTING.md
    AGENT.md
    ARCHITECTURE.md
    docs/GAMEPLAY_AND_CONTROLS.md
    docs/PROJECT_AUDIT.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)

# ───────────────────────────────────────────────────────────────────────
# Print summary
# ───────────────────────────────────────────────────────────────────────

message(STATUS "")
message(STATUS "=== PersonaRM - Native Launcher & Port Suite ===")
message(STATUS "Version: ${PROJECT_VERSION}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "Target Executable: personarm")
message(STATUS "Tests: ${BUILD_TESTS}")
message(STATUS "================================================")
message(STATUS "")
