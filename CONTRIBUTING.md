# Contributing to Velo

Use the build and test commands in [README.md](README.md). Keep changes focused and describe the user-visible problem, the solution, and the validation performed.

## Code layout

- `src/core/`: decoding, export, color, file operations, and shared UI helpers.
- `src/viewer/`: Quick View and the folder explorer.
- `src/editor/`: the separate editing process.
- `tests/`: C++ integration checks and an interactive Python smoke test.
- `installer/`: Inno Setup configuration.
- `tools/`: packaging, tests, and icon generation.

`CMakeLists.txt` is the version source for executable resources and packaging. Keep the installer AppId stable so existing installations can be upgraded.

## Before submitting

1. Build x64 Release and run `tools/test-workspace.ps1`.
2. Exercise UI changes on a Windows desktop and report DPI/display conditions when relevant.
3. Add regression coverage for behavior changes when practical. Use generated fixtures or files with clear redistribution rights.
4. Keep generated files, installers, personal images, credentials, and alternate local snapshots out of commits.

For bug reports, include the Velo version, Windows version, steps to reproduce, expected and actual behavior, and relevant format/codec details. Share only images you have permission to publish; remove personal metadata first.

Contributions are welcome under the project's [MIT License](LICENSE).
