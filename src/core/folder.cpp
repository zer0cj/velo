#include "folder.h"

#include <knownfolders.h>
#include <shlobj.h>
#include <shlwapi.h>

namespace {

const wchar_t* const kExtensions[] = {
    L"jpg", L"jpeg", L"jpe", L"jfif", L"png", L"gif", L"bmp", L"tif", L"tiff", L"webp", L"heic", L"heif", L"avif", L"tga", L"psd",
    L"dng", L"cr2", L"cr3", L"nef", L"nrw", L"arw", L"sr2", L"srf", L"orf", L"rw2", L"raf", L"pef", L"srw", L"raw",
};

struct FileFacts {
    std::wstring name;  // compared for Name and as the tie-breaker
    std::wstring path;  // full path when sorting paths; empty when listing a folder
    uint64_t size = 0;
    FILETIME modified{};
};

int CompareFacts(const FileFacts& a, const FileFacts& b, SortKey key)
{
    int c = 0;
    switch (key) {
    case SortKey::Modified: c = CompareFileTime(&a.modified, &b.modified); break;
    case SortKey::Size: c = a.size < b.size ? -1 : a.size > b.size ? 1 : 0; break;
    case SortKey::Type: c = _wcsicmp(LowerExt(a.name).c_str(), LowerExt(b.name).c_str()); break;
    case SortKey::Name: break;
    }
    if (c == 0) c = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
    if (c == 0) c = StrCmpLogicalW(a.path.c_str(), b.path.c_str());
    return c;
}

void SortFacts(std::vector<FileFacts>& facts, SortOrder order)
{
    std::sort(facts.begin(), facts.end(), [&](const FileFacts& a, const FileFacts& b) {
        const int c = CompareFacts(a, b, order.key);
        return order.descending ? c > 0 : c < 0;
    });
}

}  // namespace

bool IsSupportedImage(const std::wstring& name)
{
    const std::wstring ext = LowerExt(name);
    for (const wchar_t* e : kExtensions)
        if (ext == e) return true;
    return false;
}

std::vector<std::wstring> SupportedExtensions()
{
    return { std::begin(kExtensions), std::end(kExtensions) };
}

const wchar_t* OpenDialogPattern()
{
    return L"*.jpg;*.jpeg;*.jpe;*.jfif;*.png;*.gif;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.heif;*.avif;*.tga;*.psd;*.dng;*.cr2;*.cr3;*.nef;*.nrw;*.arw;*.sr2;*.srf;*.orf;*.rw2;*.raf;*.pef;*.srw;*.raw";
}

std::vector<std::wstring> ListImages(const std::wstring& dir, SortOrder order)
{
    std::vector<FileFacts> facts;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW(JoinPath(dir, L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch,
                                   nullptr, FIND_FIRST_EX_LARGE_FETCH);
    std::vector<std::wstring> names;
    if (find == INVALID_HANDLE_VALUE) return names;
    do {
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (!IsSupportedImage(data.cFileName)) continue;
        // The listing already carries size and date, so other orders cost nothing extra.
        facts.push_back({ data.cFileName, L"",
                          (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                          data.ftLastWriteTime });
    } while (FindNextFileW(find, &data));
    FindClose(find);

    SortFacts(facts, order);
    names.reserve(facts.size());
    for (auto& f : facts) names.push_back(std::move(f.name));
    return names;
}

void SortPaths(std::vector<std::wstring>& paths, SortOrder order)
{
    std::vector<FileFacts> facts;
    facts.reserve(paths.size());
    for (auto& p : paths) {
        FileFacts f{ FileNameOf(p), std::move(p) };
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (order.key != SortKey::Name && order.key != SortKey::Type &&
            GetFileAttributesExW(f.path.c_str(), GetFileExInfoStandard, &data)) {
            f.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            f.modified = data.ftLastWriteTime;
        }
        facts.push_back(std::move(f));
    }
    SortFacts(facts, order);
    paths.clear();
    for (auto& f : facts) paths.push_back(std::move(f.path));
}

std::vector<std::wstring> ListSubfolders(const std::wstring& dir)
{
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileExW(JoinPath(dir, L"*").c_str(), FindExInfoBasic, &data, FindExSearchLimitToDirectories,
                                   nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return names;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
        names.emplace_back(data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(names.begin(), names.end(),
              [](const std::wstring& a, const std::wstring& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    return names;
}

std::vector<Place> ListPlaces()
{
    std::vector<Place> places;
    const struct { PlaceKind kind; const KNOWNFOLDERID& id; const wchar_t* label; } known[] = {
        { PlaceKind::Desktop, FOLDERID_Desktop, L"Desktop" },
        { PlaceKind::Downloads, FOLDERID_Downloads, L"Downloads" },
        { PlaceKind::Pictures, FOLDERID_Pictures, L"Pictures" },
    };
    for (const auto& k : known) {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(k.id, KF_FLAG_DONT_VERIFY, nullptr, &path))) {
            const DWORD attributes = GetFileAttributesW(path);
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
                places.push_back({ k.kind, k.label, path });
        }
        CoTaskMemFree(path);
    }

    wchar_t drives[512] = {};
    const DWORD length = GetLogicalDriveStringsW(ARRAYSIZE(drives), drives);
    if (length == 0 || length >= ARRAYSIZE(drives)) return places;
    for (const wchar_t* root = drives; *root; root += wcslen(root) + 1) {
        const std::wstring letter = std::wstring(root, 2);  // "C:"
        switch (GetDriveTypeW(root)) {
        case DRIVE_FIXED:
        case DRIVE_RAMDISK: {
            wchar_t name[MAX_PATH + 1] = {};
            GetVolumeInformationW(root, name, ARRAYSIZE(name), nullptr, nullptr, nullptr, nullptr, 0);
            places.push_back({ PlaceKind::Fixed, std::wstring(*name ? name : L"Local Disk") + L" (" + letter + L")", root });
            break;
        }
        case DRIVE_REMOVABLE: places.push_back({ PlaceKind::Removable, L"Removable drive (" + letter + L")", root }); break;
        case DRIVE_REMOTE: places.push_back({ PlaceKind::Network, L"Network drive (" + letter + L")", root }); break;
        case DRIVE_CDROM: places.push_back({ PlaceKind::Optical, L"CD/DVD drive (" + letter + L")", root }); break;
        default: break;  // no root directory or unknown
        }
    }
    return places;
}

int IndexOfName(const std::vector<std::wstring>& names, const std::wstring& name)
{
    for (size_t i = 0; i < names.size(); ++i)
        if (_wcsicmp(names[i].c_str(), name.c_str()) == 0) return static_cast<int>(i);
    return -1;
}

FolderWatcher::~FolderWatcher() { Stop(); }

void FolderWatcher::Start(const std::wstring& dir, HWND notify)
{
    Stop();
    notify_ = notify;
    dir_ = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir_ == INVALID_HANDLE_VALUE) return;
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { Run(); });
}

void FolderWatcher::Stop()
{
    if (thread_.joinable()) {
        SetEvent(stopEvent_);
        thread_.join();
    }
    if (stopEvent_) CloseHandle(stopEvent_);
    if (dir_ != INVALID_HANDLE_VALUE) CloseHandle(dir_);
    stopEvent_ = nullptr;
    dir_ = INVALID_HANDLE_VALUE;
}

void FolderWatcher::Run()
{
    OVERLAPPED overlapped{};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    alignas(DWORD) BYTE buffer[16 * 1024];
    const DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
                         FILE_NOTIFY_CHANGE_SIZE;

    for (;;) {
        ResetEvent(overlapped.hEvent);
        // Fails on some network shares; the user can still refresh with F5.
        if (!ReadDirectoryChangesW(dir_, buffer, sizeof(buffer), FALSE, filter, nullptr, &overlapped, nullptr)) break;

        HANDLE handles[] = { stopEvent_, overlapped.hEvent };
        const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        DWORD bytes = 0;
        if (wait != WAIT_OBJECT_0 + 1) {
            CancelIoEx(dir_, &overlapped);
            GetOverlappedResult(dir_, &overlapped, &bytes, TRUE);
            break;
        }
        if (!GetOverlappedResult(dir_, &overlapped, &bytes, FALSE)) break;
        PostMessageW(notify_, WM_APP_FOLDER_CHANGED, 0, 0);
    }
    CloseHandle(overlapped.hEvent);
}

bool IsRawImage(const std::wstring& name)
{
    const auto ext = LowerExt(name);
    return ext == L"dng" || ext == L"cr2" || ext == L"cr3" || ext == L"nef" || ext == L"nrw" || ext == L"arw" || ext == L"sr2" || ext == L"srf" || ext == L"orf" || ext == L"rw2" || ext == L"raf" || ext == L"pef" || ext == L"srw" || ext == L"raw";
}
