cmake_minimum_required(VERSION 3.20)

project(gta_prototype_bridge
    VERSION 0.1.0
    DESCRIPTION "Dual-engine GTA V <-> Prototype 2009 IPC pass-through bridge"
    LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "This project targets Windows only.")
endif()

# ---------------------------------------------------------------------------
# Component selection
#
# The two artifacts have different bitness requirements:
#   * gta_bridge.asi        -> x64  (GTA V is a 64-bit process)
#   * prototype_headless.dll-> Win32 (Prototype 2009 is a 32-bit process)
#
# Because CMake configures one architecture per build tree, configure this
# project twice (see scripts/build.ps1) with the appropriate -A flag.
# ---------------------------------------------------------------------------
option(BRIDGE_BUILD_GTA "Build the x64 GTA V ScriptHookV ASI plugin" ON)
option(BRIDGE_BUILD_PROTOTYPE "Build the Prototype background DLL" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Stage artifacts into /dist regardless of generator layout. Both build trees
# write here; each only touches its own target file.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY            "${CMAKE_SOURCE_DIR}/dist")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG      "${CMAKE_SOURCE_DIR}/dist")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE    "${CMAKE_SOURCE_DIR}/dist")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_SOURCE_DIR}/dist")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_SOURCE_DIR}/dist")

if(MSVC)
    add_compile_options(/utf-8)
    add_definitions(-D_CRT_SECURE_NO_WARNINGS)
    # Wherever a target links with /DEBUG (prototype_headless always, any target in Debug / RelWithDebInfo), the
    # binary records only the PDB's file name, not its full path on the build machine (C:\Users\<name>\...).
    # The PDB itself is still written next to the binary for local debugging. scripts\package.ps1 checks this.
    add_link_options(/PDBALTPATH:%_PDB%)
endif()

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/third_party/nlohmann/json.hpp")
    message(FATAL_ERROR
        "third_party/nlohmann/json.hpp is missing. Run scripts/fetch-deps.ps1 first.")
endif()

if(BRIDGE_BUILD_PROTOTYPE)
    add_subdirectory(prototype_headless)
endif()

if(BRIDGE_BUILD_GTA)
    add_subdirectory(gta_bridge)
    add_subdirectory(gta_compositor)
endif()

# Same-bitness injector (injector32.exe / injector64.exe) for the orchestrator.
if(BRIDGE_BUILD_GTA OR BRIDGE_BUILD_PROTOTYPE)
    add_subdirectory(tools/injector)
endif()

message(STATUS "Artifacts are written to: ${CMAKE_SOURCE_DIR}/dist")
