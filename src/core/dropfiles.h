#pragma once
#include "folder.h"
#include <shellapi.h>
#include <oleidl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <set>

// Synchronous message: lParam borrows a vector of paths; handler returns accepted.
constexpr UINT WM_APP_DROP_PATHS = WM_APP + 20;
constexpr UINT WM_APP_DRAG_QUERY = WM_APP + 21;
constexpr UINT WM_APP_DRAG_DROP = WM_APP + 22;
constexpr UINT WM_APP_DRAG_LEAVE = WM_APP + 23;
struct FileDragEvent {
    const std::vector<std::wstring>& paths;
    POINTL screen;
    DWORD keys, allowed;
};

inline std::vector<std::wstring> ReadDropPaths(HDROP drop)
{
    std::vector<std::wstring> paths;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        const UINT size = DragQueryFileW(drop, i, nullptr, 0);
        if (!size || size > 32767) continue;
        std::wstring path(size + 1, L'\0');
        if (DragQueryFileW(drop, i, path.data(), size + 1)) {
            path.resize(size); paths.push_back(std::move(path));
        }
    }
    return paths;
}

inline std::vector<std::wstring> DroppedImages(const std::vector<std::wstring>& paths)
{
    std::vector<std::wstring> images;
    std::set<std::wstring> seen;
    auto add = [&](const std::wstring& path) {
        if (IsSupportedImage(path) && seen.insert(ToLower(path)).second) images.push_back(path);
    };
    for (const auto& path : paths) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) continue;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
            for (const auto& name : ListImages(path)) add(JoinPath(path, name));
        } else add(path);
    }
    return images;
}

class FileDropTarget final : public IDropTarget {
public:
    explicit FileDropTarget(HWND hwnd) : hwnd_(hwnd) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropTarget) return E_NOINTERFACE;
        *out = static_cast<IDropTarget*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto refs = InterlockedDecrement(&refs_); if (!refs) delete this; return refs;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD keys, POINTL point, DWORD* effect) override {
        paths_ = ReadData(data);
        return DragOver(keys, point, effect);
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD keys, POINTL point, DWORD* effect) override {
        if (!effect) return E_POINTER;
        FileDragEvent event{paths_, point, keys, *effect};
        *effect = paths_.empty() ? DROPEFFECT_NONE : static_cast<DWORD>(SendMessageW(hwnd_, WM_APP_DRAG_QUERY, 0,
            reinterpret_cast<LPARAM>(&event))) & *effect;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        paths_.clear(); SendMessageW(hwnd_, WM_APP_DRAG_LEAVE, 0, 0); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD keys, POINTL point, DWORD* effect) override {
        if (!effect) return E_POINTER;
        auto paths = ReadData(data);
        FileDragEvent event{paths, point, keys, *effect};
        *effect = paths.empty() ? DROPEFFECT_NONE : static_cast<DWORD>(SendMessageW(hwnd_, WM_APP_DRAG_DROP, 0,
            reinterpret_cast<LPARAM>(&event))) & *effect;
        DragLeave(); return S_OK;
    }
    static std::vector<std::wstring> ReadData(IDataObject* data) {
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        if (!data || FAILED(data->GetData(&format, &medium))) return {};
        auto paths = medium.tymed == TYMED_HGLOBAL ? ReadDropPaths(static_cast<HDROP>(medium.hGlobal)) : std::vector<std::wstring>{};
        ReleaseStgMedium(&medium);
        return paths;
    }
private:
    LONG refs_ = 1;
    HWND hwnd_;
    std::vector<std::wstring> paths_;
};

inline void EnableFileDrops(HWND hwnd)
{
    auto* target = new FileDropTarget(hwnd);
    // OLE retains the target until RevokeDragDrop; classic drops remain a fallback.
    RegisterDragDrop(hwnd, target);
    target->Release();
    DragAcceptFiles(hwnd, TRUE);
}
inline void DisableFileDrops(HWND hwnd)
{
    RevokeDragDrop(hwnd);
    DragAcceptFiles(hwnd, FALSE);
}

inline HRESULT ImageDragData(const std::vector<std::wstring>& paths, IDataObject** data)
{
    if (!data || paths.empty()) return E_INVALIDARG;
    *data = nullptr;
    std::vector<PIDLIST_ABSOLUTE> ids;
    HRESULT hr = S_OK;
    for (const auto& path : paths) {
        PIDLIST_ABSOLUTE id = nullptr;
        hr = SHParseDisplayName(path.c_str(), nullptr, &id, 0, nullptr);
        if (FAILED(hr)) break;
        ids.push_back(id);
    }
    ComPtr<IShellItemArray> items;
    if (SUCCEEDED(hr)) hr = SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()),
        const_cast<PCIDLIST_ABSOLUTE*>(ids.data()), &items);
    for (auto id : ids) CoTaskMemFree(id);
    if (SUCCEEDED(hr)) hr = items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(data));
    return hr;
}
class ImageDragSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER; *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropSource) return E_NOINTERFACE;
        *out = static_cast<IDropSource*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override { auto n = InterlockedDecrement(&refs_); if (!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        return escape ? DRAGDROP_S_CANCEL : !(keys & MK_LBUTTON) ? DRAGDROP_S_DROP : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
private:
    LONG refs_ = 1;
};
