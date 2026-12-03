# GTA V host client: gta_bridge.asi (ScriptHookV plugin)
#
# Builds as an x64 Windows DLL with the .asi extension so the ASI loader picks
# it up from the GTA V game directory. GTA V is 64-bit only.

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR
        "gta_bridge must be built for x64 (GTA V is a 64-bit process). "
        "Configure with -A x64.")
endif()

set(GTA_BRIDGE_SOURCES
    src/main.cpp
    src/placement.cpp
    src/scene_light.cpp
    src/bridge_client.cpp
    src/controller/gta_util.cpp
    src/controller/world_query.cpp
    src/controller/world_feed.cpp
    src/controller/input_capture.cpp
    src/controller/movement.cpp
    src/controller/orientation.cpp
    src/controller/combat.cpp
    src/controller/crime.cpp
    src/controller/people_mirror.cpp
    src/controller/guest_launcher.cpp
    src/controller/skeleton_lab.cpp
    src/controller/skeleton_pose.cpp
    src/controller/dissection.cpp
    src/controller/draw_cut.cpp
    src/controller/guns.cpp
    src/controller/effects.cpp
    src/controller/camera_controller.cpp
    src/controller/mercer_controller.cpp
    "${CMAKE_SOURCE_DIR}/shared/clock.cpp"
    # Shared-memory frame reader (same as the compositor's): the takeover camera follows
    # the exact camera of the published Mercer frame.
    "${CMAKE_SOURCE_DIR}/gta_compositor/src/proto_frame.cpp"
)

add_library(gta_bridge SHARED ${GTA_BRIDGE_SOURCES})

target_include_directories(gta_bridge PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/shared"
    "${CMAKE_SOURCE_DIR}/third_party"
    "${CMAKE_SOURCE_DIR}/third_party/sdk/inc"
    "${CMAKE_SOURCE_DIR}/gta_compositor/src"
)

target_compile_definitions(gta_bridge PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

set(SH_LIB "${CMAKE_SOURCE_DIR}/third_party/sdk/lib/ScriptHookV.lib")
if(NOT EXISTS "${SH_LIB}")
    message(FATAL_ERROR
        "ScriptHookV.lib not found at ${SH_LIB}. Run scripts/fetch-deps.ps1 "
        "(or download the ScriptHookV SDK manually into third_party/sdk).")
endif()

target_link_libraries(gta_bridge PRIVATE
    ws2_32
    "${SH_LIB}"
)

# Emit gta_bridge.asi (a plain DLL with a renamed extension).
set_target_properties(gta_bridge PROPERTIES
    PREFIX ""
    OUTPUT_NAME "gta_bridge"
    SUFFIX ".asi"
)

if(MSVC)
    target_compile_options(gta_bridge PRIVATE /W3 /EHsc /MP)
    target_link_options(gta_bridge PRIVATE /DYNAMICBASE /NXCOMPAT)
    # Static CRT, as the compositor: without the VC++ x64 redistributable a dynamic one made the plugin fail to
    # load, silently. (CMP0091 is NEW: cmake_minimum_required 3.20.)
    set_property(TARGET gta_bridge PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
