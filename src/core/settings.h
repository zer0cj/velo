#pragma once

#include "common.h"

#include <set>

// Settings live in %APPDATA%\Velo, shared by Velo and (later) VeloEdit.
std::wstring SettingsDir();
int ReadSetting(const wchar_t* section, const wchar_t* key, int fallback);
void WriteSetting(const wchar_t* section, const wchar_t* key, int value);
std::wstring ReadSettingString(const wchar_t* section, const wchar_t* key);
void WriteSettingString(const wchar_t* section, const wchar_t* key, const std::wstring& value);

// Recently opened folders, most recent first.
std::vector<std::wstring> LoadRecentFolders();
void AddRecentFolder(const std::wstring& dir);

// Favorite images: the only thing Velo remembers about the user's photos. Kept
// as a plain list of paths in %APPDATA%\Velo\favorites.txt; image files are
// never modified.
class Favorites {
public:
    void Load();
    bool Contains(const std::wstring& path) const;
    void Set(const std::wstring& path, bool favorite);
    void Remove(const std::wstring& path) { Set(path, false); }
    size_t RemoveMissing();                 // drops files that no longer exist
    std::vector<std::wstring> List() const; // sorted by file name
    size_t Count() const { return paths_.size(); }

private:
    void Save() const;
    std::vector<std::wstring> paths_;
    std::set<std::wstring> lower_;
};
