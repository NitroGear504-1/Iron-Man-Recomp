# AMD FSR 3 upscaler

Source of the upscaler of FSR 3.1.4 from the
[FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), tag `v1.1.4`
(`c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`), under the terms in `LICENSE.txt`. Only the files that
it needs are here. None of them is changed:

| Here | In the SDK |
| --- | --- |
| `include/FidelityFX/` | `sdk/include/FidelityFX/` |
| `src/ffx_fsr3upscaler*` | `sdk/src/components/fsr3upscaler/` |
| `src/ffx_object_management*`, `src/ffx_assert.cpp`, `src/ffx_message.cpp` | `sdk/src/shared/` |
| `shaders/` | `sdk/src/backends/dx12/shaders/fsr3upscaler/` |

`Build.bat` builds all of it: `scripts/Compile-Fsr3.cmake` the shaders, with `dxc.exe` of the Windows
SDK, and `CMakeLists.txt` the rest. `../upscaler.h` takes the place of the SDK's own backend for
Direct3D 12. Frame generation is not included.
