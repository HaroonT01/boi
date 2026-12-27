#pragma once

#include <cstdint>
#include <string_view>

namespace loader {
enum class priority : int {
  min = 0,
  normal = 100,
  console = 200,
  scheduler = 300,
  steam = 400,
  max = 500,
};

// Modular lifecycle interface inspired by BOIII's component model.
// Each subsystem implements only the phases it needs.
class component_interface {
public:
  virtual ~component_interface() = default;

  virtual priority get_priority() const { return priority::normal; }
  virtual bool is_supported() const { return true; }

  // Called during DLL_PROCESS_ATTACH before IAT hooks are installed.
  virtual void post_start() {}

  // Called during DLL_PROCESS_ATTACH for each import of the game binary.
  // Return a non-null hook address to replace the IAT entry, or nullptr to leave it untouched.
  virtual void *load_import(std::string_view /*library*/, std::string_view /*function*/) { return nullptr; }

  // Called during DLL_PROCESS_ATTACH after IAT hooks are installed.
  virtual void post_load() {}

  // Called once on the game's main thread after CRT startup / before the main loop.
  virtual void post_unpack() {}

  // Called on shutdown (DLL_PROCESS_DETACH or clean exit).
  virtual void pre_destroy() {}
};
} // namespace loader
