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
    src/unity/Application.cpp
    src/unity/Camera.cpp
    src/unity/Component.cpp
    src/unity/Components.cpp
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
