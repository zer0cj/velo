#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <iterator>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

#define RETURN_IF_FAILED(expr)          \
    do {                                \
        const HRESULT hr__ = (expr);    \
        if (FAILED(hr__)) return hr__;  \
    } while (0)

// Messages posted to the viewer window by worker threads.
constexpr UINT WM_APP_DECODED = WM_APP + 1;
constexpr UINT WM_APP_FOLDER_CHANGED = WM_APP + 2;
constexpr UINT WM_APP_FILE_OP_DONE = WM_APP + 3;
constexpr UINT WM_APP_ASSOC_CHECKED = WM_APP + 4;  // lParam: new std::vector<std::wstring> of extensions
constexpr UINT WM_APP_THUMBS = WM_APP + 5;
constexpr UINT WM_APP_FOLDER_LISTED = WM_APP + 7;
constexpr UINT WM_APP_EXPORT_DONE = WM_APP + 6;

// Quick edit hands an image to an open viewer with WM_COPYDATA: this tag, and the
// image's full path (UTF-16, no terminator). The viewer shows it in Explorer.
constexpr ULONG_PTR kCopyDataExplore = 0x56455850;  // 'VEXP'

// One of the eight EXIF orientations, as a 2x2 matrix that maps stored pixel
// coordinates (centred on the image) to display coordinates (y points down):
//   x' = a*x + b*y,  y' = c*x + d*y
struct Orient {
    int a = 1, b = 0, c = 0, d = 1;

    bool operator==(const Orient&) const = default;
    bool SwapsAxes() const { return a == 0; }

    // Apply this orientation, then `next`.
    Orient Then(const Orient& next) const
    {
        return { next.a * a + next.b * c, next.a * b + next.b * d,
                 next.c * a + next.d * c, next.c * b + next.d * d };
    }
    Orient Inverse() const { return { a, c, b, d }; }  // orthogonal: inverse is the transpose

    static Orient RotateCW() { return { 0, -1, 1, 0 }; }
    static Orient RotateCCW() { return { 0, 1, -1, 0 }; }

    static Orient FromExif(int code)
    {
        switch (code) {
        case 2: return { -1, 0, 0, 1 };   // mirror horizontal
        case 3: return { -1, 0, 0, -1 };  // rotate 180
        case 4: return { 1, 0, 0, -1 };   // mirror vertical
        case 5: return { 0, 1, 1, 0 };    // transpose
        case 6: return { 0, -1, 1, 0 };   // rotate 90 clockwise
        case 7: return { 0, -1, -1, 0 };  // transverse
        case 8: return { 0, 1, -1, 0 };   // rotate 90 counter-clockwise
        default: return {};
        }
    }
    int ToExif() const
    {
        for (int code = 1; code <= 8; ++code)
            if (FromExif(code) == *this) return code;
        return 1;
    }
};

inline std::wstring ToLower(std::wstring s)
{
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
    return s;
}

inline std::wstring LowerExt(const std::wstring& path)
{
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    return ToLower(path.substr(dot + 1));
}

inline std::wstring FileNameOf(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

inline std::wstring DirOf(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"";
    if (slash == 2 && path[1] == L':') return path.substr(0, 3);  // keep "C:\"
    return path.substr(0, slash);
}

inline std::wstring JoinPath(const std::wstring& dir, const std::wstring& name)
{
    if (dir.empty()) return name;
    const wchar_t last = dir.back();
    return (last == L'\\' || last == L'/') ? dir + name : dir + L"\\" + name;
}

inline bool GetLastWriteTime(const std::wstring& path, FILETIME& time)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    time = data.ftLastWriteTime;
    return true;
}

inline bool SameTime(const FILETIME& a, const FILETIME& b)
{
    return CompareFileTime(&a, &b) == 0;
}
