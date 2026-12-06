#pragma once

#include "common.h"
#include <set>

struct RenamePair { std::wstring from, to; };

// Expand a numbered pattern without changing file extensions or overwriting files.
inline bool PlanBatchRename(const std::vector<std::wstring>& sources, const std::wstring& pattern,
                            std::vector<RenamePair>& plan, std::wstring& error)
{
    plan.clear();
    error.clear();
    if (pattern.find(L"{n}") == std::wstring::npos) {
        error = L"Include {n} for the sequence number, for example Holiday {n}.";
        return false;
    }
    std::set<std::wstring> targets;
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto& source = sources[i];
        const std::wstring oldName = FileNameOf(source);
        const size_t dot = oldName.find_last_of(L'.');
        const std::wstring stem = oldName.substr(0, dot);
        const std::wstring extension = dot == std::wstring::npos ? L"" : oldName.substr(dot);
        std::wstring number = std::to_wstring(i + 1);
        if (number.size() < 3) number.insert(0, 3 - number.size(), L'0');
        std::wstring name;
        for (size_t j = 0; j < pattern.size();) {
            if (pattern.compare(j, 3, L"{n}") == 0) { name += number; j += 3; }
            else if (pattern.compare(j, 6, L"{name}") == 0) { name += stem; j += 6; }
            else name += pattern[j++];
        }
        if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
            name.find_first_of(L"\\/:*?\"<>|{}") != std::wstring::npos ||
            std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; })) {
            error = L"Use a valid filename pattern without slashes, reserved characters or trailing spaces.";
            return false;
        }
        std::wstring device = name.substr(0, name.find(L'.'));
        std::transform(device.begin(), device.end(), device.begin(), towupper);
        if (device == L"CON" || device == L"PRN" || device == L"AUX" || device == L"NUL" ||
            (device.size() == 4 && (device.starts_with(L"COM") || device.starts_with(L"LPT")) &&
             ((device[3] >= L'1' && device[3] <= L'9') || device[3] == L'\x00B9' ||
              device[3] == L'\x00B2' || device[3] == L'\x00B3'))) {
            error = L"Windows reserves one of these filenames. Choose another pattern.";
            return false;
        }
        name += extension;
        if (name.size() > 255) { error = L"The resulting filename is too long."; return false; }
        const std::wstring target = JoinPath(DirOf(source), name);
        std::wstring key = target;
        std::transform(key.begin(), key.end(), key.begin(), towlower);
        if (!targets.insert(key).second ||
            (_wcsicmp(source.c_str(), target.c_str()) != 0 && GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES)) {
            error = L"A file named " + name + L" already exists. Choose another pattern.";
            return false;
        }
        plan.push_back({ source, target });
    }
    return true;
}
