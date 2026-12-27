#!/bin/bash
# Starts a real BO1 executable under Wine from a staging directory so ~/bo1_game_files is untouched.
#   tests/real.sh BlackOps.exe [seconds]
#   BO1_CLIENT_LAUNCH=1 BO1_CLIENT_SELFTEST=1 tests/real.sh BlackOpsMP.exe 30
set -uo pipefail
cd "$(dirname "$0")/.."
GAME=${GAME:-$HOME/bo1_game_files} EXE=$1 SECONDS_MAX=${2:-60}
. "$HOME/waw/scripts/rounds/wine_env.sh"
export WINEDLLOVERRIDES="$WINEDLLOVERRIDES;xinput1_3=n,b" WINEPREFIX=$PWD/build/prefix GUARD_MEM=5000
[ -f "$WINEPREFIX/drive_c/windows/syswow64/zlib1.dll" ] || new_prefix "$WINEPREFIX"
export WINEDEBUG=${TRACE:--all}
dir=$PWD/build/real-${EXE%.exe}
rm -rf "$dir"; mkdir -p "$dir"
cp "$GAME/$EXE" "$GAME"/binkw32.dll "$GAME"/localization*.txt "$dir/"
for link in main zone redist; do [ -e "$GAME/$link" ] && ln -s "$GAME/$link" "$dir/$link"; done
# Copy steam_api.dll if present next to BO1 or from bo2_game_files for Wine loader resolution
if [ -f "$GAME/steam_api.dll" ]; then
  cp "$GAME/steam_api.dll" "$dir/"
elif [ -f "$HOME/bo2_game_files/steam_api.dll" ]; then
  cp "$HOME/bo2_game_files/steam_api.dll" "$dir/"
fi
cd "$dir"
if [ -n "${BO1_CLIENT_LAUNCH:-}" ]; then
  cp "$OLDPWD/build/bo1-client.exe" "$OLDPWD/build/bo1-client.dll" "$dir/"
  export WINEDLLOVERRIDES="${WINEDLLOVERRIDES//;xinput1_3=n,b/}"
  MODE_FLAG="-mp"; [ "$EXE" = "BlackOps.exe" ] && MODE_FLAG="-sp"
  guarded report.json "$SECONDS_MAX" bash -c '
    "$0" ./bo1-client.exe "$1" > out.txt 2>&1 & pid=$!
    for i in $(seq 1 12); do sleep 1; kill -0 $pid 2>/dev/null || break
      xwininfo -root -tree 2>/dev/null | grep -E "\"[^\"]+\"" > windows.txt; done
    wait $pid' "$WINE" "$MODE_FLAG" > guard.txt 2>&1
else
  cp "$OLDPWD/build/XINPUT1_3.dll" "$dir/"
  guarded report.json "$SECONDS_MAX" bash -c '
    "$0" "./$1" > out.txt 2>&1 & pid=$!
    for i in $(seq 1 12); do sleep 1; kill -0 $pid 2>/dev/null || break
      xwininfo -root -tree 2>/dev/null | grep -E "\"[^\"]+\"" > windows.txt; done
    wait $pid' "$WINE" "$EXE" > guard.txt 2>&1
fi
python3 -c 'import json; d=json.load(open("report.json")); print({k:d[k] for k in ("exit_code","terminated_by_guard","elapsed_s","peak_tagged_mem_mb")})'
echo "--- client log"; cat bo1-client.log 2>/dev/null || echo "(none: the library was not loaded)"
[ -n "${BO1_CLIENT_SELFTEST:-}" ] && exit "$(python3 -c 'import json; print(0 if json.load(open("report.json"))["exit_code"] == 43 else 1)')"
echo "--- windows"; cat windows.txt 2>/dev/null
echo "--- wine"; tail -40 out.txt
echo "--- files made"; find . -newer "$EXE" -type f | head -20
