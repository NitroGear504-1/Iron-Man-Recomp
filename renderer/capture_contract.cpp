// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include <ironman_renderer/capture_contract.h>
namespace ironman::renderer {
std::string_view BackendName() {
#if defined(IRONMAN_NATIVE_D3D12)
  return "D3D12";
#elif defined(IRONMAN_NATIVE_VULKAN)
  return "Vulkan";
#else
#error Select a native backend in CMake
#endif
}
}
