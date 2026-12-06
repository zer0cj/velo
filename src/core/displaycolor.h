#pragma once
#include "common.h"
#include <d2d1_1.h>
#include <d2d1effects.h>

// The working surface is sRGB. Transform only at presentation, never on export.
// GetICMProfile supplies the Windows compatibility profile on Advanced Color
// displays; do not bypass it by reading the physical panel profile directly.
class DisplayColor {
public:
    void Reset() { effect_.Reset(); device_ = nullptr; monitor_ = nullptr; checked_ = 0; path_.clear(); stamp_ = {}; }
    ID2D1Effect* Update(ID2D1DeviceContext* dc, HWND hwnd)
    {
        const auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        const auto now = GetTickCount64();
        if (device_ == dc && monitor_ == monitor && now - checked_ < 2000) return effect_.Get();
        const bool deviceChanged = device_ != dc;
        device_ = dc; monitor_ = monitor; checked_ = now;
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        std::wstring path;
        if (GetMonitorInfoW(monitor, &info)) {
            if (HDC hdc = CreateDCW(L"DISPLAY", info.szDevice, nullptr, nullptr)) {
                DWORD length = 0;
                GetICMProfileW(hdc, &length, nullptr);
                if (length && length < 32768) {
                    path.resize(length);
                    if (!GetICMProfileW(hdc, &length, path.data())) path.clear();
                    else path.resize(wcslen(path.c_str()));
                }
                DeleteDC(hdc);
            }
        }
        WIN32_FILE_ATTRIBUTE_DATA facts{};
        if (!path.empty()) GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &facts);
        if (!deviceChanged && path == path_ && CompareFileTime(&stamp_, &facts.ftLastWriteTime) == 0)
            return effect_.Get();
        path_ = path;
        stamp_ = facts.ftLastWriteTime;
        // Rebuild only when the device or assigned profile has changed.
        effect_.Reset();
        if (path.empty()) return nullptr;
        ComPtr<ID2D1ColorContext> source, target;
        ComPtr<ID2D1Effect> effect;
        if (FAILED(dc->CreateColorContext(D2D1_COLOR_SPACE_SRGB, nullptr, 0, &source)) ||
            FAILED(dc->CreateColorContextFromFilename(path.c_str(), &target)) ||
            FAILED(dc->CreateEffect(CLSID_D2D1ColorManagement, &effect)) ||
            FAILED(effect->SetValue(D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, source.Get())) ||
            FAILED(effect->SetValue(D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, target.Get()))) return nullptr;
        effect->SetValue(D2D1_COLORMANAGEMENT_PROP_SOURCE_RENDERING_INTENT,
                         D2D1_COLORMANAGEMENT_RENDERING_INTENT_RELATIVE_COLORIMETRIC);
        effect->SetValue(D2D1_COLORMANAGEMENT_PROP_DESTINATION_RENDERING_INTENT,
                         D2D1_COLORMANAGEMENT_RENDERING_INTENT_RELATIVE_COLORIMETRIC);
        effect_ = effect;
        return effect_.Get();
    }
    HRESULT Present(ID2D1DeviceContext* dc, HWND hwnd, ID2D1Bitmap1* composed, ID2D1Bitmap1* target)
    {
        auto effect = Update(dc, hwnd);
        dc->SetTarget(target);
        dc->BeginDraw();
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (effect) { effect->SetInput(0, composed); dc->DrawImage(effect); }
        else dc->DrawImage(composed);
        HRESULT hr = dc->EndDraw();
        if (effect) effect->SetInput(0, nullptr);
        if (FAILED(hr) && effect && hr != D2DERR_RECREATE_TARGET) {
            // A damaged/unsupported monitor profile must not blank the window.
            effect_.Reset();
            dc->BeginDraw(); dc->DrawImage(composed); hr = dc->EndDraw();
        }
        return hr;
    }
private:
    ID2D1DeviceContext* device_ = nullptr;
    HMONITOR monitor_ = nullptr;
    ULONGLONG checked_ = 0;
    std::wstring path_;
    FILETIME stamp_{};
    ComPtr<ID2D1Effect> effect_;
};
