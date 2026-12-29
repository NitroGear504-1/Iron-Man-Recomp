# SPDX-License-Identifier: GPL-3.0-only
# Builds the shaders of AMD FSR 3 into OUTPUT, a C++ header, with the options that upscaler.h
# expects. Without a compiler that can do it, or when it fails, the header says that there are
# none, and the game leaves the option out.
#   cmake -DDXC=<dxc.exe> -DSOURCE=<fsr3 folder> -DOUTPUT=<header> -P <this>
set(parts "")
set(why "")
get_filename_component(folder "${OUTPUT}" DIRECTORY)
# As in CMakeCompileFSR3UpscalerShaders.txt of the FidelityFX SDK. The picture is not HDR, its
# motion has its own size and no shifts, and depth is reversed.
set(options -Wno-for-redefinition -Wno-ambig-lit-shift -D FFX_GPU=1 -D FFX_HLSL=1 -D FFX_HALF=0
  -D FFX_FSR3UPSCALER_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0
  -D FFX_FSR3UPSCALER_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0
  -D FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1
  -D FFX_FSR3UPSCALER_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0
  -D FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2
  -D FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE=0
  -D FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT=0
  -D FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1
  -D FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS=0
  -D FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=1
  -D FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=0)
set(passes prepare_inputs luma_pyramid shading_change_pyramid shading_change prepare_reactivity
  luma_instability accumulate)
if(DXC)
  foreach(pass ${passes})
    set(part "${folder}/fsr3_${pass}.h")
    file(REMOVE "${part}")
    execute_process(
      COMMAND "${DXC}" -nologo -T cs_6_2 -E CS -O3 ${options} -I "${SOURCE}/include/FidelityFX/gpu"
        -Vn kFsr3_${pass} -Fh "${part}" "${SOURCE}/shaders/ffx_fsr3upscaler_${pass}_pass.hlsl"
      RESULT_VARIABLE result ERROR_VARIABLE messages OUTPUT_VARIABLE messages)
    if(NOT result EQUAL 0 OR NOT EXISTS "${part}")
      set(why "${DXC} gave ${result} for ${pass}. ${messages}")
      break()
    endif()
    file(READ "${part}" text)
    string(APPEND parts "${text}\n")
  endforeach()
else()
  set(why "dxc.exe of the Windows SDK was not found.")
endif()
if(why STREQUAL "")
  file(WRITE "${OUTPUT}" "#pragma once\n${parts}")
  message(STATUS "FSR 3 shaders built with ${DXC}")
else()
  set(parts "")
  foreach(pass ${passes})
    string(APPEND parts "inline constexpr unsigned char kFsr3_${pass}[1]{};\n")
  endforeach()
  file(WRITE "${OUTPUT}" "#pragma once\n${parts}")
  message(STATUS "FSR 3 LEFT OUT: ${why}")
endif()
