cmake_minimum_required(VERSION 3.20)
project(PhasmoSDK LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(PhasmoSDK STATIC
    src/Sdk.cpp
    src/il2cpp/Api.cpp
    src/il2cpp/Class.cpp
    src/il2cpp/Method.cpp
    src/il2cpp/String.cpp
    src/unity/Camera.cpp
    src/unity/Component.cpp
    src/unity/GameObject.cpp
    src/unity/Object.cpp
    src/unity/Time.cpp
    src/unity/Transform.cpp
)

target_include_directories(PhasmoSDK PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(WIN32)
    target_compile_definitions(PhasmoSDK PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(PhasmoSDK PUBLIC kernel32)
endif()
