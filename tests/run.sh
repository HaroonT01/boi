#!/bin/bash
# Runs bo1-client inside stand-in programs under Wine. Never starts the game.
set -uo pipefail
cd "$(dirname "$0")/.."
./build.sh tests || exit 1
. "$HOME/waw/scripts/rounds/wine_env.sh"
export WINEDLLOVERRIDES="$WINEDLLOVERRIDES;xinput1_3=n,b"
export WINEPREFIX=$PWD/build/prefix
if [ ! -f "$WINEPREFIX/system.reg" ]; then
  new_prefix "$WINEPREFIX"
  guarded build/wineboot.json 180 "$WINE" wineboot --init >/dev/null 2>&1
fi
failed=0
check() { # name, expected text in the log, [timestamp, size]
  local dir=build/run-$1
  rm -rf "$dir"; mkdir -p "$dir"
  cp build/XINPUT1_3.dll "$dir/"
  if [ $# -gt 2 ]; then python3 -I tests/pe.py stamp build/host.exe "$dir/host.exe" "$3" "$4"
  else cp build/host.exe "$dir/"; fi
  (cd "$dir" && guarded "report.json" 60 "$WINE" ./host.exe >/dev/null 2>&1)
  local code
  code=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["exit_code"])' "$dir/report.json")
  if [ "$code" = 42 ] && grep -qF "$2" "$dir/bo1-client.log" && grep -q "using the system's" "$dir/bo1-client.log" \
    && [ "$(tr -d '\r' < "$dir/host.txt")" = "1167 1167 1167" ]; then echo "ok    $1"
  else echo "FAIL  $1 (exit $code)"; cat "$dir/bo1-client.log" "$dir/host.txt" 2>/dev/null; failed=1; fi
}
check unknown "not a known build"
check singleplayer "running in: Black Ops singleplayer/zombies" 0x4e601011 0x4277000
check multiplayer "running in: Black Ops multiplayer" 0x4eb1e843 0x4fd4000

ldir=build/run-launcher
rm -rf "$ldir"; mkdir -p "$ldir"
cp build/bo1-client.exe build/bo1-client.dll build/host_plain.exe "$ldir/"
(cd "$ldir" && WINEDLLOVERRIDES="${WINEDLLOVERRIDES//;xinput1_3=n,b/}" guarded "report.json" 60 \
  "$WINE" ./bo1-client.exe -exe host_plain.exe >/dev/null 2>&1)
lcode=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["exit_code"])' "$ldir/report.json")
if [ "$lcode" = 42 ] && grep -qF "not a known build" "$ldir/bo1-client.log" \
  && [ "$(tr -d '\r' < "$ldir/host_launcher.txt" 2>/dev/null)" = "loaded=1" ]; then
  echo "ok    launcher"
else
  echo "FAIL  launcher (exit $lcode)"; cat "$ldir/bo1-client.log" "$ldir/host_launcher.txt" 2>/dev/null; failed=1
fi
exit $failed
