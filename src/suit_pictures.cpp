// SPDX-License-Identifier: GPL-3.0-only
#include "suit_pictures.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "generated/default/IronMan_funcs.h"
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>
#include <rex/string/text.h>

#include "added_files.h"
#include "picture_blocks.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

namespace ironman {
namespace {

constexpr std::string_view kCanvas = "MissionSetup_Evolution_Suits_hulksuit";

// As on the disc: 269x456 in DXT3, in memory 96 blocks wide and 128 high.
constexpr int kWidth = 269, kHeight = 456;
constexpr uint32_t kAcross = 96, kBytes = kAcross * 128 * 16;

std::mutex mutex;  // Levels load on a thread of their own.
uint8_t* memory = nullptr;
uint32_t canvas = 0;           // The texture in guest memory, or 0.
std::string drawn;             // The suit whose picture is in it, or empty.
std::vector<uint8_t> original;  // Its own texels, once there was something else in it.
std::map<std::string, std::vector<uint8_t>, std::less<>> made;  // Empty for a bad picture.

uint32_t Load(uint8_t* base, uint32_t address) { return REX_LOAD_U32(address); }

// The texels of the canvas, or nothing when it is not the one of the disc.
uint8_t* Texels() {
  if (!canvas) return nullptr;
  // The fetch constant is at 48: tiled and the row length, then the format and the
  // order of the bytes, then the size. The texels are in the object at 72, which has
  // their address at 36.
  const uint32_t row = Load(memory, canvas + 48), format = Load(memory, canvas + 52),
                 size = Load(memory, canvas + 56);
  const uint32_t surface = Load(memory, canvas + 72);
  const uint32_t address = surface ? Load(memory, surface + 36) : 0;
  if (row >> 31 != 1 || (row >> 22 & 511) * 32 != kAcross * 4 || (format & 63) != 19 ||
      (format >> 6 & 3) != 1 || (size & 8191) != kWidth - 1 || (size >> 13 & 8191) != kHeight - 1 ||
      address < 0xA0000000) {
    REXLOG_WARN("IronMan: no place for suit pictures, texture {:08X} {:08X} {:08X} at {:08X}", row,
                format, size, address);
    return nullptr;
  }
  uint8_t* base = memory;
  return reinterpret_cast<uint8_t*>(REX_RAW_ADDR(address));
}

std::vector<uint8_t> Make(const std::filesystem::path& path) {
  const std::string name = rex::string::PathToUTF8(path.filename());
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  std::vector<uint8_t> file(error || size > 64 << 20 ? 0 : size_t(size));
  std::ifstream in(path, std::ios::binary);
  int width = 0, height = 0, channels = 0;
  stbi_uc* pixels =
      !file.empty() && in.read(reinterpret_cast<char*>(file.data()), std::streamsize(file.size()))
          ? stbi_load_from_memory(file.data(), int(file.size()), &width, &height, &channels, 4)
          : nullptr;
  if (!pixels) {
    REXLOG_WARN("IronMan: {} is not a PNG picture that can be read", name);
    return {};
  }
  auto out = MakeTexels(pixels, width, height, kWidth, kHeight, kAcross);
  stbi_image_free(pixels);
  REXLOG_INFO("IronMan: suit picture {}, {}x{}{}", name, width, height,
              channels == 2 || channels == 4 ? "" : ", without transparency");
  return out;
}

}  // namespace

bool DrawSuitPicture(std::string_view suit) {
  const std::filesystem::path path = SuitPictureOf(suit);
  std::lock_guard lock(mutex);
  const std::vector<uint8_t>* picture = nullptr;
  if (!path.empty()) {
    auto known = made.find(suit);
    if (known == made.end()) known = made.emplace(std::string(suit), Make(path)).first;
    if (known->second.size() == kBytes) picture = &known->second;
  }
  if (!picture && drawn.empty()) return false;
  if (picture && drawn == suit) return true;
  uint8_t* texels = Texels();
  if (!texels) return false;
  if (original.empty()) original.assign(texels, texels + kBytes);
  std::memcpy(texels, picture ? picture->data() : original.data(), kBytes);
  drawn = picture ? suit : std::string_view{};
  return picture != nullptr;
}

void SuitTextureCreated(uint8_t* base, uint32_t texture, std::string_view name) {
  if (name != kCanvas) return;
  std::lock_guard lock(mutex);
  memory = base;
  canvas = texture;
  drawn.clear();
  original.clear();
}

void SuitTextureDeleted(uint32_t texture) {
  std::lock_guard lock(mutex);
  if (texture != canvas) return;
  canvas = 0;
  drawn.clear();
}

}  // namespace ironman
