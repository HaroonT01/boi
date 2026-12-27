#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hook {
using import_resolver = void *(*)(std::string_view library, std::string_view function);

// Walks the main module's Import Address Table and replaces any entry for which
// resolver(dll_name, func_name) returns non-null. Returns the number of patched entries.
int patch_imports(import_resolver resolver);

// Returns the original IAT target saved before patch_imports replaced it, or nullptr.
void *original_import(std::string_view library, std::string_view function);

// Safe memory writing with VirtualProtect + FlushInstructionCache.
bool write_bytes(uintptr_t address, const void *data, size_t size);
bool nop(uintptr_t address, size_t size);

// Replaces a 5-byte relative CALL (E8) or JMP (E9) at `address` with a call/jump to `target`.
// For call(), optionally returns the previous call target in `original_target`.
bool call(uintptr_t address, void *target, uintptr_t *original_target = nullptr);
bool jump(uintptr_t address, void *target);
} // namespace hook
