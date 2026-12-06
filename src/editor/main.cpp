#include "editor.h"
#include "pathlist.h"

#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    std::wstring path;
    std::vector<std::wstring> batch;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        if (argc == 3 && std::wstring(argv[1]) == L"--batch") {
            batch = ReadPathList(argv[2]);
            if (!batch.empty()) {
                path = batch.front();
                DeleteFileW(argv[2]);
            }
        } else if (argc > 1) {
            wchar_t full[MAX_PATH * 4];
            const DWORD n = GetFullPathNameW(argv[1], static_cast<DWORD>(std::size(full)), full, nullptr);
            path = (n > 0 && n < std::size(full)) ? full : argv[1];
        }
        LocalFree(argv);
    }
    return RunEditor(instance, path, showCommand, batch);
}
