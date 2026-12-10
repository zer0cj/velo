# Velo

Velo is a native Windows image viewer and practical photo editor written in C++20. Browse a folder, compare images, and launch a separate editor when you need it.

Version 0.3.1 is an early release. Compatibility and performance across real camera files and physical displays still need broader testing.

## Features

- Image viewing and a folder explorer with thumbnails, multi-selection, and file operations.
- Crop, straighten, rotate, flip, resize, and light/color adjustments with undo/redo.
- Batch editing and export; JPEG, PNG, and TIFF output.
- 16-bit PNG/TIFF exports, embedded RGB profile conversion, and monitor-profile presentation.
- Animated GIF playback, native TGA decoding, and supported PSD merged composites.
- Histograms, clipping overlays, and comparison of two to four images.

RAW, HEIC, AVIF, and WebP compatibility depends on installed Windows codecs. Velo does not bundle a standalone RAW developer. PSD ZIP compression, CMYK, PSB, layer rendering, animated WebP, wide-gamut working spaces, and HDR output are not implemented. The current editing workflow uses sRGB and SDR. See [format and color details](docs/color-and-raw.md).

## Build on Windows

Install Visual Studio or Visual Studio Build Tools with **Desktop development with C++**, a Windows SDK, and the C++ CMake tools (CMake 3.21 or newer). PowerShell is used for the build scripts. ARM64 builds also require the ARM64 C++ toolchain.

From the project root:

```powershell
.\build.ps1
```

The Release executables are `build/x64/Release/Velo.exe` and `VeloEdit.exe`. Keep them together. Open `Velo.exe`, or pass an image or folder path:

```powershell
.\build\x64\Release\Velo.exe "C:\Pictures"
```

Other configurations:

```powershell
.\build.ps1 -Config Debug
.\build.ps1 -Arch arm64
```

There are no downloaded third-party source dependencies in the current CMake build. It links Windows system libraries.

## Test

Build x64 Release first, then run the seven C++ integration suites:

```powershell
.\tools\test-workspace.ps1
```

These exercise explorer behavior, batch editing, color, precision, associations, native formats, and animation. Graphics checks require a Windows session with usable Direct3D/Direct2D support. Generated fixtures and executables stay under `build/`.

For the additional interactive explorer smoke test, install Python 3 and use a logged-in Windows desktop:

```powershell
python tests/ui-explorer.py
```

## Package

Install Inno Setup 6, then run:

```powershell
.\build.ps1 -Installer
```

This creates `build/installer/VeloSetup-0.3.1.exe` and its SHA-256 checksum. The installer is x64 and installs machine-wide, requesting administrator permission. Packaging does not sign the executable. ARM64 is currently a source-build option, not an installer target.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md) for development and reporting guidance. The [product definition](velo-product-definition.md) includes future goals; its implementation audit distinguishes those goals from shipped behavior. The HTML mockups are design references, not screenshots of the application.

## License

Velo is open source under the [MIT License](LICENSE). Use it, modify it, and share it.
