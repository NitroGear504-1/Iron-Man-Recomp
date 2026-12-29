// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "gpu/xenos/xenos_graphics_driver_base.h"

namespace rex::gpu::null {

// The product's Xenos driver. It keeps the SDK's "null" driver name, because
// the module takes the place of the SDK's null provider, but it presents
// through the native D3D12 backend and draws the SDK's menus there too.
class IronManGraphicsDriver final : public XenosGraphicsDriverBase {
 public:
  IronManGraphicsDriver();
  ~IronManGraphicsDriver() override;

  std::string_view GetName() const override { return "null"; }
  [[nodiscard]] Result<void> SetSurface(const NativeWindow& window) override;
  // The backend follows the window size itself.
  void ResizeSurface(u32, u32) override {}
  [[nodiscard]] bool BeginPresent() override;
  void RenderOverlays(ImDrawData& draw_data) override;
  void EndPresent() override;

 protected:
  void CreateProvider(bool with_presentation) override;

 private:
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override;
  std::string ReadSetting(std::string_view name) const;
  void ApplyVideoSettings();

  std::string resolution_;  // As it was last applied.
  bool ready_ = false;
  bool overlay_drawn_ = false;
  bool overlay_visible_ = false;
  u64 next_texture_ = 1;
};

}  // namespace rex::gpu::null
