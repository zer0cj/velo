#pragma once

#include "common.h"

#include <thread>
#include <mutex>
#include <condition_variable>
#include <optional>

// File extensions Quick View browses (Windows Imaging Component decoders).
bool IsSupportedImage(const std::wstring& name);
std::vector<std::wstring> SupportedExtensions();  // lower case, without the dot
const wchar_t* OpenDialogPattern();

enum class SortKey { Name, Modified, Size, Type };
struct SortOrder {
    SortKey key = SortKey::Name;
    bool descending = false;
};

// Image file names in `dir`, in the given order. Names compare the way File
// Explorer compares them ("img2" before "img10"), and break any ties.
std::vector<std::wstring> ListImages(const std::wstring& dir, SortOrder order = {});
// Sorts full paths in the given order (by file name, then folder, for Name).
void SortPaths(std::vector<std::wstring>& paths, SortOrder order);
std::vector<std::wstring> ListSubfolders(const std::wstring& dir);  // names, sorted, no hidden/system
int IndexOfName(const std::vector<std::wstring>& names, const std::wstring& name);

// "This PC" in the folder panel: Desktop, Downloads and Pictures, then every drive.
enum class PlaceKind { Desktop, Downloads, Pictures, Fixed, Removable, Network, Optical };
struct Place {
    PlaceKind kind;
    std::wstring label;  // "Pictures", "OS (C:)", "Removable drive (E:)"
    std::wstring path;   // "C:\Users\me\Pictures", "C:\"
};
// Only fixed drives are asked for their volume label: asking an empty card
// reader or a disconnected network drive can block for seconds.
std::vector<Place> ListPlaces();

// Posts WM_APP_FOLDER_CHANGED when files in the folder are added, removed,
// renamed, or written.
class FolderWatcher {
public:
    ~FolderWatcher();
    void Start(const std::wstring& dir, HWND notify);
    void Stop();

private:
    void Run();

    std::thread thread_;
    HANDLE dir_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    HWND notify_ = nullptr;
};

bool IsRawImage(const std::wstring& name);

// One persistent worker; rapid navigation replaces pending requests and discards stale results.
class FolderScanner {
public:
    struct Result {
        uint64_t generation = 0;
        std::wstring directory, select;
        SortOrder order;
        bool initial = false;
        std::vector<std::wstring> paths;
    };
    ~FolderScanner() { Stop(); }
    void Start(HWND window) {
        notify_ = window; stop_ = false;
        thread_ = std::thread([this] {
            for (;;) {
                Result job;
                { std::unique_lock lock(mutex_); wake_.wait(lock, [&] { return stop_ || pending_.has_value(); });
                  if (stop_) return; job = std::move(*pending_); pending_.reset(); }
                for (auto& name : ListImages(job.directory, job.order)) job.paths.push_back(JoinPath(job.directory, name));
                { std::lock_guard lock(mutex_);
                  if (stop_) return;
                  if (job.generation != generation_) continue;
                  result_ = std::move(job); }
                PostMessageW(notify_, WM_APP_FOLDER_LISTED, 0, 0);
            }
        });
    }
    bool Started() const { return thread_.joinable(); }
    void Stop() {
        { std::lock_guard lock(mutex_); stop_ = true; }
        wake_.notify_all(); if (thread_.joinable()) thread_.join();
    }
    void Request(std::wstring directory, SortOrder order, std::wstring select, bool initial) {
        { std::lock_guard lock(mutex_);
          pending_ = Result{++generation_, std::move(directory), std::move(select), order, initial, {}};
          result_.reset(); }
        wake_.notify_one();
    }
    void Cancel() { std::lock_guard lock(mutex_); ++generation_; pending_.reset(); result_.reset(); }
    std::optional<Result> Take() {
        std::lock_guard lock(mutex_); auto result = std::move(result_); result_.reset(); return result;
    }
private:
    HWND notify_ = nullptr;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Result> pending_, result_;
    uint64_t generation_ = 0;
    bool stop_ = false;
};
