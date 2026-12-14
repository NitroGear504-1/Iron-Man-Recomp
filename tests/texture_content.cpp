#include "renderer/d3d12/texture_content.h"
#include "renderer/d3d12/guest_upload_format.h"

#include <cstdio>
#include <vector>

static_assert(ironman::GuestUploadFormat(6, false) == DXGI_FORMAT_R8G8B8A8_UNORM);
static_assert(ironman::GuestUploadFormat(18, false) == DXGI_FORMAT_BC1_UNORM);
static_assert(ironman::GuestUploadFormat(19, false) == DXGI_FORMAT_BC2_UNORM);
static_assert(ironman::GuestUploadFormat(20, false) == DXGI_FORMAT_BC3_UNORM);
static_assert(ironman::GuestUploadFormat(19, true) == DXGI_FORMAT_UNKNOWN);
static_assert(ironman::GuestUploadFormat(49, true) == DXGI_FORMAT_BC5_SNORM);

static_assert(ironman::TextureVersionMatches(false, 17, 17));
static_assert(!ironman::TextureVersionMatches(false, 17, 18));
// A physical writer may leave both the page version and epoch unchanged.
static_assert(!ironman::TextureVersionMatches(true, 17, 17));

int main() {
  constexpr size_t kLegacyPrefix = 65536;
  std::vector<uint8_t> first(1280 * 720, 16);
  auto next = first;
  next[kLegacyPrefix + 4096] = 235;
  next.back() = 128;

  const std::span<const uint8_t> first_bytes(first), next_bytes(next);
  if (ironman::TextureContentHash(first_bytes.first(kLegacyPrefix)) !=
          ironman::TextureContentHash(next_bytes.first(kLegacyPrefix)) ||
      ironman::TextureContentHash(first_bytes) ==
          ironman::TextureContentHash(next_bytes) ||
      ironman::TextureContentHash(first_bytes) !=
          ironman::TextureContentHash(std::vector<uint8_t>(first))) {
    std::fputs("Texture identity must distinguish writes beyond the prefix "
               "without invalidating identical bytes.\n", stderr);
    return 1;
  }
}
