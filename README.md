# siv — simple-image-viewer in Blood

A rewrite of [simple-image-viewer](../simple-image-viewer) (the Rust/egui desktop image viewer
modelled on IrfanView) in the [Blood programming language](https://blood-lang.org)
(`anomalyco/blood`, toolchain 0.0.28).

The viewer is a single Blood package: algebraic-effect-free UI on `pkg/ui`, image decoding on
`pkg/image` plus hand-written decoders and native-library bindings, and the playlist / view /
history / settings logic in plain testable Blood.

## Features

- Keyboard-driven viewing: playlist navigation, page navigation for multi-page documents and
  archive pages, view history (Backspace / Left arrow), random jump, fit / zoom ladder / wheel
  zoom around the cursor, pan, rotate, fullscreen, play/pause animations, delete (confirmed through the desktop's native
  message box — kdialog, or zenity as fallback — with the Delete button as default; an in-app
  dialog with a primary default button is used when neither tool exists),
  rename offer when a file's extension does not match its bytes, image information dialog,
  settings dialog, keyboard-shortcut help, About.
- Menu bar (File / View / Image / Options / Help) with hover switching, dropdowns, check marks
  and per-item shortcuts, hidden in fullscreen. Settings and window placement persist in
  `~/.config/simple-image-viewer/settings.json`.
- Window position is remembered between runs ("Remembered between runs"); the window opens at
  its final size and position, without first appearing at a default location.
- Drag and drop: drop a file on the window to open it. Works for drags from X11 programs and,
  through KWin's Wayland-to-X bridge, from Wayland file managers such as Dolphin.
- Formats: PNG, APNG (animated), JPEG, GIF (animated), WebP (still + animated), BMP, TIFF, TGA,
  QOI, PNM/PPM, ICO, Radiance HDR, DDS (uncompressed, DXT1/3/5, DX10 subset), camera RAW
  (embedded preview), CBZ comic archives (multi-page), PDF (rendered pages, multi-page),
  JPEG XL. EXIF orientation is applied to JPEG/TIFF.
- Save as: PNG, JPEG, BMP, GIF, WebP, QOI, TGA, TIFF, PPM (rotation included, at native size).

## Requirements

- [Blood 0.0.28](https://github.com/anomalyco/blood/releases) toolchain on `PATH`
  (`curl -fsSL https://blood-lang.org/install.sh | sh` installs into `~/.blood/bin`).
- Its native requirements: Clang (19+ for `pkg/ui`), a Vulkan driver, `wgpu-native` v29
  (headers + `libwgpu_native.so`, e.g. in `/usr/local`), and development packages for
  Wayland, XCB, xkbcommon, FreeType, HarfBuzz and Fontconfig.
- Runtime libraries the viewer links: `libjxl` (JPEG XL), `libpoppler-glib` + `libcairo`
  (PDF), `libX11` (drag and drop), plus the usual GLib/GObject and X11 dependencies.

## Build and run

```sh
scripts/vendor-libs.sh      # copy the system .so files into vendor/lib/ for the linker
blood build -o siv           # builds ./siv
blood test                   # 64 unit tests
scripts/install.sh           # installs to ~/.local: binary, desktop entry, icon, default handler
scripts/install.sh --uninstall
./siv photo.jpg              # open a file, its folder becomes the playlist
./siv *.png                  # explicit playlist
./siv ~/Pictures             # first supported file in a folder
./siv document.pdf           # pages are walked with Space / PgUp
./siv --probe photo.jxl      # decode through the viewer's load path and print the result
./siv --wayland photo.jpg    # use the native Wayland surface instead of XWayland
```

`vendor/lib/` holds plain-named copies of the system shared libraries
(`libjxl.so`, `libpoppler_glib.so`, `libcairo.so`): the toolchain refuses symlinks for native
libraries and needs an unversioned name at link time, while the built binary loads the
system libraries themselves. Those copies are not committed; run `scripts/vendor-libs.sh`
after cloning.

On a Wayland session the window runs on XWayland by default (like the original), because
window placement and drag-and-drop are not available to Wayland surfaces. `--wayland` keeps
the native Wayland backend; positioning and drop are then unavailable.

## Keys

| Key | Action |
| --- | --- |
| `Space` / `Right` / `PgDn` | next page, moving on to the next file after the last page |
| `PgUp` | previous page, moving back a file before the first page |
| `Left` / `Backspace` / `P` | back to the image shown before this one (else previous page) |
| `N` | next file |
| `Enter` | toggle fullscreen |
| `Esc` | close menu/dialog, else quit |
| `Shift+R` / `Shift+L` | rotate right / left |
| `R` | jump to a random image in the list |
| `F` | toggle fit to window |
| `0` | back to the default scale |
| `+` / `-` | zoom in / out (ladder 12.5 % … 800 %) |
| `Up` / `Down` | pan a zoomed image |
| mouse wheel | zoom around the cursor |
| `S` | play / pause animation |
| `Ctrl+O` / `Ctrl+S` | open a file / save a copy as |
| `Ctrl+C` | copy to clipboard (not implemented in this build, shows a notice) |
| `Delete` | delete the current file, after confirmation |
| `Ctrl+I` / `Ctrl+,` | image information / settings |

## Source layout

| File | Contents |
| --- | --- |
| `main.blood` | UI, state (`App`), messages, transitions (`on`), per-frame sync, menus, dialogs, key bindings, window loop, unit tests |
| `decode.blood` | container detection and decoding, EXIF orientation, GIF animation |
| `jxl.blood` | JPEG XL via the libjxl decoder API (FFI) |
| `pdfrender.blood` | PDF pages via poppler-glib + cairo (FFI) |
| `apng.blood`, `webp_anim.blood` | animated PNG / animated WebP decoders (frame rebuild + compositing) |
| `ico.blood`, `hdr.blood`, `dds.blood`, `raw.blood`, `cbz.blood` | ICO, Radiance HDR, DDS, camera-RAW preview and ZIP comic decoders |
| `compose.blood` | viewport compositing (scale, pan, Lanczos downscale, alpha over black) |
| `view.blood` | zoom ladder, wheel zoom with snapping, pan clamping |
| `rotate.blood` | quarter turns and EXIF orientation |
| `playlist.blood`, `history.blood`, `scanner` (in playlist), `rand.blood` | playlist cursor, view history, folder walking, random |
| `settings.blood` | JSON settings |
| `formats.blood` | magic-byte sniffing for the rename offer |
| `save.blood` | save-as / conversion |
| `dialogs.blood` | file dialogs through kdialog (fallback zenity) |
| `scripts/install.sh`, `scripts/vendor-libs.sh`, `packaging/` | install/uninstall into `~/.local` (desktop entry, icon, MIME defaults) and the vendor-library helper |
| `vendor/xdnd.c` | native XDND (drag-and-drop) support compiled into the binary |

## Known limitations

- No CBR (RAR) or CB7 (7z) comic archives; only ZIP-based CBZ. JXL/PDF/RAW etc. need the
  system libraries above.
- No background decode thread or image cache: decoding and compositing run on the UI thread
  and only the current image is kept. Zoom/pan composites into a viewport-sized buffer.
- Copy to clipboard is not implemented.
- Drag-and-drop and window placement need the X11 window (`--wayland` disables both).
- The shipped examples of the original Rust project (PDF/JXL/RAW/archives, clipboard copy)
  are supported to the extent listed above; the menu bar is drawn by the app rather than a
  native toolkit menu.
- Pre-alpha UI toolkit: some interactions (e.g. hover switching of menus) are implemented in
  the app with the toolkit's generic primitives.
