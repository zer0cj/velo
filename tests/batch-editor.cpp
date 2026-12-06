#include "../build/editor-testable.cpp"
#include "pathlist.h"
#include <cstdio>
#include <stdexcept>

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    std::printf("PASS: %s\n", message);
}
void Pump(Editor& e) {
    const auto deadline = GetTickCount64() + 20000;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, e.hwnd_, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_APP_DECODED) e.OnDecoded();
            else if (msg.message == WM_APP_EXPORT_DONE) e.OnSaved(static_cast<HRESULT>(msg.wParam));
        }
        if (GetTickCount64() > deadline) throw std::runtime_error("editor operation timed out");
        Sleep(5);
    } while (e.loading_ || e.saving_ || e.batchActive_ || e.batchRestore_);
}
std::pair<UINT, UINT> Dimensions(const std::wstring& path) {
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    ComPtr<IWICBitmapDecoder> decoder;
    Check(SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnLoad, &decoder)), "output file decodes");
    ComPtr<IWICBitmapFrameDecode> frame;
    decoder->GetFrame(0, &frame);
    UINT w, h;
    frame->GetSize(&w, &h);
    return { w, h };
}
BYTE GrayPixel(const std::wstring& path) {
    ComPtr<IWICImagingFactory> f;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    ComPtr<IWICBitmapDecoder> decoder;
    Check(SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnLoad, &decoder)), "pixel sample decodes");
    ComPtr<IWICBitmapFrameDecode> frame; decoder->GetFrame(0, &frame);
    ComPtr<IWICFormatConverter> converter; f->CreateFormatConverter(&converter);
    converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
        nullptr, 0, WICBitmapPaletteTypeCustom);
    BYTE pixel[4]{};
    WICRect rect{0, 0, 1, 1};
    Check(SUCCEEDED(converter->CopyPixels(&rect, 4, 4, pixel)), "output pixel read");
    return pixel[0];
}
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096, cwd);
        const std::wstring dir = JoinPath(cwd, L"build\\batch-test-" + std::to_wstring(GetCurrentProcessId()));
        CreateDirectoryW(dir.c_str(), nullptr);
        std::vector<std::wstring> paths;
        const std::pair<UINT, UINT> sizes[] = { {16, 8}, {8, 16}, {4, 2} };
        for (int i = 0; i < 3; ++i) {
            const auto [w, h] = sizes[i];
            paths.push_back(JoinPath(dir, L"image " + std::to_wstring(i) + L".png"));
            Check(SUCCEEDED(SaveImagePixels(std::vector<uint32_t>(w * h, 0xFF404040), w, h, 96,
                L"", {ExportFormat::Png, 0, 92}, paths.back())), "source created");
        }
        const auto list = WritePathList(paths);
        Check(!list.empty() && ReadPathList(list) == paths, "batch handoff preserves paths and order");
        DeleteFileW(list.c_str());
        Editor e;
        e.hwnd_ = CreateWindowExW(0, L"STATIC", L"Batch tests", WS_OVERLAPPEDWINDOW,
            0, 0, 1200, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(e.ui_.Create(e.hwnd_), "graphics created");
        e.CreateEffects();
        e.decoder_.Start(e.hwnd_, WM_APP_DECODED, 1);
        e.batchPaths_ = paths;
        e.Load(paths.front()); Pump(e);
        e.state_.adjust.values[0] = 1.f;
        e.state_.longEdge = 8;
        e.Save(false);
        Check(e.batchActive_, "batch starts without blocking UI");
        const auto recipe = e.batchRecipe_;
        e.Click(kIdResetLight);
        Check(e.batchRecipe_ == recipe, "controls cannot alter running batch");
        Pump(e);
        Check(e.batchWritten_ == 3 && !e.Dirty(), "all selected images saved and recipe marked clean");
        Check(Dimensions(JoinPath(dir, L"image 0 edited.png")) == std::pair<UINT, UINT>{8, 4}, "landscape resized");
        Check(Dimensions(JoinPath(dir, L"image 1 edited.png")) == std::pair<UINT, UINT>{4, 8}, "portrait resized");
        Check(Dimensions(JoinPath(dir, L"image 2 edited.png")) == std::pair<UINT, UINT>{4, 2}, "small image not enlarged");
        Check(Dimensions(paths[0]) == sizes[0], "original dimensions preserved");
        for (int i = 0; i < 3; ++i) {
            Check(GrayPixel(JoinPath(dir, L"image " + std::to_wstring(i) + L" edited.png")) > 64,
                "exposure applied to every selected output");
            Check(GrayPixel(paths[i]) == 64, "original pixels unchanged");
        }
        Check(e.path_ == paths.front() && e.state_ == recipe, "preview and adjustments restored after batch");
        e.SetTool(Tool::Crop);
        Check(e.tool_ != Tool::Crop, "batch crop stays unavailable");
        e.batchPaths_[1] = JoinPath(dir, L"missing.png");
        e.Save(false); Pump(e);
        Check(e.batchWritten_ == 2 && !e.batchError_.empty() && e.Dirty(), "missing file reported without abandoning other images");
        Check(GetFileAttributesW(JoinPath(dir, L"image 0 edited 2.png").c_str()) != INVALID_FILE_ATTRIBUTES,
            "repeated batch never overwrites previous copy");
        e.state_ = e.saved_;
        Check(e.OpenDropped({paths[0], paths[1]}), "editor accepts dropped batch selection");
        Pump(e);
        Check(e.batchPaths_.size() == 2 && e.path_ == paths[0], "dropped batch retains all selected images");
        e.state_.adjust.values[0] = 0.5f;
        Check(!e.OpenDropped({paths[2]}) && e.path_ == paths[0], "drop never discards unsaved edits");
        e.state_ = e.saved_;
        e.saving_ = true;
        Check(!e.OpenDropped({paths[2]}), "drop cannot interrupt saving");
        e.saving_ = false;
        Check(e.OpenDropped({paths[2]}), "clean editor accepts a single dropped image");
        Pump(e);
        Check(e.batchPaths_.empty() && e.path_ == paths[2], "single drop exits batch editing");
        e.decoder_.Stop();
        DestroyWindow(e.hwnd_);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "FAIL: %s\n", ex.what()); return 1;
    }
    CoUninitialize();
}
