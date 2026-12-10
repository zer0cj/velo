#include "decoder.h"

#include "fileops.h"
#include "folder.h"
#include "nativeformats.h"
#include "animation.h"

#include <cmath>

namespace {

std::wstring KeyOf(const DecodeRequest& r)
{
    return r.path + L"|" + std::to_wstring(r.page) + (r.full ? L"|full" : L"") + (r.highPrecision ? L"|16" : L"") + (r.animation ? L"|anim" : L"");
}

// Windows' colour engine refuses some valid profiles (for example ICC v4.4
// profiles written by LittleCMS). Converting one pixel shows whether it can use
// this one, so an unusable profile costs the colour conversion, not the image.
bool ProfileUsable(IWICImagingFactory* factory, IWICColorContext* profile)
{
    ComPtr<IWICColorContext> srgb;
    ComPtr<IWICColorTransform> transform;
    ComPtr<IWICBitmap> pixel;
    BYTE in[4] = { 128, 128, 128, 255 }, out[4] = {};
    return SUCCEEDED(factory->CreateColorContext(&srgb)) && SUCCEEDED(srgb->InitializeFromExifColorSpace(1)) &&
        SUCCEEDED(factory->CreateBitmapFromMemory(1, 1, GUID_WICPixelFormat32bppBGRA, 4, 4, in, &pixel)) &&
        SUCCEEDED(factory->CreateColorTransformer(&transform)) &&
        SUCCEEDED(transform->Initialize(pixel.Get(), profile, srgb.Get(), GUID_WICPixelFormat32bppBGRA)) &&
        SUCCEEDED(transform->CopyPixels(nullptr, 4, 4, out));
}

}  // namespace

ComPtr<IWICColorContext> SourceProfile(IWICImagingFactory* factory, IWICBitmapFrameDecode* frame, bool* unusable)
{
    if (unusable) *unusable = false;
    UINT count = 0;
    if (FAILED(frame->GetColorContexts(0, nullptr, &count)) || count == 0) return nullptr;

    std::vector<ComPtr<IWICColorContext>> contexts(count);
    std::vector<IWICColorContext*> raw(count);
    for (UINT i = 0; i < count; ++i) {
        if (FAILED(factory->CreateColorContext(&contexts[i]))) return nullptr;
        raw[i] = contexts[i].Get();
    }
    if (FAILED(frame->GetColorContexts(count, raw.data(), &count))) return nullptr;

    for (UINT i = 0; i < count; ++i) {
        WICColorContextType type{};
        if (FAILED(contexts[i]->GetType(&type))) continue;
        if (type == WICColorContextProfile) {
            // Only RGB profiles: the pixels are converted to BGRA before the transform.
            UINT size = 0;
            if (FAILED(contexts[i]->GetProfileBytes(0, nullptr, &size)) || size < 20) continue;
            std::vector<BYTE> bytes(size);
            if (FAILED(contexts[i]->GetProfileBytes(size, bytes.data(), &size))) continue;
            if (memcmp(bytes.data() + 16, "RGB ", 4) != 0) continue;
            if (ProfileUsable(factory, contexts[i].Get())) return contexts[i];
            if (unusable) *unusable = true;
            return nullptr;  // shown as sRGB rather than not at all
        }
    }
    // Embedded ICC takes precedence over an EXIF sRGB declaration.
    for (UINT i = 0; i < count; ++i) {
        WICColorContextType type{};
        UINT space = 0;
        if (SUCCEEDED(contexts[i]->GetType(&type)) && type == WICColorContextExifColorSpace &&
            SUCCEEDED(contexts[i]->GetExifColorSpace(&space)) && space == 2) return contexts[i];
    }
    return nullptr;
}

HRESULT ConvertToSrgb(IWICImagingFactory* f, IWICBitmapFrameDecode* frame, ComPtr<IWICBitmapSource>& source, bool highPrecision)
{
    if (auto profile = SourceProfile(f, frame)) {
        ComPtr<IWICColorContext> srgb;
        ComPtr<IWICColorTransform> transform;
        RETURN_IF_FAILED(f->CreateColorContext(&srgb));
        RETURN_IF_FAILED(srgb->InitializeFromExifColorSpace(1));
        RETURN_IF_FAILED(f->CreateColorTransformer(&transform));
        RETURN_IF_FAILED(transform->Initialize(source.Get(), profile.Get(), srgb.Get(), highPrecision ? GUID_WICPixelFormat64bppRGBA : GUID_WICPixelFormat32bppBGRA));
        source = transform;
    }
    return S_OK;
}

namespace {

std::wstring QueryString(IWICMetadataQueryReader* q, const wchar_t* name)
{
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(q->GetMetadataByName(name, &v))) {
        if (v.vt == VT_LPWSTR && v.pwszVal) {
            s = v.pwszVal;
        } else if (v.vt == VT_LPSTR && v.pszVal) {
            const int n = MultiByteToWideChar(CP_ACP, 0, v.pszVal, -1, nullptr, 0);
            s.resize(n > 0 ? n : 0);
            if (n > 1) MultiByteToWideChar(CP_ACP, 0, v.pszVal, -1, s.data(), n);
        }
    }
    PropVariantClear(&v);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\0')) s.pop_back();
    while (!s.empty() && s.front() == L' ') s.erase(s.begin());
    return s;
}

bool QueryNumber(IWICMetadataQueryReader* q, const wchar_t* name, double& out)
{
    PROPVARIANT v;
    PropVariantInit(&v);
    bool ok = false;
    if (SUCCEEDED(q->GetMetadataByName(name, &v))) {
        ok = true;
        switch (v.vt) {
        case VT_R8: out = v.dblVal; break;
        case VT_R4: out = v.fltVal; break;
        case VT_UI2: out = v.uiVal; break;
        case VT_UI4: out = v.ulVal; break;
        case VT_I4: out = v.lVal; break;
        case VT_UI8:  // EXIF rational: numerator in the low half, denominator in the high half
            out = v.uhVal.HighPart ? static_cast<double>(v.uhVal.LowPart) / v.uhVal.HighPart : 0;
            break;
        default: ok = false; break;
        }
    }
    PropVariantClear(&v);
    return ok && out > 0;
}

std::wstring Trimmed(double value, int decimals)
{
    wchar_t buffer[32];
    swprintf_s(buffer, L"%.*f", decimals, value);
    std::wstring s = buffer;
    if (s.find(L'.') != std::wstring::npos) {
        while (s.back() == L'0') s.pop_back();
        if (s.back() == L'.') s.pop_back();
    }
    return s;
}

PhotoInfo ReadPhotoInfo(IWICBitmapFrameDecode* frame)
{
    PhotoInfo info;
    ComPtr<IWICMetadataQueryReader> q;
    if (FAILED(frame->GetMetadataQueryReader(&q))) return info;

    const std::wstring make = QueryString(q.Get(), L"System.Photo.CameraManufacturer");
    const std::wstring model = QueryString(q.Get(), L"System.Photo.CameraModel");
    if (!model.empty() && !make.empty() && _wcsnicmp(model.c_str(), make.c_str(), make.size()) != 0) {
        // "Canon" + "Canon EOS R5" -> "Canon EOS R5"; "SONY" + "ILCE-7M4" -> "SONY ILCE-7M4"
        const std::wstring firstWord = make.substr(0, make.find(L' '));
        info.camera = _wcsnicmp(model.c_str(), firstWord.c_str(), firstWord.size()) == 0 ? model : make + L" " + model;
    } else {
        info.camera = model.empty() ? make : model;
    }

    double value = 0;
    if (QueryNumber(q.Get(), L"System.Photo.ISOSpeed", value)) info.iso = Trimmed(value, 0);
    if (QueryNumber(q.Get(), L"System.Photo.FocalLength", value)) info.focal = Trimmed(value, 1) + L" mm";
    if (QueryNumber(q.Get(), L"System.Photo.FNumber", value)) info.aperture = L"f/" + Trimmed(value, 1);
    if (QueryNumber(q.Get(), L"System.Photo.ExposureTime", value))
        info.shutter = value >= 0.5 ? Trimmed(value, 1) + L" s"
                                    : L"1/" + std::to_wstring(static_cast<int>(std::lround(1.0 / value))) + L" s";

    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(q->GetMetadataByName(L"System.Photo.DateTaken", &v)) && v.vt == VT_FILETIME) {
        FILETIME local;
        SYSTEMTIME st;
        if (FileTimeToLocalFileTime(&v.filetime, &local) && FileTimeToSystemTime(&local, &st)) {
            wchar_t date[64] = {}, time[64] = {};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, date, 64, nullptr);
            GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, time, 64);
            info.taken = std::wstring(date) + L"  " + time;
        }
    }
    PropVariantClear(&v);
    return info;
}

HRESULT Decode(IWICImagingFactory* f, const DecodeRequest& r, DecodeResult& out)
{
    if (LowerExt(r.path) == L"gif" && !r.highPrecision) return DecodeGif(f, r, out);
    ComPtr<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(OpenImageFrame(f, r.path, r.page, frame, out.pageCount));
    UINT w = 0, h = 0;
    RETURN_IF_FAILED(frame->GetSize(&w, &h));
    if (w == 0 || h == 0) return WINCODEC_ERR_BADIMAGE;
    out.storedW = w;
    out.storedH = h;
    out.orient = Orient::FromExif(ReadExifOrientation(frame.Get()));
    if (r.metadata) {
        out.info = ReadPhotoInfo(frame.Get());
        bool unusable = false;
        auto profile = SourceProfile(f, frame.Get(), &unusable);
        out.info.color = profile ? L"ICC / EXIF to sRGB"
                       : unusable ? L"Embedded profile unsupported by Windows; shown as sRGB"
                       : L"sRGB (tagged or assumed)";
        WICPixelFormatGUID format{};
        if (SUCCEEDED(frame->GetPixelFormat(&format))) {
            const UINT bits = BitsPerPixel(f, format);
            if (bits) out.info.precision = std::to_wstring(bits) + L" bits/pixel source";
        }
        if (LowerExt(r.path) == L"psd" || LowerExt(r.path) == L"tga") out.info.precision = L"16-bit normalized channels";
        out.info.decoding = IsRawImage(r.path) ? L"RAW - Windows codec" : LowerExt(r.path) == L"psd" ? L"PSD merged composite" : LowerExt(r.path) == L"tga" ? L"Native TGA" : L"Standard image";
    }

    const double ow = out.orient.SwapsAxes() ? h : w;
    const double oh = out.orient.SwapsAxes() ? w : h;
    const double scale = std::min({ 1.0, r.maxW / ow, r.maxH / oh });
    const UINT tw = std::max(1u, static_cast<UINT>(std::lround(w * scale)));
    const UINT th = std::max(1u, static_cast<UINT>(std::lround(h * scale)));

    ComPtr<IWICBitmapSource> source = frame;
    if (r.highPrecision) {
        // Convert directly from the source precision before scaling: no 8-bit staging.
        ComPtr<IWICFormatConverter> straight;
        RETURN_IF_FAILED(f->CreateFormatConverter(&straight));
        RETURN_IF_FAILED(straight->Initialize(source.Get(), GUID_WICPixelFormat64bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        source = straight;
        RETURN_IF_FAILED(ConvertToSrgb(f, frame.Get(), source, true));
        ComPtr<IWICFormatConverter> rgba;
        RETURN_IF_FAILED(f->CreateFormatConverter(&rgba));
        RETURN_IF_FAILED(rgba->Initialize(source.Get(), GUID_WICPixelFormat64bppPRGBA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        source = rgba;
        if (tw != w || th != h) {
            ComPtr<IWICBitmapScaler> scaler;
            RETURN_IF_FAILED(f->CreateBitmapScaler(&scaler));
            RETURN_IF_FAILED(scaler->Initialize(source.Get(), tw, th, WICBitmapInterpolationModeHighQualityCubic));
            source = scaler;
        }
        const uint64_t bytes = uint64_t(tw) * th * 8;
        if (bytes > UINT_MAX) return E_OUTOFMEMORY;
        try { out.pixels16.resize(static_cast<size_t>(bytes / 2)); }
        catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
        RETURN_IF_FAILED(source->CopyPixels(nullptr, tw * 8, static_cast<UINT>(bytes),
                                            reinterpret_cast<BYTE*>(out.pixels16.data())));
        out.pixW = tw; out.pixH = th;
        return S_OK;
    }

    if (tw < w) {
        // Let the codec scale down first where it can (JPEG decodes at 1/2, 1/4, 1/8
        // size far faster than at full size), then finish with a high-quality scaler.
        ComPtr<IWICBitmapSourceTransform> transform;
        if (SUCCEEDED(frame.As(&transform))) {
            UINT cw = tw, ch = th;
            WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
            if (SUCCEEDED(transform->GetClosestSize(&cw, &ch)) && cw >= tw && ch >= th && cw < w &&
                SUCCEEDED(transform->GetClosestPixelFormat(&format))) {
                const UINT bpp = BitsPerPixel(f, format);
                if (bpp != 0) {
                    const UINT stride = ((cw * bpp + 7) / 8 + 3) & ~3u;
                    std::vector<BYTE> buffer(static_cast<size_t>(stride) * ch);
                    ComPtr<IWICBitmap> reduced;
                    if (SUCCEEDED(transform->CopyPixels(nullptr, cw, ch, &format, WICBitmapTransformRotate0,
                                                        stride, static_cast<UINT>(buffer.size()), buffer.data())) &&
                        SUCCEEDED(f->CreateBitmapFromMemory(cw, ch, format, stride, static_cast<UINT>(buffer.size()),
                                                            buffer.data(), &reduced))) {
                        source = reduced;
                    }
                }
            }
        }
        UINT sw = 0, sh = 0;
        source->GetSize(&sw, &sh);
        if (sw != tw || sh != th) {
            ComPtr<IWICBitmapScaler> scaler;
            RETURN_IF_FAILED(f->CreateBitmapScaler(&scaler));
            RETURN_IF_FAILED(scaler->Initialize(source.Get(), tw, th, WICBitmapInterpolationModeHighQualityCubic));
            source = scaler;
        }
    }

    ComPtr<IWICFormatConverter> bgra;
    RETURN_IF_FAILED(f->CreateFormatConverter(&bgra));
    RETURN_IF_FAILED(bgra->Initialize(source.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                      nullptr, 0, WICBitmapPaletteTypeMedianCut));
    source = bgra;

    RETURN_IF_FAILED(ConvertToSrgb(f, frame.Get(), source));

    ComPtr<IWICFormatConverter> premultiplied;
    RETURN_IF_FAILED(f->CreateFormatConverter(&premultiplied));
    RETURN_IF_FAILED(premultiplied->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                               nullptr, 0, WICBitmapPaletteTypeMedianCut));
    UINT pw = 0, ph = 0;
    RETURN_IF_FAILED(premultiplied->GetSize(&pw, &ph));
    const uint64_t bytes = static_cast<uint64_t>(pw) * ph * 4;
    if (bytes > 0xFFFFFFFFull) return E_OUTOFMEMORY;
    try {
        out.pixels.resize(static_cast<size_t>(bytes));
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
    RETURN_IF_FAILED(premultiplied->CopyPixels(nullptr, pw * 4, static_cast<UINT>(bytes), out.pixels.data()));
    out.pixW = pw;
    out.pixH = ph;
    return S_OK;
}

}  // namespace

int ReadExifOrientation(IWICBitmapFrameDecode* frame)
{
    ComPtr<IWICMetadataQueryReader> query;
    if (FAILED(frame->GetMetadataQueryReader(&query))) return 1;
    const wchar_t* names[] = { L"System.Photo.Orientation", L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}" };
    for (const wchar_t* name : names) {
        PROPVARIANT value;
        PropVariantInit(&value);
        int code = 0;
        if (SUCCEEDED(query->GetMetadataByName(name, &value))) {
            if (value.vt == VT_UI2) code = value.uiVal;
            else if (value.vt == VT_UI4) code = static_cast<int>(value.ulVal);
            else if (value.vt == VT_I4) code = value.lVal;
        }
        PropVariantClear(&value);
        if (code >= 1 && code <= 8) return code;
    }
    return 1;
}

UINT BitsPerPixel(IWICImagingFactory* factory, REFWICPixelFormatGUID format)
{
    ComPtr<IWICComponentInfo> info;
    ComPtr<IWICPixelFormatInfo> pixelInfo;
    UINT bpp = 0;
    if (SUCCEEDED(factory->CreateComponentInfo(format, &info)) && SUCCEEDED(info.As(&pixelInfo)))
        pixelInfo->GetBitsPerPixel(&bpp);
    return bpp;
}

std::wstring DescribeDecodeError(HRESULT hr, const std::wstring& path)
{
    const std::wstring ext = LowerExt(path);
    if (LowerExt(path) == L"psd" && (hr == WINCODEC_ERR_UNSUPPORTEDOPERATION || hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT))
        return L"This PSD variant isn't supported yet. Velo reads 8/16-bit RGB or grayscale composites with raw or RLE compression. Export a PNG/TIFF copy from Photoshop.";
    if (IsRawImage(path) && (hr == WINCODEC_ERR_COMPONENTNOTFOUND || hr == WINCODEC_ERR_BADIMAGE || hr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT))
        return L"This RAW file needs a compatible Windows RAW codec. Install Microsoft's Raw Image Extension; camera support varies. Velo does not yet include its own RAW decoder.";
    if (hr == WINCODEC_ERR_COMPONENTNOTFOUND) {
        if (ext == L"heic" || ext == L"heif")
            return L"Windows needs the HEIF Image Extensions and HEVC Video Extensions from the Microsoft Store to open this file.";
        if (ext == L"avif") return L"Windows needs the AV1 Video Extension from the Microsoft Store to open this file.";
        if (ext == L"webp") return L"Windows needs the WebP Image Extensions from the Microsoft Store to open this file.";
        return L"Windows doesn't have a decoder for this kind of file.";
    }
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
        return L"The file no longer exists.";
    if (hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) return L"Another program is using this file.";
    if (hr == E_ACCESSDENIED) return L"Velo doesn't have permission to read this file.";
    if (hr == E_OUTOFMEMORY) return L"This image is too large to open.";
    return L"The file may be damaged, or it's in a format Velo can't read.";
}

Decoder::~Decoder() { Stop(); }

void Decoder::Start(HWND notify, UINT message, int threadCount, int threadPriority)
{
    notify_ = notify;
    message_ = message;
    priority_ = threadPriority;
    stop_ = false;
    for (int i = 0; i < threadCount; ++i) threads_.emplace_back([this] { Run(); });
}

void Decoder::Stop()
{
    {
        std::lock_guard lock(mu_);
        stop_ = true;
        pending_.clear();
    }
    cv_.notify_all();
    for (auto& t : threads_)
        if (t.joinable()) t.join();
    threads_.clear();
}

void Decoder::Request(const std::vector<DecodeRequest>& requests)
{
    {
        std::lock_guard lock(mu_);
        pending_.clear();
        std::set<std::wstring> seen;
        for (const auto& r : requests) {
            const std::wstring key = KeyOf(r);
            if (active_.count(key) || !seen.insert(key).second) continue;
            pending_.push_back(r);
        }
    }
    cv_.notify_all();
}

std::vector<DecodeResult> Decoder::TakeResults()
{
    std::lock_guard lock(mu_);
    return std::exchange(results_, {});
}

void Decoder::Run()
{
    SetThreadPriority(GetCurrentThread(), priority_);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IWICImagingFactory> factory;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));

        for (;;) {
            DecodeRequest request;
            std::wstring key;
            {
                std::unique_lock lock(mu_);
                cv_.wait(lock, [this] { return stop_ || !pending_.empty(); });
                if (stop_) break;
                request = std::move(pending_.front());
                pending_.pop_front();
                key = KeyOf(request);
                active_.insert(key);
            }

            // Don't read a file while Velo is writing a rotation to it.
            for (int i = 0; i < 200 && IsSaving(request.path); ++i) Sleep(25);

            DecodeResult result;
            result.path = request.path;
            result.page = request.page;
            result.full = request.full;
            WIN32_FILE_ATTRIBUTE_DATA attributes;
            if (GetFileAttributesExW(request.path.c_str(), GetFileExInfoStandard, &attributes)) {
                result.lastWrite = attributes.ftLastWriteTime;
                result.fileSize = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
            }
            LARGE_INTEGER start, end, frequency;
            QueryPerformanceCounter(&start);
            result.hr = factory ? Decode(factory.Get(), request, result) : E_FAIL;
            QueryPerformanceCounter(&end);
            QueryPerformanceFrequency(&frequency);
            result.decodeMs = (end.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart;
            if (FAILED(result.hr)) {
                result.pixels.clear();
                result.pixels16.clear();
                result.error = DescribeDecodeError(result.hr, request.path);
            }

            {
                std::lock_guard lock(mu_);
                active_.erase(key);
                results_.push_back(std::move(result));
            }
            PostMessageW(notify_, message_, 0, 0);
        }
    }
    CoUninitialize();
}
