#pragma once
#include "common.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

inline bool ValidExplorerName(const std::wstring& name)
{
    if (name.empty() || name.size() > 255 || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; })) return false;
    std::wstring stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.pop_back();
    std::transform(stem.begin(), stem.end(), stem.begin(), towupper);
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL" ||
        stem == L"CONIN$" || stem == L"CONOUT$") return false;
    return !(stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) &&
        ((stem[3] >= L'1' && stem[3] <= L'9') || stem[3] == L'\x00B9' || stem[3] == L'\x00B2' || stem[3] == L'\x00B3'));
}

inline HRESULT CreateExplorerItem(const std::wstring& directory, std::wstring name, bool folder,
                                  std::wstring& created)
{
    created.clear();
    if (!ValidExplorerName(name)) return E_INVALIDARG;
    if (!folder && LowerExt(name) != L"txt") name += L".txt";
    if (!ValidExplorerName(name)) return E_INVALIDARG;
    const std::wstring target = JoinPath(directory, name);
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    if (folder) {
        if (!CreateDirectoryW(target.c_str(), nullptr)) return HRESULT_FROM_WIN32(GetLastError());
    } else {
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(file);
    }
    created = target;
    return S_OK;
}

inline bool CopyExplorerFiles(HWND owner, const std::vector<std::wstring>& paths)
{
    if (paths.empty()) return false;
    size_t count = 1;
    for (const auto& path : paths) count += path.size() + 1;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + count * sizeof(wchar_t));
    if (!memory) return false;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (!drop) { GlobalFree(memory); return false; }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    auto* cursor = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop) + sizeof(DROPFILES));
    for (const auto& path : paths) {
        memcpy(cursor, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
        cursor += path.size() + 1;
    }
    GlobalUnlock(memory);
    if (!OpenClipboard(owner)) { GlobalFree(memory); return false; }
    const bool ok = EmptyClipboard() && SetClipboardData(CF_HDROP, memory);
    CloseClipboard();
    if (!ok) GlobalFree(memory);  // clipboard owns the allocation on success
    return ok;
}

inline std::vector<std::wstring> ExplorerClipboardFiles(HWND owner)
{
    std::vector<std::wstring> paths;
    if (!OpenClipboard(owner)) return paths;
    if (HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP))) {
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            if (!length) continue;
            std::wstring path(length + 1, L'\0');
            DragQueryFileW(drop, i, path.data(), length + 1);
            path.resize(length);
            paths.push_back(std::move(path));
        }
    }
    CloseClipboard();
    return paths;
}

inline HRESULT TransferExplorerFiles(HWND owner, const std::vector<std::wstring>& paths,
                                  const std::wstring& directory, bool move)
{
    if (paths.empty()) return E_INVALIDARG;
    ComPtr<IFileOperation> operation;
    RETURN_IF_FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation)));
    RETURN_IF_FAILED(operation->SetOwnerWindow(owner));
    // Windows numbers colliding names and preserves extensions; never overwrite.
    RETURN_IF_FAILED(operation->SetOperationFlags(FOF_RENAMEONCOLLISION | FOF_NOCONFIRMMKDIR |
        FOF_NOERRORUI | FOFX_EARLYFAILURE | FOFX_PRESERVEFILEEXTENSIONS | FOFX_ADDUNDORECORD));
    ComPtr<IShellItem> destination;
    RETURN_IF_FAILED(SHCreateItemFromParsingName(directory.c_str(), nullptr, IID_PPV_ARGS(&destination)));
    for (const auto& path : paths) {
        ComPtr<IShellItem> source;
        RETURN_IF_FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&source)));
        if (move && _wcsicmp(DirOf(path).c_str(), directory.c_str()) == 0) continue;
        RETURN_IF_FAILED(move ? operation->MoveItem(source.Get(), destination.Get(), nullptr, nullptr) :
                               operation->CopyItem(source.Get(), destination.Get(), nullptr, nullptr));
    }
    RETURN_IF_FAILED(operation->PerformOperations());
    BOOL aborted = FALSE;
    RETURN_IF_FAILED(operation->GetAnyOperationsAborted(&aborted));
    return aborted ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
}

inline HRESULT PasteExplorerFiles(HWND owner, const std::vector<std::wstring>& paths, const std::wstring& directory)
{
    return TransferExplorerFiles(owner, paths, directory, false);
}
