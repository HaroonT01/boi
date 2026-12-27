// Minimal clean-room stub DLL exporting the 19 store API symbols statically imported by
// BlackOps.exe and BlackOpsMP.exe so the Windows loader can start the process standalone;
// bo1-client.dll patches all 19 IAT entries before WinMain executes.
#include <windows.h>

extern "C" {
bool SteamAPI_Init() { return true; }
void SteamAPI_Shutdown() {}
bool SteamAPI_RestartAppIfNecessary(unsigned int) { return false; }
void SteamAPI_RunCallbacks() {}
void SteamAPI_RegisterCallback(void *, int) {}
void SteamAPI_UnregisterCallback(void *) {}
void SteamAPI_RegisterCallResult(void *, unsigned long long) {}
void SteamAPI_UnregisterCallResult(void *, unsigned long long) {}
void *SteamUser() { return nullptr; }
void *SteamFriends() { return nullptr; }
void *SteamUtils() { return nullptr; }
void *SteamApps() { return nullptr; }
void *SteamUserStats() { return nullptr; }
void *SteamNetworking() { return nullptr; }
bool SteamGameServer_Init(unsigned int, unsigned short, unsigned short, unsigned short, unsigned short, int,
                          const char *, const char *) {
  return true;
}
void SteamGameServer_Shutdown() {}
void SteamGameServer_RunCallbacks() {}
void *SteamGameServer() { return nullptr; }
void *SteamMasterServerUpdater() { return nullptr; }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
