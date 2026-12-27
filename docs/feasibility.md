# What is possible (BO1)

Checked on 27 December 2026 with `BlackOps.exe` (SP/Zombies) and `BlackOpsMP.exe` (Multiplayer), by reading them and running tests under Wine.

## Shown to work

- The standalone BOIII-style launcher (`bo1-client.exe -sp` / `-zm` / `-mp`) starts `BlackOps.exe` and `BlackOpsMP.exe` suspended, injects `bo1-client.dll` before the entry point runs, patches 33 IAT imports across the store API (19 imports), split Winsock (`WSOCK32.dll` + `WS2_32.dll`), and diagnostics, and resumes cleanly.
- Drop-in `XINPUT1_3.dll` proxy mode also loads and forwards controller calls cleanly.
- Cross-build pattern scanning finds all core engine functions uniquely in both `BlackOps.exe` and `BlackOpsMP.exe`:
  - Dvars & commands: `Dvar_RegisterBool`, `Dvar_RegisterInt`, `Dvar_RegisterFloat`, `s_dvars` / `s_dvarCount` (`sizeof(dvar_t) == 0x70`, `boolean=0`, `decimal=1`, `integer=5`, `string=7`), `Cmd_AddCommandInternal`, `cmd_functions`, `Cmd_ExecuteSingleCommand`, `Cbuf_AddText`, `Sys_GetValue`, `g_mainThreadId`.
  - Main loop & output: `WinMain` `Com_Frame` call site, `Sys_Print` & `Conbuf_AppendText`.
  - GSC / RawFile assets: `DB_FindXAssetHeader`, all `ASSET_TYPE_RAWFILE (0x24)` lookup call sites (13 in SP, 11 in MP), `Scr_LoadScript`, `Scr_GetFunctionHandle` (3-arg BO1 ABI), `Scr_ExecThread`, `Scr_FreeThread` (BO1 `(tid, inst)` ABI), and `Scr_StartGameType` (MP).
  - Networking: 16-byte `netadr_t` (default port `3074`), `CL_Connect_f`, `NET_StringToAdr`, `NET_OutOfBandPrint`, `CL_ConnectionlessPacket` (BO1 register ABI `eax=localClientNum`, 1 caller SP / 2 callers MP), `SVC_ConnectionlessPacket` (1 caller each).
  - Dedicated server: `com_dedicated` dvar pointer (MP), `map_rotate` / `sv_mapRotation`.
- Pre-entry selftests (`BO1_CLIENT_LAUNCH=1 BO1_CLIENT_SELFTEST=1 tests/real.sh BlackOps.exe` and `BlackOpsMP.exe`) verify all 74 checks across engine commands/dvars, IAT hooks, scheduler, BO1 plaintext RawFile GSC + RFC-1950 zlib packing, Demonware crypto + Auth/Lobby/STUN + local `bdStorage`/`bdProfiles`, OOB networking, dedicated rotation/rcon/ownership gate, server list/favorites, and friends/parties (ready-up, follow-the-leader, return-to-lobby).
- Both `BlackOps.exe` and `BlackOpsMP.exe` have completely unpacked `.text` sections (no `.conceal` and no `.bind`), and `WS2_32.dll #10` (`ioctlsocket`) is mapped per-DLL separately from `WS2_32.dll #12` (`inet_ntoa`).

## Not shown yet

- Reaching the in-game menus and live matches without the store client running: live launch testing confirmed both binaries contain store CEG runtime checks (`BlackOpsMP.exe` calls `ExitProcess(0)` with sentinel return address `0x8000dead`; `BlackOps.exe` creates a `*.STEAMSTART` marker and blocks). Launching live therefore requires an owned copy with the store client running (pass `-realsteam` to keep the real store API active).
- Live multi-client dedicated server hosting, server browser refresh, and multi-client party sessions.

## Judgement per feature

| Feature | Judgement |
|---|---|
| Console, commands, settings | Works on both exes (`dvar_t` `0x70` layout verified); to confirm in a live game |
| Custom GSC scripts | Plaintext `.gsc`/`.csc` RawFile override & RFC-1950 zlib packing verified on SP & MP; to confirm in a live match |
| Direct connect & OOB | 16-byte `netadr_t`, default port `3074`, and client/server OOB hooks verified on SP & MP; to confirm on a live server |
| Online services stand-in | In-process Demonware stack over split `WSOCK32.dll`/`WS2_32.dll` IAT hooks (`cod7-*` hosts) self-tested end-to-end; to confirm live login/profiles |
| Dedicated server | `com_dedicated`, `sv_mapRotation` rotation, `rcon` auth, `getinfo`, heartbeats, and `ownership::verify_ticket` connect gate self-tested; to confirm hosting live |
| Server list, friends, parties | Master `getserversResponse`, favorites, Win32 browser, `friends.txt`, store-API friends vtable, and party ready-up / follow-the-leader / return-to-lobby self-tested on SP & MP; multi-client flow to confirm live |
