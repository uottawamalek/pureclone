# PureClone

An ultra-fast, native **C++20 + Qt6 + OpenGL 3.3 Core** reference board designed as a complete PureRef replacement for Linux/Wayland (tested for Niri + laptop touchpad ergonomics) that automatically follows **every** desktop theme live.

## Highlights
- **Blazing Fast GPU Canvas**: Batched OpenGL 3.3 Core / GLES 3.0 renderer, trilinear mipmaps + 8x anisotropic filtering, frustum culling, async multi-threaded decoding, 4ms frame-budgeted uploads, adaptive VRAM budget (default 768 MB) with LRU eviction keeping 256px proxies resident, and 0% idle CPU/GPU.
- **Follows Every Theme Live**: Watches `qt6ct.conf` + color schemes (20/21-role exact parser), `Kvantum`, `GTK3/GTK4` `@define-color` CSS (including `GTK_THEME` inside `XDG_DATA_DIRS` such as `vernissage/lemma`), XDG Desktop Portal D-Bus, and `SIGUSR1` / `pureclone --reload-theme` — atomic-replace and symlink-swap safe.
- **Complete PureRef 1.x + 2.0 Workflow**: Infinite pan/zoom, multi-select, marquee, MaxRects Optimal Pack (`Ctrl+Shift+P`), arrange/align/distribute/normalize, non-destructive crop (`C`), flip H/V, opacity, grayscale, pixel-crisp nearest scaling (`P`), animated GIF/WebP playback (`K`, `,`, `.`), crisp zoom-adaptive SVG rendering, inline text notes (`Ctrl+N`), groups (`Ctrl+G`), freehand markup (`D`, `Shift+D`, `A`), and full undo/redo.
- **Artist Critique Tools**: Zoom-loupe Eyedropper (`S` — click copies HEX, Shift=RGB, Alt=HSL), Global Board Flip (`H`), Global Grayscale Value Check (`G`), Composition Grids (`Shift+G`), and Fuzzy Command Palette (`Ctrl+P` / `Ctrl+K`).
- **Laptop & Niri Wayland Native**: Touchpad 2-finger pan, pinch-to-zoom, `Space+drag` pan, sleek toggleable on-canvas transform/crop handles (`Tab`), translucent overlay canvas (`B`), and Wayland click-through tracing mode (`pureclone --toggle-clickthrough`).
- **Instant `.pclone` Format + `.pur` Importer**: Zero-copy `mmap` lazy blob loading with SHA-256 deduplication, embedded or linked images, crash-recovery auto-save, and PureRef `.pur` import.

## Build & Install

```bash
./install.sh
```

Or build manually:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Key Shortcuts
| Action | Shortcut |
|---|---|
| Command Palette | `Ctrl+P` / `Ctrl+K` |
| Pan Canvas | 2-finger touchpad / `Space+Drag` / `Middle-Drag` |
| Zoom Canvas | Pinch / `Ctrl+Scroll` / Mouse Wheel / `Z+Drag` |
| Focus / Restore Selection | `Space` (tap) or Double-click image |
| Rotate / Scale (PureRef chords) | `Ctrl+Drag` / `Ctrl+Alt+Drag` (or drag handles) |
| Crop Mode | `C` (or `C+Drag`) |
| Optimal Pack | `Ctrl+Shift+P` |
| Color Picker Eyedropper | `S` |
| Flip Entire Board / Global Grayscale | `H` / `G` |
| Cycle Canvas Bg / Grid / Comp Grid | `B` / `Shift+B` / `Shift+G` |
| Add Note / Group / Ungroup | `Ctrl+N` / `Ctrl+G` / `Ctrl+Shift+G` |
| Pen / Highlighter / Arrow Markup | `D` / `Shift+D` / `A` |
| Reload Theme / Preferences | `Ctrl+Shift+T` / `Ctrl+,` |

## License
Copyright 2026 uottawamalek. Licensed under the [Apache License 2.0](LICENSE).

PureClone is an independent project. It is not affiliated with or endorsed by the makers of PureRef.
