#pragma once

#include "common.h"
#include "displaycolor.h"

#include <d2d1_3.h>
#include <d2d1_3helper.h>
#include <d3d11.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>

#include <initializer_list>

// Velo's look, shared by the editor: a frameless window whose content is drawn
// with Direct2D in two layers. The scene (the photo) is drawn first; glass
// panels then blur the scene behind them and are drawn on top.
namespace glass {

// Colours from the mockups.
constexpr UINT32 kMint = 0xC4F783;
constexpr UINT32 kChevron = 0xD5FF69;
constexpr UINT32 kInk = 0xEEF4F4;
constexpr UINT32 kMuted = 0xB2BEC3;
constexpr UINT32 kDim = 0x89969D;
constexpr UINT32 kBackground = 0x0B0E11;
constexpr UINT32 kGlassTint = 0x0C1115;
constexpr UINT32 kCloseRed = 0xC42B1C;
constexpr UINT32 kOnMint = 0x1C2814;
constexpr UINT32 kErrorText = 0xFF9E8F;

inline D2D1_COLOR_F Color(UINT32 rgb, float alpha = 1.f) { return D2D1::ColorF(rgb, alpha); }
inline bool Contains(const D2D1_RECT_F& r, D2D1_POINT_2F p)
{
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}
inline D2D1_RECT_F Deflate(const D2D1_RECT_F& r, float d) { return { r.left + d, r.top + d, r.right - d, r.bottom - d }; }

class Surface {
public:
    bool Create(HWND hwnd);        // text resources and the graphics device
    void Resize();                 // after WM_SIZE
    void SetDpi(UINT dpi);         // after WM_DPICHANGED (before resizing the window)
    UINT Dpi() const { return dpi_; }
    D2D1_SIZE_F ClientDip() const;
    D2D1_POINT_2F ToDip(POINT p) const { return { p.x * 96.f / dpi_, p.y * 96.f / dpi_ }; }

    // One frame: BeginScene, draw the photo, BeginOverlay, draw panels, Present.
    // Present returns false when the device was lost and has been recreated;
    // the caller must then recreate its own bitmaps.
    bool BeginScene();
    void BeginOverlay();
    bool Present();

    ID2D1DeviceContext* Dc() const { return dc_.Get(); }
    ID2D1Factory1* Factory() const { return factory_.Get(); }
    IDWriteFactory* Write() const { return dw_.Get(); }
    UINT MaxBitmapSize() const { return dc_ ? dc_->GetMaximumBitmapSize() : 16384; }

    // Drawing helpers (DIPs).
    void PushGlass(const D2D1_RECT_F& r, float radius, float opacity);  // pair with Dc()->PopLayer()
    void Panel(const D2D1_RECT_F& r, float radius, float opacity = 1.f);  // glass with nothing clipped inside
    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c);
    void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float width = 1.f);
    void DrawMark(D2D1_POINT_2F center);
    float Label(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& r, const D2D1_COLOR_F& c,
                DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float spacing = 0.f);
    float Measure(const std::wstring& text, IDWriteTextFormat* format, float spacing = 0.f);
    ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& c);
    std::wstring PickFont(std::initializer_list<const wchar_t*> families);

    // Text styles.
    ComPtr<IDWriteTextFormat> brand, chevron, ui, uiBold, mono, icon, menuIcon, message, section, name;

private:
    bool CreateDevice();
    void CreateTargets();
    void ReleaseTargets();
    void Reset();

    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID2D1Device> device_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Bitmap1> backBuffer_, scene_, composed_;
    DisplayColor displayColor_;
    ComPtr<ID2D1Effect> blur_, saturate_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteInlineObject> ellipsis_;
    HRESULT sceneResult_ = S_OK;
};

// Frameless window plumbing.
void MakeFrameless(HWND hwnd);  // dark mode, rounded corners, shadow
// Handles WM_NCCALCSIZE and WM_NCACTIVATE; returns true if handled.
bool HandleFrame(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool fullscreen, LRESULT* result);
// The resize edge under a client point, or HTNOWHERE.
LRESULT ResizeEdge(HWND hwnd, POINT client, UINT dpi);
// Caption button glyphs: minimize, maximize or restore, close.
const wchar_t* CaptionGlyph(int i, bool maximized);

}  // namespace glass
