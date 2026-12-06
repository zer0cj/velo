#include "../build/editor-testable.cpp"
#include <cstdio>
#include <stdexcept>
#include <set>

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    std::printf("PASS: %s\n", message);
}
void Load(Editor& e, const std::wstring& path) {
    e.Load(path);
    const auto deadline = GetTickCount64() + 15000;
    while (e.loading_ && GetTickCount64() < deadline) { Sleep(5); e.OnDecoded(); }
    if (!e.loaded()) std::wprintf(L"Load error: %ls\n", e.error_.c_str());
    Check(e.loaded(), "editor loads high-precision source");
}
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096, cwd);
        const auto dir = JoinPath(cwd, L"build\\precision-test-" + std::to_wstring(GetCurrentProcessId()));
        CreateDirectoryW(dir.c_str(), nullptr);
        Editor e;
        e.hwnd_ = CreateWindowExW(0, L"STATIC", L"Precision test", WS_OVERLAPPEDWINDOW,
            0, 0, 1200, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(e.ui_.Create(e.hwnd_), "graphics initialized");
        e.CreateEffects(); e.decoder_.Start(e.hwnd_, WM_APP_DECODED, 1);
        std::vector<uint16_t> gradient(1024 * 4);
        for (size_t x = 0; x < 1024; ++x) {
            gradient[x * 4] = gradient[x * 4 + 1] = gradient[x * 4 + 2] = static_cast<uint16_t>(x * 64);
            gradient[x * 4 + 3] = 65535;
        }
        for (auto format : {ExportFormat::Png, ExportFormat::Tiff}) {
            const auto path = JoinPath(dir, std::wstring(L"gradient.") + ExportExtension(format));
            Check(SUCCEEDED(SaveImagePixels16(gradient, 1024, 1, 96, L"", {format, 0, 100}, path)), "16-bit source saved");
            Load(e, path);
            Check(e.full_->GetPixelFormat().format == DXGI_FORMAT_R16G16B16A16_UNORM, "editor texture retains 16-bit channels");
            std::set<uint16_t> levels;
            for (size_t i = 0; i < e.pixels_.size(); i += 4) levels.insert(e.pixels_[i]);
            Check(levels.size() > 1000, "decoder retains more than 8-bit tonal precision");
            std::vector<uint16_t> result; UINT w, h; std::wstring error;
            Check(e.RenderOutput(result, w, h, error), "full-precision output renders");
            Check(w == 1024 && h == 1, "dimensions retained");
            levels.clear();
            for (size_t i = 0; i < result.size(); i += 4) levels.insert(result[i]);
            Check(levels.size() > 1000, "render output retains fine gradient levels");
            const auto copy = JoinPath(dir, std::wstring(L"edited.") + ExportExtension(format));
            Check(SUCCEEDED(SaveImagePixels16(result, w, h, 96, path, {format, 0, 100}, copy)), "edited 16-bit copy saved");
            Load(e, copy);
            levels.clear();
            for (size_t i = 0; i < e.pixels_.size(); i += 4) levels.insert(e.pixels_[i]);
            Check(levels.size() > 1000, "saved/reopened result retains precision");
            const auto explorerCopy = JoinPath(dir, std::wstring(L"explorer.") + ExportExtension(format));
            Exporter explorerExport;
            explorerExport.Start(e.hwnd_, {{path, 0, {}, explorerCopy}}, {format, 0, 92});
            const auto exported = explorerExport.TakeResult();
            Check(exported.written.size() == 1, "explorer precision export succeeds");
            Load(e, explorerCopy); levels.clear();
            for (size_t i = 0; i < e.pixels_.size(); i += 4) levels.insert(e.pixels_[i]);
            Check(levels.size() > 1000, "explorer export retains 16-bit source precision");
            e.state_.adjust.values[0] = 1;
            Check(e.RenderOutput(result, w, h, error), "exposure renders at full precision");
            const double encoded = 16384.0 / 65535.0;
            const double expected = 1.055 * std::pow(2 * std::pow((encoded + 0.055) / 1.055, 2.4), 1 / 2.4) - 0.055;
            std::printf("Linear exposure %.6f, expected %.6f\n", result[256 * 4] / 65535.f, expected);
            Check(std::abs(result[256 * 4] / 65535.0 - expected) < 0.003, "one stop doubles linear light, not sRGB code values");
        }
        // A reduced preview must have identical bounds before and after exposure,
        // including after moving the window between differently scaled displays.
        ComPtr<ID2D1Bitmap1> reduced;
        Check(SUCCEEDED(e.ui_.Dc()->CreateBitmap(D2D1::SizeU(512, 32), nullptr, 0,
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 24, 24),
            &reduced)), "reduced high-precision preview created");
        for (float dpi : {96.f, 144.f, 192.f}) {
            e.ui_.Dc()->SetDpi(dpi, dpi);
            D2D1_RECT_F before{}, after{};
            Adjust neutral, exposed; exposed.values[0] = 1;
            Check(SUCCEEDED(e.ui_.Dc()->GetImageLocalBounds(e.Graph(reduced.Get(), neutral, 0).Get(), &before)) &&
                  SUCCEEDED(e.ui_.Dc()->GetImageLocalBounds(e.Graph(reduced.Get(), exposed, 0).Get(), &after)),
                  "effect bounds available");
            Check(std::abs((before.right - before.left) - (after.right - after.left)) < 0.1f &&
                  std::abs((before.bottom - before.top) - (after.bottom - after.top)) < 0.1f,
                  "first slider preserves preview size at every display DPI");
        }
        const auto transparent = JoinPath(dir, L"transparent.png");
        Check(SUCCEEDED(SaveImagePixels16({8192, 4096, 2048, 32768}, 1, 1, 96, L"",
            {ExportFormat::Png, 0, 100}, transparent)), "16-bit alpha source saved");
        Load(e, transparent);
        Check(e.hasAlpha_, "16-bit alpha detected");
        e.state_.adjust.values[0] = 1;
        std::vector<uint16_t> result; UINT w, h; std::wstring error;
        Check(e.RenderOutput(result, w, h, error), "transparent exposure renders");
        Check(std::abs(int(result[3]) - 32768) <= 1, "exposure preserves alpha");
        Check(std::abs(result[0] / 32768.0 - 0.352126) < 0.003, "linear exposure handles premultiplied color");
        const auto jpeg = JoinPath(dir, L"transparent.jpg");
        Check(SUCCEEDED(SaveImagePixels16(result, 1, 1, 96, L"", {ExportFormat::Jpeg, 0, 100}, jpeg)),
              "16-bit edited image can export to JPEG");
        Load(e, jpeg);
        Check(!e.hasAlpha_ && e.pixels_[0] > 40000, "JPEG flattens transparency onto white");
        auto stats = InspectPixels({0,0,0,65535, 32768,0,0,32768, 65535,65535,65535,0});
        Check(stats.visible == 2 && stats.shadows == 1 && stats.highlights == 1,
              "histogram excludes transparent pixels and unpremultiplies translucent colors");
        Check(stats.rgb[0][255] == 1 && stats.rgb[1][0] == 2,
              "histogram counts independent RGB channels");
        e.tool_ = Tool::Inspect; e.RefreshInspection();
        Check(e.inspectionValid_ && e.inspection_.visible == 1, "editor renders sampled histogram");
        Check(e.RenderOutput(result, w, h, error), "output before clipping overlay");
        const auto clean = result;
        e.showClipping_ = true; e.state_.adjust.values[0] = 8; e.RefreshInspection();
        Check(e.inspection_.highlights == 1, "histogram refreshes after exposure changes");
        e.state_.adjust.values[0] = 0; e.RefreshInspection();
        Check(e.RenderOutput(result, w, h, error) && result == clean, "clipping overlay never changes exported pixels");
        ExportFormat selected;
        e.outputFormat_ = static_cast<int>(ExportFormat::Png);
        Check(LowerExt(e.DefaultTarget(selected)) == L"png" && selected == ExportFormat::Png,
              "export preference controls default copy format");
        for (auto tool : {Tool::Inspect, Tool::Export}) {
            e.tool_ = tool; e.RefreshInspection();
            Check(e.ui_.BeginScene(), "inspection/export scene begins"); e.DrawScene(); e.ui_.BeginOverlay();
            for (const auto& item : e.BuildUi()) e.DrawItem(item, false, false);
            auto* dc = e.ui_.Dc(); ComPtr<ID2D1Image> image; dc->GetTarget(&image);
            ComPtr<ID2D1Bitmap1> target; image.As(&target);
            Check(SUCCEEDED(dc->EndDraw()), "inspection/export panel renders without graphics errors");
            dc->SetTarget(nullptr);
            const auto size = target->GetPixelSize(); ComPtr<ID2D1Bitmap1> read;
            dc->CreateBitmap(size,nullptr,0,D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                target->GetPixelFormat(),96,96),&read);
            Check(read && SUCCEEDED(read->CopyFromBitmap(nullptr,target.Get(),nullptr)), "editor panel capture copies");
            D2D1_MAPPED_RECT map{}; Check(SUCCEEDED(read->Map(D2D1_MAP_OPTIONS_READ,&map)), "editor panel capture maps");
            std::vector<uint32_t> capture(size_t(size.width)*size.height);
            for (UINT y=0;y<size.height;++y) memcpy(capture.data()+size_t(y)*size.width,map.bits+y*map.pitch,size.width*4);
            read->Unmap();
            Check(SUCCEEDED(SaveImagePixels(std::move(capture),size.width,size.height,96,L"",{ExportFormat::Png,0,92},
                JoinPath(cwd,tool == Tool::Inspect ? L"build\\inspection-preview.png" : L"build\\export-preview.png"))),"editor panel preview saved");
        }
        e.decoder_.Stop(); DestroyWindow(e.hwnd_);
    } catch (const std::exception& ex) { std::fprintf(stderr, "FAIL: %s\n", ex.what()); return 1; }
    CoUninitialize();
}
