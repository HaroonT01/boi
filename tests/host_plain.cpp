// Plain stand-in program with NO XINPUT1_3.dll import: proves the standalone
// launcher (bo2-client.exe) injects bo1-client.dll before main() executes.
#include <windows.h>

#include <cstdio>

int main() {
  const bool loaded = GetModuleHandleW(L"bo1-client.dll") != nullptr;
  FILE *out = std::fopen("host_launcher.txt", "w");
  if (out) {
    std::fprintf(out, "loaded=%d\n", loaded ? 1 : 0);
    std::fclose(out);
  }
  return loaded ? 42 : 99;
}
