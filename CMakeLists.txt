cmake_minimum_required(VERSION 3.25)
project(IronManNative LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(WORKSPACE "${CMAKE_CURRENT_SOURCE_DIR}" ABSOLUTE)
set(SDK "${WORKSPACE}/external/rexglue" CACHE PATH "Exact locally built ReXGlue checkout")
if(NOT SDK)
  set(SDK "${WORKSPACE}/external/rexglue")
endif()
if(NOT IS_DIRECTORY "${SDK}/out/install/win-amd64")
  message(FATAL_ERROR "Build the pinned SDK with scripts/Setup.ps1 first.")
endif()
set(GUEST_DIR "${WORKSPACE}/generated/default" CACHE PATH "Locally generated guest output")
if(NOT EXISTS "${GUEST_DIR}/sources.cmake")
  message(FATAL_ERROR "Run Generate.ps1 with supported local game input.")
endif()
if(NOT EXISTS "${CMAKE_BINARY_DIR}/playable_hooks.cpp")
  message(FATAL_ERROR "Run Prepare-Runtime.ps1 before configuring the runtime.")
endif()
# Override a stale cached package location when selecting a different SDK.
set(rexglue_DIR "${SDK}/out/install/win-amd64/lib/cmake/rexglue" CACHE PATH "Pinned ReXGlue package" FORCE)
# The title and graphics provider use the RecompiledModule and Module APIs.
find_package(rexglue 0.16.1 REQUIRED CONFIG PATHS "${rexglue_DIR}" NO_DEFAULT_PATH)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
add_library(ironman_native_backend SHARED renderer/d3d12/native_d3d12.cpp)
target_compile_definitions(ironman_native_backend PRIVATE IRONMAN_BACKEND_BUILD)
# The shaders with rays need dxc.exe. The one beside rc.exe in the Windows SDK can sign what it
# builds, which Direct3D asks for. Others, as in the Vulkan SDK, often can not.
find_program(IRONMAN_RC rc)
if(IRONMAN_RC)
  get_filename_component(IRONMAN_RC_FOLDER "${IRONMAN_RC}" DIRECTORY)
  find_program(IRONMAN_DXC dxc PATHS "${IRONMAN_RC_FOLDER}" NO_DEFAULT_PATH)
endif()
if(NOT IRONMAN_DXC)
  set(IRONMAN_DXC "")
endif()
set(RAY_SHADERS "${CMAKE_BINARY_DIR}/ray_tracing_built.h")
add_custom_command(OUTPUT "${RAY_SHADERS}"
  COMMAND "${CMAKE_COMMAND}" "-DDXC=${IRONMAN_DXC}" "-DSOURCE=${WORKSPACE}/renderer/d3d12/ray_tracing.hlsl"
    "-DOUTPUT=${RAY_SHADERS}" -P "${WORKSPACE}/scripts/Compile-RayTracing.cmake"
  DEPENDS renderer/d3d12/ray_tracing.hlsl renderer/d3d12/ray_depth.hlsl renderer/d3d12/ray_shine.hlsl renderer/d3d12/ray_light.hlsl renderer/d3d12/lamps.hlsl renderer/d3d12/path_tracing.hlsl renderer/d3d12/path_read.hlsli renderer/d3d12/lamp_rays.hlsl renderer/d3d12/lamp_list.hlsli renderer/d3d12/lamp_light.hlsli renderer/d3d12/surface.hlsl renderer/d3d12/surface_read.hlsli renderer/d3d12/ray_places.hlsli renderer/d3d12/ray_memory.hlsli renderer/d3d12/ray_hits.hlsli renderer/d3d12/ray_store.hlsli renderer/d3d12/ray_tracing_common.hlsli scripts/Compile-RayTracing.cmake
  VERBATIM)
target_sources(ironman_native_backend PRIVATE "${RAY_SHADERS}")
# AMD FSR 3, from its source.
set(FSR3 "${WORKSPACE}/renderer/d3d12/fsr3")
set(FSR3_SHADERS "${CMAKE_BINARY_DIR}/fsr3_built.h")
file(GLOB_RECURSE FSR3_SOURCES CONFIGURE_DEPENDS "${FSR3}/include/FidelityFX/gpu/*.h" "${FSR3}/shaders/*.hlsl")
add_custom_command(OUTPUT "${FSR3_SHADERS}"
  COMMAND "${CMAKE_COMMAND}" "-DDXC=${IRONMAN_DXC}" "-DSOURCE=${FSR3}" "-DOUTPUT=${FSR3_SHADERS}"
    -P "${WORKSPACE}/scripts/Compile-Fsr3.cmake"
  DEPENDS ${FSR3_SOURCES} scripts/Compile-Fsr3.cmake
  VERBATIM)
target_sources(ironman_native_backend PRIVATE "${FSR3_SHADERS}"
  "${FSR3}/src/ffx_fsr3upscaler.cpp" "${FSR3}/src/ffx_object_management.cpp"
  "${FSR3}/src/ffx_assert.cpp" "${FSR3}/src/ffx_message.cpp")
target_include_directories(ironman_native_backend PRIVATE "${FSR3}/include" "${FSR3}/src")
# ffx_util.h has std::popcount without the header for it.
set_source_files_properties("${FSR3}/src/ffx_fsr3upscaler.cpp" "${FSR3}/src/ffx_object_management.cpp"
  "${FSR3}/src/ffx_assert.cpp" "${FSR3}/src/ffx_message.cpp" PROPERTIES COMPILE_OPTIONS "-include;bit")
target_include_directories(ironman_native_backend PRIVATE "${CMAKE_BINARY_DIR}")
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/renderer/d3d12/pipeline_contract.h" NATIVE_CACHE_SOURCE)
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/renderer/d3d12/pipeline_cache.h" NATIVE_CACHE_HEADER)
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/renderer/d3d12/guest_driver.cpp" NATIVE_CACHE_DRIVER)
file(SHA256 "${CMAKE_BINARY_DIR}/native_dxbc_translator.cpp" NATIVE_CACHE_TRANSLATOR)
file(SHA256 "${CMAKE_BINARY_DIR}/native_dxbc_translator_om.cpp" NATIVE_CACHE_OM)
file(SHA256 "${CMAKE_BINARY_DIR}/native_dxbc_translator_fetch.cpp" NATIVE_CACHE_FETCH)
string(SUBSTRING "${NATIVE_CACHE_SOURCE}" 0 12 NATIVE_CACHE_SOURCE_SHORT)
string(SUBSTRING "${NATIVE_CACHE_HEADER}" 0 12 NATIVE_CACHE_HEADER_SHORT)
execute_process(COMMAND git -C "${SDK}" rev-parse --short=12 HEAD OUTPUT_VARIABLE NATIVE_CACHE_SDK OUTPUT_STRIP_TRAILING_WHITESPACE)
string(SHA256 NATIVE_CACHE_ABI "${NATIVE_CACHE_SOURCE}${NATIVE_CACHE_HEADER}${NATIVE_CACHE_DRIVER}${NATIVE_CACHE_TRANSLATOR}${NATIVE_CACHE_FETCH}${NATIVE_CACHE_OM}${NATIVE_CACHE_SDK}")
string(SUBSTRING "${NATIVE_CACHE_ABI}" 0 24 NATIVE_CACHE_ABI_SHORT)
target_compile_definitions(ironman_native_backend PRIVATE IRONMAN_PSO_CACHE_ABI="${NATIVE_CACHE_ABI_SHORT}")
target_compile_options(ironman_native_backend PRIVATE -g -gcodeview)
target_link_options(ironman_native_backend PRIVATE -Wl,/DEBUG)
target_compile_definitions(ironman_native_backend PRIVATE REX_GPU_XENOS_STATIC)
target_include_directories(ironman_native_backend PRIVATE "${SDK}/src" "${SDK}/out/build/win-amd64/include" "${SDK}/thirdparty/renderdoc" "${SDK}")
target_link_libraries(ironman_native_backend PRIVATE d3d12 dxgi dxguid d3dcompiler user32 gdi32 rex::base rex::xenos "${SDK}/out/win-amd64/Release/xxhash.lib")
add_library(ironman_xenos_bridge SHARED renderer/d3d12/guest_driver.cpp renderer/d3d12/ironman_provider.cpp)
target_sources(ironman_xenos_bridge PRIVATE
 "${CMAKE_BINARY_DIR}/pm4_command_processor.cpp"
 "${SDK}/src/gpu/xenos/pipeline/shader/dxbc.cpp"
 "${CMAKE_BINARY_DIR}/native_dxbc_translator.cpp"
 "${SDK}/src/gpu/xenos/pipeline/shader/dxbc_translator_alu.cpp"
 "${CMAKE_BINARY_DIR}/native_dxbc_translator_fetch.cpp"
 "${SDK}/src/gpu/xenos/pipeline/shader/dxbc_translator_memexport.cpp"
 "${CMAKE_BINARY_DIR}/native_dxbc_translator_om.cpp"
 "${SDK}/thirdparty/dxbc/DXBCChecksum.cpp")
set_target_properties(ironman_xenos_bridge PROPERTIES OUTPUT_NAME rexgpu-xenos-null)
target_compile_definitions(ironman_xenos_bridge PRIVATE REX_GPU_XENOS_STATIC)
target_include_directories(ironman_xenos_bridge PRIVATE "${SDK}/src" "${SDK}/out/build/win-amd64/include" "${SDK}/thirdparty/renderdoc" "${SDK}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ironman_xenos_bridge PRIVATE ironman_native_backend rex::base rex::xenos
 "${SDK}/out/win-amd64/Release/rexgpu-xenos-base.lib"
 "${SDK}/out/win-amd64/Release/rexgpu.lib"
 "${SDK}/out/win-amd64/Release/xxhash.lib" dxgi)
rexglue_link_host_allocator(ironman_xenos_bridge)
# Host integration includes generated/default/... from the guest workspace.
get_filename_component(GUEST_INCLUDE_ROOT "${GUEST_DIR}/../.." ABSOLUTE)
include("${GUEST_DIR}/sources.cmake")
add_library(ironman_guest_objects OBJECT ${GENERATED_SOURCES})
target_include_directories(ironman_guest_objects PRIVATE "${GUEST_INCLUDE_ROOT}" "${GUEST_DIR}" "${WORKSPACE}" "${WORKSPACE}/src")
target_link_libraries(ironman_guest_objects PRIVATE rex::sdk)
rexglue_apply_target_settings(ironman_guest_objects)
rexglue_recomp_options(REXGLUE_RECOMP_OPTIONS REXGLUE_RECOMP_OPTIMIZED)
target_compile_options(ironman_guest_objects PRIVATE ${REXGLUE_RECOMP_OPTIONS})
target_precompile_headers(ironman_guest_objects PRIVATE "${GUEST_DIR}/${GENERATED_PREFIX}_pch.h")
set(GUEST_OBJECTS $<TARGET_OBJECTS:ironman_guest_objects>)
add_executable(IronMan "${WORKSPACE}/src/main.cpp" "${WORKSPACE}/src/graphics_menu.cpp" "${WORKSPACE}/src/performance_overlay.cpp" "${WORKSPACE}/src/button_icons.cpp" "${WORKSPACE}/src/suit_pictures.cpp" "${WORKSPACE}/src/auto_exposure.cpp" "${WORKSPACE}/src/shadow_maps.cpp" "${WORKSPACE}/src/shadow_reach.cpp" "${WORKSPACE}/src/draw_distance.cpp" "${WORKSPACE}/src/grass_lod.cpp" "${WORKSPACE}/src/screen_shape.cpp" "${WORKSPACE}/src/added_files.cpp" "${WORKSPACE}/src/suit_mods.cpp" "${WORKSPACE}/src/suit_converter.cpp" "${WORKSPACE}/src/portable.cpp" "${WORKSPACE}/src/slow_frames.cpp" "${WORKSPACE}/src/warm_files.cpp" "${WORKSPACE}/src/pose_smoothing.cpp" "${WORKSPACE}/src/film_library.cpp" "${WORKSPACE}/src/native_mouse_camera.cpp" "${WORKSPACE}/src/native_camera_probe.cpp" "${WORKSPACE}/src/native_camera_control.cpp" "${WORKSPACE}/src/mouse_input_probe.cpp" "${CMAKE_BINARY_DIR}/playable_hooks.cpp" "${CMAKE_BINARY_DIR}/guest_hooks.cpp" "${CMAKE_BINARY_DIR}/profiled_update.cpp" "${CMAKE_BINARY_DIR}/profiled_scene_update.cpp" src/runtime/validation_input.cpp ${GUEST_OBJECTS})
target_include_directories(IronMan PRIVATE "${GUEST_INCLUDE_ROOT}" "${GUEST_DIR}" "${WORKSPACE}" "${CMAKE_CURRENT_SOURCE_DIR}" "${SDK}/src" "${SDK}/thirdparty/stb")
target_link_libraries(IronMan PRIVATE rex::sdk ironman_native_backend
 "${SDK}/out/win-amd64/Release/rexhid.lib" pdh dxgi)
rexglue_configure_target(IronMan NO_COPY)
add_dependencies(IronMan ironman_xenos_bridge)
target_sources(IronMan PRIVATE src/runtime/gameplay_replay.cpp)
foreach(NATIVE_HOST IronMan)
 target_compile_options(${NATIVE_HOST} PRIVATE -g -gcodeview)
 target_link_options(${NATIVE_HOST} PRIVATE -Wl,/DEBUG)
 target_sources(${NATIVE_HOST} PRIVATE src/runtime/guest_gpu_wait.cpp "${CMAKE_BINARY_DIR}/IronManPacedGpuWait.cpp" "${CMAKE_BINARY_DIR}/IronManEvenFrames.cpp")
 target_sources(${NATIVE_HOST} PRIVATE "${CMAKE_BINARY_DIR}/IronManProfiledCommandDrain.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledCommandDispatch.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledTimedCallbacks.cpp")
 target_sources(${NATIVE_HOST} PRIVATE "${CMAKE_BINARY_DIR}/IronManProfiledEntity.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledObjectWork.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledTransforms.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledComponent.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledComponentLeaf.cpp")
endforeach()

include(CTest)
if(BUILD_TESTING)
  add_executable(ironman_edram_layout_test EXCLUDE_FROM_ALL tests/edram_layout.cpp)
  set_target_properties(ironman_edram_layout_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  target_include_directories(ironman_edram_layout_test PRIVATE "${WORKSPACE}")
  add_test(NAME ironman_edram_layout COMMAND ironman_edram_layout_test)
  add_executable(ironman_gameplay_replay_test EXCLUDE_FROM_ALL tests/gameplay_replay.cpp)
  set_target_properties(ironman_gameplay_replay_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  target_include_directories(ironman_gameplay_replay_test PRIVATE "${WORKSPACE}")
  add_test(NAME ironman_gameplay_replay COMMAND ironman_gameplay_replay_test)
  add_executable(ironman_geometry_arena_test EXCLUDE_FROM_ALL tests/geometry_arena.cpp)
  set_target_properties(ironman_geometry_arena_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  target_include_directories(ironman_geometry_arena_test PRIVATE "${WORKSPACE}")
  add_test(NAME ironman_geometry_arena COMMAND ironman_geometry_arena_test)
  add_executable(ironman_texture_content_test EXCLUDE_FROM_ALL tests/texture_content.cpp)
  target_include_directories(ironman_texture_content_test PRIVATE "${WORKSPACE}")
  target_link_libraries(ironman_texture_content_test PRIVATE rex::base)
  add_test(NAME ironman_texture_content COMMAND ironman_texture_content_test)
  find_program(IRONMAN_TEST_PWSH pwsh)
  if(IRONMAN_TEST_PWSH)
    add_test(NAME ironman_gameplay_replay_profiles COMMAND "${IRONMAN_TEST_PWSH}"
      -NoProfile -File "${WORKSPACE}/tests/gameplay_replay_profiles.ps1")
  endif()
endif()
foreach(NATIVE_HOST IronMan)
 target_sources(${NATIVE_HOST} PRIVATE src/runtime/guest_profile_redirects.cpp "${CMAKE_BINARY_DIR}/IronManProfiledMotionUpdate.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledMovedBody.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledResourceFactory.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledEntityFactory.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledCollisionRefresh.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledResourceLoad.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledPhysicsLoad.cpp")
endforeach()
foreach(NATIVE_HOST IronMan)
 target_sources(${NATIVE_HOST} PRIVATE "${CMAKE_BINARY_DIR}/IronManProfiledRegistration.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledRegistrationEntries.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledWorldBodies.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledWorldConstraints.cpp" "${CMAKE_BINARY_DIR}/IronManProfiledWorldBody.cpp")
 target_sources(${NATIVE_HOST} PRIVATE src/runtime/guest_registration_probe.cpp "${CMAKE_BINARY_DIR}/IronManProfiledBroadphase.cpp")
 target_sources(${NATIVE_HOST} PRIVATE "${CMAKE_BINARY_DIR}/IronManPacedLoading.cpp" "${CMAKE_BINARY_DIR}/IronManStringTable.cpp" "${CMAKE_BINARY_DIR}/IronManAssetConstructor.cpp")
endforeach()

foreach(target IronMan ironman_native_backend ironman_xenos_bridge)
 target_include_directories(${target} PRIVATE "${WORKSPACE}/src/runtime" "${WORKSPACE}/renderer/d3d12")
endforeach()
