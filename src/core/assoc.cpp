#include "assoc.h"

#include "folder.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

namespace {

const wchar_t kAppName[] = L"Velo";
const wchar_t kProgId[] = L"Velo.Image";
const wchar_t kCapabilities[] = L"Software\\BirdsWithPants\\Velo\\Capabilities";
const wchar_t kClasses[] = L"Software\\Classes\\";

std::wstring ExePath()
{
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(n);
    return path;
}

void SetString(const std::wstring& key, const wchar_t* name, const std::wstring& value)
{
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

std::wstring GetString(const std::wstring& key, const wchar_t* name, HKEY root = HKEY_CURRENT_USER)
{
    wchar_t buffer[2048] = {};
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return L"";
    return buffer;
}

}  // namespace

bool IsInstalledCopy()
{
    // Prefer the machine installation so an old user copy cannot reclaim registrations.
    std::wstring dir = GetString(L"Software\\BirdsWithPants\\Velo", L"InstallDir", HKEY_LOCAL_MACHINE);
    if (dir.empty()) dir = GetString(L"Software\\BirdsWithPants\\Velo", L"InstallDir");
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    return !dir.empty() && _wcsicmp(DirOf(ExePath()).c_str(), dir.c_str()) == 0;
}

// The installer writes the same entries; this repairs them if they go missing.
void RegisterVelo()
{
    if (!IsInstalledCopy()) return;
    const std::wstring exe = ExePath();
    const std::wstring command = L"\"" + exe + L"\" \"%1\"";
    const std::wstring progId = std::wstring(kClasses) + kProgId;

    // Repair every supported extension, including types added by upgrades.
    // A correct main command alone does not prove the per-extension entries exist.
    SetString(progId, nullptr, L"Velo image");
    SetString(progId + L"\\DefaultIcon", nullptr, L"\"" + exe + L"\",0");
    SetString(progId + L"\\shell\\open\\command", nullptr, command);
    SetString(progId + L"\\Application", L"ApplicationName", kAppName);

    const std::wstring app = std::wstring(kClasses) + L"Applications\\" + FileNameOf(exe);
    SetString(app, L"FriendlyAppName", kAppName);
    SetString(app + L"\\shell\\open\\command", nullptr, command);

    SetString(kCapabilities, L"ApplicationName", kAppName);
    SetString(kCapabilities, L"ApplicationDescription", L"Fast image viewer");
    for (const std::wstring& ext : SupportedExtensions()) {
        const std::wstring dotted = L"." + ext;
        RegSetKeyValueW(HKEY_CURRENT_USER, (kClasses + dotted + L"\\OpenWithProgids").c_str(), kProgId, REG_NONE,
                        nullptr, 0);
        SetString(app + L"\\SupportedTypes", dotted.c_str(), L"");
        SetString(std::wstring(kCapabilities) + L"\\FileAssociations", dotted.c_str(), kProgId);
    }
    SetString(L"Software\\RegisteredApplications", kAppName, kCapabilities);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

std::vector<std::wstring> ExtensionsNotUsingVelo()
{
    const std::wstring exe = ExePath();
    std::vector<std::wstring> missing;
    for (const std::wstring& ext : SupportedExtensions()) {
        const std::wstring dotted = L"." + ext;
        wchar_t value[MAX_PATH * 2] = {};
        DWORD size = ARRAYSIZE(value);
        bool velo = SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_PROGID, dotted.c_str(), nullptr, value, &size)) &&
                    _wcsicmp(value, kProgId) == 0;
        if (!velo) {
            // Also accept Velo chosen through Open with, which uses Applications\Velo.exe.
            size = ARRAYSIZE(value);
            velo = SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, dotted.c_str(), L"open", value,
                                               &size)) &&
                   _wcsicmp(value, exe.c_str()) == 0;
        }
        if (!velo) missing.push_back(ext);
    }
    return missing;
}

std::wstring DescribeImageTypes(const std::vector<std::wstring>& extensions)
{
    auto nameOf = [](const std::wstring& ext) -> std::wstring {
        if (ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif") return L"JPEG";
        if (ext == L"tif" || ext == L"tiff") return L"TIFF";
        if (ext == L"heic" || ext == L"heif") return L"HEIC";
        if (ext == L"webp") return L"WebP";
        std::wstring upper = ext;
        for (auto& ch : upper) ch = static_cast<wchar_t>(std::towupper(ch));
        return upper;
    };
    std::vector<std::wstring> names;
    for (const auto& ext : extensions) {
        const std::wstring name = nameOf(ext);
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    if (names.empty()) return L"";
    if (names.size() == 1) return names[0];
    if (names.size() <= 3) {
        std::wstring text = names[0];
        for (size_t i = 1; i + 1 < names.size(); ++i) text += L", " + names[i];
        return text + L" and " + names.back();
    }
    return names[0] + L", " + names[1] + L" and " + std::to_wstring(names.size() - 2) + L" more types";
}

void OpenDefaultAppsSettings()
{
    // Windows 11 opens Velo's own page; the user confirms the desired defaults.
    std::wstring uri = std::wstring(L"ms-settings:defaultapps?registeredAppUser=") + kAppName;
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
}
