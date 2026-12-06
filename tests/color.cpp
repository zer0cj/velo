#include "decoder.h"
#include "exporter.h"
#include "folder.h"
#include "glass.h"
#include <cstdio>
#include <stdexcept>

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    std::printf("PASS: %s\n", message);
}

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096, cwd);
        const auto dir = JoinPath(cwd, L"build\\color-test-" + std::to_wstring(GetCurrentProcessId()));
        CreateDirectoryW(dir.c_str(), nullptr);
        ComPtr<IWICImagingFactory> f;
        Check(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&f))), "WIC factory");
        const auto hwnd = CreateWindowExW(0, L"STATIC", L"Color test", WS_OVERLAPPEDWINDOW,
                                          0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Decoder worker; worker.Start(hwnd, WM_APP + 20, 1);
        for (auto format : { ExportFormat::Png, ExportFormat::Jpeg, ExportFormat::Tiff }) {
            const auto path = JoinPath(dir, std::wstring(L"tagged.") + ExportExtension(format));
            Check(SUCCEEDED(SaveImagePixels(std::vector<uint32_t>(32 * 16, 0xff406080), 32, 16, 96,
                        L"", {format, 0, 100}, path)), "sRGB export succeeds");
            ComPtr<IWICBitmapDecoder> decoder;
            Check(SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                            WICDecodeMetadataCacheOnLoad, &decoder)), "export reopens");
            ComPtr<IWICBitmapFrameDecode> frame; decoder->GetFrame(0, &frame);
            auto profile = SourceProfile(f.Get(), frame.Get());
            Check(profile != nullptr, "PNG/JPEG/TIFF contains readable embedded ICC");
            WICColorContextType type{}; profile->GetType(&type);
            Check(type == WICColorContextProfile, "profile is ICC rather than just EXIF hint");
            worker.Request({ {path, 0, true, 32, 16, true} });
            std::vector<DecodeResult> results;
            const auto deadline = GetTickCount64() + 15000;
            while (results.empty() && GetTickCount64() < deadline) {
                Sleep(5); results = worker.TakeResults();
            }
            Check(results.size() == 1 && SUCCEEDED(results[0].hr), "tagged image decodes through color conversion");
            const auto& r = results[0];
            Check(r.pixW == 32 && r.pixH == 16, "color conversion retains dimensions");
            Check(abs(int(r.pixels[0]) - 128) <= 3 && abs(int(r.pixels[1]) - 96) <= 3 &&
                  abs(int(r.pixels[2]) - 64) <= 3, "sRGB round trip retains pixel color");
            Check(!r.info.color.empty() && !r.info.precision.empty(), "info reports color and source depth");
        }
        worker.Stop();
        for (const auto* extension : {L"CR3", L"NEF", L"ARW", L"DNG", L"RAF", L"ORF", L"RW2"}) {
            const auto name = std::wstring(L"camera.") + extension;
            Check(IsSupportedImage(name) && IsRawImage(name), "RAW recognized case-insensitively");
        }
        Check(!IsRawImage(L"picture.tif"), "TIFF remains an ordinary multipage image");
        Check(DescribeDecodeError(WINCODEC_ERR_COMPONENTNOTFOUND, L"camera.cr3").find(L"RAW codec") != std::wstring::npos,
              "missing RAW decoder has actionable explanation");
        {
            glass::Surface surface;
            Check(surface.Create(hwnd), "editor surface created");
            Check(surface.BeginScene(), "scene begins");
            surface.Dc()->Clear(D2D1::ColorF(0.2f, 0.4f, 0.6f));
            surface.BeginOverlay();
            Check(surface.Present(), "monitor-managed presentation succeeds");
            surface.SetDpi(144); surface.Resize();
            Check(surface.BeginScene(), "surface survives DPI target recreation");
            surface.BeginOverlay();
            Check(surface.Present(), "monitor-managed presentation survives recreation");
        }
        DestroyWindow(hwnd);
        std::puts("Color checks passed. RAW camera decoding requires separate camera fixtures and an installed codec.");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1;
    }
    CoUninitialize();
}
