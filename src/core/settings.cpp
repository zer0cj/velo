#include "settings.h"

#include <shlobj.h>
#include <shlwapi.h>

namespace {

constexpr int kMaxRecent = 8;

std::wstring SettingsFile()
{
    const std::wstring dir = SettingsDir();
    return dir.empty() ? L"" : JoinPath(dir, L"settings.ini");
}

std::wstring FavoritesFile()
{
    const std::wstring dir = SettingsDir();
    return dir.empty() ? L"" : JoinPath(dir, L"favorites.txt");
}

}  // namespace

std::wstring SettingsDir()
{
    static const std::wstring dir = [] {
        PWSTR appData = nullptr;
        std::wstring result;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
            result = JoinPath(appData, L"Velo");
        CoTaskMemFree(appData);
        if (!result.empty()) CreateDirectoryW(result.c_str(), nullptr);
        return result;
    }();
    return dir;
}

int ReadSetting(const wchar_t* section, const wchar_t* key, int fallback)
{
    const std::wstring value = ReadSettingString(section, key);
    return value.empty() ? fallback : _wtoi(value.c_str());
}

void WriteSetting(const wchar_t* section, const wchar_t* key, int value)
{
    WriteSettingString(section, key, std::to_wstring(value));
}

std::wstring ReadSettingString(const wchar_t* section, const wchar_t* key)
{
    const std::wstring file = SettingsFile();
    if (file.empty()) return L"";
    std::wstring buffer(4096, L'\0');
    const DWORD n = GetPrivateProfileStringW(section, key, L"", buffer.data(), static_cast<DWORD>(buffer.size()),
                                             file.c_str());
    buffer.resize(n);
    return buffer;
}

void WriteSettingString(const wchar_t* section, const wchar_t* key, const std::wstring& value)
{
    const std::wstring file = SettingsFile();
    if (!file.empty()) WritePrivateProfileStringW(section, key, value.c_str(), file.c_str());
}

std::vector<std::wstring> LoadRecentFolders()
{
    std::vector<std::wstring> folders;
    for (int i = 0; i < kMaxRecent; ++i) {
        const std::wstring value = ReadSettingString(L"Recent", (L"Folder" + std::to_wstring(i)).c_str());
        if (!value.empty()) folders.push_back(value);
    }
    return folders;
}

void AddRecentFolder(const std::wstring& dir)
{
    std::vector<std::wstring> folders = LoadRecentFolders();
    folders.erase(std::remove_if(folders.begin(), folders.end(),
                                 [&](const std::wstring& f) { return _wcsicmp(f.c_str(), dir.c_str()) == 0; }),
                  folders.end());
    folders.insert(folders.begin(), dir);
    if (folders.size() > kMaxRecent) folders.resize(kMaxRecent);
    for (int i = 0; i < kMaxRecent; ++i) {
        const std::wstring key = L"Folder" + std::to_wstring(i);
        WriteSettingString(L"Recent", key.c_str(), i < static_cast<int>(folders.size()) ? folders[i] : L"");
    }
}

void Favorites::Load()
{
    paths_.clear();
    lower_.clear();
    const std::wstring file = FavoritesFile();
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string bytes(static_cast<size_t>(std::min<LONGLONG>(size.QuadPart, 64LL << 20)), '\0');
    DWORD read = 0;
    ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(h);
    bytes.resize(read);

    const int chars = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    std::wstring text(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), chars);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(start, end - start);
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (!line.empty() && lower_.insert(ToLower(line)).second) paths_.push_back(line);
        start = end + 1;
    }
}

bool Favorites::Contains(const std::wstring& path) const { return lower_.count(ToLower(path)) > 0; }

void Favorites::Set(const std::wstring& path, bool favorite)
{
    const std::wstring key = ToLower(path);
    if (favorite == (lower_.count(key) > 0)) return;
    if (favorite) {
        lower_.insert(key);
        paths_.push_back(path);
    } else {
        lower_.erase(key);
        paths_.erase(std::remove_if(paths_.begin(), paths_.end(),
                                    [&](const std::wstring& p) { return ToLower(p) == key; }),
                     paths_.end());
    }
    Save();
}

size_t Favorites::RemoveMissing()
{
    std::vector<std::wstring> missing;
    for (const auto& p : paths_)
        if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) missing.push_back(p);
    for (const auto& p : missing) {
        lower_.erase(ToLower(p));
        paths_.erase(std::find(paths_.begin(), paths_.end(), p));
    }
    if (!missing.empty()) Save();
    return missing.size();
}

std::vector<std::wstring> Favorites::List() const
{
    std::vector<std::wstring> list = paths_;
    std::sort(list.begin(), list.end(), [](const std::wstring& a, const std::wstring& b) {
        const int byName = StrCmpLogicalW(FileNameOf(a).c_str(), FileNameOf(b).c_str());
        return byName != 0 ? byName < 0 : StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
    });
    return list;
}

void Favorites::Save() const
{
    const std::wstring file = FavoritesFile();
    if (file.empty()) return;
    std::wstring text;
    for (const auto& p : paths_) text += p + L"\r\n";
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                          nullptr, nullptr);
    std::string utf8(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), bytes, nullptr, nullptr);

    // Write a temporary file, then swap it in, so a crash can't leave a half-written list.
    const std::wstring temp = file + L".tmp";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);
    if (ok && written == utf8.size()) MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
    else DeleteFileW(temp.c_str());
}
