#pragma once

#include "common.h"

#include <wincodec.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

struct DecodeRequest {
    std::wstring path;
    UINT page = 0;
    bool full = false;          // full resolution (for zooming in)
    UINT maxW = 0, maxH = 0;    // bounds for the oriented image, in pixels
    bool metadata = false;      // also read camera details for the info panel
    bool highPrecision = false; // editor: premultiplied 16-bit RGBA, sRGB
    bool animation = false;
};

struct AnimationFrame { std::vector<uint8_t> pixels; UINT delayMs = 100; };

// Camera details, already formatted for display; empty when the file has none.
struct PhotoInfo {
    std::wstring camera, iso, focal, aperture, shutter, taken;
    std::wstring color, precision, decoding;
};

struct DecodeResult {
    std::vector<AnimationFrame> animation;
    UINT animationLoops = 1;
    bool animationChecked = false;
    std::wstring path;
    UINT page = 0;
    bool full = false;
    HRESULT hr = S_OK;
    std::wstring error;
    UINT storedW = 0, storedH = 0;  // size of the image as stored in the file
    UINT pixW = 0, pixH = 0;        // size of `pixels`
    UINT pageCount = 1;
    Orient orient;                  // orientation recorded in the file
    FILETIME lastWrite{};
    uint64_t fileSize = 0;
    PhotoInfo info;
    double decodeMs = 0;
    std::vector<uint16_t> pixels16; // highPrecision only; RGBA, four components/pixel
    std::vector<uint8_t> pixels;    // 32bpp premultiplied BGRA in sRGB, stride pixW * 4
};

// Decodes images on background threads. Requests replace whatever is still
// queued, so stale work is dropped when the user moves quickly.
class Decoder {
public:
    ~Decoder();
    // Results are announced by posting `message` to `notify`.
    void Start(HWND notify, UINT message, int threadCount, int threadPriority = THREAD_PRIORITY_NORMAL);
    void Stop();
    void Request(const std::vector<DecodeRequest>& requests);
    std::vector<DecodeResult> TakeResults();

private:
    void Run();

    std::vector<std::thread> threads_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<DecodeRequest> pending_;
    std::set<std::wstring> active_;
    std::vector<DecodeResult> results_;
    HWND notify_ = nullptr;
    UINT message_ = 0;
    int priority_ = THREAD_PRIORITY_NORMAL;
    bool stop_ = false;
};

int ReadExifOrientation(IWICBitmapFrameDecode* frame);
// The embedded colour profile if it describes an RGB space other than plain
// sRGB (so the caller should convert to sRGB), or null.
// `unusable` is set when the file has an RGB profile that Windows can't apply;
// null is returned then too, so the pixels are treated as sRGB.
ComPtr<IWICColorContext> SourceProfile(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame, bool* unusable = nullptr);
UINT BitsPerPixel(IWICImagingFactory* factory, REFWICPixelFormatGUID format);
std::wstring DescribeDecodeError(HRESULT hr, const std::wstring& path);

HRESULT ConvertToSrgb(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame, ComPtr<IWICBitmapSource>& source, bool highPrecision = false);
