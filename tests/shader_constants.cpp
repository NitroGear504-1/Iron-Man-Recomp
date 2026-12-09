// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 NitroGear504
#include "renderer/d3d12/shader_constants.h"

#include <cstdio>

using rex::gpu::Shader;
using rex::xenos::Register;
using rex::xenos::RegisterFile;
using rex::xenos::ShaderType;

int main() {
  RegisterFile registers{};
  const uint32_t vertex = static_cast<uint32_t>(Register::SHADER_CONSTANT_000_X);
  const uint32_t pixel = static_cast<uint32_t>(Register::SHADER_CONSTANT_256_X);
  for (unsigned lane = 0; lane < 1024; ++lane) {
    registers[vertex + lane] = 0x80000000u + lane;
    registers[pixel + lane] = 0x7fc00000u + lane;
  }

  unsigned cases = 0;
  for (const auto stage : {ShaderType::kVertex, ShaderType::kPixel}) {
    const uint32_t base = stage == ShaderType::kVertex ? vertex : pixel;
    // Each singleton includes all shift endpoints. Additional maps exercise
    // adjacent runs, alternating bits, and identity/dynamic addressing.
    for (unsigned fixture = 0; fixture < 262; ++fixture) {
      Shader::ConstantRegisterMap usage{};
      std::vector<uint32_t> expected;
      for (unsigned index = 0; index < 256; ++index) {
        bool active = index == fixture;
        switch (fixture) {
        case 258:
          active = index % 64 >= 62 || index % 64 <= 1;
          break;
        case 259:
          active = index % 2 == 1;
          break;
        case 260:
        case 261:
          active = true;
          break;
        }
        if (active) {
          usage.float_bitmap[index / 64] |= uint64_t{1} << (index % 64);
          ++usage.float_count;
          for (unsigned lane = 0; lane < 4; ++lane)
            expected.push_back(registers[base + index * 4 + lane]);
        }
      }
      usage.float_dynamic_addressing = fixture == 261;
      expected.resize(std::max(size_t{4}, expected.size()));
      std::vector<float> actual;
      ironman::d3d12::PackShaderConstants(
          registers, fixture == 256 ? nullptr : &usage, stage, actual);
      if (actual.size() != expected.size() ||
          std::memcmp(actual.data(), expected.data(),
                      expected.size() * sizeof(uint32_t)) != 0) {
        std::fprintf(stderr, "Constant packing mismatch: stage %u, fixture %u\n",
                     static_cast<unsigned>(stage), fixture);
        return 1;
      }
      ++cases;
    }
  }
  std::printf("%u exact stage/constant packing cases passed\n", cases);
}
