#pragma once

#include "component_interface.hpp"

#include <memory>
#include <string_view>

namespace loader {
namespace detail {
void register_component(std::unique_ptr<component_interface> component);
} // namespace detail

template <typename T>
struct installer {
  installer() { detail::register_component(std::make_unique<T>()); }
};

// Lifecycle entry points driven by the DLL loader and post-unpack trigger.
void post_start();
void install_imports();
void post_load();
void post_unpack();
void pre_destroy();

bool unpacked();
void *resolve_import(std::string_view library, std::string_view function);
} // namespace loader

#define REGISTER_COMPONENT(cls)                                                                                        \
  namespace {                                                                                                          \
  const ::loader::installer<cls> component_installer_##cls{};                                                          \
  }
