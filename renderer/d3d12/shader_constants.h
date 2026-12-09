// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#pragma once

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

#include <rex/xenos/register.h>

#include "gpu/xenos/pipeline/shader/shader.h"

namespace ironman::d3d12 {

// ReXGlue ConstantRegisterMap specifies stage-relative bitmap indices and
// ascending float4 slots. Copy contiguous runs as raw register words so no
// floating-point conversion can alter a guest value (including NaN payloads).
inline void PackShaderConstants(
    const rex::xenos::RegisterFile &registers,
    const rex::gpu::Shader::ConstantRegisterMap *usage,
    rex::xenos::ShaderType stage, std::vector<float> &output) {
  static_assert(sizeof(float) == sizeof(uint32_t));
  constexpr unsigned kLanes = 4;
  output.resize(kLanes * std::max(1u, usage ? usage->float_count : 0u));
  if (!usage)
    return;

  using rex::xenos::Register;
  const auto base = static_cast<uint32_t>(
      stage == rex::xenos::ShaderType::kVertex ? Register::SHADER_CONSTANT_000_X
                                             : Register::SHADER_CONSTANT_256_X);
  const uint32_t *bank = &registers.values[base];
  auto *destination = output.data();
  for (uint64_t active : usage->float_bitmap) {
    unsigned register_index = 0;
    while (active != 0) {
      const unsigned gap = std::countr_zero(active);
      active >>= gap;
      register_index += gap;
      const unsigned run = std::countr_one(active);
      const unsigned lanes = run * kLanes;
      std::memcpy(destination, bank + register_index * kLanes,
                  lanes * sizeof(*bank));
      destination += lanes;
      register_index += run;
      if (register_index == 64)
        break;
      active >>= run;
    }
    bank += 64 * kLanes;
  }
}

} // namespace ironman::d3d12
