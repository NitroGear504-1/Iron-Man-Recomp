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

constexpr std::array<InterfaceType, 1> kRequired = {IGraphicsSystem::kInterface};

constexpr std::array<DriverRegistration, 1> kDrivers = {
    DriverRegistration{DriverType::kGraphics, "null", GraphicsFamily::kXenos, &CreateDriver}};

}  // namespace

class IronManProvider final : public IModule, public IDriverModule {
 public:
  REX_MODULE_SERVES(::rex::IDriverModule)

  std::string_view GetName() const override { return "rexgpu-xenos-null"; }
  std::span<const InterfaceType> GetRequiredInterfaces() const override { return kRequired; }
  [[nodiscard]] Result<void> Connect(IInterfaceFactory& factory) override {
    rex::memory::SetTagName(rex::gpu::kGPU, "GPU");
    rex::gpu::RegisterXenosCounters();
    if (auto* graphics = factory.Get<IGraphicsSystem>()) {
      XenosGraphicsDriverBase::SetGraphicsSettings(&graphics->GetSettings());
    }
    return {};
  }
  void Disconnect() override { XenosGraphicsDriverBase::SetGraphicsSettings(nullptr); }
  [[nodiscard]] Result<void> Init() override { return {}; }
  void Shutdown() override {}
  IInterface* QueryInterface(std::string_view name, u32 version) override {
    return FindModuleInterface<IDriverModule>(*this, name, version);
  }
  std::span<const DriverRegistration> GetDrivers() const override { return kDrivers; }
};

}  // namespace rex::gpu::null

REX_DECLARE_MODULE(rex::gpu::null::IronManProvider)
