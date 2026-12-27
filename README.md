# bo1-client

A community client for Call of Duty: Black Ops (singleplayer/zombies `BlackOps.exe` and multiplayer `BlackOpsMP.exe`), in the spirit of BOIII.
It loads via a BOIII-style standalone launcher (`bo1-client.exe` + `bo1-client.dll`) or drop-in `XINPUT1_3.dll`, recognises both SP/ZM and MP builds, uses a BOIII-style component loader with IAT and engine hooks, provides a main-thread scheduler, store-API interface layer (19 imports), dvar manager (`client_set`, `client_unlock`), external console window (`client_info`, `client_settings`, `client_commands`, `client_quit`), plaintext RawFile GSC custom script loader (`gsc_list`, `gsc_clear_cache` with RFC-1950 zlib packing), direct-connect / OOB networking (`client_connect`, `client_reconnect`, `client_getinfo`, `client_getstatus`, `client_rcon`), dedicated server support (`client_map_rotate`, `client_server_status`, `client_heartbeat`), server list & browser (`servers_refresh`, `servers_list`, `servers_join`, `servers_add`, `servers_remove`, `servers_master`, `servers_browser`), friends & parties (`friends_*`, `party_*` with ready-up, follow-the-leader, and return-to-lobby), and an in-process Demonware online services stand-in (`dw_status`, `dw_storage`, virtual Auth/Lobby/STUN servers over split `WSOCK32.dll`/`WS2_32.dll` IAT hooks with local profile & stats persistence in `bo1-client/storage/`).
What is possible: [docs/feasibility.md](docs/feasibility.md).

## How it works

Two launch modes are supported (both leave all game files untouched):

1. **BOIII-style standalone launcher (recommended):** run `bo1-client.exe -sp` (or `-zm`) for `BlackOps.exe` or `bo1-client.exe -mp` for `BlackOpsMP.exe`. It starts the game suspended (`CREATE_SUSPENDED`), injects `bo1-client.dll` *before* the entry point runs (patching all IAT imports before a single game instruction executes), and then resumes the game.
2. **Drop-in `XINPUT1_3.dll` proxy:** place `XINPUT1_3.dll` next to the game's exe and forward controller calls to the system's copy (on Linux, add `WINEDLLOVERRIDES="xinput1_3=n,b" %command%`).

Like BOIII, subsystems are modular components (`src/loader/`, `src/utils/`, `src/component/`, `src/demonware/`) with `post_start`, `load_import`, `post_load`, `post_unpack`, and `pre_destroy` lifecycle hooks. To remove the client, delete `bo1-client.exe` and `bo1-client.dll` (or `XINPUT1_3.dll`).

## Rules

- The client contains no game files.
- Builds are recognised by PE header values, and engine code is located by cross-build patterns, never file hashes.
- No code from leaked sources or closed clients.
- **No code copied from BOIII while the ownership check is meant to be closed.** BOIII is GPL-3.0; only its architectural ideas are used.

## Ownership check

`src/ownership.cpp` is a placeholder (`not_checked`). The real check is designed to live in a separate, closed module verified server-side on connect.

## Building and testing

    ./build.sh          # build/bo1-client.exe, build/bo1-client.dll, and build/XINPUT1_3.dll (32-bit)
    tests/run.sh        # runs proxy + launcher pre-entry injection tests under Wine; never starts the game
    BO1_CLIENT_LAUNCH=1 BO1_CLIENT_SELFTEST=1 tests/real.sh BlackOps.exe    # runs all 74 selftests on SP/ZM
    BO1_CLIENT_LAUNCH=1 BO1_CLIENT_SELFTEST=1 tests/real.sh BlackOpsMP.exe  # runs all 74 selftests on MP

Launcher options (`bo1-client.exe`):

    bo1-client.exe -sp                     # launch BlackOps.exe (SP + Zombies)
    bo1-client.exe -zm                     # alias for -sp (BlackOps.exe)
    bo1-client.exe -mp                     # launch BlackOpsMP.exe (default)
    bo1-client.exe -mp -dedicated          # launch MP dedicated server (+set dedicated 2)
    bo1-client.exe -mp -dedicated -port 3074 -config dedicated.cfg
    bo1-client.exe -sp -dir <game_folder>  # launch from a specific game folder
    bo1-client.exe -mp -noconsole          # skip external console window
    bo1-client.exe -mp -realsteam          # pass store API calls through to the original DLL

It writes `bo1-client.log` next to the exe.

## Steps

1. [x] Load with the game, recognise both SP/ZM and MP builds, write a log
2. [ ] Console: BOIII-style component loader, scheduler, dvar manager (`dvar_t` 0x70 layout), external console window, `Sys_Print` output hook, and client commands verified on both exes; still to do: confirm in a live running game
3. [ ] Load custom scripts (GSC) from a folder: `DB_FindXAssetHeader(ASSET_TYPE_RAWFILE=0x24)` hooks (13 SP / 11 MP sites), clean-room RFC-1950 zlib RawFile packer for plaintext `.gsc`/`.csc`, `Scr_StartGameType` auto-loader, and `gsc_list` / `gsc_clear_cache`; still to do: confirm in a live match
4. [ ] Connect to a server by address: `CL_Connect_f`, `NET_StringToAdr`, `NET_OutOfBandPrint`, `CL_ConnectionlessPacket`, and `SVC_ConnectionlessPacket` found & hooked across SP and MP (16-byte `netadr_t`, default port `3074`); still to do: confirm joining a live server
5. [ ] Dedicated server: `-dedicated` / `-port` / `-config`, `com_dedicated` setup, `map_rotate` (`sv_mapRotation` parser/cycler), `dedicated.cfg` auto-exec, `rcon` password auth, `getinfo` replies, heartbeats, and `ownership::verify_ticket` connect gate; still to do: confirm hosting a live match
6. [ ] Stand-in for the online services: in-process BOIII-style Demonware stack over split `WSOCK32.dll`/`WS2_32.dll` IAT hooks (`cod7-steam-auth`, `cod7-pc-live.lsg`, `cod7-stun.*`), clean-room MD5/SHA-1/SHA-256/HMAC-SHA1/3DES-CBC, Auth/Lobby/STUN servers, local disk `bdStorage` & `bdProfiles`, and core services; still to do: confirm live login/profile flow in-game
7. [ ] Server list and browser: master-server `getservers`/`getserversResponse` binary protocol, `getinfo`/`infoResponse` probing, persisted `favorites.txt`, `servers_*` commands, and Win32 browser window; still to do: confirm refreshing & joining live servers in-game
8. [ ] Friends and parties: persisted `friends.txt`, store-API friends vtable integration, `friendPing`/`friendPong` presence, `party_*` ready-up, follow-the-leader, and return-to-lobby; still to do: confirm multi-client party flow in a live game
9. [ ] Installing and updating from Pluto Launcher

## Known builds

| Program | Built | Timestamp | Image size |
|---|---|---|---|
| `BlackOps.exe` (SP/Zombies) | 1 September 2011 | `0x4e601011` | `0x4277000` |
| `BlackOpsMP.exe` (MP) | 3 November 2011 | `0x4eb1e843` | `0x4fd4000` |
