#include "dvar.hpp"

#include "../game.hpp"
#include "../loader/component_loader.hpp"
#include "../log.hpp"
#include "command.hpp"

#include <cstdlib>
#include <cstring>
#include <string>

namespace dvar {
namespace {
struct int_range {
  int min;
  int max;
};

struct float_range {
  float min;
  float max;
};

int_range read_int_range(const engine::setting &s) {
  int_range r{};
  std::memcpy(&r, s.range.size, sizeof(r));
  return r;
}

float_range read_float_range(const engine::setting &s) {
  float_range r{};
  std::memcpy(&r, s.range.size, sizeof(r));
  return r;
}

class component final : public loader::component_interface {
public:
  loader::priority get_priority() const override { return loader::priority::normal; }
  bool is_supported() const override { return game::identify().which != game::mode::unknown; }

  void post_unpack() override {
    command::add("client_set", [](const command::params &args) {
      if (args.size() < 3) {
        logging::write("[dvar] usage: client_set <name> <value>");
        return;
      }
      const std::string_view name = args.get(1);
      const std::string value = args.join(2);
      unlock(name);
      if (set_from_string(name, value)) {
        logging::write("[dvar] set %.*s = %s", static_cast<int>(name.size()), name.data(), value.c_str());
      } else {
        logging::write("[dvar] failed to set %.*s to %s", static_cast<int>(name.size()), name.data(), value.c_str());
      }
    });

    command::add("client_unlock", [](const command::params &args) {
      if (args.size() < 2) {
        logging::write("[dvar] usage: client_unlock <name>");
        return;
      }
      const std::string_view name = args.get(1);
      if (unlock(name)) {
        logging::write("[dvar] unlocked %.*s", static_cast<int>(name.size()), name.data());
      } else {
        logging::write("[dvar] dvar not found: %.*s", static_cast<int>(name.size()), name.data());
      }
    });
  }
};
} // namespace

engine::setting *find(const std::string_view name) {
  const engine::parts &parts = engine::find();
  if (!parts.settings || !parts.setting_count) {
    return nullptr;
  }
  for (int i = 0; i < *parts.setting_count; ++i) {
    if (parts.settings[i] && parts.settings[i]->name && name == parts.settings[i]->name) {
      return parts.settings[i];
    }
  }
  return nullptr;
}

engine::setting *register_bool(const char *name, const bool value, const uint32_t flags, const char *description) {
  const engine::parts &parts = engine::find();
  return parts.register_bool ? parts.register_bool(name, value, flags, description) : nullptr;
}

engine::setting *register_int(const char *name, const int value, const int min, const int max, const uint32_t flags,
                              const char *description) {
  const engine::parts &parts = engine::find();
  return parts.register_int ? parts.register_int(name, value, min, max, flags, description) : nullptr;
}

engine::setting *register_float(const char *name, const float value, const float min, const float max,
                                const uint32_t flags, const char *description) {
  const engine::parts &parts = engine::find();
  return parts.register_float ? parts.register_float(name, value, min, max, flags, description) : nullptr;
}

bool unlock(const std::string_view name) {
  engine::setting *s = find(name);
  if (!s) {
    return false;
  }
  s->flags &= ~(flag_cheat | flag_rom | flag_init);
  return true;
}

bool set_bool(const std::string_view name, const bool value) {
  engine::setting *s = find(name);
  if (!s || s->type != engine::setting_type::boolean) {
    return false;
  }
  s->current.boolean = value;
  s->latched.boolean = value;
  s->modified = true;
  return true;
}

bool set_int(const std::string_view name, const int value) {
  engine::setting *s = find(name);
  if (!s || s->type != engine::setting_type::integer) {
    return false;
  }
  const int_range r = read_int_range(*s);
  if (r.min <= r.max && (value < r.min || value > r.max)) {
    return false;
  }
  s->current.integer = value;
  s->latched.integer = value;
  s->modified = true;
  return true;
}

bool set_float(const std::string_view name, const float value) {
  engine::setting *s = find(name);
  if (!s || s->type != engine::setting_type::decimal) {
    return false;
  }
  const float_range r = read_float_range(*s);
  if (r.min <= r.max && (value < r.min || value > r.max)) {
    return false;
  }
  s->current.decimal = value;
  s->latched.decimal = value;
  s->modified = true;
  return true;
}

bool set_from_string(const std::string_view name, const std::string_view text) {
  engine::setting *s = find(name);
  if (!s || text.empty()) {
    return false;
  }
  const std::string copy(text);
  char *end = nullptr;
  switch (s->type) {
  case engine::setting_type::boolean: {
    if (copy == "1" || copy == "true" || copy == "on") {
      return set_bool(name, true);
    }
    if (copy == "0" || copy == "false" || copy == "off") {
      return set_bool(name, false);
    }
    return false;
  }
  case engine::setting_type::integer: {
    const long val = std::strtol(copy.c_str(), &end, 10);
    if (end == copy.c_str() || *end != '\0') {
      return false;
    }
    return set_int(name, static_cast<int>(val));
  }
  case engine::setting_type::decimal: {
    const float val = std::strtof(copy.c_str(), &end);
    if (end == copy.c_str() || *end != '\0') {
      return false;
    }
    return set_float(name, val);
  }
  case engine::setting_type::string:
    return false;
  }
  return false;
}

REGISTER_COMPONENT(component)
} // namespace dvar
