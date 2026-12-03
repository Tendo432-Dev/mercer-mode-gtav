# GTA V side of the Prototype passthrough: a ReShade add-on (.asi) that reads
# Prototype's shared-memory frame transport and feeds ProtoPassthrough.fx.
#
# Header-only ReShade API (v6.8.0): nothing is linked against ReShade; the add-on
# finds ReShade in-process at runtime and registers itself.

add_library(proto_compositor SHARED
    src/addon.cpp
    src/proto_frame.cpp
)

target_include_directories(proto_compositor PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/reshade"
)

target_compile_definitions(proto_compositor PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

set_target_properties(proto_compositor PROPERTIES
    PREFIX ""
    OUTPUT_NAME "ProtoCompositor"
    SUFFIX ".asi"
)

if(MSVC)
    target_compile_options(proto_compositor PRIVATE /W3 /EHsc /MP)
    # Static CRT: the add-on must not add a runtime dependency to GTA.
    set_property(TARGET proto_compositor PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()
