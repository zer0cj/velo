#include "nativeformats.h"
#include "folder.h"
#include "animation.h"
#include <array>
#include <cstdio>
#include <span>

namespace {
constexpr size_t kMaxBytes = 512ull * 1024 * 1024;
struct Reader {
    std::span<const BYTE> data;
    size_t pos = 0;
    std::span<const BYTE> take(size_t n) {
        if (n > data.size() - pos) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        auto result = data.subspan(pos, n); pos += n; return result;
    }
    BYTE u8() { return take(1)[0]; }
    unsigned le16() { auto b = take(2); return b[0] | (unsigned(b[1]) << 8); }
    unsigned be16() { auto b = take(2); return (unsigned(b[0]) << 8) | b[1]; }
    unsigned be32() { auto b = take(4); return (unsigned(b[0]) << 24) | (unsigned(b[1]) << 16) | (unsigned(b[2]) << 8) | b[3]; }
};
struct Raster {
    UINT w = 0, h = 0;
    std::vector<uint16_t> rgba;
    std::vector<BYTE> profile;
    void allocate() {
        if (!w || !h) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        if (uint64_t(w) * h * 8 > kMaxBytes) throw HRESULT(E_OUTOFMEMORY);
        rgba.resize(size_t(w) * h * 4);
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 65535;
    }
};

void Tga(Reader& r, Raster& out)
{
    const unsigned id = r.u8(), map = r.u8(), type = r.u8();
    const unsigned first = r.le16(), colors = r.le16(), mapBits = r.u8();
    r.take(4); out.w = r.le16(); out.h = r.le16();
    const unsigned bits = r.u8(), descriptor = r.u8();
    const unsigned base = type & 7;
    if (map > 1 || (type != 1 && type != 2 && type != 3 && type != 9 && type != 10 && type != 11) ||
        (descriptor & 0xc0) || (base == 1 && !map)) throw HRESULT(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
    bool alpha = (descriptor & 15) != 0, premultiplied = false;
    // TGA 2.0 extension explicitly distinguishes useful alpha from padding.
    if (r.data.size() >= 26) {
        const auto footer = r.data.subspan(r.data.size() - 26);
        if (memcmp(footer.data() + 8, "TRUEVISION-XFILE.\0", 18) == 0) {
            const uint32_t ext = footer[0] | (uint32_t(footer[1]) << 8) | (uint32_t(footer[2]) << 16) | (uint32_t(footer[3]) << 24);
            if (ext) {
                if (ext > r.data.size() || r.data.size() - ext < 495) throw HRESULT(WINCODEC_ERR_BADIMAGE);
                const BYTE attr = r.data[ext + 494];
                alpha = attr == 3 || attr == 4; premultiplied = attr == 4;
            }
        }
    }
    r.take(id); out.allocate();
    auto color = [&](unsigned depth, bool gray) -> std::array<uint16_t, 4> {
        std::array<uint16_t, 4> c{0, 0, 0, 65535};
        if (gray && (depth == 8 || depth == 16)) {
            c[0] = c[1] = c[2] = uint16_t(r.u8() * 257);
            if (depth == 16) { auto a = r.u8(); if (alpha) c[3] = uint16_t(a * 257); }
        } else if (!gray && (depth == 15 || depth == 16)) {
            const auto p = r.le16();
            c[0] = uint16_t(((p >> 10) & 31) * 65535 / 31);
            c[1] = uint16_t(((p >> 5) & 31) * 65535 / 31); c[2] = uint16_t((p & 31) * 65535 / 31);
            if (alpha && depth == 16) c[3] = p & 0x8000 ? 65535 : 0;
        } else if (!gray && (depth == 24 || depth == 32)) {
            c[2] = uint16_t(r.u8() * 257); c[1] = uint16_t(r.u8() * 257); c[0] = uint16_t(r.u8() * 257);
            if (depth == 32) { auto a = r.u8(); if (alpha) c[3] = uint16_t(a * 257); }
        } else throw HRESULT(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
        if (premultiplied) for (int k = 0; k < 3; ++k)
            c[k] = c[3] ? uint16_t(std::min(65535u, unsigned(c[k]) * 65535u / c[3])) : 0;
        return c;
    };
    std::vector<std::array<uint16_t, 4>> palette;
    if (map) for (unsigned i = 0; i < colors; ++i) palette.push_back(color(mapBits, false));
    auto pixel = [&]() {
        if (base != 1) return color(bits, base == 3);
        unsigned index;
        if (bits == 8) index = r.u8(); else if (bits == 16) index = r.le16();
        else throw HRESULT(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
        if (index < first || index - first >= palette.size()) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        return palette[index - first];
    };
    const size_t count = size_t(out.w) * out.h;
    for (size_t at = 0; at < count;) {
        const unsigned header = type >= 9 ? r.u8() : 0;
        const size_t run = type >= 9 ? (header & 127) + 1 : 1;
        if (run > count - at) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        std::array<uint16_t, 4> c{};
        if (header & 128) c = pixel();
        for (size_t i = 0; i < run; ++i, ++at) {
            if (!(header & 128)) c = pixel();
            const size_t x = descriptor & 16 ? out.w - 1 - at % out.w : at % out.w;
            const size_t y = descriptor & 32 ? at / out.w : out.h - 1 - at / out.w;
            std::copy(c.begin(), c.end(), out.rgba.begin() + (y * out.w + x) * 4);
        }
    }
}

void Psd(Reader& r, Raster& out)
{
    if (r.be32() != 0x38425053 || r.be16() != 1) throw HRESULT(WINCODEC_ERR_BADIMAGE);
    for (BYTE b : r.take(6)) if (b) throw HRESULT(WINCODEC_ERR_BADIMAGE);
    const unsigned channels = r.be16(); out.h = r.be32(); out.w = r.be32();
    const unsigned depth = r.be16(), mode = r.be16();
    const unsigned base = mode == 3 ? 3 : mode == 1 ? 1 : 0;
    if (!base || (depth != 8 && depth != 16) || channels < base || channels > 56)
        throw HRESULT(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
    out.allocate(); r.take(r.be32()); // color-mode data
    Reader resources{r.take(r.be32())};
    while (resources.pos < resources.data.size()) {
        if (resources.be32() != 0x3842494d) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        const unsigned id = resources.be16(), name = resources.u8();
        resources.take(name); if ((name + 1) & 1) resources.take(1);
        const unsigned size = resources.be32(); const auto bytes = resources.take(size);
        if (id == 1039) out.profile.assign(bytes.begin(), bytes.end());
        if (size & 1) resources.take(1);
    }
    Reader layers{r.take(r.be32())};
    bool alpha = false;
    if (!layers.data.empty()) {
        Reader info{layers.take(layers.be32())};
        if (!info.data.empty()) alpha = static_cast<int16_t>(info.be16()) < 0;
    }
    const unsigned compression = r.be16();
    if (compression > 1) throw HRESULT(WINCODEC_ERR_UNSUPPORTEDOPERATION);
    const size_t rowBytes = size_t(out.w) * (depth / 8);
    std::vector<unsigned> lengths;
    if (compression) for (size_t i = 0; i < size_t(channels) * out.h; ++i) lengths.push_back(r.be16());
    std::vector<BYTE> row(rowBytes);
    for (unsigned c = 0; c < channels; ++c) for (UINT y = 0; y < out.h; ++y) {
        if (!compression) {
            auto bytes = r.take(rowBytes); std::copy(bytes.begin(), bytes.end(), row.begin());
        } else {
            Reader packed{r.take(lengths[size_t(c) * out.h + y])}; size_t x = 0;
            while (packed.pos < packed.data.size()) {
                const int op = static_cast<int8_t>(packed.u8());
                if (op == -128) continue;
                const size_t n = op >= 0 ? op + 1 : 1 - op;
                if (n > rowBytes - x) throw HRESULT(WINCODEC_ERR_BADIMAGE);
                if (op >= 0) { auto bytes = packed.take(n); std::copy(bytes.begin(), bytes.end(), row.begin() + x); }
                else { const BYTE value = packed.u8(); std::fill_n(row.begin() + x, n, value); }
                x += n;
            }
            if (x != rowBytes) throw HRESULT(WINCODEC_ERR_BADIMAGE);
        }
        if (c >= base && !(alpha && c == base)) continue;
        for (UINT x = 0; x < out.w; ++x) {
            const uint16_t value = depth == 8 ? uint16_t(row[x] * 257) : uint16_t((unsigned(row[x * 2]) << 8) | row[x * 2 + 1]);
            auto* p = &out.rgba[(size_t(y) * out.w + x) * 4];
            if (c == base) p[3] = value;
            else if (base == 1) p[0] = p[1] = p[2] = value;
            else p[c] = value;
        }
    }
}

class RasterFrame final : public IWICBitmapFrameDecode {
public:
    ComPtr<IWICBitmap> bitmap;
    std::vector<BYTE> profile;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER; *out = nullptr;
        if (id != IID_IUnknown && id != IID_IWICBitmapSource && id != IID_IWICBitmapFrameDecode) return E_NOINTERFACE;
        *out = static_cast<IWICBitmapFrameDecode*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override { auto n = InterlockedDecrement(&refs_); if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE GetSize(UINT* w, UINT* h) override { return bitmap->GetSize(w, h); }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(WICPixelFormatGUID* f) override { return bitmap->GetPixelFormat(f); }
    HRESULT STDMETHODCALLTYPE GetResolution(double* x, double* y) override { return bitmap->GetResolution(x, y); }
    HRESULT STDMETHODCALLTYPE CopyPalette(IWICPalette* p) override { return bitmap->CopyPalette(p); }
    HRESULT STDMETHODCALLTYPE CopyPixels(const WICRect* r, UINT stride, UINT size, BYTE* b) override { return bitmap->CopyPixels(r, stride, size, b); }
    HRESULT STDMETHODCALLTYPE GetMetadataQueryReader(IWICMetadataQueryReader** out) override { if (out) *out = nullptr; return WINCODEC_ERR_UNSUPPORTEDOPERATION; }
    HRESULT STDMETHODCALLTYPE GetThumbnail(IWICBitmapSource** out) override { if (out) *out = nullptr; return WINCODEC_ERR_CODECNOTHUMBNAIL; }
    HRESULT STDMETHODCALLTYPE GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actual) override {
        if (!actual) return E_POINTER; *actual = profile.empty() ? 0 : 1;
        if (!count || profile.empty()) return S_OK;
        if (!contexts || !contexts[0]) return E_POINTER;
        return contexts[0]->InitializeFromMemory(profile.data(), static_cast<UINT>(profile.size()));
    }
private:
    LONG refs_ = 1;
};
}

HRESULT OpenImageFrame(IWICImagingFactory* f, const std::wstring& path, UINT page,
                       ComPtr<IWICBitmapFrameDecode>& frame, UINT& pages)
{
    frame.Reset(); pages = 1;
    const auto ext = LowerExt(path);
    if (ext == L"gif") {
        DecodeResult image;
        RETURN_IF_FAILED(DecodeGif(f, {path, 0, false, UINT_MAX, UINT_MAX, false}, image));
        ComPtr<RasterFrame> result; result.Attach(new RasterFrame);
        RETURN_IF_FAILED(f->CreateBitmapFromMemory(image.pixW, image.pixH, GUID_WICPixelFormat32bppPBGRA,
            image.pixW * 4, static_cast<UINT>(image.pixels.size()), image.pixels.data(), &result->bitmap));
        frame = result; return S_OK;
    }
    if (ext != L"tga" && ext != L"psd") {
        ComPtr<IWICBitmapDecoder> decoder;
        RETURN_IF_FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder));
        GUID container{}; decoder->GetContainerFormat(&container);
        if (container == GUID_ContainerFormatTiff && !IsRawImage(path)) decoder->GetFrameCount(&pages);
        pages = std::max(1u, pages);
        return decoder->GetFrame(std::min(page, pages - 1), &frame);
    }
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") || !file) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    _fseeki64(file, 0, SEEK_END); const auto size = _ftelli64(file); _fseeki64(file, 0, SEEK_SET);
    if (size < 0 || uint64_t(size) > kMaxBytes) { fclose(file); return E_OUTOFMEMORY; }
    try {
        std::vector<BYTE> bytes(static_cast<size_t>(size));
        const auto read = fread(bytes.data(), 1, bytes.size(), file); fclose(file); file = nullptr;
        if (read != bytes.size()) return WINCODEC_ERR_BADIMAGE;
        Reader reader{bytes}; Raster raster;
        if (ext == L"tga") Tga(reader, raster); else Psd(reader, raster);
        ComPtr<RasterFrame> result; result.Attach(new RasterFrame);
        RETURN_IF_FAILED(f->CreateBitmapFromMemory(raster.w, raster.h, GUID_WICPixelFormat64bppRGBA, raster.w * 8,
            static_cast<UINT>(raster.rgba.size() * 2), reinterpret_cast<BYTE*>(raster.rgba.data()), &result->bitmap));
        result->profile = std::move(raster.profile);
        frame = result;
        return S_OK;
    } catch (HRESULT hr) { if (file) fclose(file); return hr; }
      catch (const std::bad_alloc&) { if (file) fclose(file); return E_OUTOFMEMORY; }
}
