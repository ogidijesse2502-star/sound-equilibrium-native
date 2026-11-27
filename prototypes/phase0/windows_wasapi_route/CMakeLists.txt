cmake_minimum_required(VERSION 3.20)
project(se_phase0_windows_wasapi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
  message(FATAL_ERROR "se_phase0_windows_wasapi targets Windows 10/11 WASAPI (MSVC / Windows SDK).")
endif()

add_library(se_engine STATIC
  ../engine_boundary/src/se_engine.cpp
)
target_include_directories(se_engine PUBLIC
  ../engine_boundary/include
)

add_executable(wasapi_route_prototype
  src/wasapi_route_prototype.cpp
)
target_link_libraries(wasapi_route_prototype PRIVATE
  se_engine
  ole32
  avrt
  mmdevapi
)
target_compile_definitions(wasapi_route_prototype PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)
