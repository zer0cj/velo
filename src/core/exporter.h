#pragma once

#include "common.h"

#include <atomic>
#include <mutex>
#include <thread>

enum class ExportFormat { Jpeg, Png, Tiff };

struct ExportOptions {
    ExportFormat format = ExportFormat::Jpeg;
    UINT longEdge = 0;  // 0 keeps the original size; images are never enlarged
    int quality = 88;   // JPEG only, 1-100
};

struct ExportItem {
    std::wstring source;
    UINT page = 0;
    Orient extra;        // on-screen rotation that isn't saved in the file
    std::wstring target;
};

struct ExportResult {
    size_t total = 0;
    std::vector<std::wstring> written;
    std::wstring failedName;  // the first file that couldn't be exported
    std::wstring error;
};

const wchar_t* ExportExtension(ExportFormat format);  // without the dot

// Encodes premultiplied sRGB BGRA pixels (stride w * 4) to `target`, keeping
// the same metadata from `metadataSource` that exports keep. JPEG has no
// transparency, so transparent pixels are placed on white. Writes a temporary
// file first, so a failure never leaves half a file. Call from a COM thread.
HRESULT SaveImagePixels(std::vector<uint32_t> pixels, UINT w, UINT h, double dpi, const std::wstring& metadataSource,
                        const ExportOptions& options, const std::wstring& target);

// A user-facing explanation of an export or save failure.
std::wstring DescribeSaveError(HRESULT hr, const std::wstring& path);
// Writes resized copies on a background thread, one batch at a time, and posts
// WM_APP_EXPORT_DONE when the batch is finished. Copies are sRGB, with the
// orientation applied to the pixels. Date taken and camera settings are kept
// for JPEG and TIFF; location and other metadata are not copied.
class Exporter {
public:
    ~Exporter();
    bool Busy() const { return busy_; }
    void Start(HWND notify, std::vector<ExportItem> items, ExportOptions options);
    void Wait();  // finishes the running batch
    ExportResult TakeResult();

private:
    std::thread thread_;
    std::atomic<bool> busy_{ false };
    std::mutex mu_;
    ExportResult result_;
};

// Premultiplied 16-bit RGBA in sRGB. PNG/TIFF retain 16 bits/channel;
// JPEG is flattened on white and quantized to its supported 8-bit output.
HRESULT SaveImagePixels16(std::vector<uint16_t> pixels, UINT w, UINT h, double dpi,
                          const std::wstring& metadataSource, const ExportOptions& options, const std::wstring& target);
