#pragma once
#include "common.h"

inline std::wstring WritePathList(const std::vector<std::wstring>& paths)
{
    wchar_t temp[MAX_PATH], name[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"Vlo", 0, name)) return {};
    HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) { DeleteFileW(name); return {}; }
    std::wstring data = L"VELO-BATCH-1\n";
    for (const auto& path : paths) data += path + L"\n";
    DWORD written = 0;
    const DWORD bytes = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    const bool ok = WriteFile(file, data.data(), bytes, &written, nullptr) && written == bytes;
    CloseHandle(file);
    if (!ok) { DeleteFileW(name); return {}; }
    return name;
}

inline std::vector<std::wstring> ReadPathList(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 26 || size.QuadPart > 16 * 1024 * 1024 || size.QuadPart % 2) {
        CloseHandle(file); return {};
    }
    std::wstring data(static_cast<size_t>(size.QuadPart / 2), L'\0');
    DWORD read = 0;
    const bool ok = ReadFile(file, data.data(), static_cast<DWORD>(size.QuadPart), &read, nullptr) && read == size.QuadPart;
    CloseHandle(file);
    if (!ok || !data.starts_with(L"VELO-BATCH-1\n")) return {};
    std::vector<std::wstring> paths;
    for (size_t start = 13, end; start < data.size(); start = end + 1) {
        end = data.find(L'\n', start);
        if (end == std::wstring::npos) return {};
        if (end > start) paths.push_back(data.substr(start, end - start));
    }
    return paths;
}
