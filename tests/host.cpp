// Stands in for the game: imports the same three functions by number.
#include <windows.h>
#include <xinput.h>
#include <cstdio>

int main() {
  XINPUT_STATE state{};
  XINPUT_CAPABILITIES capabilities{};
  XINPUT_VIBRATION vibration{};
  const DWORD a = XInputGetState(0, &state);
  const DWORD b = XInputGetCapabilities(0, 0, &capabilities);
  const DWORD c = XInputSetState(0, &vibration);
  FILE *out = std::fopen("host.txt", "w");
  std::fprintf(out, "%lu %lu %lu\n", a, b, c);
  std::fclose(out);
  return 42;
}
