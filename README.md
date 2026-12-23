# DitherStudio

Desktop image editor for macOS and Linux. Requires C++20, CMake 3.21+, Qt 6.4+ Widgets and Concurrent, pkg-config and libwebp. On Debian or Ubuntu install build-essential, cmake, pkg-config, qt6-base-dev, libwebp-dev and optionally ninja-build.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

On Linux run `./build/DitherStudio`. On macOS use `open build/DitherStudio.app`.

## Automated builds

Run from the project directory with Python 3, Ninja and the build dependencies above.

```sh
./build_all.sh --doctor
./build_all.sh
```

On macOS the default builds the native Mac architecture and both x86-64 and ARM64 Linux. It requires macdeployqt, qmake6, the Apple command line tools, QEMU and Visual Lua's prepared x86-64 and aarch64 Linux workers. Set VLUA_CACHE if the cache lives outside ~/.local/share/visual-lua-release. The guest runs with disposable disk writes, restricted networking and loopback SSH. It receives only the inputs listed in scripts/linux-files.txt. Both workers need the libwebp development package. The x86-64 worker uses its cached Qt SDK and AppImage tools. The ARM64 worker uses a separate Qt desktop SDK. The first ARM64 build downloads pinned Qt, Ubuntu and AppImage dependencies via curl and GitHub CLI, verifies SHA-256 hashes and caches them under build/arm-tools. Install 7z, curl and gh on the Mac. Set DITHER_ARM_CACHE to an absolute path to share an existing cache. Dependency installation inside the ARM VM only affects its disposable disk overlay. Avoid running the Visual Lua builder against the same disk at the same time.

- `./build_all.sh --macos` creates dist/DitherStudio.app and a locally signed ZIP, tests the installed app, extracts the ZIP and tests it again.
- `./build_all.sh --linux` builds both Linux architectures on macOS. Use `--linux-arm64` or `--linux-x86_64` for one. ARM64 filenames use the Linux architecture name `aarch64`. Each build produces the executable, an installation tarball including desktop and thumbnail integration, and a portable AppImage in dist/. Add `--no-appimage` to skip the portable package. The plain executable and tarball need compatible Qt and WebP libraries. Prefer the AppImage for distribution.
- On a Linux host the default builds for that host. For AppImage output provide linuxdeploy, linuxdeploy-plugin-qt and appimagetool on PATH and set APPIMAGE_RUNTIME to a matching local type 2 runtime. Set QMAKE to the Qt 6 qmake path if needed.
- `--doctor` checks the source list and host tools without starting a guest. Each build runs the workflow tests. Failed builds may leave earlier files in dist/, so check the exit status before distributing anything.

## GitHub Releases

Run `./build_all.sh --release --dry-run` on the Mac to check the destination, access, patch version and asset names. Before publishing, review the working tree. The release command includes all approved files, including uncommitted changes. Run it on main synced with pixelkarma/DitherStudio using authenticated Git and GitHub CLI.

`./build_all.sh --release` increments only the 0.1.x patch, builds a fresh source snapshot, notarizes the Mac ZIP through Apple, and tests the Linux executable and AppImage. It commits the approved source and version, pushes main and the matching v0.1.x tag together, then publishes a GitHub Release with the notarized Mac ZIP, an executable, installation archive and AppImage for each Linux architecture, and SHA256SUMS. The versioned packages stay under dist/. Ordinary builds keep the existing version.

If the push or upload fails after the release commit, run `./build_all.sh --release --resume` from that commit. It checks local checksums and reuses the same tag and assets. It can finish an existing draft.

## Source hygiene

The Git ignore file lists individual approved files. Add new sources explicitly, including the Linux file list when needed. Keep signing material, private configuration, project samples, models and VM disks outside the checkout. Build and distribution trees are ignored. The build checks approved files for unexpected binary data, symlinks and common secret patterns.

Run `./scripts/check.py` to check the working files or `./scripts/check.py --staged` to check the Git index, including forced additions. The automated build runs the working-file check. Git commits do not run it automatically. Review staged changes before publishing. Pattern checks cannot identify every credential.

## Editing

Open several images or projects at once with File → Open or drop them onto the canvas. Each document gets an independent window. File → New (Cmd+N) creates a white canvas. Choose a preset, enter dimensions and save them with Add Size, or use the clipboard image’s dimensions. Use Cmd+C or Cmd+X to copy or cut a marquee selection from the active layer. Edit → Copy Merged (Cmd+Shift+C) copies the full rendered result from all visible layers. Cmd+V pastes a new layer at the original position in the same document. Other clipboard images paste centered at their original pixel size. Cmd+Shift+V opens the clipboard image as a new document. Use the Window menu to switch and Cmd+W to close a window (Ctrl on Linux). Opening an already open project activates its window.

Use the Layer menu or expand Layers to add, import, duplicate or delete a layer. Drag rows to reorder them, double-click a name to rename it, and use the checkbox to toggle visibility. Imported layers open centered at their original pixel size with Transform active. Opacity affects the selected layer. Painting targets the active layer. The visible stack shares one dither pattern.

Right-click a layer or use Layer → Remove White or Remove Black. Gradual turns gray into partially transparent black or white. Hard Cut clears matching pixels and keeps the others unchanged. Threshold starts at 0 for pure white or black. Raise it to include nearby grays. Layers with an active effect show α. Reopen the command to adjust it or choose Reset Tone to Alpha to restore the original pixels.

Press V for Move. Drag to reposition the active layer, or drag inside a marquee to move only the selected pixels. Release to commit the move or press Escape during the drag to cancel.

Drag a Rectangular Marquee to limit painting or transform part of the selected layer. Drag inside the red marquee to reposition it or outside to draw another. The square handles resize the selection and the round handle rotates it without changing pixels. Cmd+T transforms the selected pixels or the whole layer. While transforming, Undo and Redo step through handle adjustments. Drag inside to move, drag handles to resize, hold Shift to keep proportions, and drag the round handle to rotate. Enter applies, Escape cancels, and Cmd+D clears the marquee. Whole-layer transforms preserve the source. Transforming a selection edits its pixels.

Drop a photo into the window. Expand Image to resize or change the grayscale conversion. Click the lock between width and height to adjust them independently. Use the Image menu to rotate or flip the canvas, or the Layer menu to rotate or flip only the active layer. Crop starts with the full image. Drag an edge or corner to resize the box, drag inside to move it, or drag the round handle above it to rotate the image. The image scales as needed to fill the crop. Enter applies the crop and Escape cancels it. Both return to Pan. Set the final pixel dimensions before judging the pattern. Opening a photo flattens transparency onto white. Importing it as a layer preserves transparency. At the bottom of Image, Grays sets the number of gray levels. Ink and Paper set the two output colors and their transparency.

Filter → Invert (Cmd+I), Blur, Gaussian Blur and Sharpen edit the selected pixels on the active layer. Gaussian Blur previews the radius on the canvas as you adjust it. With no marquee, they affect the entire layer. Each application is one undo step.

Image → Pixelation reduces grayscale sampling resolution after tone adjustments and before dithering. Inspect the effect in Adjusted. 0% keeps full detail, 50% samples at three quarters of each dimension and 100% samples at half width and height. The output dimensions and dither grid stay unchanged.

Click the crosshair beside Black or White to sample that point from the image. Drag the black and white handles below the Levels histogram and the gamma handle above it. Release to focus the matching input. Use Up or Down for one step, Shift with Up or Down for ten, or type a value. Double-click a handle to reset it. Gamma is shown as a percentage with 100% neutral.

Open Tone & Texture → Texture for Smooth, Edge aware and Despeckle. Double-click a slider to reset it. After selecting a dither pattern, use Up and Down to cycle through the list. Click the three dots beside the pattern or press P to open Compare patterns. The browser samples the center of the visible image at output resolution. Click a star or press Space to mark a favorite. Show favorites filters the grid. Favorites appear first next time the browser opens. Diffusion will differ on the full image because adjacent pixels affect the result.

Drag the divider in Split view to compare adjusted grayscale with the result. Pan with two fingers or middle-drag. Pinch or use the wheel to zoom. Tab moves between controls. F toggles panels outside editors and dialogs. Hold Space to inspect adjusted grayscale outside editors and dialogs. Shift+Up/Down nudges values by 10 (2 for short ranges). Use [ and ] to decrease or increase brush diameter by one pixel. In Match Tone, use Shift+[ and Shift+] to decrease or increase tolerance by one. At 100% one image pixel maps to one physical display pixel.

Select a brush to show its options beside the view buttons. Presets and Reset All are in Edit. Export is in File. Use the shape button to select Circle, Square or Triangle. Each brush remembers its shape, size and opacity during the session. Opacity applies once per stroke for Pencil, Paintbrush, Clone, Smooth, Eraser and Match Tone. Retracing a path without lifting keeps the same strength. Lift and start a new stroke to build up the effect.

Match Tone samples the adjusted gray at the start of each stroke. Drag across a gradient to flatten only pixels within the tolerance, measured in gray levels from 0 to 50. At the default tolerance of 16, starting on gray 120 targets 104 through 136. At 100% opacity and the default 0% Feather, they become 120. Raise Feather to soften the edges without changing the tolerance. Match Tone and Paintbrush remember separate Feather settings. Lower opacity blends once per stroke. This brush operates before dithering.

Pencil paints hard edges. Paintbrush works before dithering and fades toward the edge of the selected shape. Hover to preview the paint inside the outline. Pause briefly to see the resulting dither pattern. Feather sets how much of the tip fades, from 0% for a hard edge to 100% for a fade from the center. Click either overlapping square on the left toolbar to set the foreground or background. X swaps them and D restores black over white. Click a gray swatch or release the slider to select a gray and close the picker.

With Pencil, Paintbrush or Paint Bucket selected, hold Option (Alt on Linux) to magnify a 9 × 9 pixel area. Use the arrow keys to move the target one image pixel at a time, even when zoomed out. Click to sample the outlined pixel, then release Option to paint. Sampling reads the adjusted gray before dithering. It changes the brush without touching the image or undo history.

The tool strip contains Pan, Move, Rectangular Marquee, Crop, Transform, Pencil, Paintbrush, Clone, Smooth, Eraser, Match Tone and Paint Bucket. Clone marks the source with a crosshair and previews the texture inside the brush outline before you click. In Dithered view, pause briefly to see the pattern recalculated at the destination. Click once to sample, then paint. Hold Option (Alt on Linux) to hide the preview while keeping the selected outline and size. Click to resample. Right-click also resamples. Smooth reduces local texture before dithering and protects high-contrast edges. Eraser (E) previews the result inside the outline and removes image pixels and paint from the active layer. Check All Layers to erase through every layer, including hidden ones. A marquee limits the stroke to the selection. Undo restores the entire stroke. Extreme reductions can hide a single-pixel edit until you zoom the output dimensions back up.

Paint Bucket fills with the foreground gray. The clicked pixel determines which tones match. Contiguous is on by default. Turn it off to fill matching areas across the image. Tolerance ranges from 0 to 50 and measures the maximum difference from the starting gray. Only horizontal and vertical neighbors connect.

Enable Contiguous to apply this boundary to Pencil, Paintbrush, Clone, Smooth, Eraser and Match Tone. Each stroke uses the region under the first press until you lift. Turn Contiguous off to paint across separate areas again.

Save writes a .dstudio project with the full-resolution imported image, settings and layers. The source file is no longer needed to reopen the project. Keep it for original metadata, transparency or color profiles. Import converts tagged images to sRGB and composites transparency onto white. Undo history is session-only. Export writes the current result without overlays. Use Cmd on macOS or Ctrl on Linux with S to save, Shift+S for Save As, E to export, 0 to fit and 1 for actual pixels.

## License and privacy

DitherStudio by [pixelkarma](https://pixelkarma.com) is released under [The Unlicense](LICENSE).
The app uses no AI. All image processing happens locally. See [Privacy](PRIVACY.txt)
and the [third-party notices](notices/NOTICES.txt). These are accessible from Help.

## Developer ID release

Run `./build_all.sh --macos --notarize`
from the project directory in a login session with Keychain access. The script reads
Visual Lua's saved certificate fingerprint and notary profile name. Override them
using DITHER_SIGN_ID and DITHER_NOTARY_PROFILE if needed. DITHER_KEYCHAIN optionally
selects an explicit signing keychain. Keep credentials outside the repository.

This sends the signed build to Apple. Only an accepted, stapled and verified app
is archived as a notarized ZIP under dist/. Use `--signed` for a Developer ID test ZIP without notarization. The adjacent app and local ZIP remain ad hoc signed. Review the dependency notices and corresponding source availability
when changing the bundled libraries.

## Project thumbnails

New projects use DST2 exclusively. Earlier .dstudio files cannot be opened. Each save writes four ASCII bytes `DST2`, a big-endian unsigned 32-bit byte count, the PNG preview and the editable project data. The preview shows the final output without editor overlays at up to 512 pixels on the long edge. File → Recent Projects displays up to ten saved or opened projects. Clear List removes the saved paths without deleting any files.

### macOS

The app bundles Finder thumbnail and Quick Look preview extensions for macOS 12 and later. Install the bundle in Applications and launch it to register the project type. Check Quick Look extensions in System Settings if previews are disabled.

### Linux

Install into a prefix on PATH and XDG_DATA_DIRS. For a system package with prefix /usr, refresh the MIME database with `update-mime-database /usr/share/mime` and the application database with `update-desktop-database /usr/share/applications`. GNOME and KDE versions supporting external .thumbnailer entries use the same helper. Enable previews in the file manager. The helper accepts an input project path, output PNG path and requested pixel size.

### Windows Explorer

Build the standalone handler from a Visual Studio developer PowerShell with the Windows SDK and C++ tools. Choose the architecture matching Explorer. The following commands target x64. Keep the installed DLL in place while registered.

```powershell
cmake -S previews/windows -B build/explorer -A x64
cmake --build build/explorer --config Release
cmake --install build/explorer --config Release --prefix "$env:LOCALAPPDATA/DitherStudio"
& "$env:LOCALAPPDATA/DitherStudio/bin/register.ps1"
```

Run the same registration script with `-Uninstall` before removing the DLL. Registration is per user and does not change the default application for opening projects.
