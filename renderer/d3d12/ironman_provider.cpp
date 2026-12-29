// Registers the Iron Man graphics driver in place of the SDK's null provider.
// Adapted from the ReXGlue SDK's gpu/xenos/null/null_xenos_provider.cpp.
//
// Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
// SPDX-License-Identifier: BSD-3-Clause

#include <array>
#include <memory>

#include <rex/driver.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/gpu/graphics_driver.h>
#include <rex/gpu/graphics_system.h>

#include "gpu/xenos/xenos_counters.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"
#include "ironman_graphics_driver.h"

namespace rex::gpu::null {
namespace {

std::unique_ptr<IDriver> CreateDriver() {
  return std::make_unique<IronManGraphicsDriver>();
}

constexpr std::array<DriverRegistration, 1> kDrivers = {
    DriverRegistration{DriverType::kGraphics, "null", GraphicsFamily::kXenos, &CreateDriver}};

}  // namespace

class IronManProvider final : public Module, public IDriverModule {
 public:
  REX_MODULE_NAME("rexgpu-xenos-null")
  REX_SERVES(::rex::IDriverModule)
  REX_NEEDS(IGraphicsSystem)

  [[nodiscard]] Result<void> Connect(IInterfaceFactory& factory) override {
    rex::memory::SetTagName(rex::gpu::kGPU, "GPU");
    rex::gpu::RegisterXenosCounters();
    if (auto* graphics = factory.Get<IGraphicsSystem>()) {
      XenosGraphicsDriverBase::SetGraphicsSettings(&graphics->GetSettings());
    }
    return {};
  }
  void Disconnect() override { XenosGraphicsDriverBase::SetGraphicsSettings(nullptr); }
  std::span<const DriverRegistration> GetDrivers() const override { return kDrivers; }
};

}  // namespace rex::gpu::null

REX_DECLARE_MODULE(rex::gpu::null::IronManProvider)
