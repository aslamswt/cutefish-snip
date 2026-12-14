#!/bin/sh
# Remove Cutefish Snip and its Super+Shift+S shortcut. Settings and saved screenshots are kept.
SHARE="${XDG_DATA_HOME:-$HOME/.local/share}"
"$HOME/.local/bin/cutefish-snip" --quit >/dev/null 2>&1
rm -f "$HOME/.local/bin/cutefish-snip" "$SHARE/applications/cutefish-snip.desktop" \
      "$SHARE/icons/hicolor/scalable/apps/cutefish-snip.svg"
rm -rf "$SHARE/cutefish-snip"
python3 - <<'PY'
import json, subprocess
BUS = ["busctl", "--user", "call", "org.cutefish.Shortcuts1", "/org/cutefish/Shortcuts1", "org.cutefish.Shortcuts1"]
out = subprocess.run(BUS + ["accelerators"], capture_output=True, text=True).stdout.strip()
if out:
    for a in json.loads(json.loads(out[out.index('"'):]))["actions"]:
        if a.get("custom", {}).get("command", "").endswith("cutefish-snip --snip"):
            subprocess.run(BUS + ["removeCustomCommand", "s", a["name"]], capture_output=True)
            print("Removed shortcut", a["name"])
PY
echo "Uninstalled."
