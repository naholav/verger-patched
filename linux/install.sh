#!/usr/bin/env bash
# Second step, after ../setup.sh: sharp picture on Wayland, three patches for Wine, the app's icons, and a launcher in the app menu.
set -euo pipefail
H="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; V="$(cd "$H/.." && pwd)"
WINEDLLS="$V/wine/lib/wine/x86_64-windows"; WINESOS="$V/wine/lib/wine/x86_64-unix"
ENTRY="${XDG_DATA_HOME:-$HOME/.local/share}/applications/verger-patched.desktop"
die() { echo "error: $*" >&2; exit 1; }
usage() {
  cat <<END
usage: linux/install.sh [--scale PERCENT] [--scroll-sensitivity PERCENT]
                                            --scale PERCENT = scale of your monitor in the desktop settings
                                            --scroll-sensitivity PERCENT = touchpad sensitivity (100 = 25 units)
                                            higher sensitivity = faster scrolling
                                            (without each: the one set before, 100 the first time)
       linux/install.sh --undo              take all of this back
END
  exit "${1:-0}"
}
SCALE= SCROLL= UNDO=0
while [ $# -gt 0 ]; do
  case $1 in
    --scale) SCALE=${2:-}; shift; [[ "$SCALE" =~ ^[1-9][0-9]{2}$ ]] || usage 1 ;;
    --scroll-sensitivity) SCROLL=${2:-}; shift; [[ "$SCROLL" =~ ^([1-9][0-9]{0,2}|1000)$ ]] || usage 1 ;;
    --undo) UNDO=1 ;;
    -h|--help) usage ;;
    *) usage 1 ;;
  esac
  shift
done
[ -x "$V/wine/bin/wine" ] && [ -f "$V/prefix/system.reg" ] || die "run ./setup.sh first"
for p in $(pgrep -u "$UID" -r D,R,S,T,t,I -x 'AppleMusic.exe|AMPLibraryAgent'); do   # only this folder's copy counts
  ! tr '\0' '\n' 2>/dev/null <"/proc/$p/environ" | grep -qxF "WINEPREFIX=$V/prefix" || die "close Apple Music first"
done
[[ "$V" != *[\"\`\$\\%:]* ]] || die "the folder's path contains one of \" \` \$ \\ % : and a launcher cannot hold that; move it"
export WINEDEBUG=-all
reg() { "$V/env.sh" wine reg "$@" /f >/dev/null 2>&1; }
FONTS='HKLM\Software\Microsoft\Windows NT\CurrentVersion\Fonts' FONTDIR="$V/prefix/drive_c/windows/Fonts" EMOJI=verger-emoji.ttf
declare -A ICONS=([Segoe Fluent Icons]=verger-fluent.ttf [Segoe MDL2 Assets]=verger-mdl2.ttf) REAL=([Segoe Fluent Icons]=SegoeIcons.ttf [Segoe MDL2 Assets]=segmdl2.ttf)
has() { "$V/env.sh" wine reg query "$FONTS" /v "$1 (TrueType)" 2>/dev/null | tr -d '\r' | sed -n 's/.*REG_SZ *//p'; }   # the file of a font, if there is one

if [ $UNDO = 1 ]; then
  reg delete 'HKCU\Software\Wine\Drivers' /v Graphics || true
  reg delete 'HKCU\Control Panel\Desktop' /v LogPixels || true
  for n in "${!ICONS[@]}"; do
    if [ "$(has "$n")" = "${ICONS[$n]}" ]; then reg delete "$FONTS" /v "$n (TrueType)" || true; fi
    rm -f "$FONTDIR/${ICONS[$n]}"
  done
  reg delete "$FONTS" /v 'Verger Emoji (TrueType)' || true
  rm -f "$FONTDIR/$EMOJI"
  "$H/set-frame.sh" --undo
  "$V/env.sh" wineserver -k || true; "$V/env.sh" wineserver -w
  for f in "$WINEDLLS"/{ntdll,rpcrt4}.dll "$WINESOS/winewayland.so"; do [ ! -f "$f.orig" ] || mv -f "$f.orig" "$f"; done
  ! grep -qsF "Exec=\"$H/start.sh\"" "$ENTRY" || rm -f "$ENTRY"   # only this folder's launcher
  rm -f "$H/libwlqueue.so" "$H/libmemsect.so" "$H/alive.exe" "$H/stacks.exe" "$H/.stopped" "$H/.reopened" "$H/scroll-sensitivity"
  echo "undone; ./apple-music.sh still starts the app"; exit
fi

if [ -z "$SCROLL" ] && [ -r "$H/scroll-sensitivity" ]; then read -r SCROLL < "$H/scroll-sensitivity"; fi
[[ "$SCROLL" =~ ^([1-9][0-9]{0,2}|1000)$ ]] || SCROLL=100
printf '%s\n' "$SCROLL" > "$H/scroll-sensitivity"
echo "==> Touchpad scrolling, sensitivity $SCROLL % (higher is faster; 100 = 25 units)"

echo "==> helpers"
x86_64-w64-mingw32-gcc -O2 -s -mwindows -o "$H/alive.exe" "$H/alive.c"
x86_64-w64-mingw32-gcc -O2 -s -o "$H/stacks.exe" "$H/stacks.c" -ldbghelp -lpsapi -lntdll
lib() {   # lib <name> <more for the compiler>
  local n="$1"; shift; cc -O2 -s -shared -fPIC -o "$H/lib$n.so.new" "$H/$n.c" "$@" && mv -f "$H/lib$n.so.new" "$H/lib$n.so"
}
# Ubuntu's package has the library without the name that the linker looks for
lib wlqueue -l:libwayland-client.so.0 -ldl -DVERGER_SCROLL_PERCENT=$SCROLL
lib memsect -ldl || { rm -f "$H/libmemsect.so"; echo "without libmemsect.so: Wine keeps shared memory in files in /tmp"; }

echo "==> patches for Wine"
"$V/env.sh" wineserver -k || true; "$V/env.sh" wineserver -w   # nothing may run on the old files
# The same build, patched before: only a few bytes differ. Another build of the same size differs in many places.
same() { [ "$(stat -c %s "$1")" = "$(stat -c %s "$2")" ] && [ "$( (cmp -l "$1" "$2" || true) | head -4001 | wc -l)" -le 4000 ]; }
patch() {   # patch <file> <script>; the first file stays as .orig, and a Wine fetched later by setup.sh replaces it
  local f="$1" n="$(basename "$1")"
  if python3 -I "$H/winefix/$2" "$f" "$f.new" 2>/dev/null; then cp -p "$f" "$f.orig"
  elif [ -f "$f.orig" ] && python3 -I "$H/winefix/$2" "$f.orig" "$f.new" >/dev/null && same "$f" "$f.orig"; then
    cmp -s "$f.new" "$f" && { rm -f "$f.new"; echo "$n: patched already"; return; }   # else: the patch has changed since then
  else rm -f "$f.new"; echo "$n: left as it is, this Wine build is not the one the patch was made for"; return; fi
  chmod --reference="$f.orig" "$f.new"; mv -f "$f.new" "$f"; echo "$n: patched"
}
patch "$WINEDLLS/ntdll.dll" ntfix.py
patch "$WINEDLLS/rpcrt4.dll" rpcfix.py
patch "$WINESOS/winewayland.so" wlfix.py

if [ -z "$SCALE" ]; then
  dpi=$("$V/env.sh" wine reg query 'HKCU\Control Panel\Desktop' /v LogPixels 2>/dev/null | tr -d '\r' | sed -n 's/.*REG_DWORD *0x//p') || true
  SCALE=$(( (16#${dpi:-60} * 100 + 95) / 96 ))
fi
echo "==> Wayland driver, scale $SCALE %"
reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland,x11 || die "could not write to the registry"
reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $((96 * SCALE / 100)) || die "could not write to the registry"
"$H/set-frame.sh" "$SCALE"
"$V/env.sh" wineserver -w

echo "==> icons"
# The app draws its signs (search, back, "...") with two fonts of Windows. These are own drawings under the same names.
if t=$(mktemp -d) && python3 "$H/icons.py" "$t" >/dev/null && mkdir -p "$FONTDIR"; then
  for n in "${!ICONS[@]}"; do
    had=$(has "$n") || true
    [ ! -f "$FONTDIR/${REAL[$n]}" ] || had="${REAL[$n]}"      # Microsoft's own, put there by hand
    [ -z "$had" ] || [ "$had" = "${ICONS[$n]}" ] || { echo "$n: there is one already ($had), left as it is"; continue; }
    cp "$t/${ICONS[$n]}" "$FONTDIR/" && reg add "$FONTS" /v "$n (TrueType)" /t REG_SZ /d "${ICONS[$n]}" || echo "$n: could not be added"
  done
else echo "the icon font could not be made (fontTools missing?); some buttons stay without a sign"; fi
[ -z "${t:-}" ] || rm -rf "$t"

echo "==> coloured emoji"
if t=$(mktemp -d) && python3 "$H/emoji.py" "$t/$EMOJI"; then
  mkdir -p "$FONTDIR"
  { cp "$t/$EMOJI" "$FONTDIR/" && reg add "$FONTS" /v 'Verger Emoji (TrueType)' /t REG_SZ /d "$EMOJI"; } || echo "the emoji font could not be added"
elif [ -f "$FONTDIR/$EMOJI" ]; then echo "the emoji font of the last time stays"
else echo "emoji stay without colour, or a box"; fi
[ -z "${t:-}" ] || rm -rf "$t"
"$V/env.sh" wineserver -w

echo "==> launcher"
mkdir -p "$(dirname "$ENTRY")"
cat > "$ENTRY" <<END
[Desktop Entry]
Type=Application
Name=Apple Music (Verger)
Comment=The Windows app running in Wine
Exec="$H/start.sh"
Icon=$V/app/Images/Square44x44Logo.targetsize-256_altform-unplated.png
Terminal=false
Categories=AudioVideo;Audio;Player;
StartupWMClass=applemusic.exe
Actions=ForceQuit;

[Desktop Action ForceQuit]
Name=Force quit (if frozen)
Exec="$H/start.sh" --quit
END
echo "done: start it from the app menu, or with linux/start.sh"
