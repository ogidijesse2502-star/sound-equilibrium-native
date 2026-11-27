cmake_minimum_required(VERSION 3.20)
project(se_audio_engine_windows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
  message(FATAL_ERROR "se_audio_engine_windows targets Windows 10/11 WASAPI (MSVC / Windows SDK).")
endif()

add_library(se_audio_engine SHARED
  ../../engine/src/se_audio_engine.cpp
  se_wasapi_adapter.cpp
)

target_include_directories(se_audio_engine PUBLIC
  ../../engine/include
  ../../engine/src
)

target_compile_definitions(se_audio_engine PRIVATE
  SE_AUDIO_ENGINE_BUILD_DLL
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

target_link_libraries(se_audio_engine PRIVATE
  ole32
  avrt
  mmdevapi
)
