#include "common.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <map>
#include <cstdio>
#include <stdexcept>

// Exercise the actual registration code against a private, in-memory registry.
using Key = std::pair<std::wstring, std::wstring>;
std::map<Key, std::vector<BYTE>> registry;
std::map<Key, std::vector<BYTE>> machineRegistry;
std::wstring executable = L"D:\\Velo\\Velo.exe";
unsigned notifications = 0;
LSTATUS WINAPI TestSet(HKEY root, LPCWSTR key, LPCWSTR name, DWORD, LPCVOID data, DWORD size) {
    if (root != HKEY_CURRENT_USER) throw std::runtime_error("registration must be per-user");
    const auto* bytes = static_cast<const BYTE*>(data);
    registry[{key, name ? name : L""}] = size ? std::vector<BYTE>(bytes, bytes + size) : std::vector<BYTE>{};
    return ERROR_SUCCESS;
}
LSTATUS WINAPI TestGet(HKEY root, LPCWSTR key, LPCWSTR name, DWORD, LPDWORD, PVOID data, LPDWORD size) {
    const auto& entries = root == HKEY_LOCAL_MACHINE ? machineRegistry : registry;
    const auto found = entries.find({key, name ? name : L""});
    if (found == entries.end()) return ERROR_FILE_NOT_FOUND;
    if (*size < found->second.size()) return ERROR_MORE_DATA;
    *size = static_cast<DWORD>(found->second.size());
    if (*size) memcpy(data, found->second.data(), *size);
    return ERROR_SUCCESS;
}
DWORD WINAPI TestModule(HMODULE, LPWSTR buffer, DWORD count) {
    if (count <= executable.size()) return 0;
    wcscpy_s(buffer, count, executable.c_str());
    return static_cast<DWORD>(executable.size());
}
void WINAPI TestNotify(LONG, UINT, LPCVOID, LPCVOID) { ++notifications; }
#define RegSetKeyValueW TestSet
#define RegGetValueW TestGet
#define GetModuleFileNameW TestModule
#define SHChangeNotify TestNotify
#include "../src/core/assoc.cpp"
#undef RegSetKeyValueW
#undef RegGetValueW
#undef GetModuleFileNameW
#undef SHChangeNotify

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    std::printf("PASS: %s\n", message);
}
int main() {
    try {
        RegisterVelo();
        Check(registry.empty(), "portable copy does not change associations");
        SetString(L"Software\\BirdsWithPants\\Velo", L"InstallDir", L"D:\\Velo");
        SetString(L"Software\\Classes\\Velo.Image\\shell\\open\\command", nullptr, L"\"D:\\Velo\\Velo.exe\" \"%1\"");
        SetString(L"Software\\RegisteredApplications", L"Velo", L"Software\\BirdsWithPants\\Velo\\Capabilities");
        const auto choice = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.jpg\\UserChoice";
        SetString(choice, L"ProgId", L"AnotherPhotoApp");
        RegisterVelo();
        for (const auto& ext : SupportedExtensions()) {
            const auto dotted = L"." + ext;
            Check(registry.count({L"Software\\Classes\\" + dotted + L"\\OpenWithProgids", L"Velo.Image"}) == 1,
                  "format repaired despite existing main registration");
            Check(GetString(L"Software\\BirdsWithPants\\Velo\\Capabilities\\FileAssociations", dotted.c_str()) == L"Velo.Image",
                  "format appears in Default Apps capabilities");
        }
        const Key deleted{L"Software\\Classes\\.cr3\\OpenWithProgids", L"Velo.Image"};
        registry.erase(deleted);
        RegisterVelo();
        Check(registry.count(deleted) == 1, "later missing format repaired on next startup");
        Check(GetString(choice, L"ProgId") == L"AnotherPhotoApp", "repair preserves the user's default choice");
        Check(notifications == 2, "Windows notified after repairs");
        const auto snapshot = registry;
        executable = L"D:\\Development\\Velo.exe";
        RegisterVelo();
        Check(registry == snapshot, "development build cannot redirect installed associations");
        const std::wstring machinePath = L"C:\\Program Files\\Velo";
        const auto* bytes = reinterpret_cast<const BYTE*>(machinePath.c_str());
        machineRegistry[{L"Software\\BirdsWithPants\\Velo", L"InstallDir"}] =
            std::vector<BYTE>(bytes, bytes + (machinePath.size() + 1) * sizeof(wchar_t));
        executable = machinePath + L"\\Velo.exe";
        Check(IsInstalledCopy(), "all-users installation recognized without a per-user marker");
        RegisterVelo();
        Check(GetString(L"Software\\Classes\\Velo.Image\\shell\\open\\command", nullptr) ==
              L"\"C:\\Program Files\\Velo\\Velo.exe\" \"%1\"", "repair uses the Program Files executable");
        executable = L"D:\\Velo\\Velo.exe";
        Check(!IsInstalledCopy(), "obsolete per-user copy cannot override machine installation");
    } catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
