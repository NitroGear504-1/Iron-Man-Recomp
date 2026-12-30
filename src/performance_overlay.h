// SPDX-License-Identifier: GPL-3.0-only
// F1: frame rate, processor, memory and graphics card use in the corner of the picture.
#pragma once

namespace rex::ui {
class IUISystem;
}

namespace ironman {

// Once the window is open.
void AddPerformanceOverlay(rex::ui::IUISystem& ui);

}  // namespace ironman
