#include "glass.h"

#include <d2d1effects.h>
#include <dwmapi.h>

namespace glass {

bool Surface::Create(HWND hwnd)
{
    hwnd_ = hwnd;
    dpi_ = GetDpiForWindow(hwnd);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw_.GetAddressOf()));
    if (!dw_) return false;
    const std::wstring display = PickFont({ L"Segoe UI Variable Display", L"Segoe UI" });
    const std::wstring text = PickFont({ L"Segoe UI Variable Text", L"Segoe UI" });
    const std::wstring monoFamily = PickFont({ L"Cascadia Mono", L"Consolas" });
    const std::wstring icons = PickFont({ L"Segoe Fluent Icons", L"Segoe MDL2 Assets" });
    auto make = [&](const std::wstring& family, DWRITE_FONT_WEIGHT weight, float size, ComPtr<IDWriteTextFormat>& out) {
        dw_->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                              L"en-us", &out);
    };
    make(display, DWRITE_FONT_WEIGHT_BOLD, 11.5f, brand);
    make(display, DWRITE_FONT_WEIGHT_BOLD, 19.f, chevron);
    make(text, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, ui);
    make(text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 12.5f, uiBold);
    make(monoFamily, DWRITE_FONT_WEIGHT_NORMAL, 11.f, mono);
    make(icons, DWRITE_FONT_WEIGHT_NORMAL, 10.f, icon);
    make(icons, DWRITE_FONT_WEIGHT_NORMAL, 14.f, menuIcon);
    make(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, message);
    make(monoFamily, DWRITE_FONT_WEIGHT_NORMAL, 10.f, section);
    make(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.f, name);
    dw_->CreateEllipsisTrimmingSign(ui.Get(), &ellipsis_);
    return CreateDevice();
}

std::wstring Surface::PickFont(std::initializer_list<const wchar_t*> families)
{
    ComPtr<IDWriteFontCollection> fonts;
    if (dw_ && SUCCEEDED(dw_->GetSystemFontCollection(&fonts))) {
        for (const wchar_t* family : families) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(fonts->FindFamilyName(family, &index, &exists)) && exists) return family;
        }
    }
    return L"Segoe UI";
}

bool Surface::CreateDevice()
{
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                         D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) return false;
    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3d_.As(&dxgiDevice))) return false;
    if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return false;
    if (FAILED(factory_->CreateDevice(dxgiDevice.Get(), &device_))) return false;
    if (FAILED(device_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(dxgiFactory->CreateSwapChainForHwnd(d3d_.Get(), hwnd_, &desc, nullptr, nullptr, &swapChain_))) return false;
    dxgiFactory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    dc_->CreateSolidColorBrush(Color(kInk), &brush_);

    // Frosted glass: blur the scene behind each panel and lift its saturation.
    dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 18.f);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    dc_->CreateEffect(CLSID_D2D1ColorMatrix, &saturate_);
    saturate_->SetInputEffect(0, blur_.Get());
    const float s = 1.35f, lr = 0.2126f * (1 - s), lg = 0.7152f * (1 - s), lb = 0.0722f * (1 - s);
    saturate_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,
                        D2D1::Matrix5x4F(lr + s, lr, lr, 0, lg, lg + s, lg, 0, lb, lb, lb + s, 0, 0, 0, 0, 1, 0, 0, 0, 0));
    CreateTargets();
    return true;
}

void Surface::CreateTargets()
{
    if (!swapChain_) return;
    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return;
    const float dpi = static_cast<float>(dpi_);
    dc_->SetDpi(dpi, dpi);
    const auto targetProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                                                     dpi, dpi);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &targetProps, &backBuffer_))) return;
    const auto sceneProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    dc_->CreateBitmap(backBuffer_->GetPixelSize(), nullptr, 0, &sceneProps, &scene_);
    dc_->CreateBitmap(backBuffer_->GetPixelSize(), nullptr, 0, &sceneProps, &composed_);
    blur_->SetInput(0, scene_.Get());
}

void Surface::ReleaseTargets()
{
    if (dc_) dc_->SetTarget(nullptr);
    if (blur_) blur_->SetInput(0, nullptr);
    backBuffer_.Reset();
    scene_.Reset();
    composed_.Reset();
    displayColor_.Reset();
}

void Surface::Resize()
{
    if (!swapChain_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const UINT w = std::max<LONG>(1, rc.right), h = std::max<LONG>(1, rc.bottom);
    DXGI_SWAP_CHAIN_DESC1 desc;
    swapChain_->GetDesc1(&desc);
    if (desc.Width == w && desc.Height == h && backBuffer_) return;
    ReleaseTargets();
    if (FAILED(swapChain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) {
        Reset();
        return;
    }
    CreateTargets();
}

void Surface::SetDpi(UINT dpi)
{
    dpi_ = dpi;
    ReleaseTargets();  // recreated at the new size by Resize()
}

void Surface::Reset()
{
    ReleaseTargets();
    blur_.Reset();
    saturate_.Reset();
    brush_.Reset();
    dc_.Reset();
    device_.Reset();
    swapChain_.Reset();
    d3d_.Reset();
    CreateDevice();
}

D2D1_SIZE_F Surface::ClientDip() const
{
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    return { rc.right * 96.f / dpi_, rc.bottom * 96.f / dpi_ };
}

bool Surface::BeginScene()
{
    if (!backBuffer_) Resize();
    if (!dc_ || !backBuffer_ || !scene_ || !composed_) return false;
    dc_->SetTarget(scene_.Get());
    dc_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));  // off-screen renders may have changed it
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->Clear(Color(kBackground));
    return true;
}

void Surface::BeginOverlay()
{
    sceneResult_ = dc_->EndDraw();
    dc_->SetTarget(composed_.Get());
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->DrawImage(scene_.Get());
}

bool Surface::Present()
{
    HRESULT hr = dc_->EndDraw();
    if (SUCCEEDED(hr)) hr = sceneResult_;
    if (SUCCEEDED(hr)) hr = displayColor_.Present(dc_.Get(), hwnd_, composed_.Get(), backBuffer_.Get());
    if (SUCCEEDED(hr)) hr = swapChain_->Present(1, 0);
    if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        Reset();
        return false;
    }
    return SUCCEEDED(hr);
}

void Surface::PushGlass(const D2D1_RECT_F& r, float radius, float opacity)
{
    ComPtr<ID2D1RoundedRectangleGeometry> shape;
    factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, radius, radius), &shape);
    dc_->PushLayer(D2D1::LayerParameters1(r, shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(),
                                          opacity, nullptr, D2D1_LAYER_OPTIONS1_NONE),
                   nullptr);
    // DrawImage places the top-left of imageRectangle at targetOffset, so the
    // offset must be the panel's own corner for the blur to line up with it.
    const D2D1_POINT_2F origin{ r.left, r.top };
    dc_->DrawImage(saturate_.Get(), &origin, &r);
    brush_->SetColor(Color(kGlassTint, 0.55f));
    dc_->FillRectangle(r, brush_.Get());
    brush_->SetColor(Color(0xFFFFFF, 0.17f));
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(Deflate(r, 0.5f), radius - 0.5f, radius - 0.5f), brush_.Get(), 1.f);
}

void Surface::Panel(const D2D1_RECT_F& r, float radius, float opacity)
{
    PushGlass(r, radius, opacity);
    dc_->PopLayer();
}

ID2D1SolidColorBrush* Surface::Brush(const D2D1_COLOR_F& c)
{
    brush_->SetColor(c);
    return brush_.Get();
}

void Surface::FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c)
{
    dc_->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), Brush(c));
}

void Surface::StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float width)
{
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(Deflate(r, width / 2), radius - width / 2, radius - width / 2), Brush(c),
                              width);
}

void Surface::DrawMark(D2D1_POINT_2F center)
{
    dc_->SetTransform(D2D1::Matrix3x2F::Rotation(45, center));
    dc_->DrawRoundedRectangle(D2D1::RoundedRect({ center.x - 5, center.y - 5, center.x + 5, center.y + 5 }, 2.5f, 2.5f),
                              Brush(Color(kMint)), 1.5f);
    dc_->FillEllipse(D2D1::Ellipse({ center.x + 2.f, center.y - 2.f }, 1.3f, 1.3f), brush_.Get());
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
}

float Surface::Label(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& r, const D2D1_COLOR_F& c,
                     DWRITE_TEXT_ALIGNMENT align, float spacing)
{
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                     std::max(0.f, r.right - r.left), std::max(0.f, r.bottom - r.top), &layout)))
        return 0;
    layout->SetTextAlignment(align);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    layout->SetTrimming(&trimming, ellipsis_.Get());
    if (spacing != 0.f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)))
            layout1->SetCharacterSpacing(0, spacing, 0, { 0, static_cast<UINT32>(text.size()) });
    }
    dc_->DrawTextLayout({ r.left, r.top }, layout.Get(), Brush(c));
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

float Surface::Measure(const std::wstring& text, IDWriteTextFormat* format, float spacing)
{
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 10000.f, 100.f, &layout)))
        return 0;
    if (spacing != 0.f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)))
            layout1->SetCharacterSpacing(0, spacing, 0, { 0, static_cast<UINT32>(text.size()) });
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

void MakeFrameless(HWND hwnd)
{
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    const MARGINS margins{ 0, 0, 1, 0 };  // keeps the system shadow on a frameless window
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

bool HandleFrame(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool fullscreen, LRESULT* result)
{
    if (msg == WM_NCCALCSIZE && wp) {
        // The whole window is client area. When maximized, Windows places the
        // window partly off-screen by the frame width, so pull the edges in.
        if (IsZoomed(hwnd) && !fullscreen) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
            const UINT dpi = GetDpiForWindow(hwnd);
            const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
            const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
            params->rgrc[0].left += fx;
            params->rgrc[0].right -= fx;
            params->rgrc[0].top += fy;
            params->rgrc[0].bottom -= fy;
        }
        *result = 0;
        return true;
    }
    if (msg == WM_NCACTIVATE) {
        *result = DefWindowProcW(hwnd, msg, wp, -1);  // no classic frame repaint
        return true;
    }
    return false;
}

LRESULT ResizeEdge(HWND hwnd, POINT pt, UINT dpi)
{
    if (IsZoomed(hwnd)) return HTNOWHERE;
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int b = MulDiv(6, static_cast<int>(dpi), 96);
    const bool left = pt.x < b, right = pt.x >= rc.right - b, top = pt.y < b, bottom = pt.y >= rc.bottom - b;
    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return HTNOWHERE;
}

const wchar_t* CaptionGlyph(int i, bool maximized)
{
    switch (i) {
    case 0: return L"\xE921";
    case 1: return maximized ? L"\xE923" : L"\xE922";
    default: return L"\xE8BB";
    }
}

}  // namespace glass
