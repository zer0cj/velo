#include "viewer.h"

#include <shellapi.h>

namespace {

std::wstring FullPath(const wchar_t* arg)
{
    std::wstring full(32768, L'\0');
    const DWORD n = GetFullPathNameW(arg, static_cast<DWORD>(full.size()), full.data(), nullptr);
    std::wstring path = (n > 0 && n < full.size()) ? full.substr(0, n) : arg;
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return path;
}

}  // namespace

// Usage: Velo.exe [--explorer] [image-or-folder]
//        Velo.exe --benchmark <results-file> <image>
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    ViewerOptions options;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        int i = 1;
        if (argc > 2 && _wcsicmp(argv[1], L"--benchmark") == 0) {
            options.benchmarkFile = FullPath(argv[2]);
            i = 3;
        } else if (argc > 1 && _wcsicmp(argv[1], L"--explorer") == 0) {
            options.explorer = true;
            i = 2;
        }
        if (i < argc) options.path = FullPath(argv[i]);
        LocalFree(argv);
    }
    return RunViewer(instance, options, showCommand);
}
