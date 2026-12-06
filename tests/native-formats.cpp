#include "nativeformats.h"
#include "exporter.h"
#include <cstdio>
#include <stdexcept>

void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); std::printf("PASS: %s\n", message); }
void Be(std::vector<BYTE>& b, uint32_t v, int n) { for (int i = n - 1; i >= 0; --i) b.push_back(BYTE(v >> (i * 8))); }
void Write(const std::wstring& path, const std::vector<BYTE>& data) {
    FILE* file = nullptr; _wfopen_s(&file, path.c_str(), L"wb"); Check(file != nullptr, "fixture opened");
    const auto count = fwrite(data.data(), 1, data.size(), file); fclose(file); Check(count == data.size(), "fixture written");
}
std::vector<BYTE> Psd(bool rle, unsigned depth, unsigned mode = 3) {
    std::vector<BYTE> b; Be(b, 0x38425053, 4); Be(b, 1, 2); b.resize(12);
    Be(b, mode == 3 ? 3 : 1, 2); Be(b, 1, 4); Be(b, 2, 4); Be(b, depth, 2); Be(b, mode, 2);
    Be(b, 0, 4); Be(b, 0, 4); Be(b, 0, 4); Be(b, rle ? 1 : 0, 2);
    const unsigned channels = mode == 3 ? 3 : 1;
    if (rle) for (unsigned c = 0; c < channels; ++c) Be(b, 2 * (depth / 8) + 1, 2);
    for (unsigned c = 0; c < channels; ++c) {
        if (rle) b.push_back(BYTE(2 * (depth / 8) - 1));
        Be(b, depth == 8 ? 20 + c * 20 : 10001 + c * 10000, depth / 8);
        Be(b, depth == 8 ? 30 + c * 20 : 10002 + c * 10000, depth / 8);
    }
    return b;
}
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096, cwd);
        auto dir = JoinPath(cwd, L"build\\formats-test-" + std::to_wstring(GetCurrentProcessId())); CreateDirectoryW(dir.c_str(), nullptr);
        ComPtr<IWICImagingFactory> f; CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        auto read = [&](const std::wstring& path, UINT expectedW, UINT expectedH) {
            ComPtr<IWICBitmapFrameDecode> frame; UINT pages = 0, w = 0, h = 0;
            Check(SUCCEEDED(OpenImageFrame(f.Get(), path, 0, frame, pages)), "native frame opens"); frame->GetSize(&w, &h);
            Check(w == expectedW && h == expectedH && pages == 1, "native dimensions and page count");
            std::vector<uint16_t> pixels(size_t(w) * h * 4);
            Check(SUCCEEDED(frame->CopyPixels(nullptr, w * 8, static_cast<UINT>(pixels.size() * 2), reinterpret_cast<BYTE*>(pixels.data()))), "native pixels readable");
            return pixels;
        };
        for (bool rle : {false, true}) for (unsigned depth : {8u, 16u}) for (unsigned mode : {1u, 3u}) {
            auto bytes = Psd(rle, depth, mode); auto path = JoinPath(dir, L"composite.psd"); Write(path, bytes);
            auto pixels = read(path, 2, 1);
            Check(pixels[0] == (depth == 8 ? 20 * 257 : 10001) && pixels[4] == (depth == 8 ? 30 * 257 : 10002), "PSD raw/RLE preserves 8/16-bit values");
            Check(mode != 1 || (pixels[0] == pixels[1] && pixels[1] == pixels[2]), "PSD grayscale expands correctly");
        }
        std::vector<BYTE> tga(18); tga[2] = 2; tga[12] = 1; tga[14] = 2; tga[16] = 24;
        tga.insert(tga.end(), {255, 0, 0, 0, 0, 255});
        auto path = JoinPath(dir, L"orientation.tga"); Write(path, tga);
        auto pixels = read(path, 1, 2); Check(pixels[0] == 65535 && pixels[6] == 65535, "TGA bottom-origin is upright");
        tga[2] = 10; tga[14] = 1; tga[12] = 2; tga[17] = 32; tga.resize(18); tga.insert(tga.end(), {129, 0, 255, 0});
        Write(path, tga); pixels = read(path, 2, 1); Check(pixels[1] == 65535 && pixels[5] == 65535, "TGA RLE expands repeated pixels");
        tga[2] = 1; tga[1] = 1; tga[3] = 5; tga[5] = 2; tga[7] = 24; tga[16] = 8; tga.resize(18);
        tga.insert(tga.end(), {0, 0, 255, 255, 0, 0, 5, 6}); Write(path, tga); pixels = read(path, 2, 1);
        Check(pixels[0] == 65535 && pixels[6] == 65535, "TGA indexed palette respects first-entry offset");
        // Both viewer decode and export must use the same reader.
        Exporter exporter; auto exported = JoinPath(dir, L"exported.png");
        exporter.Start(nullptr, {{path, 0, {}, exported}}, {ExportFormat::Png, 0, 92}); exporter.Wait();
        Check(exporter.TakeResult().written.size() == 1, "native file exports through normal exporter");
        Decoder decoder; decoder.Start(nullptr, WM_APP_DECODED, 1);
        decoder.Request({{path, 0, true, 100, 100, true, true}});
        std::vector<DecodeResult> results; auto deadline = GetTickCount64() + 10000;
        while (results.empty() && GetTickCount64() < deadline) { Sleep(5); results = decoder.TakeResults(); }
        Check(results.size() == 1 && SUCCEEDED(results[0].hr) && results[0].pixels16.size() == 8, "native image enters editor decode pipeline"); decoder.Stop();
        for (auto ext : {L"tga", L"psd"}) {
            auto valid = std::wstring(ext) == L"tga" ? tga : Psd(true, 16);
            auto broken = JoinPath(dir, std::wstring(L"broken.") + ext);
            for (size_t size = 0; size < valid.size(); ++size) {
                FILE* file = nullptr; _wfopen_s(&file, broken.c_str(), L"wb"); fwrite(valid.data(), 1, size, file); fclose(file);
                ComPtr<IWICBitmapFrameDecode> frame; UINT pages;
                if (SUCCEEDED(OpenImageFrame(f.Get(), broken, 0, frame, pages))) throw std::runtime_error("truncated native file accepted");
            }
            Check(true, "every truncated fixture is rejected safely");
        }
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
    CoUninitialize();
}
