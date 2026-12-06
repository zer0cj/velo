# Color, precision, and RAW milestones

## Version 0.3.0

The explorer export path now shares the editor's 16-bit PNG/TIFF output precision. Both paths normalize to 16-bit sRGB before scaling, preserve alpha, and embed the sRGB profile. JPEG remains an 8-bit output format.

Editor inspection (H) shows an RGB histogram of the edited crop at a maximum 384-pixel sample edge. J overlays black pixels in blue and clipped channels in red. Fully transparent pixels are excluded, translucent colors are unpremultiplied for analysis, and inspection overlays never enter saved files. These are sampled display-space indicators, not sensor RAW clipping measurements.

The Export panel chooses Auto/JPEG/PNG/TIFF and JPEG quality (100/92/80/70), and shows the output dimensions and suggested filename. Batch copies use the same settings. Explorer comparison accepts two to four selected images via C or the context menu; Esc returns with the selection intact.

TGA decoding handles indexed, grayscale and truecolor files, raw/RLE packets, origin flags, and TGA 2.0 alpha attributes. PSD support reads merged RGB/grayscale composites at 8/16-bit depth with raw/PackBits compression and embedded RGB profiles. ZIP, CMYK, PSB, individual layers, and comprehensive real-Photoshop transparency fixtures remain outstanding. Native normalized channel depth is labeled explicitly in the info panel.

GIF playback composites logical-canvas frames with transparency and disposal modes, respects delays/loop counts, and supports Space to pause/resume. Oversized animations fall back to a still preview (1,000-frame / 64 MiB cache limits; logical canvases above 128 MiB are rejected). Editing/exporting a GIF uses its composited first frame. WebP animation and bundled codecs remain outstanding.

Image folder scans and sorting run in the background with stale-result rejection. Subfolder tree building, final list updates, and cancellation of in-flight image decoding remain performance work.

Standalone RAW, wide-gamut working spaces, HDR output and physical display validation are still outstanding. The features above do not change that boundary. Network dependency retrieval remains unavailable in this environment.

Implementation references: [WIC GIF metadata](https://learn.microsoft.com/en-us/windows/win32/wic/-wic-native-image-format-metadata-queries), [Adobe PSD specification](https://www.adobe.com/devnet-apps/photoshop/fileformatashtml/).

## Earlier precision build

`build/precision/Release` adds a 16-bit-per-channel sRGB editor pipeline. Source data is normalized and color-converted at 16-bit precision, retained on the CPU for device recovery, and uploaded to 16-bit GPU textures. Reduced previews retain that precision. Effects use 32-bit floating-point intermediates.

Exposure now converts sRGB to linear scRGB, applies the exposure gain, then converts back for the remaining adjustments and display. A +1 EV change doubles linear light; it no longer doubles gamma-encoded sRGB values. This changes the appearance of the exposure slider compared with previous builds. Other tonal/color controls remain in their documented sRGB domain.

Editor PNG and TIFF copies use 16-bit channels (including alpha); Save As identifies those formats. JPEG copies remain 8-bit and flatten transparency on white. Quick View/explorer display decoding remains 8-bit; version 0.3.0 upgrades the explorer's direct resize/export path to 16-bit output.

Precision tests verify over 1,000 distinct gradient levels through decoding, GPU rendering, saving, and reopening both PNG and TIFF. They also verify the numerical +1 EV result, premultiplied transparency, JPEG flattening, and unchanged reduced-preview dimensions at 96/144/192 DPI.

The standalone RAW dependency is still blocked: both the LibRaw release site and GitHub source-archive downloads failed to connect. No LibRaw code is bundled. Wide-gamut working spaces, sensor-level RAW development, and HDR presentation remain outstanding; the new editor pipeline is higher precision but still limited to sRGB gamut and SDR presentation.

## Earlier color build

Implemented in the color build:

- Embedded RGB ICC profiles take precedence over EXIF color-space hints. Viewing and exporting use the same conversion to sRGB. Conversion failures no longer silently produce incorrectly interpreted colors.
- Viewer, explorer thumbnails/preview, and editor are composed in sRGB and converted to the monitor's Windows-reported ICC profile at presentation. Monitor changes are detected during rendering; assigned profiles are checked every two seconds, with transforms cached until the profile changes. An unavailable or unsupported monitor profile falls back to sRGB presentation.
- JPEG, PNG, and TIFF exports embed the Windows standard sRGB ICC profile. Monitor transforms never enter saved pixels.
- Explorer information includes source pixel depth, color-conversion status, and decoding route.
- Common RAW extensions are browsable and registered for Open With. Decoding uses installed Windows WIC codecs. RAW containers are treated as a single photograph rather than multipage TIFF. Missing/unsupported decoders produce an actionable message. RAW editing exports rendered copies in ordinary image formats.

Limits of the earlier color build (the precision build supersedes its editor precision):

- This is an 8-bit sRGB SDR working pipeline. Tagged Adobe RGB, P3, and ProPhoto RGB images are converted into that space; their full gamut and original precision are not retained. Source bits per pixel in the info panel describes the source format, not editing precision.
- There is no linear-light viewing switch, high-precision RAW development, HDR output, or soft proofing yet.
- RAW support depends on the installed Windows codec and its camera coverage. No standalone RAW decoder or embedded-preview extractor is bundled. Downloading LibRaw failed in the development environment; integrating it remains outstanding.
- Camera-file decoding, calibrated multi-monitor accuracy, and HDR/Advanced Color hardware need manual validation. Automated graphics tests cover successful presentation and DPI recreation, not physical display accuracy.

Validation: `tools/test-workspace.ps1` covers explorer interactions, batch editing, and `tests/color.cpp`. Color checks export and reopen all three formats, verify embedded ICC contexts, round-trip colored pixels through the background decoder, check RAW recognition/errors, and exercise the editor's managed presentation path.

References: [Direct2D color management](https://learn.microsoft.com/en-us/windows/win32/direct2d/color-management), [Advanced Color and ICC compatibility](https://learn.microsoft.com/en-us/windows/win32/wcs/advanced-color-icc-profiles), [Windows codecs](https://learn.microsoft.com/en-us/windows/win32/wic/native-wic-codecs).
