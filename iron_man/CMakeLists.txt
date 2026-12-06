# IronMan - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(IronMan LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.11.0 REQUIRED CONFIG)
endif ()
set(REXGLUE_HOST_TARGET ironman_recomp)
rexglue_project(IronMan OUTPUT_DIR generated/default)

# Host sources. src/main.cpp stays on the executable.
set(IRONMAN_HOST_SOURCES src/IronMan_hooks.cpp src/native_mouse_camera.cpp src/native_camera_probe.cpp src/native_camera_control.cpp src/mouse_input_probe.cpp)
set(IRONMAN_EXPERIMENT_HOOKS "" CACHE FILEPATH "Optional isolated renderer experiment hooks; empty for the playable build")
if(IRONMAN_EXPERIMENT_HOOKS)
  list(APPEND IRONMAN_HOST_SOURCES "${IRONMAN_EXPERIMENT_HOOKS}")
endif()

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(IronMan_common OBJECT ${IRONMAN_HOST_SOURCES})
rexglue_setup_host_library(IronMan_common)

# Diagnostic builds keep a console; Release uses the SDK's Windows GUI entry point.
add_executable(ironman_recomp src/main.cpp)

rexglue_setup_target(ironman_recomp)
target_link_libraries(ironman_recomp PRIVATE IronMan_common)

# The SDK creates IronMan_recompiled from sources.cmake: 104 recompilation units
# plus the generated image configuration and address-to-function registrations.
foreach (target IN ITEMS ironman_recomp IronMan_common IronMan_recompiled)
  target_compile_options(${target} PRIVATE
    $<$<CONFIG:RelWithDebInfo>:-fno-omit-frame-pointer>
  )
  if (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(${target} PRIVATE $<$<CONFIG:RelWithDebInfo>:-gcodeview>)
  endif ()
endforeach ()
if (WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  target_link_options(ironman_recomp PRIVATE $<$<CONFIG:RelWithDebInfo>:-Wl,/DEBUG:FULL>)
  target_link_options(ironman_recomp PRIVATE "$<$<CONFIG:Release>:-Wl,/MAP:${CMAKE_CURRENT_BINARY_DIR}/Release/ironman_recomp.map>")
endif ()
set_target_properties(ironman_recomp PROPERTIES
  WIN32_EXECUTABLE "$<CONFIG:Release>"
  PDB_NAME ironman_recomp
  VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
  VS_DEBUGGER_COMMAND_ARGUMENTS "--title.game_root=\"${CMAKE_CURRENT_SOURCE_DIR}/../extracted_game\" --gpu.driver=d3d12"
)
