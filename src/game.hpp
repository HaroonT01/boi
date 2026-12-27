#pragma once

#include <cstdint>

namespace game {
enum class mode { unknown, singleplayer, multiplayer };

struct build {
  mode which;
  const char *name;
  uint32_t timestamp;
  uint32_t size_of_image;
};

// Looks at the PE header of the running exe (never its file hash).
const build &identify();
} // namespace game
