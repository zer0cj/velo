# Velo — product definition

## Implementation audit (0.3.0, 29 November 2026)

The sections below describe the product target, not a guarantee that every listed feature has shipped. This table records the current implementation and supersedes older present-tense claims in this document.

| Area | Current status |
|---|---|
| Explorer workflow | Implemented: thumbnail grid, multi-selection, resizable folders/info/preview panels, context menus, new folders/text documents, batch rename and editing. |
| Drag and drop | Added in 0.2.2: drag selected image thumbnails onto a folder in the left panel to copy; Shift-drag moves. Targets highlight; collisions receive new names. Incoming local images/folders work in viewer and editor; multiple images become a selection/batch. Editor drops preserve unsaved work. Shell drag-out is enabled. Folder reparenting and virtual attachments are not implemented. |
| Practical editing | Implemented: crop/straighten/rotate/flip, light/color controls, resize, undo/redo, hold-to-compare and channel inspection. Batch crop is intentionally disabled. |
| Color and precision | Implemented: embedded RGB profile conversion, monitor-profile presentation, 16-bit editor input/output for PNG/TIFF, linear-light exposure, tagged sRGB exports. Explorer exports now also retain 16-bit channels for PNG/TIFF. |
| RAW and codecs | Partial: Windows-codec RAW decoding only. Bundled RAW preview extraction/development and codec-independent HEIC/AVIF/WebP support remain outstanding. Real camera compatibility testing is still needed. |
| Other formats | Native TGA (raw/RLE, indexed/RGB/grayscale) and PSD merged composites (8/16-bit RGB/grayscale, raw/RLE) are implemented. PSD ZIP/CMYK/PSB/layer rendering remain unsupported. GIF playback handles offsets, transparency, disposal, timing and loop counts; Space pauses/resumes. Animations over 1,000 frames or 64 MiB of cached previews stay still. WebP animation remains outstanding. |
| Inspection tools | Channel viewing and hold-to-compare, sampled RGB histograms (H), clipping overlays (J), and comparison of two to four selected explorer images (C or context menu) are implemented. Comparison is fit-to-panel; synchronized zoom/pan remains outstanding. |
| Wide gamut / HDR | No wide-gamut working space or HDR output yet. Higher precision currently remains within an sRGB SDR workflow. |
| Export controls | Viewer and editor export offer format, JPEG quality and resize controls. The editor Export panel previews the filename, dimensions and bit depth; selections apply to batch copies. PNG/TIFF retain 16-bit channels in both export paths. Full per-image batch output previews and a shared export dialog remain incomplete. |
| Performance | Background decoding, thumbnail generation, prefetch and caching exist. Image folder enumeration and sorting now run on a worker, discarding stale results during rapid navigation. Library subfolder enumeration and final UI list updates still run synchronously. Active decodes are not interruptible; latency targets remain unvalidated across a representative library. |
| Packaging / associations | Machine-wide Program Files installer; per-user preferences. All 29 registered formats are checked/repaired, with Windows user confirmation required for default-app changes. |
| Printing | Uses Windows Print Pictures. No dedicated Velo contact-sheet designer/exporter. |

Validation also covers native format fixtures and truncation rejection, histogram/overlay export isolation, 16-bit explorer exports, comparison caching and selection preservation, stale folder results, GIF compositing and playback. Manual camera-file/display validation remains outstanding.

Earlier validation for 0.2.2 covers actual shell drag data/target callbacks, copy and Shift-move between temporary folders, collision preservation, multi-selection, explorer refresh, cancellation, incoming drops, and edit/save protection. Manual drag testing with the installed app and other applications remains useful.


## What it is

Velo is a fast Windows image viewer with a separate, on-demand editing mode. It is designed for opening a folder, moving through its images immediately, and doing common practical tasks without loading a large editing suite.

The default experience is a full-bleed image with a small floating **VELO** control in the top-left corner. The control opens the available actions when needed. Browsing stays simple and responsive; heavier editing tools start only when the user enters Edit mode.

## Product principles

- **Show the image first.** Keep the photo full bleed, with no frame around it. Place controls in small translucent panels over the image and keep them hidden or compact when they are not needed.
- **Make browsing immediate.** The viewer should feel like a quick image utility, not a catalog that must finish importing before it becomes useful.
- **Keep the viewer light.** Do not load editing components, batch-processing libraries, or background indexing work into the normal viewing session.
- **Make editing an explicit step.** Users can opt into a slightly heavier editing session when they need more tools.
- **Preserve originals by default.** Editing and batch operations should save copies unless the user explicitly chooses to overwrite. The only exception is rotation in Quick View, which saves to the file without quality loss (see Rotate).
- **Never permanently delete.** Deleting always sends files to the Recycle Bin.

## Mode 1: Quick View

Quick View is the default mode and the main reason to use Velo. It opens an image or folder and displays the first available image as soon as it can. It does not wait for a library import or thumbnail scan to finish.

### Navigation

- **Left Arrow** opens the previous supported image in the current folder.
- **Right Arrow** opens the next supported image in the current folder.
- **Mouse wheel** moves through images one at a time. Scrolling down advances; scrolling up goes back. The direction should be consistent and configurable if user feedback calls for it.
- Navigation follows the current folder's displayed sort order. The initial default is filename order; the user can choose another sort order.
- When the user opens one image from File Explorer, Velo treats its containing folder as the browsing set. An image opened from File Explorer or the desktop always starts in Quick View, even if Explorer was open last time; opening a folder reopens Explorer if it was left open.
- Navigation does not wrap from the last image to the first unless the user enables looping.
- The current image remains visible while the next image is decoded. Velo should avoid blank flashes during navigation.

### Folder changes

Velo watches the open folder and refreshes when files are added, removed, renamed, or changed, where Windows reports those changes reliably (local drives, most removable drives).

- New images appear in their sorted position without interrupting the current image.
- Removed images disappear from navigation and the filmstrip. If the current image is removed by another program, Velo moves to the next image.
- If the current image is changed by another program, Velo reloads it.
- On drives where change notifications are unreliable (some network shares), Velo does not poll. **F5** refreshes the folder manually.

### Supported formats

Velo opens these formats in Quick View and Edit mode:

| Format | Extensions | Notes |
|---|---|---|
| JPEG | .jpg, .jpeg, .jpe, .jfif | |
| PNG | .png | Including transparency |
| GIF | .gif | Animated GIFs play and loop |
| WebP | .webp | Including animated WebP |
| AVIF | .avif | |
| HEIC / HEIF | .heic, .heif | The default format for iPhone photos |
| TIFF | .tif, .tiff | Including multi-page files (see below) |
| BMP | .bmp | |
| TGA | .tga | |
| PSD | .psd | Shows the flattened composite stored in the file; layers are not shown |
| Camera RAW | .cr2, .cr3, .nef, .arw, .dng, .orf, .rw2, .raf, .pef, .srw | Shows the preview image stored in the file (see below) |

**Multi-page TIFF.** Velo opens on the first page and shows a small page indicator (for example, "Page 1 / 4"). **Page Up** and **Page Down** move between pages; the arrow keys and mouse wheel still move between files. Rotating a multi-page TIFF rotates every page.

**Camera RAW.** Velo does not develop RAW data. It shows the full-size JPEG preview that cameras store inside RAW files, which is fast and matches what the camera showed. If a file has no usable preview, Velo shows a message instead of an image. Rotating a RAW file changes only the on-screen view and is never written to the RAW file. In Edit mode, edits and batch exports work from the preview image and always save as a new file.

Velo should bundle its own decoders where Windows does not include them, so formats work without the user installing Microsoft Store codec extensions. HEIC in particular depends on the paid HEVC extension when using Windows' built-in codec.

PSD files saved without Photoshop's "Maximize compatibility" option have no stored composite image. Velo shows a clear message for these rather than trying to render the layers.

### Default app

Velo registers itself for the current user (no administrator rights needed) as an app that can open every supported format, so it appears in **Settings > Default apps** and in **Open with**. Windows doesn't let apps make themselves the default, so Velo asks instead:

- A few seconds after startup, Velo checks in the background which supported formats open with another app.
- If any do, a small glass banner offers **Set as default** (opens Velo's page in Default apps), **Not now** (asks again next launch), and **Don't ask again**.
- When the user returns from Settings, Velo checks again and confirms when it has become the default.
- **Set as default viewer…** in Velo's Settings opens the same Windows page at any time.

### Color

- Velo displays images in sRGB.
- Images with an embedded color profile (for example, Adobe RGB or Display P3) are converted to sRGB for display. Images without a profile are treated as sRGB.
- Velo does not use the monitor's color profile, and does not support wide-gamut or HDR display in the first version. These can be added later as optional modes.

### Quick actions

The compact floating VELO control expands to reveal a short action menu. Common actions include:

- Open Edit mode
- Rotate left or right
- Delete (to the Recycle Bin)
- Rename the current file
- Resize or export a copy
- Print
- Open the containing folder

- Add to or remove from favorites
- Show library

The viewer also supports zoom-to-fit, actual-size viewing, and basic image information. Controls should not permanently cover important parts of the photo; the user can dismiss the expanded menu and return to the minimal view.

A small **Edit** button in Quick View's top bar, beside the window buttons, opens the image in Quick edit (Edit mode). Shortcuts: **E** opens Edit mode, **F2** renames, **Ctrl + S** resizes or exports a copy, **Ctrl + P** prints, **Ctrl + ,** opens Settings, **Ctrl + O** opens an image, **Ctrl + Shift + O** opens a folder in Explorer, and **Alt + Up** goes to the parent folder. Rename, export and settings open as small glass dialogs over the image; **Esc** or a click outside closes them.

- **Rename** applies to the current image. The name is selected without its extension, as in File Explorer. Velo refuses names Windows can't use, names already taken, and extensions that aren't images (renaming never converts a file). A pending rotation is saved under the old name first.
- **Resize or export** saves a copy, never replacing the original. Formats: JPEG (quality Best / High / Medium / Small), PNG and TIFF. Size is the long edge: Original, 3840, 2560, 1920, 1280 or a custom value; images are never enlarged. Copies are converted to sRGB with the rotation applied to the pixels. For JPEG and TIFF, the date taken, camera and exposure details and copyright are kept; location and other metadata are left out, since copies are usually made for sharing. With a selection, Velo asks for a folder and numbers any name that's taken. Export runs in the background; the last choices are remembered.
- **Print** opens the Windows Print Pictures dialog with the current image or the selection.

### Settings

- **Sort images by** Name (default), Date modified, Size or Type, ascending or descending. Applies to folders and to Favorites.
- **After the last image:** stop (default) or loop back to the first.
- **Scrolling down shows** the next image (default) or the previous one.
- **Default app:** shows which image types don't open with Velo, opens Velo's page in Default apps, and turns the startup reminder back on or off.

### Zoom

- **Ctrl + mouse wheel** zooms in and out around the pointer.
- **Ctrl + =** (Ctrl + Plus) zooms in and **Ctrl + −** zooms out, centred on the image.
- When zoomed in, drag with the mouse to pan. The mouse wheel without Ctrl still moves to the next or previous image.
- Moving to another image returns to zoom-to-fit.
- Zooming beyond screen size loads the full-resolution image in the background; the screen-sized preview stays visible and is sharpened when the full image is ready.

### Rotate

- Rotate left and right apply to the displayed image immediately.
- The rotation is saved to the file automatically when the user moves to another image, changes folder, opens Edit mode, or closes Velo. There is no separate save step.
- Rotating back to the original orientation before moving on saves nothing.
- JPEG files are rotated losslessly. Lossless formats such as PNG and TIFF are re-saved without quality loss. Image metadata is kept.
- If a file cannot be rotated without quality loss (for example, some lossy WebP or HEIC files), Velo does not overwrite it. It shows a short notice and offers to save a rotated copy instead.
- If saving fails (for example, the file is read-only or on a disconnected drive), Velo keeps the rotation on screen, shows a short notice, and does not block navigation.

### Selecting and deleting

- In Explorer, the thumbnail grid supports multiple selection: **Ctrl + click** adds or removes an image, and **Shift + click** selects a range. **Ctrl + A** selects every image in the folder.
- With nothing selected, actions apply to the current image. With a selection, Delete and batch actions apply to the selected images.
- **Delete** and **Shift + Delete** both send the current image, or the selected images, to the Recycle Bin. Velo never permanently deletes files, including with Shift + Delete.
- No confirmation prompt is shown, because files can be restored from the Recycle Bin.
- After deleting, Velo shows the next image in the folder, or the previous image if the deleted one was last.
- If a file is on a drive without a Recycle Bin (such as some network or removable drives), Velo does not delete it. It explains that the file can't be sent to the Recycle Bin and leaves it in place.
- Deleted images are removed from favorites.

### Light library

Quick View has two states. The default is **minimal**: the photo, the small VELO control and the Edit button. Double-clicking the photo, pressing **Tab**, or choosing **Open explorer** switches to **Explorer**, which shows a thumbnail grid, a folder tree, selection details, and batch actions. Pressing Tab again returns to the photo.

The flow runs Quick View → Quick edit → Explorer: Quick edit's top bar has a small **Explorer** button that closes Quick edit (asking about unsaved edits first) and shows the same image in Explorer. It reuses the open Velo window when there is one, otherwise it starts Velo in Explorer.

The library is intentionally small:

- **Folders**: a folder tree read directly from disk. Opening a folder starts browsing immediately; nothing is imported.
- **Recent folders**: a short list of recently opened folders.
- **Favorites**: images the user has marked as favorites. This is the only information Velo stores about the user's photos.

Velo stores favorites as a small list of file paths alongside its settings. It does not create a database or search index, and it does not modify the image files. If a favorite is moved or deleted outside Velo, it is removed from the list or shown as missing; Velo does not search the disk to find it.

The library does not include ratings, tags, keywords, collections, or search across folders.

## Mode 2: Edit

Edit mode provides practical, lightweight image work. It may take longer to open than Quick View, but it should not change the speed or memory footprint of a normal viewing session.

### Editing features

- Rotate and straighten an image.
- Crop an image.
- Make a small set of basic light and color adjustments.
- View individual channels with a five-way toggle at the top of the editor: **Color, R, G, B, A**. Each single channel is shown in grayscale. **A** shows the alpha channel and is disabled for images without transparency. The channel view only changes what is displayed; it does not affect the saved image. This is available in Edit mode only.
- Resize one image or a selected group of images.
- Batch rename with a filename pattern and an incrementing number.
- Preview output names and dimensions before starting a batch.
- Choose output format, quality, and destination folder.
- Print an image or a simple contact sheet.
- Save edited images as copies by default.

The editing interface uses the same full-bleed photo canvas and floating glass panels as Quick View. Its panels expose more controls but should remain visually secondary to the image.

### Edit mode, first version

**E** (or **Edit image** in the VELO menu) opens the current image in `VeloEdit.exe`. Quick View stays open underneath and saves any pending rotation first. Implemented:

- **Top bar:** the Color / R / G / B / A channel toggle (A only for images with transparency), Undo and Redo, Compare (press and hold, or hold **\\**, to see the original), and **Save copy**.
- **Tools** (floating on the left): Adjust, Crop & straighten (**C**), and Resize.
- **Adjust:** Exposure (±2 stops), Contrast, Highlights, Shadows, Temperature, Tint and Saturation. The sliders update the photo live; double-click a slider to reset it; each group has a Reset.
- **Crop & straighten:** drag the edges or corners; aspect ratios Free, Original, 1:1, 4:3, 3:2 and 16:9; straighten ±45°; rotate left or right; flip. The crop always stays inside the photo, so straightening never leaves empty corners. **Enter** or **Done** returns to Adjust.
- **Resize:** long edge Original, 3840, 2560, 1920 or 1280, applied when saving.
- **Zoom:** the mouse wheel, Ctrl + / −, Ctrl + 0 (fit) and Ctrl + 1 (100%); drag to pan when zoomed in.
- **Undo** (Ctrl + Z) and **Redo** (Ctrl + Y) cover every change.
- **Saving:** **Save copy** (Ctrl + S) writes "*name* edited" beside the original in the same format (JPEG, PNG or TIFF; other formats save as JPEG). **Save as…** (Ctrl + Shift + S) chooses the name and format. The original file is never overwritten. Copies are sRGB at full resolution, rendered with high-precision intermediates, and keep the same metadata as Quick View's exports.
- Closing with unsaved edits asks whether to save them as a copy.

Not yet in this version: printing a contact sheet, moving to the next image inside the editor, and images larger than the graphics card's maximum texture size (usually 16,384 pixels on a side).

## Two-process design

To protect Quick View's startup and browsing performance, Velo should separate viewing from editing at the process boundary:

1. **`Velo.exe`** is the lightweight viewer. It handles folder navigation, image display, keyboard and wheel input, zoom, lossless rotation, deleting to the Recycle Bin, multiple selection, and the compact action menu.
2. **`VeloEdit.exe`** is launched only when the user selects Edit or a heavier batch task. It contains the editing interface and processing components.
3. When launched from Quick View, the editor receives the current file, selected files, folder, and requested action through a small, explicit handoff. The editor can return the user to the same image and folder when it closes.
4. The two processes should share settings, recent folders, and favorites without requiring the viewer to load the editor's libraries. If a seamless handoff is possible, the viewer can remain open underneath the editor or be hidden until the user returns.

The user should experience this as one product with two modes, not as two unrelated applications. Use a clear Velo Edit window title and consistent visual styling. Keep the viewer process out of the way while editing and close it when it is no longer needed, so the two-process design does not leave unnecessary background processes running.

## Performance expectations

Performance is a core feature. The implementation should prioritize:

- Fast process startup and first-image display.
- Incremental folder enumeration so the first image appears before the whole folder has been scanned.
- Asynchronous image decoding and thumbnail generation so the interface remains responsive.
- Preloading the likely next and previous images in the background, with a small memory limit.
- Reusing decoded image data when the user moves back and forth.
- Avoiding full-resolution decode when a screen-sized preview is sufficient; load full resolution for zoom or editing as needed.
- Cancelling stale decode and thumbnail work when the user changes folders or moves quickly through images.
- Keeping background work quiet: no mandatory catalog import, face recognition, cloud sync, or full-disk scan.

Suggested initial performance goals, to be validated on a defined reference Windows PC and representative photo folders:

- Warm launch to an already-known image: **under 400 ms**.
- First visible preview after opening a typical JPEG: **under 700 ms**.
- Next or previous image, when prefetched: **under 100 ms**.
- Keyboard and wheel input should never wait for full-resolution decoding or thumbnail generation.

These are product targets, not guarantees. Large, unusual, damaged, network-hosted, or slow-storage files may take longer. Show a useful loading or error state without freezing navigation.

## What Velo does not do

Velo is intentionally not a full digital asset management or professional photo-production suite. The first version does not aim to provide:

- A catalog, import workflow, or database. The light library (folders, recent folders, favorites) is the full extent of cataloging.
- Ratings, tags, keywords, collections, or search across folders.
- Cloud photo storage, account sync, sharing, or online galleries.
- Face recognition, AI tagging, automatic keywording, or background analysis.
- Professional RAW development, tethered shooting, panorama stitching, HDR merging, or layer-based compositing.
- A large plugin ecosystem or a complex workspace with dockable panels.
- Video playback or video editing.
- Destructive batch overwrites as the default behavior.
- Permanent deletion. Files are only ever sent to the Recycle Bin.

These exclusions keep the initial product focused. They can be reconsidered later if they do not compromise the viewer's speed and simplicity.

## Product success

Velo is succeeding when a user can open a folder, move through images with the arrow keys or mouse wheel, and get back to their photos without waiting for an import. When a task needs more than viewing, the user can deliberately open Edit mode and complete common edits, renames, resizes, or print jobs without the viewer carrying that extra weight all the time.


### Explorer and batch workflow

Double-clicking the photo in Quick View opens Explorer in the same window. Tab also switches between Explorer and Quick View. Explorer shows a scrolling grid of uncropped thumbnails and filenames, with a folder tree, selection details, and visible Edit, Rename, Save / resize, Select all and View photo actions. Ctrl-click toggles images, Shift-click selects a range, and Ctrl+A selects the folder.

Edit opens the selected images in one editing session. For multiple images, light/color adjustments and the resize setting apply to the whole selection; the first image previews the shared settings. Save copies writes numbered, non-overwriting edited copies beside the originals. Save as chooses an output folder. Batch work runs one image at a time and reports failures while continuing with the remaining images. Cropping and straightening remain individual-image operations. Double-clicking an Explorer thumbnail opens that image in Edit mode.

Rename supports patterns containing {n} (001, 002, ...) and optionally {name} (the original stem). It previews names, keeps extensions, checks the entire plan for collisions, and never replaces existing files. Save / resize uses the existing batch exporter with format, quality, size and destination choices.

The left panel holds Favorites, Recent folders and a folder tree: **Places** (Desktop, Pictures, Downloads, Documents) and **This PC** (every drive: internal drives by name, such as "OS (C:)", and removable, network and optical drives by type and letter, because asking an empty card reader or a disconnected network drive for its name can stall). The tree updates when a drive is connected or removed. Chevrons expand and collapse any folder without leaving the current one; clicking a folder opens it. The open folder's branch is expanded and scrolled into view, starting from the place that holds it, or else from its drive.

Explorer panel dividers are draggable: the vertical dividers resize the folder and info/preview columns while the image grid takes the remaining space. The horizontal divider adjusts the info/preview height split. Overflowing image details scroll with the mouse wheel. Divider positions are remembered, and double-clicking a divider restores its default position. Panels retain minimum sizes, and sidebars hide automatically in narrow windows.

Explorer has a native right-click menu for Copy, Paste, Delete, and New > Folder / Text document. Right-clicking a selected thumbnail preserves the multi-selection; blank space disables item-specific actions. Copy and paste use the Windows file clipboard (Ctrl+C / Ctrl+V), and pastes receive new names on collisions. Delete uses the Recycle Bin. New items have a naming dialog and never replace existing entries. Text documents are listed in the sidebar under Documents and open in their associated app.
