[![License: GPL-3.0](https://img.shields.io/static/v1?label=License&message=GPL-3.0&color=blue)](LICENSE)
[![Krita](https://img.shields.io/static/v1?label=Krita&message=5.3%20Windows&color=3aa5dc)](https://krita.org)
[![YouTube](https://img.shields.io/static/v1?label=YouTube&message=@VictoryLuode&color=red&logo=youtube&logoColor=white)](https://www.youtube.com/@VictoryLuode)
[![ArtStation](https://img.shields.io/static/v1?label=ArtStation&message=victoryluode&color=0077b5&logo=artstation&logoColor=white)](https://www.artstation.com/victoryluode)
[![X](https://img.shields.io/static/v1?label=X&message=@victoryluode&color=black&logo=x&logoColor=white)](https://x.com/victoryluode)
[![Website](https://img.shields.io/static/v1?label=Website&message=victoryluode.com&color=ff5200)](https://www.victoryluode.com)

# TFM — Tool & Filter & Menu

![TFM](assets/tfm-hero.jpg)

Custom **menus**, **native filters**, **Advanced Selection**, and an **asset library** for Krita — one plugin under **Tools → TFM**.

## Highlights

- **Custom menus** — create lists or pie menus, nest items, assign shortcuts and import or export your layout.
- **Native filters** — adjust Bloom, Film Grain, Lens Flare, Anamorphic Flare, Guided Color Match, Background Removal and blur effects through `kritatfm.dll`.
- **Vulkan compute** — GPU work runs in a separate `tfm_vulkan_worker.exe` process. Set a global preference or choose a backend for a single filter.
- **Advanced Selection** — preview and refine luminance, channel or sampled-color selections. Apply a selection or add a transparency mask.
- **Asset Library** — store and reuse paint layers, filter layers and groups. Filter the current folder by name, tags or favorites.
- **Quick Image Search** and **Layer Color Space** are optional tools under Configure TFM → Tools.

## Working with existing artwork

New 8-bit filters use the same RGB order as high-depth images. Older configurations keep their original channel order. Where available, clear **Preserve legacy 8-bit colors** to update a filter after checking the preview.

### Reuse an editable asset

Save a layer or group to the library. Drag it onto the canvas to center it at the drop point, or choose **Insert at original position** for saved coordinates. **Insert at view center** uses the current view. Review the list of unsupported nodes before accepting a partial save. If a damaged package still has its separate preview, you can explicitly import that image as a flat copy. Encoding editable packages runs in the background after Krita supplies the layer data.

- Editable groups, local filter layers, masked layers and raw paint data use a `.png.tfmasset` package alongside the PNG preview. The package includes its own preview and can be dropped into the library on its own. The separate PNG only provides a flattened image.
- Ordinary PNG assets can have a `.png.json` file for placement and color settings. Older editable JSON assets remain readable. Keep the image and its companion files together when moving them outside the library.
- Favorites, tags and source links live in an optional `.png.tfm-tags.json` file. In Quick Image Search, right-click a loaded preview and choose **Save to Asset Library** to add it to **References** with the available title and source.
- RGBA 16-bit assets keep their precision. Raw floating-point and other native data require a matching color model, depth and installed ICC profile. ICC files are not embedded.

### Refine a selection

Choose **Sample canvas** and click to start a color sample. Shift-click includes another color and Alt-click excludes one. Press Esc to leave sampling. Use **Grow / shrink**, **Feather** and **Contrast** to refine the edge. Preview **Replace**, **Add**, **Subtract** or **Intersect** before applying. **Create Transparency Mask** uses the combined preview on the active layer and keeps the current selection. Sampling uses an 8-bit display projection.

### Tune effects and shortcuts

- **Compute backend** offers **Default (Settings)** to follow the global choice and **Auto (independent)** to let one filter decide. For new Bloom configurations, Auto favors CPU for diffusion on standard 8-bit sRGB images. Other color formats use the same preference from 3840 × 2160 pixels upward. An explicit GPU choice still requests Vulkan within device and memory limits.
- Bloom keeps manual controls. With diffusion enabled, the optional **Quick preview** shows an approximate composite, highlights or glow in a small thumbnail. Check the full canvas for final color and detail. **Lens warmth** tints the full image.
- Lens Flare has **Edge light falloff** in its detailed controls. Film Grain has separate tonal weights for shadows, midtones and highlights. Guided Color Match can protect near-neutral colors.
- In the menu editor, find menus or commands, copy or paste items from the context menu, and undo or redo edits before saving. A shortcut takeover keeps the other bindings on the original action. **Recovery** can restore a binding even after its menu has been removed.

## What's new in 0.1.12

- Editable assets use portable `.tfmasset` packages that preserve nested transparency masks, local filter coverage and raw pixel blocks, with drop-point or original-coordinate placement, folder search, tag editing and sending image search previews to **References**.
- Menu editor adds command/menu search, item copy/paste, undo/redo before saving, alternate-shortcut preservation during takeover and per-menu binding recovery.
- Filters add independent per-filter **Auto** backend selection, Bloom quick preview (composite / highlights / glow), tonal Film Grain weights, Lens Flare edge light falloff, neutral protection in Guided Color Match and CPU thread control for Background Removal.
- Advanced Selection adds canvas color sampling (Shift to include, Alt to exclude), edge refinement (grow/shrink, feather, contrast), combined selection previews and creating a transparency mask while keeping the active selection.

Full changelog: [RELEASE_NOTES.md](RELEASE_NOTES.md).

## Demo

<a href="https://github.com/VictoryLuode/Krita-TFM/releases/download/0.1.6/tfm-demo-1.mp4"><img src="assets/tfm-demo-1.gif" alt="TFM demo 1" width="720"></a>

*Quick Tool / popup actions while painting* — [Demo 1 (mp4)](https://github.com/VictoryLuode/Krita-TFM/releases/download/0.1.6/tfm-demo-1.mp4)

<a href="https://github.com/VictoryLuode/Krita-TFM/releases/download/0.1.6/tfm-demo-2.mp4"><img src="assets/tfm-demo-2.gif" alt="TFM demo 2" width="720"></a>

*Asset Library — browse categories and place cutouts* — [Demo 2 (mp4)](https://github.com/VictoryLuode/Krita-TFM/releases/download/0.1.6/tfm-demo-2.mp4)

![Quick Tool](assets/tfm-quicktool.jpg)

*Quick Tool popup (shortcut **Q**) — nested filters and TFM actions at the cursor*

## Install

> **Requires Krita 5.3 on Windows (Qt5 build).** Close Krita before installing or updating.

**OS support:**

- [x] Windows (10, 11) — Krita 5.3 Qt5
- [ ] Linux
- [ ] macOS
- [ ] Android

1. Download the latest packaged `TFM-*.zip` from [Releases](../../releases).
2. Copy everything under `resource/` into your Krita **resource** directory.
3. Copy `kritaplugins/kritatfm.dll` and `kritaplugins/tfm_vulkan_worker.exe` into the Krita install `lib/kritaplugins/` folder (same directory).
4. Start Krita and enable **TFM** under **Settings → Manage Resources → Python Plugin Manager** if needed.

Settings and menu lists live under `<ResourceDirectory>/TFM/`. Optional BiRefNet models for Background Removal go under `TFM/background-removal/models/` (`BiRefNet-lite-F16.gguf`, `BiRefNet-dynamic-F16.gguf`). They are not in the zip — use **Configure TFM → Filters → Open BiRefNet models folder** (writes a local `README.txt`) after installing compatible GGUF weights. Focus/Motion Blur discover a local GIMP install for GEGL modules and never ship those DLLs in the TFM zip (see `docs/gegl-isolated-runtime.md`).

## Quick start

**Tools → TFM → Configure TFM**

- **Menus** — build Quick Tool (and other lists), add Krita actions / filters / scripts, bind shortcuts.
- **Filters** — enable TFM filters and set defaults / **Compute backend**, then **Save Filters**; the native plugin re-syncs the registry (restart only if a Filter menu label stays stale).
- **Tools** — turn on Advanced Selection, Asset Library, Quick Image Search, Layer Color Space (checkboxes apply immediately).
- **Settings** — window size, CPU threads, GPU memory budget, default filter backend.

Open the cursor popup with your list shortcut (often **Q** for Quick Tool), or use **Select → Advanced Selection…**.

## Community

- [Report a bug](../../issues)
- [Latest release](../../releases)

## Build from source

See [SOURCE-NOTES.md](SOURCE-NOTES.md). Filter plugin: `python native/fx/build.py`.

## License

[GPL-3.0](LICENSE).
