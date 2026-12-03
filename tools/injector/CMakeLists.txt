# Same-bitness remote-thread DLL injector. Built once per architecture tree:
#   x86 tree -> dist\injector32.exe
#   x64 tree -> dist\injector64.exe

add_executable(bridge_injector injector.cpp)

target_compile_definitions(bridge_injector PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_target_properties(bridge_injector PROPERTIES OUTPUT_NAME "injector32")
else()
    set_target_properties(bridge_injector PROPERTIES OUTPUT_NAME "injector64")
endif()

set_target_properties(bridge_injector PROPERTIES PREFIX "")

if(MSVC)
    target_compile_options(bridge_injector PRIVATE /W3 /EHsc)
endif()
