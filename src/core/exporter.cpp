#include "exporter.h"

#include "decoder.h"
#include "nativeformats.h"
#include "fileops.h"

#include <wincodec.h>
#include <icm.h>

#include <cmath>

namespace {

// Kept on export: what a photo is and when it was taken. Location, names of
// people and editing history are left out, since copies are usually for sharing.
const wchar_t* const kKeptMetadata[] = {
    L"System.Photo.DateTaken",    L"System.Photo.CameraManufacturer", L"System.Photo.CameraModel",
    L"System.Photo.ExposureTime", L"System.Photo.FNumber",            L"System.Photo.ISOSpeed",
    L"System.Photo.FocalLength",  L"System.Copyright",
};

struct Metadata {
    std::vector<std::pair<const wchar_t*, PROPVARIANT>> values;
    ~Metadata()
    {
        for (auto& [name, value] : values) PropVariantClear(&value);
    }
};

void ReadKeptMetadata(IWICBitmapFrameDecode* frame, Metadata& out)
{
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader))) return;
    for (const wchar_t* name : kKeptMetadata) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(reader->GetMetadataByName(name, &value)) && value.vt != VT_EMPTY) out.values.push_back({ name, value });
        else PropVariantClear(&value);
    }
}

// Decodes at 16-bit sRGB precision, scaled so the long edge is at
// most `longEdge`, with `orient` applied to the pixels.
HRESULT RenderPixels(IWICImagingFactory* f, IWICBitmapFrameDecode* frame, const Orient& orient, UINT longEdge,
                     std::vector<uint64_t>& out, UINT& outW, UINT& outH)
{
    UINT w = 0, h = 0;
    RETURN_IF_FAILED(frame->GetSize(&w, &h));
    if (w == 0 || h == 0) return WINCODEC_ERR_BADIMAGE;

    ComPtr<IWICBitmapSource> source = frame;
    ComPtr<IWICFormatConverter> bgra;
    RETURN_IF_FAILED(f->CreateFormatConverter(&bgra));
    RETURN_IF_FAILED(bgra->Initialize(source.Get(), GUID_WICPixelFormat64bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                      WICBitmapPaletteTypeMedianCut));
    source = bgra;
    RETURN_IF_FAILED(ConvertToSrgb(f, frame, source, true));
    // Scale premultiplied, so transparent edges don't pick up dark fringes.
    ComPtr<IWICFormatConverter> premultiplied;
    RETURN_IF_FAILED(f->CreateFormatConverter(&premultiplied));
    RETURN_IF_FAILED(premultiplied->Initialize(source.Get(), GUID_WICPixelFormat64bppPRGBA, WICBitmapDitherTypeNone,
                                               nullptr, 0, WICBitmapPaletteTypeMedianCut));
    source = premultiplied;

    UINT tw = w, th = h;
    const UINT longest = std::max(w, h);
    if (longEdge > 0 && longEdge < longest) {
        const double s = static_cast<double>(longEdge) / longest;
        tw = std::max(1u, static_cast<UINT>(std::lround(w * s)));
        th = std::max(1u, static_cast<UINT>(std::lround(h * s)));
        ComPtr<IWICBitmapScaler> scaler;
        RETURN_IF_FAILED(f->CreateBitmapScaler(&scaler));
        RETURN_IF_FAILED(scaler->Initialize(source.Get(), tw, th, WICBitmapInterpolationModeHighQualityCubic));
        source = scaler;
    }

    const uint64_t count = static_cast<uint64_t>(tw) * th;
    if (count * 8 > 0xFFFFFFFFull) return E_OUTOFMEMORY;
    std::vector<uint64_t> pixels;
    try {
        pixels.resize(static_cast<size_t>(count));
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    RETURN_IF_FAILED(source->CopyPixels(nullptr, tw * 8, static_cast<UINT>(count * 8),
                                        reinterpret_cast<BYTE*>(pixels.data())));

    if (orient == Orient{}) {
        out = std::move(pixels);
        outW = tw;
        outH = th;
        return S_OK;
    }
    const bool swap = orient.SwapsAxes();
    const UINT W = swap ? th : tw, H = swap ? tw : th;
    try {
        out.assign(static_cast<size_t>(count), 0);
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    for (UINT Y = 0; Y < H; ++Y) {
        for (UINT X = 0; X < W; ++X) {
            // Doubled, centred coordinates keep the mapping exact in integers.
            const int X2 = static_cast<int>(2 * X + 1) - static_cast<int>(W);
            const int Y2 = static_cast<int>(2 * Y + 1) - static_cast<int>(H);
            const int x2 = orient.a * X2 + orient.c * Y2;  // inverse = transpose
            const int y2 = orient.b * X2 + orient.d * Y2;
            const UINT x = static_cast<UINT>((x2 + static_cast<int>(tw) - 1) / 2);
            const UINT y = static_cast<UINT>((y2 + static_cast<int>(th) - 1) / 2);
            out[static_cast<size_t>(Y) * W + X] = pixels[static_cast<size_t>(y) * tw + x];
        }
    }
    outW = W;
    outH = H;
    return S_OK;
}

HRESULT WriteProperty(IPropertyBag2* bag, const wchar_t* name, VARIANT value)
{
    PROPBAG2 option{};
    option.pstrName = const_cast<LPOLESTR>(name);
    return bag->Write(1, &option, &value);
}

HRESULT Encode(IWICImagingFactory* f, IWICBitmapSource* bitmap, UINT w, UINT h, bool alpha, double dpi,
               const Metadata& metadata, const ExportOptions& options, const std::wstring& file, bool highPrecision = false)
{
    const GUID container = options.format == ExportFormat::Png    ? GUID_ContainerFormatPng
                           : options.format == ExportFormat::Tiff ? GUID_ContainerFormatTiff
                                                                  : GUID_ContainerFormatJpeg;
    ComPtr<IWICStream> stream;
    RETURN_IF_FAILED(f->CreateStream(&stream));
    RETURN_IF_FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    RETURN_IF_FAILED(f->CreateEncoder(container, nullptr, &encoder));
    RETURN_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    RETURN_IF_FAILED(encoder->CreateNewFrame(&frame, &props));

    VARIANT v;
    VariantInit(&v);
    if (options.format == ExportFormat::Jpeg) {
        v.vt = VT_R4;
        v.fltVal = std::clamp(options.quality, 1, 100) / 100.f;
        WriteProperty(props.Get(), L"ImageQuality", v);
        // Full-resolution colour at high quality settings; the usual 4:2:0 below.
        v.vt = VT_UI1;
        v.bVal = static_cast<BYTE>(options.quality >= 90 ? WICJpegYCrCbSubsampling444 : WICJpegYCrCbSubsampling420);
        WriteProperty(props.Get(), L"JpegYCrCbSubsampling", v);
    } else if (options.format == ExportFormat::Tiff) {
        v.vt = VT_UI1;
        v.bVal = WICTiffCompressionZIP;
        WriteProperty(props.Get(), L"TiffCompressionMethod", v);
    }
    RETURN_IF_FAILED(frame->Initialize(props.Get()));
    RETURN_IF_FAILED(frame->SetSize(w, h));
    if (dpi > 0) frame->SetResolution(dpi, dpi);

    const bool sixteen = highPrecision && options.format != ExportFormat::Jpeg;
    const WICPixelFormatGUID wanted = sixteen ? (alpha ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat48bppRGB)
                                              : (alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR);
    WICPixelFormatGUID format = wanted;
    RETURN_IF_FAILED(frame->SetPixelFormat(&format));
    if (sixteen && format != wanted) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;

    // Embed the actual working-space profile in every exported format.
    DWORD length = 0;
    GetStandardColorSpaceProfileW(nullptr, LCS_sRGB, nullptr, &length);
    if (!length || length > 32768) return HRESULT_FROM_WIN32(ERROR_INVALID_PROFILE);
    std::wstring profilePath(length, L'\0');
    if (!GetStandardColorSpaceProfileW(nullptr, LCS_sRGB, profilePath.data(), &length))
        return HRESULT_FROM_WIN32(GetLastError());
    ComPtr<IWICColorContext> srgb;
    RETURN_IF_FAILED(f->CreateColorContext(&srgb));
    RETURN_IF_FAILED(srgb->InitializeFromFilename(profilePath.c_str()));
    IWICColorContext* contexts[] = { srgb.Get() };
    RETURN_IF_FAILED(frame->SetColorContexts(1, contexts));

    if (options.format != ExportFormat::Png && !metadata.values.empty()) {
        ComPtr<IWICMetadataQueryWriter> writer;
        if (SUCCEEDED(frame->GetMetadataQueryWriter(&writer)))
            for (const auto& [name, value] : metadata.values) writer->SetMetadataByName(name, &value);  // best effort
    }

    ComPtr<IWICFormatConverter> converter;
    RETURN_IF_FAILED(f->CreateFormatConverter(&converter));
    RETURN_IF_FAILED(converter->Initialize(bitmap, format, WICBitmapDitherTypeNone, nullptr, 0,
                                           WICBitmapPaletteTypeMedianCut));
    RETURN_IF_FAILED(frame->WriteSource(converter.Get(), nullptr));
    RETURN_IF_FAILED(frame->Commit());
    return encoder->Commit();
}

HRESULT ExportOne(IWICImagingFactory* f, const ExportItem& item, const ExportOptions& options)
{
    try {
    WaitUntilSaved(item.source);  // a rotation of this image may still be on its way to disk

    std::vector<uint64_t> pixels;
    UINT w = 0, h = 0;
    double dpi = 0;
    {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT frames = 1;
        RETURN_IF_FAILED(OpenImageFrame(f, item.source, item.page, frame, frames));
        const Orient orient = Orient::FromExif(ReadExifOrientation(frame.Get())).Then(item.extra);
        RETURN_IF_FAILED(RenderPixels(f, frame.Get(), orient, options.longEdge, pixels, w, h));
        double dx = 0, dy = 0;
        if (SUCCEEDED(frame->GetResolution(&dx, &dy)) && dx > 1 && dx < 10000) dpi = dx;
    }  // the source file is closed here, before anything is written
    std::vector<uint16_t> rgba(pixels.size() * 4);
    memcpy(rgba.data(), pixels.data(), pixels.size() * 8);
    return SaveImagePixels16(std::move(rgba), w, h, dpi, item.source, options, item.target);
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
}

}  // namespace

HRESULT SaveImagePixels(std::vector<uint32_t> pixels, UINT w, UINT h, double dpi, const std::wstring& metadataSource,
                        const ExportOptions& options, const std::wstring& target)
{
    ComPtr<IWICImagingFactory> f;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
    if (pixels.size() != static_cast<size_t>(w) * h) return E_INVALIDARG;
    Metadata metadata;
    {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (!metadataSource.empty() &&
            SUCCEEDED(f->CreateDecoderFromFilename(metadataSource.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)))
            ReadKeptMetadata(frame.Get(), metadata);
    }

    bool alpha = false;
    for (uint32_t p : pixels)
        if ((p >> 24) != 0xFF) {
            alpha = true;
            break;
        }
    if (alpha && options.format == ExportFormat::Jpeg) {
        // JPEG has no transparency: place the image on white.
        for (uint32_t& p : pixels) {
            const uint32_t gap = 0xFF - (p >> 24);
            const uint32_t b = (p & 0xFF) + gap, g = ((p >> 8) & 0xFF) + gap, r = ((p >> 16) & 0xFF) + gap;
            p = 0xFF000000u | (std::min(r, 0xFFu) << 16) | (std::min(g, 0xFFu) << 8) | std::min(b, 0xFFu);
        }
        alpha = false;
    }

    // Write beside the target, then swap it in, so a failure never leaves half a file.
    const std::wstring temp = target + L".velo-tmp";
    ComPtr<IWICBitmap> bitmap;
    RETURN_IF_FAILED(f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4,
        static_cast<UINT>(pixels.size() * 4), reinterpret_cast<BYTE*>(pixels.data()), &bitmap));
    HRESULT hr = Encode(f.Get(), bitmap.Get(), w, h, alpha, dpi, metadata, options, temp);
    if (SUCCEEDED(hr) && !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (FAILED(hr)) DeleteFileW(temp.c_str());
    return hr;
}

HRESULT SaveImagePixels16(std::vector<uint16_t> pixels, UINT w, UINT h, double dpi,
                          const std::wstring& metadataSource, const ExportOptions& options, const std::wstring& target)
{
    if (!w || !h || uint64_t(w) * h * 8 > UINT_MAX || pixels.size() != size_t(w) * h * 4) return E_INVALIDARG;
    ComPtr<IWICImagingFactory> f;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
    Metadata metadata;
    {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (!metadataSource.empty() && SUCCEEDED(f->CreateDecoderFromFilename(metadataSource.c_str(), nullptr,
            GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)))
            ReadKeptMetadata(frame.Get(), metadata);
    }
    bool alpha = false;
    for (size_t i = 3; i < pixels.size(); i += 4) if (pixels[i] != 65535) { alpha = true; break; }
    if (alpha && options.format == ExportFormat::Jpeg) {
        for (size_t i = 0; i < pixels.size(); i += 4) {
            const unsigned gap = 65535 - pixels[i + 3];
            for (int c = 0; c < 3; ++c) pixels[i + c] = static_cast<uint16_t>(std::min(65535u, pixels[i + c] + gap));
            pixels[i + 3] = 65535;
        }
        alpha = false;
    }
    ComPtr<IWICBitmap> bitmap;
    RETURN_IF_FAILED(f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat64bppPRGBA, w * 8,
        static_cast<UINT>(pixels.size() * 2), reinterpret_cast<BYTE*>(pixels.data()), &bitmap));
    const auto temp = target + L".velo-tmp";
    HRESULT hr = Encode(f.Get(), bitmap.Get(), w, h, alpha, dpi, metadata, options, temp, true);
    if (SUCCEEDED(hr) && !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (FAILED(hr)) DeleteFileW(temp.c_str());
    return hr;
}

std::wstring DescribeSaveError(HRESULT hr, const std::wstring& path)
{
    if (hr == E_ACCESSDENIED) return L"Velo doesn't have permission to write there.";
    if (hr == HRESULT_FROM_WIN32(ERROR_DISK_FULL) || hr == HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))
        return L"The drive is full.";
    if (hr == E_OUTOFMEMORY) return L"The image is too large to export.";
    if (FAILED(hr) && HRESULT_FACILITY(hr) == FACILITY_WINCODEC_ERR) return DescribeDecodeError(hr, path);
    const std::wstring system = SystemMessage(hr);
    return system.empty() ? DescribeDecodeError(hr, path) : system;
}

const wchar_t* ExportExtension(ExportFormat format)
{
    switch (format) {
    case ExportFormat::Png: return L"png";
    case ExportFormat::Tiff: return L"tif";
    default: return L"jpg";
    }
}

Exporter::~Exporter() { Wait(); }

void Exporter::Start(HWND notify, std::vector<ExportItem> items, ExportOptions options)
{
    Wait();
    busy_ = true;
    thread_ = std::thread([this, notify, items = std::move(items), options] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ExportResult result;
        result.total = items.size();
        {
            ComPtr<IWICImagingFactory> factory;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            for (const auto& item : items) {
                const HRESULT hr = factory ? ExportOne(factory.Get(), item, options) : E_FAIL;
                if (SUCCEEDED(hr)) {
                    result.written.push_back(item.target);
                } else if (result.failedName.empty()) {
                    result.failedName = FileNameOf(item.source);
                    result.error = DescribeSaveError(hr, item.source);
                }
            }
        }
        CoUninitialize();
        {
            std::lock_guard lock(mu_);
            result_ = std::move(result);
        }
        busy_ = false;
        PostMessageW(notify, WM_APP_EXPORT_DONE, 0, 0);
    });
}

void Exporter::Wait()
{
    if (thread_.joinable()) thread_.join();
}

ExportResult Exporter::TakeResult()
{
    Wait();
    std::lock_guard lock(mu_);
    return std::exchange(result_, {});
}
