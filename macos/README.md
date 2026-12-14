# Snip for macOS

The same snipping and markup tool as [Snip for Cutefish OS](../README.md), as a native Mac app.
It lives in the menu bar (✂︎) and snips with **⌘⇧2** from anywhere.

![Snip for macOS](../docs/screenshots/mac-editor-light.png)

<table>
<tr>
<td width="50%"><img src="../docs/screenshots/mac-capture.png" alt="Snipping an area"><br><sub>Snipping an area: frozen screen, size readout, mode bar</sub></td>
<td width="50%"><img src="../docs/screenshots/mac-editor-dark.png" alt="Dark appearance"><br><sub>Follows the system light/dark appearance</sub></td>
</tr>
<tr>
<td width="50%"><img src="../docs/screenshots/mac-crop.png" alt="Crop"><br><sub>Crop with handles and thirds guides</sub></td>
<td width="50%"><img src="../docs/screenshots/mac-start.png" alt="Start page"><br><sub>Start page</sub></td>
</tr>
</table>

*Screenshots are taken automatically on GitHub's Mac build servers with a fictional sample dashboard.*

## What it adds to the built-in macOS screenshot tool

macOS already snips with ⌘⇧3/4/5 and lets you mark up the thumbnail. Snip adds:

- **Freeform snips:** draw around anything; everything outside is transparent.
- **Redact:** pixelate e-mails, names and numbers before you share.
- **Highlighter** that doesn't cover the text underneath.
- **Marks stay editable:** move between tools freely, erase single marks, edit text later, and undo or redo without limit. The original pixels are never changed.
- **Extract Text** from the snip in one click (on-device, using Apple's Vision framework).
- **Snipping Tool workflow:** every snip is copied to the clipboard and saved to `~/Pictures/Screenshots`; later edits are copied again as you make them.

Everything else is here too: rectangle, window, full-screen and delayed snips; pen, line, arrow, rectangle,
ellipse, text and crop; copy, Save As (PNG/JPEG/HEIC/TIFF), Share, Print; light and dark appearance.

## Install

1. Download **Snip-macOS.zip** from the [latest Mac build](https://github.com/aslamswt/cutefish-snip/releases/tag/mac-latest)
   and unzip it.
2. Move **Snip** into your **Applications** folder.
3. The app isn't notarized by Apple, so the first time, **right-click Snip › Open**, then **Open** again.
   (Or run `xattr -dr com.apple.quarantine /Applications/Snip.app` in Terminal.)
4. Press **⌘⇧2**. macOS asks for **Screen & System Audio Recording** permission: turn on Snip in
   System Settings › Privacy & Security, then quit Snip from its menu-bar icon and open it again.

Requires macOS 14 Sonoma or later; runs natively on Apple silicon and Intel.

> Each new download is signed differently, so after updating Snip macOS may ask for the
> screen-recording permission again. Remove the old Snip entry from the list and allow the new one.

## Using it

| Shortcut | Action |
|---|---|
| ⌘⇧2 (anywhere) | New snip |
| Esc / right-click | Cancel snipping |
| ⇧ while dragging | Square selection, square/circle shapes, 45° lines |
| P H E L A R O T X C | Pen, Highlighter, Eraser, Line, Arrow, Rectangle, Ellipse, Text, Redact, Crop |
| Return / Esc (crop) | Apply / cancel the crop |
| ⌘Z / ⇧⌘Z | Undo / Redo |
| ⌘C / ⌘S / ⌘P | Copy / Save As / Print |
| ⌘T | Extract text |
| ⌘= / ⌘− / ⌘0 / ⌘1, pinch, ⌘-scroll | Zoom in / out / fit / actual size |

The menu-bar icon has the snip mode, delayed snips (3/5/10 s), what happens after snipping
(copy, save, open the editor), the save folder, and **Open at Login**.

## Build it yourself

Needs macOS 14+ with Xcode or the Command Line Tools:

```bash
cd macos
./build-app.sh        # → build/Snip.app and build/Snip-macOS.zip (universal)
```

`swift run` also works for quick tries (the shortcut and menu-bar icon work; the screen-recording
permission is then granted to Terminal).

Every push that changes `macos/` is built by GitHub Actions on a Mac
([workflow](../.github/workflows/macos.yml)). The build also runs `Snip --demo`, which drives the real editor
and capture screen with a fictional sample image and saves the screenshots used in this README.

## How it works

| File | Purpose |
|---|---|
| `Capture.swift` | Freezes every display with ScreenCaptureKit, shows a full-screen overlay per display, reads window positions with `CGWindowListCopyWindowInfo` for Window mode |
| `Canvas.swift` | The editor canvas: tools, crop, text editing, zoom; each edit is an immutable state, which gives unlimited undo |
| `Model.swift` | Marks and the renderer shared by the screen and the exported image |
| `Editor.swift` | Window, unified toolbar, palette, save/copy/share/print, text extraction |
| `AppDelegate.swift` | Menu-bar item, ⌘⇧2 (a Carbon hot key, so no Accessibility permission is needed), menus, settings |
