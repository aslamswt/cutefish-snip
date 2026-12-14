# Snip — a snipping & markup tool for Cutefish OS

**Snip** is a fast, native screen-snipping and annotation tool **designed for [Cutefish OS](https://github.com/cutefishos)**
and its Wayland compositor. It brings the full workflow of the Windows Snipping Tool — snip a region,
a window, a freeform shape or the whole screen, then crop, draw, highlight, add text and redact — with a
clean, modern **macOS-style interface** that matches the Cutefish desktop.

Cutefish ships [`cutefish-screenshot`](https://github.com/cutefishs/screenshot), which saves a picture of
the screen but cannot crop or mark it up. Snip builds on it: it uses the shell's own capture for pixels and
adds everything after the click.

![Snip editor with markup](docs/screenshots/editor-light.png)

> **On a Mac?** There's a native macOS version too, with the same features and a ⌘⇧2 shortcut:
> see **[Snip for macOS](macos/README.md)**.

<table>
<tr>
<td width="50%"><img src="docs/screenshots/capture.png" alt="Snipping a region"><br><sub>Snipping a region — dark floating mode bar, live size readout</sub></td>
<td width="50%"><img src="docs/screenshots/editor-dark.png" alt="Dark appearance"><br><sub>Follows the system light/dark appearance</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/screenshots/crop.png" alt="Crop tool"><br><sub>Crop with handles and rule-of-thirds guides</sub></td>
<td width="50%"><img src="docs/screenshots/start-page.png" alt="Start page"><br><sub>Start page with one-click snip modes</sub></td>
</tr>
</table>

*All screenshots use a fictional sample dashboard ("Northwind Analytics", `example.com` addresses).*

## Features

**Capture**
- Four snip modes: **Rectangle**, **Window** (hover to highlight, click to take it), **Freeform** (anything you draw around, transparent outside) and **Full screen**
- Global shortcuts **Super + Shift + S** and **Super + Print**, registered with the Cutefish compositor
- Delay timer: none, 3, 5 or 10 seconds
- Frozen-screen overlay, so menus and tooltips stay put while you select
- Every snip is copied to the clipboard and auto-saved to `~/Pictures/Screenshots` (both optional)
- Screen recording button that starts the Cutefish shell's own recorder

**Markup editor**
- Pen, highlighter, eraser (removes whole strokes), line, arrow, rectangle, ellipse (outline or filled)
- Text with any size and colour, editable after placing; Unicode and right-to-left scripts work
- **Redact** tool that pixelates e-mails, names and numbers before you share
- **Crop** with eight handles, move, reset and live pixel size
- Hold **Shift** to snap lines to 45° and keep squares and circles
- Colour palette plus a custom colour picker, size slider per tool
- Unlimited **undo / redo** — markup stays editable, the original pixels are never touched
- Zoom (Ctrl + wheel, fit, 100 %)

**Output**
- Copy, Save as PNG / JPEG / BMP, Print
- Edits are copied to the clipboard automatically as you go
- **Extract text** (OCR) from the snip with Tesseract
- Open any existing image and mark it up

**Look & feel**
- macOS-style window: traffic-light buttons, unified toolbar with grouped chips, frosted floating tool palette
- Light and dark appearance, switching live with the Cutefish system setting
- Inter typeface, symbolic icons that recolour with the theme

## Install

Snip is a small C / GTK 3 program. On Cutefish OS the build dependencies are normally already present;
otherwise install them first:

```bash
sudo apt install build-essential libgtk-3-dev libjson-glib-dev
```

Then build and install for your user (no root needed):

```bash
git clone https://github.com/aslamswt/cutefish-snip.git
cd cutefish-snip
./install.sh
```

`install.sh` puts the program in `~/.local/bin`, adds **Snip** to the launcher and binds
**Super + Shift + S** and **Super + Print**. Run it again after pulling updates. To remove everything:

```bash
./uninstall.sh
```

Optional, for text extraction:

```bash
sudo apt install tesseract-ocr        # add e.g. tesseract-ocr-ara, -urd, -deu for more languages
```

## Usage

Press **Super + Shift + S** (or **Super + Print**) anywhere, pick a mode in the bar at the bottom of the
screen and select. The snip is on your clipboard immediately and opens in the editor.

| Shortcut | Action |
|---|---|
| Super + Shift + S, Super + Print | New snip (anywhere) |
| Esc / right click | Cancel snipping |
| Ctrl + N | New snip |
| Ctrl + R | Record the screen |
| Ctrl + C | Copy |
| Ctrl + S | Save as |
| Ctrl + O | Open an image |
| Ctrl + P | Print |
| Ctrl + T | Extract text |
| Ctrl + Z / Ctrl + Y | Undo / Redo |
| Ctrl + = / Ctrl + − / Ctrl + 0 / Ctrl + 1 | Zoom in / out / fit / 100 % |
| P H E L A R O T X C | Pen, Highlighter, Eraser, Line, Arrow, Rectangle, Ellipse, Text, Redact, Crop |
| Shift (while drawing) | Snap angle, square, circle |
| Enter / Esc (crop) | Apply / cancel crop |
| F1 | All shortcuts |

### Command line

```text
cutefish-snip                         open the editor
cutefish-snip --snip                  start a snip (uses the last mode)
cutefish-snip --snip --mode window    rect | window | freeform | full
cutefish-snip --snip --delay 5        wait before snipping
cutefish-snip --snip --no-editor      copy/save only, show a notification
cutefish-snip picture.png             open an image for markup
cutefish-snip --record                start the system screen recorder
cutefish-snip --quit                  stop the background instance
```

After the first snip Snip stays running in the background (a few MB) so the clipboard keeps the image and
the next shortcut opens instantly.

### Settings

Toggle in the editor's **⋯** menu, stored in `~/.config/cutefish-snip/settings.ini`:

| Key | Default | Meaning |
|---|---|---|
| `AutoCopy` | true | copy each snip and later edits to the clipboard |
| `AutoSave` | true | save each snip to `SaveDir` |
| `OpenEditor` | true | open the editor after snipping |
| `SaveDir` | `~/Pictures/Screenshots` | where snips are saved |

## How it works

| Part | Details |
|---|---|
| `src/capture.c` | Grabs each output with `cutefish-screenshot`, shows a fullscreen overlay of the frozen image, reads window geometry from the compositor (`org.cutefish.WindowDebug1.ListWindows`) for Window mode |
| `src/editor.c` | Keeps the snip as *base image + annotation objects + crop rectangle*; every edit is an immutable state, which gives unlimited undo and lossless re-editing |
| `src/style.c` | CSS for the macOS-style look, light/dark palettes following `org.freedesktop.appearance`, self-recolouring icons |
| `src/main.c` | Single-instance `GtkApplication`, command line, settings, clipboard and auto-save |
| `install.sh` | Registers shortcuts via `org.cutefish.Shortcuts1` (`setCustomCommand`, then `addAccelerator(action, evdev keycode, key state, modifiers)`) |

### Development

```bash
./build.sh                                      # builds build/cutefish-snip
SNIP_DEV=1 build/cutefish-snip                  # runs next to an installed copy
SNIP_APPEARANCE=dark SNIP_DEV=1 build/cutefish-snip
```

`tests/` contains programs that drive the real event handlers with synthetic input
(`selftest.c` for the editor, `capturetest.c` for every capture mode) and the demos that generate the
README screenshots (`demo-editor.c`, `demo-capture.c`).

## Known limitations

- Plain **Print** stays with the shell's capture mode: the compositor only allows custom commands on keys
  with a modifier, hence Super + Print.
- The shell shows its own "Screenshot taken" notice for each capture.
- GTK 3 cannot blur what is behind a window, so the "glass" panels are translucent rather than blurred.
- Tested on a single monitor; multiple monitors are supported but not yet verified.

## License

[MIT](LICENSE). Snip is an independent project and is not affiliated with Microsoft or Apple; the
Windows Snipping Tool and macOS are mentioned only to describe the feature set and style.
