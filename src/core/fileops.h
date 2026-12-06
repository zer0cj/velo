#pragma once

#include "common.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

// True while a rotation is queued or being written for `path`.
bool IsSaving(const std::wstring& path);

enum class RecycleOutcome { Recycled, NoRecycleBin, Failed };

// Sends a file to the Recycle Bin. Never deletes permanently: if the drive has
// no Recycle Bin, the file is left in place and NoRecycleBin is returned.
RecycleOutcome RecycleFile(HWND owner, const std::wstring& path);

struct RecycleResult {
    std::vector<std::wstring> recycled;  // files that are now in the Recycle Bin
    bool noRecycleBin = false;           // at least one file was left because its drive has no Recycle Bin
};
// Sends several files to the Recycle Bin in one operation, with the same
// never-delete-permanently rule as RecycleFile.
RecycleResult RecycleFiles(HWND owner, const std::vector<std::wstring>& paths);

void OpenContainingFolder(const std::wstring& path);

// Opens the Windows "Print Pictures" dialog for the given images.
HRESULT PrintImages(const std::vector<std::wstring>& paths);

// The system's description of an error, without the trailing newline.
std::wstring SystemMessage(HRESULT hr);

// Waits (briefly) until any queued rotation of `path` has been written.
void WaitUntilSaved(const std::wstring& path, DWORD timeoutMs = 5000);

struct RotateJob {
    std::wstring path;
    Orient delta;  // rotation the user applied on top of the file's current orientation
};

struct RotateResult {
    std::wstring path;
    Orient delta;
    bool saved = false;
    bool unsupported = false;  // the format can't be rotated without quality loss
    std::wstring message;
    FILETIME lastWrite{};
};

// Writes rotations to disk in the background, one file at a time.
class FileWorker {
public:
    ~FileWorker();
    void Start(HWND notify);
    void Stop();  // finishes queued jobs first
    void Queue(RotateJob job);
    std::vector<RotateResult> TakeResults();

private:
    void Run();

    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<RotateJob> jobs_;
    std::vector<RotateResult> results_;
    HWND notify_ = nullptr;
    bool stop_ = false;
};
