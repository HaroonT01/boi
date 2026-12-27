#include "component_loader.hpp"

#include "../engine.hpp"
#include "../log.hpp"
#include "../utils/hook.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace loader {
namespace {
std::vector<std::unique_ptr<component_interface>> &registry() {
  static std::vector<std::unique_ptr<component_interface>> components;
  return components;
}

std::atomic<bool> is_unpacked{false};
std::once_flag unpack_once;
bool sorted = false;

void ensure_sorted() {
  if (sorted) {
    return;
  }
  auto &list = registry();
  std::stable_sort(list.begin(), list.end(), [](const auto &a, const auto &b) {
    return static_cast<int>(a->get_priority()) > static_cast<int>(b->get_priority());
  });
  sorted = true;
}
} // namespace

namespace detail {
void register_component(std::unique_ptr<component_interface> component) { registry().push_back(std::move(component)); }
} // namespace detail

void post_start() {
  ensure_sorted();
  for (auto &component : registry()) {
    if (component->is_supported()) {
      component->post_start();
    }
  }
}

void *resolve_import(const std::string_view library, const std::string_view function) {
  ensure_sorted();
  for (auto &component : registry()) {
    if (!component->is_supported()) {
      continue;
    }
    if (void *replacement = component->load_import(library, function)) {
      return replacement;
    }
  }
  return nullptr;
}

void install_imports() {
  const int patched = hook::patch_imports(resolve_import);
  logging::write("[loader] patched %d game imports", patched);
}

void post_load() {
  ensure_sorted();
  for (auto &component : registry()) {
    if (component->is_supported()) {
      component->post_load();
    }
  }
}

void post_unpack() {
  std::call_once(unpack_once, [] {
    const engine::parts &parts = engine::rescan();
    logging::write("[engine] post-unpack: %s (com_frame=%#x, sys_print=%#x, gsc=%s/%zu, net=%s, ded=%s)",
                   parts.complete() ? "all parts found" : "some parts missing",
                   static_cast<unsigned>(parts.com_frame_call),
                   static_cast<unsigned>(reinterpret_cast<uintptr_t>(parts.sys_print)),
                   parts.gsc_complete() ? "ready" : "missing", parts.rawfile_asset_calls.size(),
                   parts.network_complete() ? "ready" : "missing",
                   parts.dedicated_complete() ? "ready" : "n/a");
    ensure_sorted();
    logging::write("[loader] running post_unpack for %zu components", registry().size());
    for (auto &component : registry()) {
      if (component->is_supported()) {
        component->post_unpack();
      }
    }
    is_unpacked.store(true, std::memory_order_release);
  });
}

void pre_destroy() {
  ensure_sorted();
  auto &list = registry();
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    if ((*it)->is_supported()) {
      (*it)->pre_destroy();
    }
  }
}

bool unpacked() { return is_unpacked.load(std::memory_order_acquire); }
} // namespace loader
