#pragma once

#include "../engine.hpp"

#include <cstdint>
#include <string_view>

namespace dvar {
// Standard IW/Treyarch dvar protection flags.
constexpr uint32_t flag_archive = 0x01;
constexpr uint32_t flag_latch = 0x10;
constexpr uint32_t flag_init = 0x20;
constexpr uint32_t flag_rom = 0x40;
constexpr uint32_t flag_cheat = 0x80;

engine::setting *find(std::string_view name);

engine::setting *register_bool(const char *name, bool value, uint32_t flags, const char *description);
engine::setting *register_int(const char *name, int value, int min, int max, uint32_t flags, const char *description);
engine::setting *register_float(const char *name, float value, float min, float max, uint32_t flags,
                                const char *description);

// Removes write/cheat/ROM protection flags from a dvar.
bool unlock(std::string_view name);

// Direct typed updates (validate against the dvar's registered range; work even before CRT init).
bool set_bool(std::string_view name, bool value);
bool set_int(std::string_view name, int value);
bool set_float(std::string_view name, float value);
bool set_from_string(std::string_view name, std::string_view text);
} // namespace dvar
