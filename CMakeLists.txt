cmake_minimum_required(VERSION 3.20)
project(PhasmoSDK LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(PhasmoSDK STATIC
    src/Sdk.cpp
    src/il2cpp/Api.cpp
    src/il2cpp/Class.cpp
    src/il2cpp/Method.cpp
    src/il2cpp/String.cpp
    src/diagnostics/FieldWatch.cpp
    src/unity/Application.cpp
    src/unity/Camera.cpp
    src/unity/Component.cpp
    src/unity/Components.cpp
    src/unity/GUI.cpp
    src/unity/GameObject.cpp
    src/unity/Object.cpp
    src/unity/Physics.cpp
    src/unity/Time.cpp
    src/unity/Transform.cpp
)

target_include_directories(PhasmoSDK PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(MSVC)
    target_compile_options(PhasmoSDK PUBLIC /W4 /permissive-)
else()
    target_compile_options(PhasmoSDK PUBLIC -Wall -Wextra -Wpedantic)
    # Generated layout structs use inheritance plus offsetof, which is
    # conditionally supported but well-defined for these standard-layout
    # members on every compiler we target.
    target_compile_options(PhasmoSDK PUBLIC -Wno-invalid-offsetof)
endif()

if(WIN32)
    target_compile_definitions(PhasmoSDK PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(PhasmoSDK PUBLIC kernel32)
endif()

# Compile-only check that the generated game surface is usable.
add_library(PhasmoSDKExample OBJECT examples/example.cpp)
target_link_libraries(PhasmoSDKExample PRIVATE PhasmoSDK)

# Windows-only tools: the plugin injected into the game and its injector.
# Build them with the mingw toolchain (see run.sh).
option(PHA_BUILD_PLUGIN "Build the injected plugin and injector (Windows)" OFF)
if(PHA_BUILD_PLUGIN)
    set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
    add_library(PhasmoSDKPlugin SHARED
        examples/plugin.cpp
        src/platform/D3D11Overlay.cpp
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
        ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    )
    target_include_directories(PhasmoSDKPlugin PRIVATE ${IMGUI_DIR} ${IMGUI_DIR}/backends)
    target_link_libraries(PhasmoSDKPlugin PRIVATE PhasmoSDK d3d11 dxgi d3dcompiler dwmapi)
    set_target_properties(PhasmoSDKPlugin PROPERTIES PREFIX "" OUTPUT_NAME "PhasmoSDKPlugin")

    add_library(PhasmoNoop SHARED examples/noop.cpp)
    target_link_libraries(PhasmoNoop PRIVATE kernel32)
    set_target_properties(PhasmoNoop PROPERTIES PREFIX "" OUTPUT_NAME "PhasmoNoop")
    if(MINGW)
        target_link_options(PhasmoNoop PRIVATE -static -static-libgcc -static-libstdc++)
    endif()

    add_executable(phasmo-injector examples/injector.cpp examples/manual_map.cpp)

    # The injected DLL must not depend on mingw's runtime DLLs: they are not in
    # the game's search path, so LoadLibraryA would fail.
    if(MINGW)
        target_link_options(PhasmoSDKPlugin PRIVATE -static -static-libgcc -static-libstdc++)
        target_link_options(phasmo-injector PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
