#include "game.hpp"

#include <windows.h>

namespace game {
namespace {
constexpr build KNOWN[] = {
    {mode::singleplayer, "Black Ops singleplayer/zombies", 0x4e601011, 0x4277000},
    {mode::multiplayer, "Black Ops multiplayer", 0x4eb1e843, 0x4fd4000},
};
} // namespace

const build &identify() {
  static const build result = [] {
    const auto base = reinterpret_cast<const uint8_t *>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
    const uint32_t timestamp = nt->FileHeader.TimeDateStamp;
    const uint32_t size = nt->OptionalHeader.SizeOfImage;
    for (const build &known : KNOWN) {
      if (known.timestamp == timestamp && known.size_of_image == size) {
        return known;
      }
    }
    return build{mode::unknown, "unknown program", timestamp, size};
  }();
  return result;
}
} // namespace game
