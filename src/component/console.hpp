#pragma once

#include "../engine.hpp"

#include <string_view>

namespace console {
bool add(const char *name, void (*function)());
int argument_count();
const char *argument(int index);
void run(const char *text);
void enqueue(std::string_view text);
engine::setting *find_setting(std::string_view name);
void add_client_commands();
} // namespace console
