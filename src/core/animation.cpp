#include "animation.h"
#include <cmath>
namespace {
unsigned Number(IWICMetadataQueryReader* query, const wchar_t* key, unsigned fallback = 0) {
    if (!query) return fallback;
    PROPVARIANT value{}; unsigned result = fallback;
    if (SUCCEEDED(query->GetMetadataByName(key, &value))) {
        if (value.vt == VT_UI1) result = value.bVal;
        else if (value.vt == VT_UI2) result = value.uiVal;
        else if (value.vt == VT_BOOL) result = value.boolVal != VARIANT_FALSE;
    }
    PropVariantClear(&value); return result;
}
}
HRESULT DecodeGif(IWICImagingFactory* f, const DecodeRequest& request, DecodeResult& out) {
    try {
        ComPtr<IWICBitmapDecoder> decoder;
        RETURN_IF_FAILED(f->CreateDecoderFromFilename(request.path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder));
        ComPtr<IWICMetadataQueryReader> metadata; decoder->GetMetadataQueryReader(&metadata);
        const UINT w = Number(metadata.Get(), L"/logscrdesc/Width"), h = Number(metadata.Get(), L"/logscrdesc/Height");
        UINT count = 0; RETURN_IF_FAILED(decoder->GetFrameCount(&count));
        if (!w || !h || !count) return WINCODEC_ERR_BADIMAGE;
        if (uint64_t(w) * h * 4 > 128 * 1024 * 1024) return E_OUTOFMEMORY;
        // Cache at most 64 MiB of displayed frames; oversize animations remain still images.
        double scale = std::min({1.0, double(request.maxW) / w, double(request.maxH) / h});
        const UINT tw = std::max(1u, UINT(std::lround(w * scale))), th = std::max(1u, UINT(std::lround(h * scale)));
        const bool animate = request.animation && count > 1 && count <= 1000 && uint64_t(tw) * th * 4 * count <= 64 * 1024 * 1024;
        out.animationChecked = request.animation;
        out.storedW = w; out.storedH = h; out.pixW = tw; out.pixH = th;
        out.info.color = L"sRGB (GIF palette)"; out.info.precision = L"Indexed color";
        out.info.decoding = animate ? L"Animated GIF" : count > 1 ? L"GIF - still preview" : L"GIF";
        out.animationLoops = 1;
        if (metadata) {
            PROPVARIANT app{}, data{};
            if (SUCCEEDED(metadata->GetMetadataByName(L"/appext/Application", &app)) &&
                app.vt == (VT_VECTOR | VT_UI1) && app.caub.cElems == 11 &&
                (!memcmp(app.caub.pElems, "NETSCAPE2.0", 11) || !memcmp(app.caub.pElems, "ANIMEXTS1.0", 11)) &&
                SUCCEEDED(metadata->GetMetadataByName(L"/appext/Data", &data)) &&
                data.vt == (VT_VECTOR | VT_UI1) && data.caub.cElems >= 4 && data.caub.pElems[0] == 3 && data.caub.pElems[1] == 1) {
                const UINT repeat = data.caub.pElems[2] | (UINT(data.caub.pElems[3]) << 8);
                out.animationLoops = repeat ? repeat + 1 : 0;
            }
            PropVariantClear(&app); PropVariantClear(&data);
        }
        std::vector<BYTE> canvas(size_t(w) * h * 4), previous;
        ComPtr<IWICPalette> palette; f->CreatePalette(&palette);
        WICColor colors[256]{}; UINT colorsRead = 0;
        if (palette && SUCCEEDED(decoder->CopyPalette(palette.Get()))) palette->GetColors(256, colors, &colorsRead);
        const UINT backgroundIndex = Number(metadata.Get(), L"/logscrdesc/BackgroundColorIndex");
        const uint32_t background = backgroundIndex < colorsRead ? colors[backgroundIndex] : 0;
        for (UINT i = 0; i < (animate ? count : 1); ++i) {
            ComPtr<IWICBitmapFrameDecode> frame; RETURN_IF_FAILED(decoder->GetFrame(i, &frame));
            ComPtr<IWICMetadataQueryReader> query; frame->GetMetadataQueryReader(&query);
            const UINT left = Number(query.Get(), L"/imgdesc/Left"), top = Number(query.Get(), L"/imgdesc/Top");
            const UINT disposal = Number(query.Get(), L"/grctlext/Disposal");
            const bool transparent = Number(query.Get(), L"/grctlext/TransparencyFlag") != 0;
            const uint32_t clear = transparent ? 0 : background;
            if (i == 0) for (size_t k = 0; k < canvas.size(); k += 4) memcpy(canvas.data() + k, &clear, 4);
            UINT fw = 0, fh = 0; RETURN_IF_FAILED(frame->GetSize(&fw, &fh));
            if (left > w || top > h || fw > w - left || fh > h - top) return WINCODEC_ERR_BADIMAGE;
            if (disposal == 3) previous = canvas;
            ComPtr<IWICFormatConverter> converter; RETURN_IF_FAILED(f->CreateFormatConverter(&converter));
            RETURN_IF_FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                nullptr, 0, WICBitmapPaletteTypeCustom));
            std::vector<BYTE> pixels(size_t(fw) * fh * 4);
            RETURN_IF_FAILED(converter->CopyPixels(nullptr, fw * 4, UINT(pixels.size()), pixels.data()));
            for (UINT y = 0; y < fh; ++y) for (UINT x = 0; x < fw; ++x) {
                const auto* source = &pixels[(size_t(y) * fw + x) * 4];
                auto* target = &canvas[(size_t(top + y) * w + left + x) * 4];
                if (source[3]) memcpy(target, source, 4); // GIF alpha is binary.
            }
            ComPtr<IWICBitmap> bitmap;
            RETURN_IF_FAILED(f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4,
                UINT(canvas.size()), canvas.data(), &bitmap));
            ComPtr<IWICBitmapSource> resized = bitmap;
            if (w != tw || h != th) {
                ComPtr<IWICBitmapScaler> scaler; RETURN_IF_FAILED(f->CreateBitmapScaler(&scaler));
                RETURN_IF_FAILED(scaler->Initialize(bitmap.Get(), tw, th, WICBitmapInterpolationModeFant)); resized = scaler;
            }
            AnimationFrame displayed;
            displayed.delayMs = Number(query.Get(), L"/grctlext/Delay", 10) * 10;
            if (displayed.delayMs < 20) displayed.delayMs = 100;
            displayed.pixels.resize(size_t(tw) * th * 4);
            RETURN_IF_FAILED(resized->CopyPixels(nullptr, tw * 4, UINT(displayed.pixels.size()), displayed.pixels.data()));
            if (i == 0) out.pixels = displayed.pixels;
            if (animate) out.animation.push_back(std::move(displayed));
            if (disposal == 2) {
                for (UINT y = 0; y < fh; ++y) for (UINT x = 0; x < fw; ++x)
                    memcpy(&canvas[(size_t(top + y) * w + left + x) * 4], &clear, 4);
            } else if (disposal == 3) canvas.swap(previous);
        }
        return S_OK;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
}
