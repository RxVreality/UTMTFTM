#!/bin/sh
# Installs the packed Frame download into a throwaway home folder, the way a person would, and runs the installed program
# against a simulated SteamVR (tests/fake_steamvr.cpp). It shows the program starts on this CPU, finds everything it
# needs, draws, and moves a hand end to end through the real driver. It can't show how the real SteamVR behaves.
# Usage: tests/test_frame_run.sh <UTMTFTM-*-linux-arm64.tar.gz> <folder for pictures and logs>
set -u

TAR=$(readlink -f "$1")
mkdir -p "$2"
OUT=$(readlink -f "$2")
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

fails=0
pass() { echo "ok    $1"; }
fail() { echo "FAIL  $1"; fails=$((fails + 1)); }
expect() { if eval "$2"; then pass "$1"; else fail "$1"; fi; }

export HOME="$WORK/home"
RUNTIME="$WORK/steamvr"
export UTMTFTM_STEAMVR="$RUNTIME"
export FAKE_STEAMVR_LOG="$OUT/steamvr.log"
export FAKE_STEAMVR_SHOTS="$OUT"
export FAKE_STEAMVR_APPS="$WORK/apps-list"  # whether UTMTFTM is on SteamVR's list, and starts with it
unset XDG_CONFIG_HOME XDG_DATA_HOME
rm -f "$FAKE_STEAMVR_LOG"
APP="$HOME/.local/share/UTMTFTM/app"
DATA="$HOME/.local/share/UTMTFTM"

mkdir -p "$RUNTIME/bin/linuxarm64" "$HOME/.config/openvr" "$WORK/unpack"
cp "$ROOT/dist/fake_steamvr/vrclient.so" "$RUNTIME/bin/linuxarm64/"
cat > "$RUNTIME/bin/linuxarm64/vrpathreg" <<'EOF'
#!/bin/sh
echo "vrpathreg $*" >> "$FAKE_STEAMVR_LOG"
EOF
chmod +x "$RUNTIME/bin/linuxarm64/vrpathreg"
cat > "$HOME/.config/openvr/openvrpaths.vrpath" <<EOF
{"config":["$WORK/config"],"external_drivers":null,"jsonid":"vrpathreg","log":["$WORK/logs"],"runtime":["$RUNTIME"],"version":1}
EOF
mkdir -p "$WORK/config" "$WORK/logs"
tar xzf "$TAR" -C "$WORK/unpack"

# On a Frame this uses the headset's own OpenVR loader, which reads the file above, the way the installed program will.
# Anywhere else there's only the SDK's copy, which ignores that file (it looks in /data/work) but listens to these.
if [ ! -e /opt/steamvr/bin/linuxarm64/libopenvr_api.so ]; then
  export LD_LIBRARY_PATH="$ROOT/dist"
  export VR_OVERRIDE="$RUNTIME" VR_CONFIG_PATH="$WORK/config" VR_LOG_PATH="$WORK/logs"
fi

echo "--- installing"
sh "$WORK/unpack/UTMTFTM/install.sh" --no-restart
expect "install.sh finishes without an error" "[ $? -eq 0 ]"
expect "the program is installed and can run" "[ -x '$APP/utmtftm' ]"
expect "the driver is installed where SteamVR looks" "[ -x '$APP/driver/bin/linuxarm64/driver_utmtftm.so' ]"
expect "the driver's manifest is beside its bin folder" "[ -f '$APP/driver/driver.vrdrivermanifest' ]"
expect "the fonts are installed" "[ -f '$APP/fonts/Barlow-Regular.ttf' ] && [ -f '$APP/fonts/Barlow-SemiBold.ttf' ]"
expect "the + menu entry is installed" "grep -q 'Exec=$APP/open-utmtftm.sh' '$HOME/.local/share/applications/utmtftm.desktop'"
expect "no placeholder is left in the manifest" "! grep -q '@APP@' '$APP/utmtftm.vrmanifest'"
expect "the driver was added with vrpathreg" "grep -q 'vrpathreg adddriver $APP/driver' '$FAKE_STEAMVR_LOG'"
expect "the manifest was added to SteamVR" "grep -q 'AddApplicationManifest $APP/utmtftm.vrmanifest' '$FAKE_STEAMVR_LOG'"
expect "it was set to start with SteamVR" "grep -q 'SetApplicationAutoLaunch utmtftm.overlay 1' '$FAKE_STEAMVR_LOG' && grep -q 1 '$FAKE_STEAMVR_APPS'"

echo "--- the add-on switched off"
: > "$FAKE_STEAMVR_LOG"
FAKE_STEAMVR_SCENARIO=addon_off timeout 30 "$APP/utmtftm" 2>/dev/null
expect "it leaves by itself" "[ $? -eq 0 ]"
expect "it shows nothing in the dashboard" "! grep -q CreateDashboardOverlay '$FAKE_STEAMVR_LOG'"

echo "--- placing a hand"
: > "$FAKE_STEAMVR_LOG"
FAKE_STEAMVR_SCENARIO=place timeout 60 "$APP/utmtftm" 2>"$OUT/stderr-place.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/place.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "it says the add-on is running" "grep -q 'driver add-on is running' '$DATA/utmtftm.log'"
expect "it says it closed" "grep -q 'UTMTFTM closed' '$DATA/utmtftm.log'"
expect "the driver took the hook" "grep -q 'IVRServerDriverHost_006: hooked' '$DATA/driver.log'"
expect "the offset was saved for the game" "grep -q 'steam.app.12345' '$DATA/profiles.json' && grep -q '\"override_global\" : true' '$DATA/profiles.json'"
cp "$DATA/utmtftm.log" "$OUT/utmtftm-place.log"
cp "$DATA/driver.log" "$OUT/driver-place.log"
cp "$DATA/profiles.json" "$OUT/profiles.json"

echo "--- controllers the hook can't see"
: > "$FAKE_STEAMVR_LOG"
FAKE_STEAMVR_SCENARIO=bypass timeout 60 "$APP/utmtftm" 2>/dev/null
code=$?
cat "$FAKE_STEAMVR_LOG"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "it noticed, and didn't claim to be live" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"

echo "--- the bindings page"
: > "$FAKE_STEAMVR_LOG"
mkdir -p "$OUT/bindings"
FAKE_STEAMVR_SHOTS="$OUT/bindings" FAKE_STEAMVR_SCENARIO=bindings timeout 90 "$APP/utmtftm" 2>"$OUT/stderr-bindings.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/bindings.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "what's chosen is saved" "[ -f '$DATA/bindings.json' ]"
cp "$DATA/bindings.json" "$OUT/bindings.json"
rm -f "$DATA/bindings.json"

echo "--- fine adjust"
: > "$FAKE_STEAMVR_LOG"
rm -f "$DATA/profiles.json"
FAKE_STEAMVR_SCENARIO=fine timeout 90 "$APP/utmtftm" 2>"$OUT/stderr-fine.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/fine.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "the adjustment was saved for the game" "grep -q 'steam.app.12345' '$DATA/profiles.json' && grep -q '\"override_global\" : true' '$DATA/profiles.json'"

echo "--- the combos page"
: > "$FAKE_STEAMVR_LOG"
mkdir -p "$OUT/combos"
FAKE_STEAMVR_SHOTS="$OUT/combos" FAKE_STEAMVR_SCENARIO=combos timeout 90 "$APP/utmtftm" 2>"$OUT/stderr-combos.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/combos.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
rm -f "$DATA/bindings.json"

echo "--- macros"
: > "$FAKE_STEAMVR_LOG"
mkdir -p "$OUT/recorded"
FAKE_STEAMVR_SHOTS="$OUT/recorded" FAKE_STEAMVR_SCENARIO=recorded timeout 90 "$APP/utmtftm" 2>"$OUT/stderr-recorded.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/recorded.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "the combo was saved" "grep -q '\"recorded\"' '$DATA/bindings.json' && grep -q '/input/b' '$DATA/bindings.json'"
expect "the driver took the button hook" "grep -q 'IVRDriverInput_005: hooked' '$DATA/driver.log'"
rm -f "$DATA/bindings.json"

echo "--- Decaffeinate"
: > "$FAKE_STEAMVR_LOG"
rm -f "$DATA/profiles.json"  # the fine adjust run left the left hand turned 3 degrees, which this would count as shake
FAKE_STEAMVR_SCENARIO=decaf timeout 90 "$APP/utmtftm" 2>"$OUT/stderr-decaf.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/decaf.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "the step was saved for the game" "grep -q '\"decaf\" : 3' '$DATA/profiles.json'"

# Every way out, each checked to leave the driver as SteamVR quitting does (close_normal). Then the two Restart
# buttons, where the old copy starts a new one that waits for it.
export FAKE_STEAMVR_ONE_COPY="$WORK/dashboard-tab"
for how in close_normal close_page close_settings close_bar close_old restart_page restart_settings restart_signal; do
  echo "--- $how"
  : > "$FAKE_STEAMVR_LOG"
  rm -f "$DATA/profiles.json" "$FAKE_STEAMVR_ONE_COPY"
  : > "$DATA/utmtftm.log"
  mkdir -p "$OUT/$how"
  FAKE_STEAMVR_SHOTS="$OUT/$how" FAKE_STEAMVR_SCENARIO=$how timeout 60 "$APP/utmtftm" 2>"$OUT/stderr-$how.txt"
  code=$?
  want=1
  case $how in
    restart_*)
      want=2  # the old copy's result, then the new one's
      n=0
      while [ "$(grep -c '^RESULT' "$FAKE_STEAMVR_LOG")" -lt 2 ] && [ $n -lt 40 ]; do sleep 1; n=$((n + 1)); done
      n=0
      while pgrep -f "$APP/utmtftm --restarted" >/dev/null && [ $n -lt 20 ]; do sleep 1; n=$((n + 1)); done
      ;;
  esac
  cat "$FAKE_STEAMVR_LOG"
  cp "$FAKE_STEAMVR_LOG" "$OUT/$how.log"
  cp "$DATA/utmtftm.log" "$OUT/utmtftm-$how.log"
  expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
  expect "every check inside passed, in $want of $want" "[ \$(grep -c 'RESULT PASS' '$FAKE_STEAMVR_LOG') -eq $want ] && ! grep -q 'RESULT FAIL' '$FAKE_STEAMVR_LOG'"
  expect "it closed the ordinary way" "[ \$(grep -c 'UTMTFTM closed' '$DATA/utmtftm.log') -eq $want ]"
  expect "nothing of it is left running, and its tab's gone" "! pgrep -f '$APP/utmtftm' >/dev/null && [ ! -e '$FAKE_STEAMVR_ONE_COPY' ]"
done
unset FAKE_STEAMVR_ONE_COPY
grep -h 'restart:' "$OUT"/utmtftm-restart_*.log

echo "--- no stick drift on the Frame"
# 16 November: stick drift is Windows only for now. The Frame's TMR sticks don't wear, so its driver leaves them alone.
expect "the Frame's driver never looked for sticks to fix" "! grep -q 'stick drift' '$DATA/driver.log'"
expect "and the program never saved a stick check" "[ ! -e '$DATA/drift.json' ]"

echo "--- start with SteamVR"
: > "$FAKE_STEAMVR_LOG"
sh "$WORK/unpack/UTMTFTM/install.sh" --no-restart >/dev/null
expect "updating leaves it starting with SteamVR" "grep -q 1 '$FAKE_STEAMVR_APPS'"
: > "$FAKE_STEAMVR_LOG"
mkdir -p "$OUT/autostart"
FAKE_STEAMVR_SHOTS="$OUT/autostart" FAKE_STEAMVR_SCENARIO=autostart timeout 60 "$APP/utmtftm" 2>"$OUT/stderr-autostart.txt"
code=$?
cat "$FAKE_STEAMVR_LOG"
cp "$FAKE_STEAMVR_LOG" "$OUT/autostart.log"
expect "the program ran and quit cleanly (exit $code)" "[ $code -eq 0 ]"
expect "every check inside the run passed" "grep -q 'RESULT PASS' '$FAKE_STEAMVR_LOG'"
expect "it's left switched off" "grep -q 0 '$FAKE_STEAMVR_APPS'"

echo "--- updating over the top"
: > "$FAKE_STEAMVR_LOG"
sh "$WORK/unpack/UTMTFTM/install.sh" --no-restart >/dev/null
expect "installing again works" "[ $? -eq 0 ]"
expect "and leaves it switched off, as chosen" "grep -q 0 '$FAKE_STEAMVR_APPS' && ! grep -q 'SetApplicationAutoLaunch utmtftm.overlay 1' '$FAKE_STEAMVR_LOG'"
expect "installing again keeps saved offsets" "grep -q 'steam.app.12345' '$DATA/profiles.json'"

echo "--- removing"
: > "$FAKE_STEAMVR_LOG"
sh "$APP/uninstall.sh" --no-restart
expect "uninstall.sh finishes without an error" "[ $? -eq 0 ]"
expect "the driver was removed with vrpathreg" "grep -q 'vrpathreg removedriver $APP/driver' '$FAKE_STEAMVR_LOG'"
expect "the manifest was removed from SteamVR" "grep -q 'RemoveApplicationManifest $APP/utmtftm.vrmanifest' '$FAKE_STEAMVR_LOG'"
expect "the program's gone" "[ ! -e '$APP' ]"
expect "the + menu entry's gone" "[ ! -e '$HOME/.local/share/applications/utmtftm.desktop' ]"
expect "saved offsets stay by default" "[ -f '$DATA/profiles.json' ]"

sh "$WORK/unpack/UTMTFTM/install.sh" --no-restart >/dev/null
expect "a fresh install starts with SteamVR again" "grep -q 1 '$FAKE_STEAMVR_APPS'"
sh "$APP/uninstall.sh" --no-restart --purge >/dev/null
expect "--purge removes the saved offsets too" "[ ! -e '$DATA' ]"

# The one-line installer, with GitHub swapped for a local folder.
FROM=$(dirname "$TAR")
if [ -f "$FROM/install-frame.sh" ]; then
  echo "--- the one-line installer"
  NAME=$(basename "$TAR")
  mkdir -p "$WORK/bad"
  cp "$TAR" "$WORK/bad/"
  echo "0000000000000000000000000000000000000000000000000000000000000000  $NAME" > "$WORK/bad/$NAME.sha256"
  sed "s|^BASE=.*|BASE=file://$WORK/bad|" "$FROM/install-frame.sh" > "$WORK/install-bad.sh"
  sh "$WORK/install-bad.sh" --no-restart >/dev/null 2>&1
  expect "it refuses a download that doesn't match its checksum" "[ $? -ne 0 ] && [ ! -e '$APP' ]"
  sed "s|^BASE=.*|BASE=file://$FROM|" "$FROM/install-frame.sh" > "$WORK/install-good.sh"
  sh "$WORK/install-good.sh" --no-restart >/dev/null 2>&1
  expect "it downloads, checks and installs" "[ $? -eq 0 ] && [ -x '$APP/utmtftm' ]"
fi

echo "--- pictures"
ls "$OUT"/*.png 2>/dev/null | wc -l

if [ "$fails" -ne 0 ]; then
  echo "FAILED: $fails"
  exit 1
fi
echo "PASSED"
