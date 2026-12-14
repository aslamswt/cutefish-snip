#!/bin/sh
# Install Cutefish Snip for the current user (no root needed) and bind Super+Shift+S and Super+Print.
set -e
cd "$(dirname "$0")"
./build.sh

BIN="$HOME/.local/bin"
SHARE="${XDG_DATA_HOME:-$HOME/.local/share}"
mkdir -p "$BIN" "$SHARE/cutefish-snip/icons" "$SHARE/icons/hicolor/scalable/apps" "$SHARE/applications"

install -m 755 build/cutefish-snip "$BIN/cutefish-snip"
install -m 644 data/icons/*-symbolic.svg "$SHARE/cutefish-snip/icons/"
install -m 644 data/icons/cutefish-snip.svg "$SHARE/icons/hicolor/scalable/apps/cutefish-snip.svg"
sed "s|@BIN@|$BIN|g" data/cutefish-snip.desktop > "$SHARE/applications/cutefish-snip.desktop"
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t "$SHARE/icons/hicolor" 2>/dev/null || true
command -v update-desktop-database >/dev/null && update-desktop-database -q "$SHARE/applications" 2>/dev/null || true

# Running instance picks up the new binary on next start.
"$BIN/cutefish-snip" --quit >/dev/null 2>&1 || true

# Keyboard shortcut through the Cutefish compositor (org.cutefish.Shortcuts1).
python3 - "$BIN/cutefish-snip" <<'PY'
import json, subprocess, sys
exe = sys.argv[1]
BUS = ["busctl", "--user", "call", "org.cutefish.Shortcuts1", "/org/cutefish/Shortcuts1", "org.cutefish.Shortcuts1"]
def call(*args):
    out = subprocess.run(BUS + list(args), capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit("shortcut service: " + out.stderr.strip())
    s = out.stdout.strip()
    return json.loads(json.loads(s[s.index('"'):]))
try:
    state = call("accelerators")
except SystemExit as e:
    print("Could not reach the Cutefish shortcut service; bind Super+Shift+S to "
          f"'{exe} --snip' in Settings > Keyboard.  ({e})")
    sys.exit(0)

# Listing reports X keysyms ('s' = 115); addAccelerator takes the evdev keycode
# (KEY_S = 31), a key state (0 = pressed) and the modifier mask (Super 8 | Shift 1).
SUPER_SHIFT, KEY_S, KEYCODE_S = 9, 115, 31
# Re-use our own entry if it exists, drop stale duplicates.
ours = [a for a in state["actions"] if a.get("custom", {}).get("command", "").endswith("cutefish-snip --snip")]
for extra in ours[1:]:
    call("removeCustomCommand", "s", extra["name"])
for a in state["actions"]:
    for acc in a["accelerators"]:
        if acc["keysym"] in (115, 83) and acc["modifiers"] == SUPER_SHIFT and (not ours or a["name"] != ours[0]["name"]):
            print(f"Note: Super+Shift+S was bound to '{a['name']}'; it now opens Snip instead.")
            call("removeAccelerator", "suu", a["name"], str(acc["keysym"]), str(acc["modifiers"]))
r = call("setCustomCommand", "sss", ours[0]["name"] if ours else "", "Snip (new snip)", exe + " --snip")
action = r.get("action") or (ours[0]["name"] if ours else None)
if r.get("result") != "success" or not action:
    sys.exit(f"Could not register the Snip command: {r}")
# (keysym in listings, evdev keycode for addAccelerator, modifiers, label)
# Plain Print cannot be used: custom commands need a modifier.
WANT = [(KEY_S, KEYCODE_S, SUPER_SHIFT, "Super+Shift+S"), (0xff61, 99, 8, "Super+Print")]
current = [(acc["keysym"], acc["modifiers"]) for a in state["actions"] if a["name"] == action
           for acc in a["accelerators"]]
for keysym, keycode, mods, label in WANT:
    if (keysym, mods) in current or (keysym == KEY_S and (83, mods) in current):
        continue
    taken = [a["name"] for a in state["actions"] if a["name"] != action
             for acc in a["accelerators"] if acc["keysym"] == keysym and acc["modifiers"] == mods]
    if taken:
        print(f"Skipping {label}: already used by {taken[0]}")
        continue
    r = call("addAccelerator", "suuu", action, str(keycode), "0", str(mods))
    if r.get("result") != "success":
        print(f"Could not bind {label}: {r}")
check = [a for a in call("accelerators")["actions"] if a["name"] == action]
print("Shortcut:", action, [(x["keyName"], x["modifiers"], x["keyState"]) for x in check[0]["accelerators"]])
PY
echo "Installed. Press Super+Shift+S or Super+Print to snip, or open 'Snip' from the launcher."
