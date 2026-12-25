#pragma once
#include <cstdint>

namespace ironman {
constexpr bool FreshStickAge(uint64_t age_ms) { return age_ms <= 250; }
}
