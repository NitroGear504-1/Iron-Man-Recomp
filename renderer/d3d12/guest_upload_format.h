#pragma once

#include <dxgiformat.h>
#include <cstdint>

namespace ironman {
// Uploads expose normalized guest codes. The translated shader handles
// gamma per swizzled component, after filtering, as specified by its fetch
// signs. An sRGB SRV would apply a different transfer before filtering.
constexpr DXGI_FORMAT GuestUploadFormat(uint32_t base_format, bool is_signed) {
  switch (base_format) {
    case 2:
    case 58: return is_signed ? DXGI_FORMAT_R8_SNORM : DXGI_FORMAT_R8_UNORM;
    case 3:
    case 6:
    case 15: return is_signed ? DXGI_FORMAT_R8G8B8A8_SNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    case 18: return is_signed ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_BC1_UNORM;
    case 19: return is_signed ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_BC2_UNORM;
    case 20: return is_signed ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_BC3_UNORM;
    case 36: return DXGI_FORMAT_R32_FLOAT;
    case 49: return is_signed ? DXGI_FORMAT_BC5_SNORM : DXGI_FORMAT_BC5_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}
} // namespace ironman
