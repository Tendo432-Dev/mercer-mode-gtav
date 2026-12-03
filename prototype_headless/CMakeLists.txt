# Prototype 2009 background engine: prototype_headless.dll
#
# A native Windows DLL injected into prototypef.exe. Prototype (2009) ships as a
# 32-bit executable, so this must be built with the Win32 toolset. A warning is
# emitted if configured for x64 so a 64-bit target process can still be used.

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(WARNING
        "prototype_headless is being built as x64. Prototype 2009 (prototypef.exe) "
        "is a 32-bit process; configure with -A Win32 unless you target a 64-bit build.")
endif()

set(PROTOTYPE_HEADLESS_SOURCES
    src/dllmain.cpp
    src/bridge_server.cpp
    src/mercer_state.cpp
    src/prototype_reader.cpp
    src/prototype_recon.cpp
    src/prototype_hook.cpp
    src/prototype_d3d9.cpp
    src/frame_export.cpp
    src/crash_handler.cpp
    src/hooks.cpp
    "${CMAKE_SOURCE_DIR}/shared/clock.cpp"
)

add_library(prototype_headless SHARED ${PROTOTYPE_HEADLESS_SOURCES})

target_include_directories(prototype_headless PRIVATE
    "${CMAKE_SOURCE_DIR}/shared"
    "${CMAKE_SOURCE_DIR}/third_party"
)

target_compile_definitions(prototype_headless PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

target_link_libraries(prototype_headless PRIVATE
    ws2_32
)

set_target_properties(prototype_headless PROPERTIES
    PREFIX ""
    OUTPUT_NAME "prototype_headless"
    SUFFIX ".dll"
)

# Emit a PDB + linker map so the VEH crash report's RVAs can be symbolized.
# Diagnostic aid for the VCRUNTIME140!memcpy crash; harmless but strip for release.
option(PROTOTYPE_DIAG_SYMBOLS "Emit PDB + linker map for crash symbolization" ON)

if(MSVC)
    target_compile_options(prototype_headless PRIVATE /W3 /EHsc /MP)
    target_link_options(prototype_headless PRIVATE /DYNAMICBASE /NXCOMPAT)
    # Static CRT: without the VC++ x86 redistributable a dynamic one made the guest fail to load in Prototype,
    # silently. (CMP0091 is NEW: cmake_minimum_required 3.20.)
    set_property(TARGET prototype_headless PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(PROTOTYPE_DIAG_SYMBOLS)
        target_compile_options(prototype_headless PRIVATE /Zi)
        # /PDBALTPATH:%_PDB% (top-level CMakeLists.txt) keeps the build machine's path out of the shipped DLL.
        target_link_options(prototype_headless PRIVATE /DEBUG "/MAP:${CMAKE_BINARY_DIR}/prototype_headless.map")
    endif()
endif()
