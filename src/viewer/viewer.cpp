#include "viewer.h"

#include "assoc.h"
#include "batchrename.h"
#include "pathlist.h"
#include "decoder.h"
#include "displaycolor.h"
#include "exporter.h"
#include "explorerops.h"
#include "fileops.h"
#include "folder.h"
#include "dropfiles.h"
#include "settings.h"

#include <commctrl.h>
#include <d2d1_3.h>
#include <d2d1_3helper.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <thread>
#include <unordered_map>

namespace {

using Clock = std::chrono::steady_clock;

// Layout, in device-independent pixels.
constexpr float kBarInset = 10.f;
constexpr float kBarHeight = 40.f;
constexpr float kBarRadius = 12.f;
constexpr float kVeloWidth = 96.f;
constexpr float kCaptionWidth = 42.f;
constexpr float kResizeBorder = 6.f;
constexpr float kMenuWidth = 272.f;
constexpr float kMenuItemHeight = 32.f;
constexpr float kMenuSepHeight = 9.f;
constexpr float kMenuPad = 6.f;

// Browse view panels.
constexpr float kEdge = 10.f;
constexpr float kGap = 8.f;
constexpr float kLibraryWidth = 224.f;
constexpr float kDetailsWidth = 248.f;
constexpr float kStripHeight = 80.f;
constexpr float kThumbW = 84.f;
constexpr float kThumbH = 58.f;
constexpr float kThumbGap = 6.f;
constexpr float kStripPad = 11.f;
constexpr float kStripCountWidth = 172.f;
constexpr float kRowHeight = 28.f;
constexpr float kSectionHeight = 28.f;

constexpr UINT_PTR kTimerAnim = 1;
constexpr UINT_PTR kTimerIdle = 2;
constexpr UINT_PTR kTimerFolder = 3;
constexpr UINT_PTR kTimerGif = 4;
constexpr auto kIdleHide = std::chrono::milliseconds(2500);
constexpr auto kToastTime = std::chrono::milliseconds(3500);
constexpr size_t kMaxThumbs = 600;

// Colours from the mockups.
constexpr UINT32 kMint = 0xC4F783;
constexpr UINT32 kChevron = 0xD5FF69;
constexpr UINT32 kInk = 0xEEF4F4;
constexpr UINT32 kMuted = 0xB2BEC3;
constexpr UINT32 kDim = 0x89969D;
constexpr UINT32 kBackground = 0x0B0E11;
constexpr UINT32 kGlassTint = 0x0C1115;
constexpr UINT32 kCloseRed = 0xC42B1C;
constexpr UINT32 kField = 0x14191D;     // text fields: solid, so the Windows edit control matches
constexpr UINT32 kOnMint = 0x1C2814;    // text on mint
constexpr UINT32 kErrorText = 0xFF9E8F;

// Segoe Fluent Icons / Segoe MDL2 Assets.
const wchar_t kGlyphHeart[] = L"\xEB51";
const wchar_t kGlyphHeartFill[] = L"\xEB52";
const wchar_t kGlyphFolder[] = L"\xE8B7";
const wchar_t kGlyphFolderOpen[] = L"\xE838";
const wchar_t kGlyphRecent[] = L"\xE81C";
const wchar_t kGlyphWarning[] = L"\xE7BA";

enum class Cmd {
    None, Edit, RotateLeft, RotateRight, ZoomFit, ZoomActual, FullScreen, Rename, Export, Print, ShowInFolder,
    Favorite, Library, Open, OpenFolder, Settings, Delete
};

struct MenuItem {
    Cmd cmd;
    const wchar_t* glyph;
    const wchar_t* label;     // nullptr: depends on state, see MenuLabel()
    const wchar_t* shortcut;
    bool mirrorGlyph;
};

const MenuItem kMenu[] = {
    { Cmd::Edit, L"\xE70F", L"Edit image", L"E", false },
    { Cmd::None, nullptr, nullptr, nullptr, false },
    { Cmd::RotateLeft, L"\xE7AD", L"Rotate left", L"Ctrl+Shift+R", true },
    { Cmd::RotateRight, L"\xE7AD", L"Rotate right", L"Ctrl+R", false },
    { Cmd::ZoomFit, L"\xE9A6", L"Zoom to fit", L"Ctrl+0", false },
    { Cmd::ZoomActual, L"\xE71E", L"Actual size", L"Ctrl+1", false },
    { Cmd::FullScreen, L"\xE740", L"Full screen", L"F11", false },
    { Cmd::None, nullptr, nullptr, nullptr, false },
    { Cmd::Rename, L"\xE8AC", L"Rename\x2026", L"F2", false },
    { Cmd::Export, L"\xE792", nullptr, L"Ctrl+S", false },
    { Cmd::Print, L"\xE749", nullptr, L"Ctrl+P", false },
    { Cmd::ShowInFolder, kGlyphFolderOpen, L"Open containing folder", L"", false },
    { Cmd::None, nullptr, nullptr, nullptr, false },
    { Cmd::Favorite, kGlyphHeart, nullptr, L"F", false },
    { Cmd::Library, L"\xE8F1", nullptr, L"Tab", false },
    { Cmd::None, nullptr, nullptr, nullptr, false },
    { Cmd::Open, L"\xE8E5", L"Open\x2026", L"Ctrl+O", false },
    { Cmd::OpenFolder, kGlyphFolder, L"Open folder\x2026", L"Ctrl+Shift+O", false },
    { Cmd::Settings, L"\xE713", L"Settings", L"Ctrl+,", false },
    { Cmd::None, nullptr, nullptr, nullptr, false },
    { Cmd::Delete, L"\xE74D", nullptr, L"Del", false },
};
constexpr int kMenuCount = static_cast<int>(std::size(kMenu));

enum class Hot {
    None, Velo, EditButton, Minimize, Maximize, Close, Menu, BannerSet, BannerLater, BannerNever,
    Thumb, WorkspaceAction, LibraryRow, DetailsFavorite, DetailsFolder, Dialog, Panel
};

// Rename, export and settings are small glass dialogs drawn by Velo itself.
// Each is described as a list of items, used both to draw it and to hit-test it.
enum class Dialog { None, Rename, Export, Settings, NewFolder, NewText };

enum class DlgKind { Title, Text, Error, Label, Chip, Button, Primary, Field, Close };

// Dialog item ids. Chip groups use a base id plus the option's index.
enum : int {
    kIdNone = 0, kIdClose, kIdCancel, kIdOk, kIdSetDefault,
    kIdSort = 100, kIdOrder = 110, kIdLoop = 120, kIdWheel = 130, kIdAsk = 140,
    kIdFormat = 200, kIdSize = 210, kIdQuality = 230,
};

struct DlgItem {
    DlgKind kind;
    D2D1_RECT_F r{};
    int id = kIdNone;
    std::wstring text;
    bool on = false;
    bool enabled = true;
};

struct DlgLayout {
    D2D1_RECT_F card{};
    std::vector<DlgItem> items;
    int field = -1;  // index of the text field, if the dialog has one
};

const UINT kSizePresets[] = { 0, 3840, 2560, 1920, 1280 };  // 0: original; one more chip is Custom
constexpr int kSizeCustom = static_cast<int>(std::size(kSizePresets));
const int kQualityPresets[] = { 95, 88, 78, 65 };
const wchar_t* const kQualityNames[] = { L"Best", L"High", L"Medium", L"Small" };

const wchar_t* const kBannerButtons[] = { L"Set as default", L"Not now", L"Don't ask again" };

enum class Collection { Folder, Favorites, Dropped };

struct Entry {
    std::vector<AnimationFrame> animation;
    UINT animationLoops = 1;
    bool animationChecked = false;
    std::wstring path;
    UINT page = 0;
    ComPtr<ID2D1Bitmap1> bitmap;
    bool full = false;    // decoded at full resolution
    bool stale = false;   // changed on disk; keep showing it until the reload arrives
    UINT storedW = 0, storedH = 0, pixW = 0, pixH = 0, pageCount = 1;
    Orient orient;        // orientation shown on screen
    Orient fileOrient;    // orientation as saved in the file
    FILETIME lastWrite{};
    uint64_t fileSize = 0;
    PhotoInfo info;
    HRESULT hr = S_OK;
    std::wstring error;
};

struct Thumb {
    ComPtr<ID2D1Bitmap1> bitmap;
    UINT pixW = 0, pixH = 0;
    Orient orient;
    FILETIME lastWrite{};
    bool failed = false;
};

enum class RowKind { Section, Favorites, Recent, Folder, Document };

struct LibRow {
    RowKind kind;
    std::wstring label;
    std::wstring path;
    int depth = 0;
    bool active = false;
    const wchar_t* glyph = nullptr;
    std::wstring badge;
    bool expandable = false;  // folder tree: draws a chevron that expands or collapses it
    bool expanded = false;
};

constexpr float kTreeIndent = 12.f;
constexpr float kTreeChevron = 16.f;

// Case-insensitive key for a folder, without a trailing backslash (except "C:\").
std::wstring FolderKey(std::wstring path)
{
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    for (auto& ch : path) ch = static_cast<wchar_t>(std::towlower(ch));
    return path;
}

// Whether `path` is `base` or inside it.
bool IsWithin(const std::wstring& path, const std::wstring& base)
{
    const std::wstring p = FolderKey(path), b = FolderKey(base);
    if (b.empty() || p.size() < b.size() || p.compare(0, b.size(), b) != 0) return false;
    return p.size() == b.size() || b.back() == L'\\' || p[b.size()] == L'\\';
}

struct DetailsLayout {
    D2D1_RECT_F panel{}, label{}, name{}, meta{}, favorite{}, grid{}, folder{}, hint{}, preview{}, info{}, divider{};
    float maxScroll = 0;
    bool multi = false;
};

D2D1_COLOR_F Color(UINT32 rgb, float alpha = 1.f) { return D2D1::ColorF(rgb, alpha); }

bool Contains(const D2D1_RECT_F& r, D2D1_POINT_2F p)
{
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

D2D1_RECT_F Deflate(const D2D1_RECT_F& r, float d) { return { r.left + d, r.top + d, r.right - d, r.bottom - d }; }

std::wstring KeyFor(const std::wstring& path, UINT page) { return path + L"|" + std::to_wstring(page); }

bool SamePath(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

std::wstring FormatBytes(uint64_t bytes)
{
    wchar_t buffer[32];
    if (bytes >= (1ull << 30)) swprintf_s(buffer, L"%.2f GB", bytes / double(1ull << 30));
    else if (bytes >= (1ull << 20)) swprintf_s(buffer, L"%.1f MB", bytes / double(1ull << 20));
    else swprintf_s(buffer, L"%.0f KB", std::max(1.0, bytes / 1024.0));
    return buffer;
}

std::wstring FormatDate(const FILETIME& time)
{
    FILETIME local;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&time, &local) || !FileTimeToSystemTime(&local, &st)) return L"";
    wchar_t date[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, date, 64, nullptr);
    return date;
}

std::wstring Upper(std::wstring s)
{
    for (auto& ch : s) ch = static_cast<wchar_t>(std::towupper(ch));
    return s;
}

// Milliseconds since this process was created.
double MsSinceProcessStart()
{
    FILETIME created, exited, kernel, user, now;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME& t) { return (static_cast<int64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return (ticks(now) - ticks(created)) / 10000.0;
}

double QpcMs()
{
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return now.QuadPart * 1000.0 / frequency.QuadPart;
}

class Viewer {
public:
    int Run(HINSTANCE instance, const ViewerOptions& options, int show);

private:
    // Window
    static LRESULT CALLBACK WndProcThunk(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HitTest(LPARAM lp);
    void OnMouseMove(LPARAM lp);
    void OnLButtonDown(WPARAM wp, LPARAM lp);
    void OnLButtonUp(LPARAM lp);
    void OnMouseWheel(WPARAM wp, LPARAM lp, bool horizontal);
    bool OnKeyDown(WPARAM key);
    void ToggleFullscreen();
    void LoadPlacement(int show);
    void SavePlacement();

    // Graphics
    void CreateTextResources();
    bool CreateDevice();
    void CreateTargets();
    void ReleaseTargets();
    void ResizeSwapChain();
    void HandleDeviceLost();
    void Render();
    void TickGif();
    std::wstring animationKey_;
    size_t animationFrame_ = 0;
    UINT animationCycle_ = 0;
    ULONGLONG animationDue_ = 0;
    bool animationPaused_ = false;
    void ToggleComparison();
    void DrawComparison();
    std::vector<std::wstring> comparison_;
    void Invalidate() { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
    void DrawPicture(const Entry& e);
    void DrawCenterMessage();
    void DrawBar(float alpha);
    void DrawMenu(float t);
    void DrawToast(float alpha);
    void DrawLibrary();
    void DrawDetails();
    void DrawDetailsInfo(const DetailsLayout& d);
    void DrawDetailsPreview(const DetailsLayout& layout);
    void DrawSplitters();
    void DrawStrip();
    D2D1_RECT_F WorkspaceActionRect(int i);
    int GridColumns();
    std::pair<int, int> VisibleThumbs();
    void DrawThumb(int index, const D2D1_RECT_F& cell);
    void DrawMark(D2D1_POINT_2F center);
    void PushGlass(const D2D1_RECT_F& r, float radius, float opacity);
    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c);
    float DrawLabel(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& r, const D2D1_COLOR_F& c,
                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float spacing = 0.f);
    float MeasureLabel(const std::wstring& text, IDWriteTextFormat* format, float spacing = 0.f);
    std::wstring PickFont(std::initializer_list<const wchar_t*> families);

    // Layout
    D2D1_SIZE_F ClientDip() const;
    D2D1_POINT_2F ToDip(POINT p) const { return { p.x * 96.f / dpi_, p.y * 96.f / dpi_ }; }
    D2D1_RECT_F BarRect() const;
    D2D1_RECT_F VeloRect() const;
    D2D1_RECT_F CaptionRect(int i) const;
    D2D1_RECT_F EditButtonRect();  // Quick View's Edit button; empty when it isn't shown
    D2D1_RECT_F MenuRect() const;
    D2D1_RECT_F MenuItemRect(int i) const;
    int MenuItemAt(D2D1_POINT_2F p) const;
    bool LibraryVisible() const { return browse_ && ClientDip().width >= 620; }
    bool DetailsVisible() const { return browse_ && ClientDip().width >= 800; }
    std::pair<float, float> PanelWidths() const;
    D2D1_RECT_F SplitterRect(int id);
    int SplitterAt(D2D1_POINT_2F p);
    void SavePanelLayout();
    D2D1_RECT_F LibraryRect() const;
    DetailsLayout Details();
    D2D1_RECT_F StripRect();
    D2D1_RECT_F StripCells();
    D2D1_RECT_F ThumbRect(int i);
    int ThumbAt(D2D1_POINT_2F p);
    float MaxStripScroll();
    void EnsureCurrentVisible();
    void EnsureLibraryRows();
    float LibraryContentHeight();
    D2D1_RECT_F LibraryRowRect(int i);
    int LibraryRowAt(D2D1_POINT_2F p);
    Hot HitUi(D2D1_POINT_2F p, int* index);

    // Folder and images
    void Open(const std::wstring& path);
    bool OpenDropped(const std::vector<std::wstring>& paths);
    DWORD HandleFileDrag(const FileDragEvent& event, bool commit);
    void StartImageDrag();
    void ShowOpenDialog(bool folders);  // an image, or with folders a folder (shown in the explorer)
    void OpenParentFolder();            // Alt+Up
    void ShowContextMenu(LPARAM position);
    void CopySelection();
    void PasteInto(const std::wstring& directory);
    void StartNewItem(bool folder, const std::wstring& directory);
    void ConfirmNewItem();
    void SetFolder(const std::wstring& dir, const std::wstring& select);
    void OpenFavorites();
    void SetItems(std::vector<std::wstring> items);
    int IndexOfPath(const std::wstring& path) const;
    void GoTo(int index, bool saveRotation = true);
    void Step(int delta);
    void ChangePage(int delta);
    void LeaveCurrent();
    void RequestDecodes();
    void Evict();
    void OnDecoded();
    void OnFileOpsDone();
    void ReconcileFolder();
    void DeleteSelectedOrCurrent();
    std::wstring PathAt(int i) const { return items_[static_cast<size_t>(i)]; }
    int IndexNear(const std::wstring& path) const;
    Entry* Find(const std::wstring& key);
    Entry* Current() { return currentKey_.empty() ? nullptr : Find(currentKey_); }
    Entry* Shown() { return shownKey_.empty() ? nullptr : Find(shownKey_); }
    bool ShowingCurrent() { Entry* e = Shown(); return e && e->bitmap && shownKey_ == currentKey_; }
    std::wstring CollectionName() const;
    void UpdateTitle();
    std::wstring InfoText();
    std::pair<UINT, UINT> MonitorPixels() const;
    UINT MaxBitmapSize() const { return dc_ ? dc_->GetMaximumBitmapSize() : 16384; }

    // Thumbnails, selection, favorites
    void RequestThumbs();
    void OnThumbs();
    void EvictThumbs();
    void ClickThumb(int index, bool ctrl, bool shift);
    void SelectAll();
    void ClearSelection();
    void SelectionChanged();
    void ToggleFavorite();
    bool IsFavorite() const { return index_ >= 0 && favorites_.Contains(PathAt(index_)); }
    void SetBrowse(bool on);

    // View
    D2D1_SIZE_F OrientedPixels(const Entry& e) const;
    float FitScale(const Entry& e) const;
    bool NeedsFull(const Entry& e) const;
    void ResetView();
    void ClampView();
    void ZoomTo(float scale, D2D1_POINT_2F anchor);
    void ZoomBy(float factor, D2D1_POINT_2F anchor);
    bool CanPan();
    void Rotate(bool clockwise);

    // Chrome
    void Execute(Cmd cmd);
    bool Enabled(Cmd cmd);
    std::wstring MenuLabel(int i);
    void SetMenuOpen(bool open);
    void SetHot(Hot hot, int index);
    void NoteActivity();
    void UpdateChromeVisibility();
    void StartAnimation();
    void Animate();
    void ShowToast(const std::wstring& text);
    float BottomOfFreeArea();  // where toasts and the banner sit

    // Default-app banner
    D2D1_RECT_F BannerRect();
    D2D1_RECT_F BannerButtonRect(int i);  // 0 set, 1 not now, 2 don't ask again
    void DrawBanner(float alpha);
    void StartAssociationCheck(bool registerFirst);
    void OnAssociationsChecked(std::vector<std::wstring> missing);
    void SetBannerVisible(bool visible);

    // Dialogs: rename, resize/export, settings
    DlgLayout BuildDialog();
    void DrawDialog();
    void OpenDialog(Dialog dialog);
    void CloseDialog();
    void DialogClick(int id);
    void DialogConfirm();
    void PlaceField();
    void EnsureField(bool numeric);
    std::wstring FieldText() const;
    static LRESULT CALLBACK FieldProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

    // Quick actions
    std::vector<std::wstring> Targets() const;  // the selection, or else the current image
    void OpenEditor();
    void StartRename();
    void ConfirmRename();
    void ApplyRename(const std::wstring& from, const std::wstring& to, bool reconcile = true);
    void StartExport();
    void ConfirmExport();
    void OnExportDone();
    void PrintTargets();
    void LoadPreferences();
    void ApplySort();
    int Neighbor(int delta) const;  // index_ + delta, wrapping when looping is on; -1 if none

    // Benchmark mode
    void BenchmarkAfterPresent();
    void BenchmarkCheckPrefetch();

    HWND hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;
    UINT dpi_ = 96;

    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> factory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> dc_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Bitmap1> backBuffer_, composed_;
    DisplayColor displayColor_;
    ComPtr<ID2D1Bitmap1> scene_;  // the picture layer; the glass panels blur it
    ComPtr<ID2D1Effect> blur_;
    ComPtr<ID2D1Effect> saturate_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1SolidColorBrush> dimBrush_;
    ComPtr<ID2D1SolidColorBrush> brightBrush_;
    ComPtr<ID2D1StrokeStyle> dashed_;

    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteTextFormat> brandFormat_, chevronFormat_, uiFormat_, monoFormat_, iconFormat_, menuIconFormat_,
        messageFormat_, subFormat_, sectionFormat_, nameFormat_;
    ComPtr<IDWriteInlineObject> ellipsis_;

    Decoder decoder_;
    Decoder thumbs_;
    FileWorker fileWorker_;
    FolderWatcher watcher_;
    FolderScanner scanner_;
    bool folderLoading_ = false;
    void OnFolderListed();
    void ApplyFolder(std::vector<std::wstring> paths, const std::wstring& select, bool initial);

    Collection collection_ = Collection::Folder;
    std::wstring dir_;       // open folder; empty while browsing favorites
    std::wstring treeDir_;   // folder shown in the library's folder tree
    std::vector<std::wstring> items_;  // full paths, in browsing order
    std::unordered_map<std::wstring, int> indexOf_;
    int index_ = -1;
    UINT page_ = 0;
    int lastDir_ = 1;
    std::wstring currentKey_;
    std::wstring shownKey_;
    std::unordered_map<std::wstring, Entry> cache_;
    std::unordered_map<std::wstring, Thumb> thumbCache_;

    Favorites favorites_;
    std::vector<std::wstring> recent_;
    std::vector<LibRow> libRows_;
    bool libRowsDirty_ = true;
    // Folder tree
    struct Place { std::wstring label, path; const wchar_t* glyph; };
    std::vector<Place> places_;            // Desktop, Pictures and so on; found once
    std::set<std::wstring> expanded_;      // FolderKey()s of expanded tree folders
    std::unordered_map<wchar_t, std::wstring> driveNames_;  // fixed drives' volume labels; cleared when drives change
    bool revealTree_ = false;              // scroll the open folder's row into view at the next rebuild
    void LoadPlaces();
    void RevealInTree(const std::wstring& dir);
    void AddTreeRows(const std::wstring& path, const std::wstring& label, int depth, const wchar_t* glyph, int& budget);
    D2D1_RECT_F LibraryChevronRect(int i);

    bool browse_ = false;
    float stripScroll_ = 0.f;
    float libScroll_ = 0.f;
    float folderWidth_ = kLibraryWidth, detailsWidth_ = kDetailsWidth;
    float infoFraction_ = 0.60f, infoScroll_ = 0;
    int splitterDrag_ = 0;
    D2D1_POINT_2F splitterStart_{};
    float splitterInitial_ = 0;
    std::set<std::wstring> selected_;
    int anchor_ = -1;
    uint64_t selectedBytes_ = 0;

    bool fit_ = true;
    float scale_ = 1.f;            // device pixels per image pixel
    D2D1_POINT_2F center_{};       // image centre on screen, in DIPs

    bool fullscreen_ = false;
    WINDOWPLACEMENT savedPlacement_{ sizeof(WINDOWPLACEMENT) };
    bool menuOpen_ = false;
    Hot hot_ = Hot::None;
    int hotIndex_ = -1;            // menu item, thumbnail or library row under the pointer
    int pressedMenu_ = -1;
    WPARAM pressedCaption_ = 0;
    bool trackingClient_ = false;
    bool trackingNc_ = false;
    bool pointerInBar_ = false;
    bool dragging_ = false;
    int pendingImageDrag_ = -1, dropFolderRow_ = -1;
    bool sourceDrag_ = false, collapseDragSelection_ = false;
    POINT imageDragStart_{};
    D2D1_POINT_2F dragLast_{};
    POINT lastMouse_{ -1, -1 };
    int wheelAccum_ = 0;
    bool cursorHidden_ = false;

    float barAlpha_ = 1.f, barTarget_ = 1.f;
    float menuT_ = 0.f;
    float toastAlpha_ = 0.f;
    std::wstring toast_;
    Clock::time_point toastUntil_{};
    Clock::time_point lastActivity_ = Clock::now();
    Clock::time_point lastAnim_{};
    bool animating_ = false;

    bool bannerVisible_ = false;
    float bannerAlpha_ = 0.f;
    std::wstring bannerText_;
    bool assocChecking_ = false;
    bool awaitingSettings_ = false;  // re-check when the user returns from Settings
    bool bannerDismissed_ = false;   // "Not now" for this session
    bool installedCopy_ = false;
    bool assocKnown_ = false;
    std::vector<std::wstring> assocMissing_;  // extensions that open with another app

    // Preferences (Settings)
    SortOrder sort_;
    bool loop_ = false;
    bool wheelDownGoesBack_ = false;

    // Dialogs
    Dialog dialog_ = Dialog::None;
    HWND field_ = nullptr;        // a Windows edit control, for typing with IME, undo and clipboard
    bool fieldNumeric_ = false;
    HFONT fieldFont_ = nullptr;
    HBRUSH fieldBrush_ = nullptr;
    std::wstring dialogError_;
    int pressedDialog_ = -1;
    std::wstring renamePath_;     // the file being renamed
    std::wstring newItemDirectory_;
    std::vector<std::wstring> renameTargets_;
    std::vector<std::wstring> exportTargets_;
    Orient exportExtra_;          // unsaved rotation of the current image, for its copy
    ExportFormat exportFormat_ = ExportFormat::Jpeg;
    int exportSize_ = 0;          // index into kSizePresets, or kSizeCustom
    int exportQuality_ = 1;       // index into kQualityPresets
    std::wstring exportCustom_ = L"1600";
    Exporter exporter_;
    std::vector<std::wstring> printQueue_;  // set while upright copies are made for printing
    bool printing_ = false;
    bool askAtStartup_ = true;    // the default-app reminder, as shown in Settings

    // Benchmark: 1 waiting for first frame, 2 waiting for prefetch, 3 waiting for next frame, 4 done.
    std::wstring benchmarkFile_;
    int benchStage_ = 0;
    double benchWindowMs_ = 0, benchFirstMs_ = 0, benchDecodeMs_ = 0, benchStepStart_ = 0;
};

// ---------------------------------------------------------------------------
// Startup

int Viewer::Run(HINSTANCE instance, const ViewerOptions& options, int show)
{
    if (FAILED(OleInitialize(nullptr))) return 1;
    instance_ = instance;
    benchmarkFile_ = options.benchmarkFile;
    benchStage_ = benchmarkFile_.empty() ? 0 : 1;
    const std::wstring& path = options.path;
    CreateTextResources();
    favorites_.Load();
    recent_ = LoadRecentFolders();
    LoadPreferences();
    // An image opened from File Explorer or the desktop always starts in Quick View;
    // only a folder (or nothing) reopens Explorer if it was left open last time.
    const DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    const bool image = attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    browse_ = !benchStage_ && (options.explorer || (!image && ReadSetting(L"View", L"Library", 0) != 0));

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProcThunk;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.lpszClassName = L"VeloViewer";
    RegisterClassExW(&wc);

    // Clip children: the dialogs' text field is a child window above the swap chain.
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"Velo", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) return 1;
    dpi_ = GetDpiForWindow(hwnd_);

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    const MARGINS margins{ 0, 0, 1, 0 };  // keeps the system shadow on a frameless window
    DwmExtendFrameIntoClientArea(hwnd_, &margins);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    EnableFileDrops(hwnd_);

    scanner_.Start(hwnd_);
    decoder_.Start(hwnd_, WM_APP_DECODED, 2);
    thumbs_.Start(hwnd_, WM_APP_THUMBS, 1, THREAD_PRIORITY_BELOW_NORMAL);
    fileWorker_.Start(hwnd_);
    if (!path.empty()) Open(path);  // decoding starts while the graphics device is created

    if (!CreateDevice()) {
        MessageBoxW(hwnd_, L"Velo couldn't start the graphics device.", L"Velo", MB_ICONERROR);
        return 1;
    }
    LoadPlacement(show);
    SetTimer(hwnd_, kTimerIdle, 250, nullptr);
    if (benchStage_) {
        benchWindowMs_ = MsSinceProcessStart();
    } else {
        installedCopy_ = IsInstalledCopy();
        StartAssociationCheck(true);  // off the UI thread, after startup has settled
        if (browse_) {
            EnsureCurrentVisible();
            RequestThumbs();
        }
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    OleUninitialize();
    return static_cast<int>(msg.wParam);
}

std::wstring Viewer::PickFont(std::initializer_list<const wchar_t*> families)
{
    ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(dw_->GetSystemFontCollection(&fonts))) {
        for (const wchar_t* family : families) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(fonts->FindFamilyName(family, &index, &exists)) && exists) return family;
        }
    }
    return L"Segoe UI";
}

void Viewer::CreateTextResources()
{
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dw_.GetAddressOf()));
    const std::wstring display = PickFont({ L"Segoe UI Variable Display", L"Segoe UI" });
    const std::wstring text = PickFont({ L"Segoe UI Variable Text", L"Segoe UI" });
    const std::wstring mono = PickFont({ L"Cascadia Mono", L"Consolas" });
    const std::wstring icons = PickFont({ L"Segoe Fluent Icons", L"Segoe MDL2 Assets" });

    auto make = [&](const std::wstring& family, DWRITE_FONT_WEIGHT weight, float size, ComPtr<IDWriteTextFormat>& out) {
        dw_->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              size, L"en-us", &out);
    };
    make(display, DWRITE_FONT_WEIGHT_BOLD, 11.5f, brandFormat_);
    make(display, DWRITE_FONT_WEIGHT_BOLD, 19.f, chevronFormat_);
    make(text, DWRITE_FONT_WEIGHT_NORMAL, 12.5f, uiFormat_);
    make(mono, DWRITE_FONT_WEIGHT_NORMAL, 11.f, monoFormat_);
    make(icons, DWRITE_FONT_WEIGHT_NORMAL, 10.f, iconFormat_);
    make(icons, DWRITE_FONT_WEIGHT_NORMAL, 14.f, menuIconFormat_);
    make(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, messageFormat_);
    make(text, DWRITE_FONT_WEIGHT_NORMAL, 13.f, subFormat_);
    make(mono, DWRITE_FONT_WEIGHT_NORMAL, 10.f, sectionFormat_);
    make(display, DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.f, nameFormat_);
    dw_->CreateEllipsisTrimmingSign(uiFormat_.Get(), &ellipsis_);
}

bool Viewer::CreateDevice()
{
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                         D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               ARRAYSIZE(levels), D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr)) return false;

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3d_.As(&dxgiDevice))) return false;
    if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return false;
    if (FAILED(factory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(dxgiFactory->CreateSwapChainForHwnd(d3d_.Get(), hwnd_, &desc, nullptr, nullptr, &swapChain_)))
        return false;
    dxgiFactory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);

    dc_->CreateSolidColorBrush(Color(kInk), &brush_);
    dc_->CreateSolidColorBrush(Color(kMuted), &dimBrush_);
    dc_->CreateSolidColorBrush(Color(kInk), &brightBrush_);
    if (!dashed_)
        factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                                D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_ROUND, 10.f,
                                                                D2D1_DASH_STYLE_DASH, 0.f),
                                    nullptr, 0, &dashed_);

    // Frosted glass: blur the picture behind each panel and lift its saturation.
    dc_->CreateEffect(CLSID_D2D1GaussianBlur, &blur_);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 18.f);
    blur_->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    dc_->CreateEffect(CLSID_D2D1ColorMatrix, &saturate_);
    saturate_->SetInputEffect(0, blur_.Get());
    const float s = 1.35f, lr = 0.2126f * (1 - s), lg = 0.7152f * (1 - s), lb = 0.0722f * (1 - s);
    const D2D1_MATRIX_5X4_F matrix = D2D1::Matrix5x4F(lr + s, lr, lr, 0, lg, lg + s, lg, 0, lb, lb, lb + s, 0, 0, 0, 0,
                                                      1, 0, 0, 0, 0);
    saturate_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, matrix);

    CreateTargets();
    return true;
}

void Viewer::CreateTargets()
{
    if (!swapChain_) return;
    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return;
    const float dpi = static_cast<float>(dpi_);
    dc_->SetDpi(dpi, dpi);
    const auto targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &targetProps, &backBuffer_))) return;

    const D2D1_SIZE_U size = backBuffer_->GetPixelSize();
    const auto sceneProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi,
        dpi);
    dc_->CreateBitmap(size, nullptr, 0, &sceneProps, &scene_);
    dc_->CreateBitmap(size, nullptr, 0, &sceneProps, &composed_);
    blur_->SetInput(0, scene_.Get());
}

void Viewer::ReleaseTargets()
{
    if (dc_) dc_->SetTarget(nullptr);
    if (blur_) blur_->SetInput(0, nullptr);
    backBuffer_.Reset();
    composed_.Reset();
    displayColor_.Reset();
    scene_.Reset();
}

void Viewer::ResizeSwapChain()
{
    if (!swapChain_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const UINT w = std::max<LONG>(1, rc.right), h = std::max<LONG>(1, rc.bottom);
    DXGI_SWAP_CHAIN_DESC1 desc;
    swapChain_->GetDesc1(&desc);
    if (desc.Width == w && desc.Height == h && backBuffer_) return;
    ReleaseTargets();
    if (FAILED(swapChain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) {
        HandleDeviceLost();
        return;
    }
    CreateTargets();
}

void Viewer::HandleDeviceLost()
{
    ReleaseTargets();
    cache_.clear();  // bitmaps belong to the lost device
    thumbCache_.clear();
    shownKey_.clear();
    blur_.Reset();
    saturate_.Reset();
    brush_.Reset();
    dimBrush_.Reset();
    brightBrush_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    d3d_.Reset();
    if (CreateDevice()) {
        RequestDecodes();
        RequestThumbs();
        Invalidate();
    }
}

// ---------------------------------------------------------------------------
// Rendering

void Viewer::Render()
{
    if (!dc_ || !backBuffer_ || !scene_ || !composed_) return;

    dc_->SetTarget(scene_.Get());
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->Clear(Color(kBackground));
    if (!browse_) { if (Entry* e = Shown(); e && e->bitmap) DrawPicture(*e); }
    if (!browse_) DrawCenterMessage();
    HRESULT hr = dc_->EndDraw();

    dc_->SetTarget(composed_.Get());
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->DrawImage(scene_.Get());
    if (browse_) {
        if (LibraryVisible()) DrawLibrary();
        if (DetailsVisible()) DrawDetails();
        DrawStrip();
        DrawSplitters();
    }
    if (!comparison_.empty()) DrawComparison();
    if (barAlpha_ > 0.004f) DrawBar(barAlpha_);
    if (bannerAlpha_ > 0.004f) DrawBanner(bannerAlpha_);
    if (menuT_ > 0.004f) DrawMenu(menuT_);
    if (dialog_ != Dialog::None) DrawDialog();
    if (toastAlpha_ > 0.004f && !toast_.empty()) DrawToast(toastAlpha_);
    const HRESULT hr2 = dc_->EndDraw();
    if (SUCCEEDED(hr)) hr = hr2;
    if (SUCCEEDED(hr)) hr = displayColor_.Present(dc_.Get(), hwnd_, composed_.Get(), backBuffer_.Get());

    if (hr == D2DERR_RECREATE_TARGET) {
        HandleDeviceLost();
        return;
    }
    hr = swapChain_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        HandleDeviceLost();
        return;
    }
    if (benchStage_) BenchmarkAfterPresent();
}

void Viewer::TickGif()
{
    Entry* e = Current();
    if (!e || e->animation.empty() || !e->bitmap) { KillTimer(hwnd_, kTimerGif); return; }
    if (animationPaused_ || !comparison_.empty() || IsIconic(hwnd_)) { animationDue_ = 0; return; }
    const auto now = GetTickCount64();
    bool changed = false;
    if (animationKey_ != currentKey_) {
        animationKey_ = currentKey_; animationFrame_ = 0; animationCycle_ = 0;
        animationDue_ = now + e->animation[0].delayMs; changed = true;
    } else if (!animationDue_) animationDue_ = now + e->animation[animationFrame_].delayMs;
    else if (now >= animationDue_) {
        if (animationFrame_ + 1 == e->animation.size()) {
            if (e->animationLoops && ++animationCycle_ >= e->animationLoops) { KillTimer(hwnd_, kTimerGif); return; }
            animationFrame_ = 0;
        } else ++animationFrame_;
        animationDue_ = now + e->animation[animationFrame_].delayMs; changed = true;
    }
    if (changed && SUCCEEDED(e->bitmap->CopyFromMemory(nullptr, e->animation[animationFrame_].pixels.data(), e->pixW * 4))) Invalidate();
}

void Viewer::ToggleComparison()
{
    if (!comparison_.empty()) { comparison_.clear(); Evict(); RequestDecodes(); Invalidate(); return; }
    if (!browse_ || selected_.size() < 2 || selected_.size() > 4) {
        ShowToast(L"Select two to four photos in the explorer, then press C to compare."); return;
    }
    for (const auto& path : items_) if (selected_.count(path)) comparison_.push_back(path);
    SetMenuOpen(false); RequestDecodes(); Invalidate();
}

void Viewer::DrawComparison()
{
    const auto client = ClientDip();
    const float top = BarRect().bottom + 8;
    FillRound({0, top, client.width, client.height}, 0, Color(kBackground));
    DrawLabel(L"COMPARE  -  Click or press Esc to return to the explorer", uiFormat_.Get(),
              {20, top, client.width - 20, top + 30}, Color(kMuted));
    const int columns = 2, rows = comparison_.size() > 2 ? 2 : 1;
    const float width = (client.width - 36) / columns, height = (client.height - top - 54) / rows;
    for (size_t i = 0; i < comparison_.size(); ++i) {
        const float x = 12 + (i % columns) * (width + 12), y = top + 40 + (i / columns) * height;
        const D2D1_RECT_F area{x + 8, y + 8, x + width - 8, y + height - 40};
        const auto& path = comparison_[i];
        auto* entry = Find(KeyFor(path, 0));
        if (entry && entry->bitmap && area.bottom > area.top && area.right > area.left) {
            const auto size = entry->bitmap->GetSize();
            const auto& o = entry->orient;
            const float scale = std::min((area.right - area.left) / (o.SwapsAxes() ? size.height : size.width),
                                         (area.bottom - area.top) / (o.SwapsAxes() ? size.width : size.height));
            dc_->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
            dc_->SetTransform(D2D1::Matrix3x2F::Translation(-size.width / 2, -size.height / 2) *
                D2D1::Matrix3x2F(float(o.a), float(o.c), float(o.b), float(o.d), 0, 0) *
                D2D1::Matrix3x2F::Scale(scale, scale) *
                D2D1::Matrix3x2F::Translation((area.left + area.right) / 2, (area.top + area.bottom) / 2));
            dc_->DrawBitmap(entry->bitmap.Get(), nullptr, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            dc_->SetTransform(D2D1::Matrix3x2F::Identity()); dc_->PopAxisAlignedClip();
        } else DrawLabel(entry && FAILED(entry->hr) ? L"Preview unavailable" : L"Loading...", uiFormat_.Get(), area,
                         Color(kMuted), DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawLabel(FileNameOf(path), uiFormat_.Get(), {x + 8, y + height - 32, x + width - 8, y + height - 8},
                  Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void Viewer::DrawPicture(const Entry& e)
{
    const float k = scale_ * 96.f / dpi_;                        // DIPs per image pixel
    const float s = k * e.storedW / static_cast<float>(e.pixW);  // DIPs per bitmap pixel
    const Orient& o = e.orient;
    D2D1::Matrix3x2F m = D2D1::Matrix3x2F::Translation(-(e.pixW / 2.f), -(e.pixH / 2.f)) *
                         D2D1::Matrix3x2F::Scale(s, s) *
                         D2D1::Matrix3x2F(static_cast<float>(o.a), static_cast<float>(o.c), static_cast<float>(o.b),
                                          static_cast<float>(o.d), 0.f, 0.f) *
                         D2D1::Matrix3x2F::Translation(center_.x, center_.y);
    // Land the picture on whole device pixels so 100% stays sharp.
    const float toDevice = dpi_ / 96.f;
    m._31 = std::round(m._31 * toDevice) / toDevice;
    m._32 = std::round(m._32 * toDevice) / toDevice;
    dc_->SetTransform(m);

    const float devicePerBitmapPixel = s * toDevice;
    const D2D1_INTERPOLATION_MODE mode = devicePerBitmapPixel < 0.999f   ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                                         : devicePerBitmapPixel <= 2.01f ? D2D1_INTERPOLATION_MODE_LINEAR
                                                                         : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
    dc_->DrawBitmap(e.bitmap.Get(), nullptr, 1.f, mode, nullptr, nullptr);
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Viewer::DrawCenterMessage()
{
    std::wstring title, sub;
    Entry* e = Shown();
    if (e && e->bitmap) return;
    if (e && FAILED(e->hr)) {
        title = L"Can't open " + FileNameOf(e->path);
        sub = e->error;
    } else if (collection_ == Collection::Favorites && items_.empty()) {
        title = L"No favorites yet";
        sub = L"Press F to add the image you're viewing to your favorites.";
    } else if (collection_ == Collection::Folder && dir_.empty()) {
        title = L"Open an image to start";
        sub = L"Press Ctrl+O, or drop an image or folder onto this window.";
    } else if (items_.empty()) {
        title = folderLoading_ ? L"Loading folder..." : L"No images in this folder";
        sub = dir_;
    } else {
        return;  // still decoding
    }
    const D2D1_SIZE_F c = ClientDip();
    DrawLabel(title, messageFormat_.Get(), { 40, c.height / 2 - 32, c.width - 40, c.height / 2 }, Color(kInk),
              DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawLabel(sub, subFormat_.Get(), { 40, c.height / 2 + 2, c.width - 40, c.height / 2 + 28 }, Color(kMuted),
              DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Viewer::PushGlass(const D2D1_RECT_F& r, float radius, float opacity)
{
    ComPtr<ID2D1RoundedRectangleGeometry> shape;
    factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(r, radius, radius), &shape);
    dc_->PushLayer(D2D1::LayerParameters1(r, shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          D2D1::IdentityMatrix(), opacity, nullptr, D2D1_LAYER_OPTIONS1_NONE),
                   nullptr);
    // DrawImage places the top-left of imageRectangle at targetOffset, so the
    // offset must be the panel's own corner for the blur to line up with it.
    const D2D1_POINT_2F origin{ r.left, r.top };
    dc_->DrawImage(saturate_.Get(), &origin, &r);
    brush_->SetColor(Color(kGlassTint, 0.55f));
    dc_->FillRectangle(r, brush_.Get());
    brush_->SetColor(Color(0xFFFFFF, 0.17f));
    dc_->DrawRoundedRectangle(D2D1::RoundedRect(Deflate(r, 0.5f), radius - 0.5f, radius - 0.5f), brush_.Get(), 1.f);
}

void Viewer::FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c)
{
    brush_->SetColor(c);
    dc_->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush_.Get());
}

void Viewer::DrawMark(D2D1_POINT_2F center)
{
    dc_->SetTransform(D2D1::Matrix3x2F::Rotation(45, center));
    brush_->SetColor(Color(kMint));
    dc_->DrawRoundedRectangle(
        D2D1::RoundedRect({ center.x - 5, center.y - 5, center.x + 5, center.y + 5 }, 2.5f, 2.5f), brush_.Get(), 1.5f);
    dc_->FillEllipse(D2D1::Ellipse({ center.x + 2.f, center.y - 2.f }, 1.3f, 1.3f), brush_.Get());
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
}

float Viewer::DrawLabel(const std::wstring& text, IDWriteTextFormat* format, const D2D1_RECT_F& r,
                        const D2D1_COLOR_F& c, DWRITE_TEXT_ALIGNMENT align, float spacing)
{
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format,
                                     std::max(0.f, r.right - r.left), std::max(0.f, r.bottom - r.top), &layout)))
        return 0;
    layout->SetTextAlignment(align);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    layout->SetTrimming(&trimming, ellipsis_.Get());
    if (spacing != 0.f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)))
            layout1->SetCharacterSpacing(0, spacing, 0, { 0, static_cast<UINT32>(text.size()) });
    }
    brush_->SetColor(c);
    dc_->DrawTextLayout({ r.left, r.top }, layout.Get(), brush_.Get());
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

float Viewer::MeasureLabel(const std::wstring& text, IDWriteTextFormat* format, float spacing)
{
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 10000.f, 100.f, &layout)))
        return 0;
    if (spacing != 0.f) {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout.As(&layout1)))
            layout1->SetCharacterSpacing(0, spacing, 0, { 0, static_cast<UINT32>(text.size()) });
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

void Viewer::DrawBar(float alpha)
{
    const D2D1_RECT_F bar = BarRect();
    const float mid = (bar.top + bar.bottom) / 2;
    PushGlass(bar, kBarRadius, alpha);

    // VELO button: diamond mark, wordmark, chevron.
    const D2D1_RECT_F velo = VeloRect();
    if (menuOpen_ || hot_ == Hot::Velo) FillRound(velo, 8, Color(0xFFFFFF, menuOpen_ ? 0.13f : 0.08f));
    DrawMark({ velo.left + 15, mid });
    DrawLabel(L"VELO", brandFormat_.Get(), { velo.left + 29, velo.top, velo.right - 20, velo.bottom }, Color(kInk),
              DWRITE_TEXT_ALIGNMENT_LEADING, 1.9f);
    const D2D1_POINT_2F chevronCenter{ velo.right - 13, mid };
    dc_->SetTransform(D2D1::Matrix3x2F::Rotation(90.f * menuT_, chevronCenter));
    DrawLabel(L"\x203A", chevronFormat_.Get(),
              { chevronCenter.x - 10, chevronCenter.y - 13, chevronCenter.x + 10, chevronCenter.y + 11 },
              Color(kChevron), DWRITE_TEXT_ALIGNMENT_CENTER);
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());

    const float separator = velo.right + 10;
    FillRound({ separator, mid - 9, separator + 1, mid + 9 }, 0, Color(0xFFFFFF, 0.16f));

    // Window buttons.
    const wchar_t* glyphs[] = { L"\xE921", fullscreen_ ? L"\xE73F" : (IsZoomed(hwnd_) ? L"\xE923" : L"\xE922"),
                                L"\xE8BB" };
    const Hot hots[] = { Hot::Minimize, Hot::Maximize, Hot::Close };
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F r = CaptionRect(i);
        const bool hot = hot_ == hots[i];
        if (hot) FillRound(r, 8, i == 2 ? Color(kCloseRed) : Color(0xFFFFFF, 0.10f));
        DrawLabel(glyphs[i], iconFormat_.Get(), r, Color(hot && i == 2 ? 0xFFFFFF : kInk),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Quick View's Edit button, beside the window buttons: opens Quick edit.
    const D2D1_RECT_F edit = EditButtonRect();
    const bool hasEdit = edit.right > edit.left;
    if (hasEdit) {
        const bool hot = hot_ == Hot::EditButton;
        FillRound(edit, 8, Color(0xFFFFFF, hot ? 0.14f : 0.07f));
        DrawLabel(L"\xE70F", menuIconFormat_.Get(), { edit.left + 8, edit.top, edit.left + 26, edit.bottom }, Color(kChevron),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawLabel(L"Edit", uiFormat_.Get(), { edit.left + 30, edit.top, edit.right - 6, edit.bottom }, Color(kInk));
    }

    // Position, page and zoom on the right; collection / file name fills the middle.
    const std::wstring info = InfoText();
    const float infoRight = (hasEdit ? edit.left : CaptionRect(0).left) - 12;
    const float infoWidth = info.empty() ? 0 : MeasureLabel(info, monoFormat_.Get()) + 2;
    if (!info.empty())
        DrawLabel(info, monoFormat_.Get(), { infoRight - infoWidth, bar.top, infoRight, bar.bottom }, Color(kMuted),
                  DWRITE_TEXT_ALIGNMENT_TRAILING);

    if (index_ >= 0) {
        const std::wstring prefix = CollectionName() + L"  /  ";
        const std::wstring text = prefix + FileNameOf(PathAt(index_));
        const D2D1_RECT_F r{ separator + 13, bar.top, infoRight - infoWidth - 16, bar.bottom };
        ComPtr<IDWriteTextLayout> layout;
        if (r.right > r.left &&
            SUCCEEDED(dw_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), uiFormat_.Get(),
                                            r.right - r.left, r.bottom - r.top, &layout))) {
            layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            layout->SetTrimming(&trimming, ellipsis_.Get());
            const DWRITE_TEXT_RANGE head{ 0, static_cast<UINT32>(prefix.size()) };
            const DWRITE_TEXT_RANGE tail{ head.length, static_cast<UINT32>(text.size() - prefix.size()) };
            dimBrush_->SetColor(Color(kMuted));
            brightBrush_->SetColor(Color(0xFFFFFF));
            layout->SetDrawingEffect(dimBrush_.Get(), head);
            layout->SetDrawingEffect(brightBrush_.Get(), tail);
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, tail);
            dc_->DrawTextLayout({ r.left, r.top }, layout.Get(), brightBrush_.Get());
        }
    }
    dc_->PopLayer();
}

void Viewer::DrawMenu(float t)
{
    D2D1_RECT_F menu = MenuRect();
    const float dy = (1 - t) * -6.f;
    menu.top += dy;
    menu.bottom += dy;
    PushGlass(menu, 12, t);
    for (int i = 0; i < kMenuCount; ++i) {
        D2D1_RECT_F r = MenuItemRect(i);
        r.top += dy;
        r.bottom += dy;
        const MenuItem& item = kMenu[i];
        if (item.cmd == Cmd::None) {
            const float y = (r.top + r.bottom) / 2;
            FillRound({ r.left + 4, y, r.right - 4, y + 1 }, 0, Color(0xFFFFFF, 0.14f));
            continue;
        }
        const bool enabled = Enabled(item.cmd);
        const float a = enabled ? 1.f : 0.38f;
        if (enabled && hot_ == Hot::Menu && hotIndex_ == i)
            FillRound(r, 7, Color(0xFFFFFF, pressedMenu_ == i ? 0.14f : 0.09f));
        const D2D1_RECT_F icon{ r.left + 6, r.top, r.left + 30, r.bottom };
        if (item.mirrorGlyph)
            dc_->SetTransform(D2D1::Matrix3x2F::Scale(-1, 1, { (icon.left + icon.right) / 2, 0 }));
        const wchar_t* glyph = item.cmd == Cmd::Favorite && IsFavorite() ? kGlyphHeartFill : item.glyph;
        DrawLabel(glyph, menuIconFormat_.Get(), icon, Color(kChevron, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        const bool hasShortcut = item.shortcut && *item.shortcut;
        DrawLabel(MenuLabel(i), uiFormat_.Get(), { r.left + 38, r.top, r.right - (hasShortcut ? 96 : 10), r.bottom },
                  Color(kInk, a));
        if (hasShortcut)
            DrawLabel(item.shortcut, monoFormat_.Get(), { r.right - 110, r.top, r.right - 10, r.bottom },
                      Color(kDim, a), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    dc_->PopLayer();
}

void Viewer::DrawToast(float alpha)
{
    const D2D1_SIZE_F c = ClientDip();
    const float width = std::min(c.width - 32, MeasureLabel(toast_, uiFormat_.Get()) + 36);
    const float bottom = bannerVisible_ ? BannerRect().top - 10 : BottomOfFreeArea();
    const D2D1_RECT_F r{ (c.width - width) / 2, bottom - 38, (c.width + width) / 2, bottom };
    PushGlass(r, 12, alpha);
    DrawLabel(toast_, uiFormat_.Get(), r, Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
    dc_->PopLayer();
}

void Viewer::DrawBanner(float alpha)
{
    const D2D1_RECT_F r = BannerRect();
    PushGlass(r, 14, alpha);
    DrawMark({ r.left + 24, (r.top + r.bottom) / 2 });
    DrawLabel(bannerText_, uiFormat_.Get(), { r.left + 42, r.top, BannerButtonRect(0).left - 12, r.bottom }, Color(kInk));
    const Hot hots[] = { Hot::BannerSet, Hot::BannerLater, Hot::BannerNever };
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F b = BannerButtonRect(i);
        const bool hot = hot_ == hots[i];
        if (i == 0) {
            FillRound(b, 8, Color(hot ? 0xD3FA9E : kMint));
            DrawLabel(kBannerButtons[i], uiFormat_.Get(), b, Color(0x1C2814), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            if (hot) FillRound(b, 8, Color(0xFFFFFF, 0.10f));
            DrawLabel(kBannerButtons[i], uiFormat_.Get(), b, Color(i == 1 ? kInk : kMuted),
                      DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    dc_->PopLayer();
}

void Viewer::DrawLibrary()
{
    EnsureLibraryRows();
    const D2D1_RECT_F panel = LibraryRect();
    PushGlass(panel, 14, 1.f);
    dc_->PushAxisAlignedClip(Deflate(panel, 1), D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < static_cast<int>(libRows_.size()); ++i) {
        const D2D1_RECT_F r = LibraryRowRect(i);
        if (r.bottom < panel.top || r.top > panel.bottom) continue;
        const LibRow& row = libRows_[static_cast<size_t>(i)];
        if (row.kind == RowKind::Section) {
            DrawLabel(row.label, sectionFormat_.Get(), { r.left + 6, r.top + 8, r.right, r.bottom }, Color(kMuted),
                      DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
            continue;
        }
        const bool hot = hot_ == Hot::LibraryRow && hotIndex_ == i;
        if (dropFolderRow_ == i) FillRound(r, 7, Color(kMint, 0.28f));
        else if (row.active) FillRound(r, 7, Color(0xFFFFFF, 0.11f));
        else if (hot) FillRound(r, 7, Color(0xFFFFFF, 0.07f));
        float indent = kTreeIndent * row.depth;
        if (row.kind == RowKind::Folder) {
            // Tree rows keep a chevron column, so names line up whether or not they expand.
            if (row.expandable) {
                DrawLabel(row.expanded ? L"\xE70D" : L"\xE76C", iconFormat_.Get(),
                          { r.left + indent, r.top, r.left + indent + kTreeChevron, r.bottom },
                          Color(hot ? kInk : kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            indent += kTreeChevron - 2;
        }
        const D2D1_RECT_F icon{ r.left + 4 + indent, r.top, r.left + 24 + indent, r.bottom };
        DrawLabel(row.glyph ? row.glyph : L"", menuIconFormat_.Get(), icon, Color(row.active ? kMint : kMuted),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        const float badgeWidth = row.badge.empty() ? 0 : MeasureLabel(row.badge, monoFormat_.Get()) + 8;
        DrawLabel(row.label, uiFormat_.Get(), { icon.right + 6, r.top, r.right - 8 - badgeWidth, r.bottom },
                  Color(row.active ? 0xFFFFFF : kInk));
        if (!row.badge.empty())
            DrawLabel(row.badge, monoFormat_.Get(), { r.right - 8 - badgeWidth, r.top, r.right - 8, r.bottom },
                      Color(kDim), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    dc_->PopAxisAlignedClip();
    dc_->PopLayer();
}

void Viewer::DrawDetails()
{
    const auto d = Details();
    PushGlass(d.panel, 14, 1.f);
    DrawDetailsPreview(d);
    dc_->PushAxisAlignedClip(d.info, D2D1_ANTIALIAS_MODE_ALIASED);
    DrawDetailsInfo(d);
    dc_->PopAxisAlignedClip();
    if (d.maxScroll > 0) {
        const float height = d.info.bottom - d.info.top;
        const float grip = std::max(20.f, height * height / (height + d.maxScroll));
        const float y = d.info.top + (height - grip) * infoScroll_ / d.maxScroll;
        FillRound({ d.info.right - 3, y, d.info.right, y + grip }, 1.5f, Color(kMuted, 0.45f));
    }
    dc_->PopLayer();
}

void Viewer::DrawDetailsInfo(const DetailsLayout& d)
{
    if (d.multi) {
        DrawLabel(std::to_wstring(selected_.size()) + L" SELECTED", sectionFormat_.Get(), d.label, Color(kMint),
                  DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
        DrawLabel(std::to_wstring(selected_.size()) + L" images", nameFormat_.Get(), d.name, Color(0xFFFFFF));
        DrawLabel(FormatBytes(selectedBytes_) + L" in total", uiFormat_.Get(), d.meta, Color(kMuted));
        const D2D1_RECT_F h = d.hint;
        const float mid = (h.top + h.bottom) / 2;
        DrawLabel(L"Delete moves them to the Recycle Bin.", uiFormat_.Get(), { h.left, h.top, h.right, mid },
                  Color(kInk));
        DrawLabel(L"Esc clears the selection.", uiFormat_.Get(), { h.left, mid, h.right, h.bottom }, Color(kMuted));
        return;
    }

    DrawLabel(L"SELECTED IMAGE", sectionFormat_.Get(), d.label, Color(kMuted), DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
    if (index_ < 0) {
        DrawLabel(L"Nothing open", nameFormat_.Get(), d.name, Color(kMuted));
        return;
    }
    const std::wstring path = PathAt(index_);
    DrawLabel(FileNameOf(path), nameFormat_.Get(), d.name, Color(0xFFFFFF));
    Entry* e = Find(KeyFor(path, 0));
    std::wstring meta = Upper(LowerExt(path));
    if (e && SUCCEEDED(e->hr)) {
        meta += L"  \x00B7  " + FormatBytes(e->fileSize);
        const std::wstring date = FormatDate(e->lastWrite);
        if (!date.empty()) meta += L"  \x00B7  Modified " + date;
    }
    DrawLabel(meta, uiFormat_.Get(), d.meta, Color(kMuted));

    const bool favorite = IsFavorite();
    const bool favHot = hot_ == Hot::DetailsFavorite;
    FillRound(d.favorite, 8, Color(0xFFFFFF, favHot ? 0.12f : 0.06f));
    DrawLabel(favorite ? kGlyphHeartFill : kGlyphHeart, menuIconFormat_.Get(),
              { d.favorite.left + 6, d.favorite.top, d.favorite.left + 30, d.favorite.bottom }, Color(kChevron),
              DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawLabel(favorite ? L"Favorite" : L"Add to favorites", uiFormat_.Get(),
              { d.favorite.left + 36, d.favorite.top, d.favorite.right - 30, d.favorite.bottom }, Color(kInk));
    DrawLabel(L"F", monoFormat_.Get(), { d.favorite.right - 30, d.favorite.top, d.favorite.right - 10, d.favorite.bottom },
              Color(kDim), DWRITE_TEXT_ALIGNMENT_TRAILING);

    FillRound({ d.grid.left, d.grid.top - 9, d.grid.right, d.grid.top - 8 }, 0, Color(0xFFFFFF, 0.14f));
    auto dash = [](const std::wstring& s) { return s.empty() ? std::wstring(L"\x2014") : s; };
    std::wstring dimensions;
    if (e && SUCCEEDED(e->hr) && e->storedW) {
        const bool swap = e->orient.SwapsAxes();
        dimensions = std::to_wstring(swap ? e->storedH : e->storedW) + L" \x00D7 " +
                     std::to_wstring(swap ? e->storedW : e->storedH);
    }
    const PhotoInfo info = e ? e->info : PhotoInfo{};
    const std::pair<const wchar_t*, std::wstring> cells[] = {
        { L"DIMENSIONS", dash(dimensions) }, { L"CAMERA", dash(info.camera) },
        { L"ISO", dash(info.iso) },          { L"FOCAL LENGTH", dash(info.focal) },
        { L"APERTURE", dash(info.aperture) }, { L"SHUTTER", dash(info.shutter) },
        { L"COLOR", dash(info.color) }, { L"SOURCE DEPTH", dash(info.precision) },
        { L"DECODING", dash(info.decoding) }, { L"TAKEN", dash(info.taken) },
    };
    const float colWidth = (d.grid.right - d.grid.left) / 2;
    for (int i = 0; i < 10; ++i) {
        const int row = i / 2, col = i % 2;
        const bool span = false;
        const float x = d.grid.left + col * colWidth;
        const float y = d.grid.top + row * 36.f;
        const float right = span ? d.grid.right : x + colWidth - 6;
        DrawLabel(cells[i].first, sectionFormat_.Get(), { x, y, right, y + 13 }, Color(kDim),
                  DWRITE_TEXT_ALIGNMENT_LEADING, 1.f);
        DrawLabel(cells[i].second, uiFormat_.Get(), { x, y + 14, right, y + 30 }, Color(kInk));
    }

    FillRound({ d.folder.left, d.folder.top - 8, d.folder.right, d.folder.top - 7 }, 0, Color(0xFFFFFF, 0.14f));
    if (hot_ == Hot::DetailsFolder) FillRound(d.folder, 8, Color(0xFFFFFF, 0.08f));
    DrawLabel(kGlyphFolderOpen, menuIconFormat_.Get(), { d.folder.left + 6, d.folder.top, d.folder.left + 30, d.folder.bottom },
              Color(kChevron), DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawLabel(L"Open containing folder", uiFormat_.Get(), { d.folder.left + 36, d.folder.top, d.folder.right, d.folder.bottom },
              Color(kInk));
}

void Viewer::DrawDetailsPreview(const DetailsLayout& layout)
{
    const auto& box = layout.preview;
    if (box.bottom <= box.top) return;
    DrawLabel(L"PREVIEW", sectionFormat_.Get(),
              { box.left, box.top - 24, box.right, box.top - 6 }, Color(kMuted), DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
    FillRound(box, 8, Color(0x000000, 0.28f));
    const std::wstring path = index_ >= 0 ? PathAt(index_) : L"";
    ID2D1Bitmap1* bitmap = nullptr;
    Orient orient;
    if (Entry* e = Current(); e && e->bitmap) {
        bitmap = e->bitmap.Get();
        orient = e->orient;
    } else if (auto it = thumbCache_.find(path); it != thumbCache_.end() && it->second.bitmap) {
        bitmap = it->second.bitmap.Get();
        orient = it->second.orient;
    }
    if (bitmap) {
        const auto size = bitmap->GetSize();
        const float ow = orient.SwapsAxes() ? size.height : size.width;
        const float oh = orient.SwapsAxes() ? size.width : size.height;
        const auto area = Deflate(box, 8);
        const float scale = std::min((area.right - area.left) / ow, (area.bottom - area.top) / oh);
        dc_->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
        dc_->SetTransform(D2D1::Matrix3x2F::Translation(-size.width / 2, -size.height / 2) *
            D2D1::Matrix3x2F(static_cast<float>(orient.a), static_cast<float>(orient.c),
                            static_cast<float>(orient.b), static_cast<float>(orient.d), 0, 0) *
            D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation((area.left + area.right) / 2, (area.top + area.bottom) / 2));
        dc_->DrawBitmap(bitmap, nullptr, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        dc_->PopAxisAlignedClip();
    } else {
        const Entry* e = Current();
        DrawLabel(path.empty() ? L"Select an image" : e && FAILED(e->hr) ? L"Preview unavailable" : L"Loading preview...",
                  uiFormat_.Get(), box, Color(kMuted), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    DrawLabel(FileNameOf(path), uiFormat_.Get(),
              { box.left, box.bottom + 4, box.right, box.bottom + 26 }, Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Viewer::DrawThumb(int index, const D2D1_RECT_F& cell)
{
    const std::wstring& path = items_[static_cast<size_t>(index)];
    const bool current = index == index_;
    const bool selected = selected_.count(path) > 0;
    const bool hot = hot_ == Hot::Thumb && hotIndex_ == index;
    auto it = thumbCache_.find(path);

    if (it != thumbCache_.end() && it->second.bitmap) {
        const Thumb& t = it->second;
        ComPtr<ID2D1RoundedRectangleGeometry> shape;
        factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(cell, 6, 6), &shape);
        dc_->PushLayer(D2D1::LayerParameters1(cell, shape.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              D2D1::IdentityMatrix(), (current || selected || hot) ? 1.f : 0.78f,
                                              nullptr, D2D1_LAYER_OPTIONS1_NONE),
                       nullptr);
        // Fill the cell (crop to cover), respecting the image's orientation.
        const bool swap = t.orient.SwapsAxes();
        const float ow = static_cast<float>(swap ? t.pixH : t.pixW), oh = static_cast<float>(swap ? t.pixW : t.pixH);
        const float s = std::min((cell.right - cell.left) / ow, (cell.bottom - cell.top) / oh);
        const Orient& o = t.orient;
        const D2D1::Matrix3x2F m =
            D2D1::Matrix3x2F::Translation(-(t.pixW / 2.f), -(t.pixH / 2.f)) * D2D1::Matrix3x2F::Scale(s, s) *
            D2D1::Matrix3x2F(static_cast<float>(o.a), static_cast<float>(o.c), static_cast<float>(o.b),
                             static_cast<float>(o.d), 0.f, 0.f) *
            D2D1::Matrix3x2F::Translation((cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2);
        dc_->SetTransform(m);
        dc_->DrawBitmap(t.bitmap.Get(), nullptr, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        dc_->PopLayer();
    } else {
        FillRound(cell, 6, Color(0xFFFFFF, 0.06f));
        if (it != thumbCache_.end() && it->second.failed)
            DrawLabel(kGlyphWarning, menuIconFormat_.Get(), cell, Color(kDim), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    const D2D1_ROUNDED_RECT outline = D2D1::RoundedRect(Deflate(cell, 0.75f), 5.5f, 5.5f);
    if (current) {
        brush_->SetColor(Color(kMint));
        dc_->DrawRoundedRectangle(outline, brush_.Get(), 1.5f);
    } else if (selected) {
        brush_->SetColor(Color(kMint));
        dc_->DrawRoundedRectangle(outline, brush_.Get(), 1.5f, dashed_.Get());
    } else {
        brush_->SetColor(Color(0xFFFFFF, hot ? 0.5f : 0.16f));
        dc_->DrawRoundedRectangle(outline, brush_.Get(), 1.f);
    }
    if (selected) {
        // A small check in the corner, so selection reads at a glance.
        const D2D1_RECT_F tick{ cell.right - 17, cell.top + 4, cell.right - 4, cell.top + 17 };
        FillRound(tick, 3, Color(kMint));
        DrawLabel(L"\xE73E", iconFormat_.Get(), tick, Color(0x1C2814), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void Viewer::DrawStrip()
{
    const auto panel = StripRect();
    PushGlass(panel, 14, 1.f);
    DrawLabel(L"EXPLORER  /  " + CollectionName(), nameFormat_.Get(),
              { panel.left + 16, panel.top + 8, panel.right - 16, panel.top + 38 }, Color(kInk));
    const wchar_t* labels[] = { L"Edit", L"Rename", L"Save / resize", L"Select all", L"View photo" };
    for (int i = 0; i < 5; ++i) {
        const auto r = WorkspaceActionRect(i);
        const bool hot = hot_ == Hot::WorkspaceAction && hotIndex_ == i;
        FillRound(r, 8, Color(i == 2 ? kMint : 0xFFFFFF, i == 2 ? 1.f : hot ? 0.15f : 0.07f));
        DrawLabel(labels[i], uiFormat_.Get(), r, Color(i == 2 ? kOnMint : kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    const auto cells = StripCells();
    dc_->PushAxisAlignedClip(cells, D2D1_ANTIALIAS_MODE_ALIASED);
    const auto [first, last] = VisibleThumbs();
    for (int i = first; i <= last; ++i) {
        const auto r = ThumbRect(i);
        DrawThumb(i, r);
        DrawLabel(FileNameOf(items_[static_cast<size_t>(i)]), uiFormat_.Get(),
                  { r.left, r.bottom + 3, r.right, r.bottom + 27 }, Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    dc_->PopAxisAlignedClip();
    DrawLabel(std::to_wstring(selected_.empty() ? (index_ >= 0 ? 1 : 0) : selected_.size()) + L" selected  /  " +
              std::to_wstring(items_.size()) + L" images  \x00B7  Ctrl / Shift + click to select",
              uiFormat_.Get(), { cells.left, panel.bottom - 32, cells.right, panel.bottom - 6 }, Color(kMuted));
    dc_->PopLayer();
}

std::wstring Viewer::InfoText()
{
    std::wstring info;
    auto add = [&](const std::wstring& part) {
        if (!info.empty()) info += L"  \x00B7  ";
        info += part;
    };
    if (index_ >= 0 && currentKey_ != shownKey_) add(L"Loading\x2026");
    Entry* shown = Shown();
    const bool current = shown && shownKey_ == currentKey_;
    if (current && shown->pageCount > 1)
        add(L"Page " + std::to_wstring(page_ + 1) + L" / " + std::to_wstring(shown->pageCount));
    if (current && shown->bitmap && !fit_) add(std::to_wstring(static_cast<int>(std::lround(scale_ * 100))) + L"%");
    if (index_ >= 0) add(std::to_wstring(index_ + 1) + L" / " + std::to_wstring(items_.size()));
    return info;
}

// ---------------------------------------------------------------------------
// Layout

D2D1_SIZE_F Viewer::ClientDip() const
{
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    return { rc.right * 96.f / dpi_, rc.bottom * 96.f / dpi_ };
}

D2D1_RECT_F Viewer::BarRect() const
{
    const D2D1_SIZE_F c = ClientDip();
    return { kBarInset, kBarInset, std::max(kBarInset + 200, c.width - kBarInset), kBarInset + kBarHeight };
}

D2D1_RECT_F Viewer::VeloRect() const
{
    const D2D1_RECT_F b = BarRect();
    return { b.left + 5, b.top + 5, b.left + 5 + kVeloWidth, b.bottom - 5 };
}

D2D1_RECT_F Viewer::CaptionRect(int i) const
{
    const D2D1_RECT_F b = BarRect();
    const float left = b.right - 4 - 3 * kCaptionWidth + i * kCaptionWidth;
    return { left, b.top + 4, left + kCaptionWidth, b.bottom - 4 };
}

D2D1_RECT_F Viewer::EditButtonRect()
{
    if (browse_ || !comparison_.empty() || !Enabled(Cmd::Edit)) return {};
    const D2D1_RECT_F b = BarRect();
    const float mid = (b.top + b.bottom) / 2;
    const float right = CaptionRect(0).left - 8;
    const float width = MeasureLabel(L"Edit", uiFormat_.Get()) + 46;
    return { right - width, mid - 14, right, mid + 14 };
}

// Rows shrink a little in short windows so the whole menu stays on screen.
float MenuRowHeight(float available)
{
    int items = 0, separators = 0;
    for (const MenuItem& item : kMenu) (item.cmd == Cmd::None ? separators : items)++;
    const float fit = (available - 2 * kMenuPad - separators * kMenuSepHeight) / items;
    return std::clamp(std::floor(fit), 24.f, kMenuItemHeight);
}

D2D1_RECT_F Viewer::MenuRect() const
{
    const D2D1_RECT_F b = BarRect();
    const float row = MenuRowHeight(ClientDip().height - b.bottom - 6 - kEdge);
    float height = 2 * kMenuPad;
    for (const MenuItem& item : kMenu) height += item.cmd == Cmd::None ? kMenuSepHeight : row;
    return { b.left, b.bottom + 6, b.left + kMenuWidth, b.bottom + 6 + height };
}

D2D1_RECT_F Viewer::MenuItemRect(int i) const
{
    const D2D1_RECT_F m = MenuRect();
    const float row = MenuRowHeight(ClientDip().height - m.top - kEdge);
    float y = m.top + kMenuPad;
    for (int j = 0; j < i; ++j) y += kMenu[j].cmd == Cmd::None ? kMenuSepHeight : row;
    const float h = kMenu[i].cmd == Cmd::None ? kMenuSepHeight : row;
    return { m.left + kMenuPad, y, m.right - kMenuPad, y + h };
}

int Viewer::MenuItemAt(D2D1_POINT_2F p) const
{
    if (!menuOpen_) return -1;
    for (int i = 0; i < kMenuCount; ++i)
        if (kMenu[i].cmd != Cmd::None && Contains(MenuItemRect(i), p)) return i;
    return -1;
}

D2D1_RECT_F Viewer::LibraryRect() const
{
    const D2D1_SIZE_F c = ClientDip();
    const float top = BarRect().bottom + kGap;
    return { kEdge, top, kEdge + PanelWidths().first, std::max(top + 80, c.height - kEdge) };
}

std::pair<float, float> Viewer::PanelWidths() const
{
    const float minLeft = LibraryVisible() ? 160.f : 0.f;
    const float minRight = DetailsVisible() ? 200.f : 0.f;
    float left = LibraryVisible() ? std::clamp(folderWidth_, 160.f, 600.f) : 0.f;
    float right = DetailsVisible() ? std::clamp(detailsWidth_, 200.f, 700.f) : 0.f;
    const float budget = ClientDip().width - 2 * kEdge - 280.f -
                         (LibraryVisible() ? kGap : 0.f) - (DetailsVisible() ? kGap : 0.f);
    if (left + right > budget) {
        const float extra = left + right - minLeft - minRight;
        const float scale = extra > 0 ? std::clamp((budget - minLeft - minRight) / extra, 0.f, 1.f) : 0.f;
        left = minLeft + (left - minLeft) * scale;
        right = minRight + (right - minRight) * scale;
    }
    return { left, right };
}

D2D1_RECT_F Viewer::SplitterRect(int id)
{
    if (id == 1 && LibraryVisible()) {
        const auto r = LibraryRect();
        return { r.right, r.top, r.right + kGap, r.bottom };
    }
    if (id == 2 && DetailsVisible()) {
        const auto r = Details().panel;
        return { r.left - kGap, r.top, r.left, r.bottom };
    }
    if (id == 3 && DetailsVisible()) return Details().divider;
    return {};
}

int Viewer::SplitterAt(D2D1_POINT_2F p)
{
    if (!browse_ || menuOpen_ || dialog_ != Dialog::None) return 0;
    for (int id = 1; id <= 3; ++id)
        if (Contains(SplitterRect(id), p)) return id;
    return 0;
}

void Viewer::DrawSplitters()
{
    const int hovered = SplitterAt(ToDip(lastMouse_));
    for (int id = 1; id <= 3; ++id) {
        const auto r = SplitterRect(id);
        if (r.right <= r.left || r.bottom <= r.top) continue;
        const bool active = splitterDrag_ == id || hovered == id;
        const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        const auto grip = id == 3 ? D2D1::RectF(cx - 24, cy - 1.5f, cx + 24, cy + 1.5f)
                                  : D2D1::RectF(cx - 1.5f, cy - 24, cx + 1.5f, cy + 24);
        FillRound(grip, 1.5f, Color(active ? kMint : kMuted, active ? 0.9f : 0.35f));
    }
}

void Viewer::SavePanelLayout()
{
    WriteSetting(L"Explorer", L"FolderWidth", static_cast<int>(std::lround(folderWidth_)));
    WriteSetting(L"Explorer", L"InfoWidth", static_cast<int>(std::lround(detailsWidth_)));
    WriteSetting(L"Explorer", L"InfoSplit", static_cast<int>(std::lround(infoFraction_ * 1000)));
}

DetailsLayout Viewer::Details()
{
    DetailsLayout d;
    d.multi = selected_.size() >= 2;
    const D2D1_SIZE_F c = ClientDip();
    const float top = BarRect().bottom + kGap;
    d.panel = { c.width - kEdge - PanelWidths().second, top, c.width - kEdge, std::max(top + 160, c.height - kEdge) };
    const float x0 = d.panel.left + 14, x1 = d.panel.right - 14;
    float y = top + 14;
    d.label = { x0, y, x1, y + 14 };
    y += 20;
    d.name = { x0, y, x1, y + 22 };
    y += 24;
    d.meta = { x0, y, x1, y + 16 };
    y += 26;
    if (d.multi) {
        d.hint = { x0, y, x1, y + 40 };
        y += 40;
    } else {
        d.favorite = { x0 - 4, y, x1 + 4, y + 30 };
        y += 30 + 22;
        d.grid = { x0, y, x1, y + 5 * 36.f };
        y += 5 * 36.f + 12;
        d.folder = { x0 - 4, y, x1 + 4, y + 30 };
        y += 30;
    }
    const float height = d.panel.bottom - top;
    const float split = top + std::clamp(height * infoFraction_, 88.f, std::max(88.f, height - 110.f));
    d.divider = { d.panel.left + 8, split - 4, d.panel.right - 8, split + 4 };
    d.info = { d.panel.left + 8, top + 8, d.panel.right - 8, split - 6 };
    d.maxScroll = std::max(0.f, y + 10 - d.info.bottom);
    infoScroll_ = std::clamp(infoScroll_, 0.f, d.maxScroll);
    for (auto* rect : { &d.label, &d.name, &d.meta, &d.favorite, &d.grid, &d.folder, &d.hint }) {
        rect->top -= infoScroll_;
        rect->bottom -= infoScroll_;
    }
    d.preview = { x0, split + 34, x1, d.panel.bottom - 36 };
    return d;
}

D2D1_RECT_F Viewer::StripRect()
{
    const auto c = ClientDip();
    const float left = LibraryVisible() ? LibraryRect().right + kGap : kEdge;
    const float right = DetailsVisible() ? Details().panel.left - kGap : c.width - kEdge;
    return { left, BarRect().bottom + kGap, std::max(left + 180, right), c.height - kEdge };
}

D2D1_RECT_F Viewer::WorkspaceActionRect(int i)
{
    const auto s = StripRect();
    const int columns = std::clamp(static_cast<int>((s.right - s.left - 24) / 112), 1, 5);
    const float x = s.left + 12 + (i % columns) * 112.f;
    const float y = s.top + 44 + (i / columns) * 38.f;
    return { x, y, x + 106, y + 32 };
}

D2D1_RECT_F Viewer::StripCells()
{
    const auto s = StripRect();
    return { s.left + 12, WorkspaceActionRect(4).bottom + 16, s.right - 12,
             std::max(WorkspaceActionRect(4).bottom + 17, s.bottom - 40) };
}

int Viewer::GridColumns()
{
    const auto c = StripCells();
    return std::max(1, static_cast<int>((c.right - c.left + 12) / 180));
}

D2D1_RECT_F Viewer::ThumbRect(int i)
{
    const auto c = StripCells();
    const int columns = GridColumns();
    const float pitch = (c.right - c.left + 12) / columns;
    const float x = c.left + (i % columns) * pitch;
    const float y = c.top + (i / columns) * 164.f - stripScroll_;
    return { x, y, x + pitch - 12, y + 128 };
}

std::pair<int, int> Viewer::VisibleThumbs()
{
    const auto c = StripCells();
    const int columns = GridColumns();
    const int first = std::max(0, static_cast<int>(stripScroll_ / 164.f) * columns);
    const int last = std::min(static_cast<int>(items_.size()) - 1,
        (static_cast<int>((stripScroll_ + c.bottom - c.top) / 164.f) + 1) * columns - 1);
    return { first, last };
}

int Viewer::ThumbAt(D2D1_POINT_2F p)
{
    const auto c = StripCells();
    if (!Contains(c, p)) return -1;
    const int columns = GridColumns();
    const float pitch = (c.right - c.left + 12) / columns;
    const int col = static_cast<int>((p.x - c.left) / pitch);
    const int row = static_cast<int>((p.y - c.top + stripScroll_) / 164.f);
    const int i = row * columns + col;
    if (col >= columns || i < 0 || i >= static_cast<int>(items_.size())) return -1;
    auto r = ThumbRect(i);
    r.bottom += 28;
    return Contains(r, p) ? i : -1;
}

float Viewer::MaxStripScroll()
{
    const auto c = StripCells();
    const int columns = GridColumns();
    const int rows = (static_cast<int>(items_.size()) + columns - 1) / columns;
    return std::max(0.f, rows * 164.f - (c.bottom - c.top));
}

void Viewer::EnsureCurrentVisible()
{
    if (!browse_ || index_ < 0) return;
    const auto c = StripCells();
    const float view = c.bottom - c.top;
    const float y = (index_ / GridColumns()) * 164.f;
    if (y < stripScroll_) stripScroll_ = y;
    else if (y + 156 > stripScroll_ + view) stripScroll_ = y + 156 - view;
    stripScroll_ = std::clamp(stripScroll_, 0.f, MaxStripScroll());
}

void Viewer::EnsureLibraryRows()
{
    if (!libRowsDirty_) return;
    libRowsDirty_ = false;
    libRows_.clear();
    libRows_.push_back({ RowKind::Section, L"LIBRARY" });
    libRows_.push_back({ RowKind::Favorites, L"Favorites", L"", 0, collection_ == Collection::Favorites, kGlyphHeart,
                         std::to_wstring(favorites_.Count()) });

    std::vector<LibRow> recent;
    for (const auto& folder : recent_) {
        if (recent.size() >= 5) break;
        if (SamePath(folder, treeDir_) || GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring label = FileNameOf(folder);
        recent.push_back({ RowKind::Recent, label.empty() ? folder : label, folder, 0, false, kGlyphRecent });
    }
    if (!recent.empty()) {
        libRows_.push_back({ RowKind::Section, L"RECENT" });
        libRows_.insert(libRows_.end(), recent.begin(), recent.end());
    }

    // Folder tree: the usual places, then every drive. Any folder expands or
    // collapses with its chevron; the open folder's branch is expanded for you.
    const bool inFolder = collection_ == Collection::Folder;
    LoadPlaces();
    int budget = 4000;  // rows, so a huge expanded branch can't stall the window
    if (!places_.empty()) {
        libRows_.push_back({ RowKind::Section, L"PLACES" });
        for (const auto& place : places_) AddTreeRows(place.path, place.label, 0, place.glyph, budget);
    }
    libRows_.push_back({ RowKind::Section, L"THIS PC" });
    const DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; ++d) {
        if (!(drives & (1u << d))) continue;
        const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + d)) + L":\\";
        const std::wstring letter = root.substr(0, 2);  // "C:"
        switch (GetDriveTypeW(root.c_str())) {
        case DRIVE_FIXED:
        case DRIVE_RAMDISK: {
            // Only fixed drives are asked for their name: asking an empty card reader or a
            // disconnected network drive can block for seconds. Asked once, then remembered.
            auto name = driveNames_.find(root[0]);
            if (name == driveNames_.end()) {
                wchar_t label[MAX_PATH + 1] = {};
                GetVolumeInformationW(root.c_str(), label, ARRAYSIZE(label), nullptr, nullptr, nullptr, nullptr, 0);
                name = driveNames_.emplace(root[0], *label ? label : L"Local disk").first;
            }
            AddTreeRows(root, name->second + L" (" + letter + L")", 0, L"\xEDA2", budget);
            break;
        }
        case DRIVE_REMOVABLE: AddTreeRows(root, L"Removable drive (" + letter + L")", 0, L"\xE88E", budget); break;
        case DRIVE_REMOTE: AddTreeRows(root, L"Network drive (" + letter + L")", 0, L"\xE8CE", budget); break;
        case DRIVE_CDROM: AddTreeRows(root, L"CD/DVD drive (" + letter + L")", 0, L"\xE958", budget); break;
        default: break;  // no root directory or unknown
        }
    }
    if (revealTree_) {
        revealTree_ = false;
        for (int i = 0; i < static_cast<int>(libRows_.size()); ++i) {
            if (!libRows_[static_cast<size_t>(i)].active) continue;
            float y = 8;
            for (int j = 0; j < i; ++j) y += libRows_[static_cast<size_t>(j)].kind == RowKind::Section ? kSectionHeight : kRowHeight;
            const D2D1_RECT_F panel = LibraryRect();
            const float view = panel.bottom - panel.top;
            if (y + kRowHeight > libScroll_ + view - 8 || y < libScroll_) libScroll_ = std::max(0.f, y - view / 3);
            break;
        }
    }
    // Text documents are available alongside folders without entering the photo grid.
    if (inFolder && !dir_.empty()) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(JoinPath(dir_, L"*.txt").c_str(), &data);
        std::vector<std::wstring> documents;
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                    documents.emplace_back(data.cFileName);
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
        std::sort(documents.begin(), documents.end(), [](const auto& a, const auto& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
        if (!documents.empty()) libRows_.push_back({ RowKind::Section, L"DOCUMENTS" });
        for (const auto& name : documents)
            libRows_.push_back({ RowKind::Document, name, JoinPath(dir_, name), 0, false, L"\xE8A5" });
    }
}

void Viewer::LoadPlaces()
{
    if (!places_.empty()) return;
    const struct { const KNOWNFOLDERID* id; const wchar_t* label; const wchar_t* glyph; } known[] = {
        { &FOLDERID_Desktop, L"Desktop", L"\xE7F4" },
        { &FOLDERID_Pictures, L"Pictures", L"\xE91B" },
        { &FOLDERID_Downloads, L"Downloads", L"\xE896" },
        { &FOLDERID_Documents, L"Documents", L"\xE8A5" },
    };
    for (const auto& k : known) {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*k.id, KF_FLAG_DONT_VERIFY, nullptr, &path)) && path) {
            const DWORD attributes = GetFileAttributesW(path);
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
                places_.push_back({ k.label, path, k.glyph });
        }
        CoTaskMemFree(path);
    }
}

// Expands the tree down to `dir`: from the place that holds it if there is one,
// otherwise from its drive.
void Viewer::RevealInTree(const std::wstring& dir)
{
    if (dir.empty()) return;
    LoadPlaces();
    std::wstring top;
    for (const auto& place : places_)
        if (IsWithin(dir, place.path) && place.path.size() > top.size()) top = place.path;
    std::wstring path = dir;
    for (;;) {
        expanded_.insert(FolderKey(path));
        if (!top.empty() && SamePath(FolderKey(path), FolderKey(top))) break;
        const std::wstring parent = DirOf(path);
        if (parent.empty() || SamePath(FolderKey(parent), FolderKey(path))) break;
        path = parent;
    }
    revealTree_ = true;
    libRowsDirty_ = true;
}

void Viewer::AddTreeRows(const std::wstring& path, const std::wstring& label, int depth, const wchar_t* glyph, int& budget)
{
    if (--budget < 0) return;
    const bool active = collection_ == Collection::Folder && !dir_.empty() && SamePath(FolderKey(path), FolderKey(dir_));
    const bool expanded = expanded_.count(FolderKey(path)) != 0;
    std::vector<std::wstring> children;
    if (expanded) children = ListSubfolders(path);
    LibRow row{ RowKind::Folder, label, path, depth, active, glyph ? glyph : active ? kGlyphFolderOpen : kGlyphFolder };
    row.expanded = expanded;
    row.expandable = !expanded || !children.empty();
    libRows_.push_back(std::move(row));
    for (const auto& child : children) AddTreeRows(JoinPath(path, child), child, depth + 1, nullptr, budget);
}

D2D1_RECT_F Viewer::LibraryChevronRect(int i)
{
    const D2D1_RECT_F r = LibraryRowRect(i);
    const float left = r.left + kTreeIndent * libRows_[static_cast<size_t>(i)].depth;
    return { left, r.top, left + kTreeChevron + 2, r.bottom };
}

float Viewer::LibraryContentHeight()
{
    EnsureLibraryRows();
    float h = 10;
    for (const auto& row : libRows_) h += row.kind == RowKind::Section ? kSectionHeight : kRowHeight;
    return h + 10;
}

D2D1_RECT_F Viewer::LibraryRowRect(int i)
{
    const D2D1_RECT_F panel = LibraryRect();
    float y = panel.top + 8 - libScroll_;
    for (int j = 0; j < i; ++j) y += libRows_[static_cast<size_t>(j)].kind == RowKind::Section ? kSectionHeight : kRowHeight;
    const float h = libRows_[static_cast<size_t>(i)].kind == RowKind::Section ? kSectionHeight : kRowHeight;
    return { panel.left + 8, y, panel.right - 8, y + h };
}

int Viewer::LibraryRowAt(D2D1_POINT_2F p)
{
    EnsureLibraryRows();
    if (!Contains(LibraryRect(), p)) return -1;
    for (int i = 0; i < static_cast<int>(libRows_.size()); ++i)
        if (libRows_[static_cast<size_t>(i)].kind != RowKind::Section && Contains(LibraryRowRect(i), p)) return i;
    return -1;
}

D2D1_RECT_F Viewer::BannerRect()
{
    const D2D1_SIZE_F c = ClientDip();
    const float w = std::min(c.width - 32, 680.f), h = 52, bottom = BottomOfFreeArea();
    return { (c.width - w) / 2, bottom - h, (c.width + w) / 2, bottom };
}

D2D1_RECT_F Viewer::BannerButtonRect(int i)
{
    const float widths[] = { 120, 80, 128 };
    const D2D1_RECT_F r = BannerRect();
    float right = r.right - 10;
    for (int j = 2; j > i; --j) right -= widths[j] + 6;
    return { right - widths[i], r.top + 10, right, r.bottom - 10 };
}

float Viewer::BottomOfFreeArea()
{
    return ClientDip().height - 24;
}

Hot Viewer::HitUi(D2D1_POINT_2F p, int* index)
{
    *index = -1;
    if (dialog_ != Dialog::None) {
        // Everything else waits while a dialog is open.
        const DlgLayout layout = BuildDialog();
        for (int i = 0; i < static_cast<int>(layout.items.size()); ++i) {
            const DlgItem& item = layout.items[static_cast<size_t>(i)];
            const bool clickable = item.kind == DlgKind::Chip || item.kind == DlgKind::Button ||
                                   item.kind == DlgKind::Primary || item.kind == DlgKind::Close;
            if (clickable && item.enabled && Contains(item.r, p)) {
                *index = i;
                return Hot::Dialog;
            }
        }
        return Hot::Panel;
    }
    if (menuOpen_ && Contains(MenuRect(), p)) {
        *index = MenuItemAt(p);
        return *index >= 0 ? Hot::Menu : Hot::Panel;
    }
    if (Contains(VeloRect(), p)) return Hot::Velo;
    if (Contains(EditButtonRect(), p)) return Hot::EditButton;
    if (bannerVisible_) {
        if (Contains(BannerButtonRect(0), p)) return Hot::BannerSet;
        if (Contains(BannerButtonRect(1), p)) return Hot::BannerLater;
        if (Contains(BannerButtonRect(2), p)) return Hot::BannerNever;
        if (Contains(BannerRect(), p)) return Hot::Panel;
    }
    if (!browse_) return Hot::None;
    if (SplitterAt(p)) return Hot::Panel;
    for (int i = 0; i < 5; ++i) {
        if (Contains(WorkspaceActionRect(i), p)) {
            *index = i;
            return Hot::WorkspaceAction;
        }
    }
    if (Contains(StripRect(), p)) {
        *index = ThumbAt(p);
        return *index >= 0 ? Hot::Thumb : Hot::Panel;
    }
    if (LibraryVisible() && Contains(LibraryRect(), p)) {
        *index = LibraryRowAt(p);
        return *index >= 0 ? Hot::LibraryRow : Hot::Panel;
    }
    if (DetailsVisible()) {
        const DetailsLayout d = Details();
        if (Contains(d.panel, p)) {
            if (Contains(d.info, p)) {
                if (!d.multi && index_ >= 0 && Contains(d.favorite, p)) return Hot::DetailsFavorite;
                if (!d.multi && index_ >= 0 && Contains(d.folder, p)) return Hot::DetailsFolder;
            }
            return Hot::Panel;
        }
    }
    return Hot::None;
}

// ---------------------------------------------------------------------------
// Window

LRESULT CALLBACK Viewer::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Viewer* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<Viewer*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Viewer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->WndProc(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Viewer::WndProc(UINT msg, WPARAM wp, LPARAM lp)
{
    if (!comparison_.empty()) {
        if (msg == WM_LBUTTONDOWN) { ToggleComparison(); return 0; }
        if (msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK || msg == WM_MOUSEMOVE ||
            msg == WM_MOUSEWHEEL || msg == WM_CONTEXTMENU) return 0;
    }
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) {
            // The whole window is client area. When maximized, Windows places the
            // window partly off-screen by the frame width, so pull the edges in.
            if (IsZoomed(hwnd_) && !fullscreen_) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                const UINT dpi = GetDpiForWindow(hwnd_);
                const int pad = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + pad;
                const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + pad;
                params->rgrc[0].left += fx;
                params->rgrc[0].right -= fx;
                params->rgrc[0].top += fy;
                params->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        return HitTest(lp);
    case WM_NCACTIVATE:
        return DefWindowProcW(hwnd_, msg, wp, -1);  // no classic frame repaint
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        Render();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) {
            ResizeSwapChain();
            ClampView();
            if (browse_) {
                stripScroll_ = std::clamp(stripScroll_, 0.f, MaxStripScroll());
                libScroll_ = std::clamp(
                    libScroll_, 0.f, std::max(0.f, LibraryContentHeight() - (LibraryRect().bottom - LibraryRect().top)));
                RequestThumbs();
            }
            PlaceField();
            Invalidate();
        }
        return 0;
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        const RECT* r = reinterpret_cast<RECT*>(lp);
        ReleaseTargets();
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (!backBuffer_) CreateTargets();
        ClampView();
        thumbCache_.clear();  // re-make thumbnails at the new pixel density
        RequestThumbs();
        if (field_) {
            if (fieldFont_) DeleteObject(fieldFont_);
            fieldFont_ = nullptr;
            EnsureField(fieldNumeric_);  // a font for the new density
        }
        PlaceField();
        Invalidate();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = { MulDiv(420, static_cast<int>(dpi_), 96), MulDiv(300, static_cast<int>(dpi_), 96) };
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            if (cursorHidden_) {
                SetCursor(nullptr);
            } else {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd_, &pt);
                const int split = splitterDrag_ ? splitterDrag_ : SplitterAt(ToDip(pt));
                if (split) {
                    SetCursor(LoadCursorW(nullptr, split == 3 ? IDC_SIZENS : IDC_SIZEWE));
                    return TRUE;
                }
                int index;
                const bool overUi = HitUi(ToDip(pt), &index) != Hot::None || Contains(BarRect(), ToDip(pt));
                SetCursor(LoadCursorW(nullptr, (dragging_ || (!overUi && CanPan())) ? IDC_SIZEALL : IDC_ARROW));
            }
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        OnMouseMove(lp);
        return 0;
    case WM_CAPTURECHANGED:
        pendingImageDrag_ = -1;
        if (splitterDrag_) {
            splitterDrag_ = 0;
            SavePanelLayout();
            RequestThumbs();
            Invalidate();
        }
        return 0;
    case WM_MOUSELEAVE:
        trackingClient_ = false;
        if (hot_ != Hot::Minimize && hot_ != Hot::Maximize && hot_ != Hot::Close) SetHot(Hot::None, -1);
        pointerInBar_ = false;
        return 0;
    case WM_NCMOUSEMOVE: {
        const Hot hot = wp == HTMINBUTTON ? Hot::Minimize : wp == HTMAXBUTTON ? Hot::Maximize
                        : wp == HTCLOSE   ? Hot::Close    : Hot::None;
        if (!trackingNc_) {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_NONCLIENT, hwnd_, 0 };
            TrackMouseEvent(&track);
            trackingNc_ = true;
        }
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd_, &pt);
        pointerInBar_ = Contains(BarRect(), ToDip(pt));
        SetHot(hot, -1);
        NoteActivity();
        if (hot != Hot::None) return 0;
        break;
    }
    case WM_NCMOUSELEAVE:
        trackingNc_ = false;
        if (hot_ == Hot::Minimize || hot_ == Hot::Maximize || hot_ == Hot::Close) SetHot(Hot::None, -1);
        pointerInBar_ = false;
        return 0;
    case WM_NCLBUTTONDOWN:
        if (menuOpen_) SetMenuOpen(false);
        if (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE) {
            pressedCaption_ = wp;
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE) {
            if (wp == pressedCaption_) {
                if (wp == HTMINBUTTON) ShowWindow(hwnd_, SW_MINIMIZE);
                else if (wp == HTCLOSE) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                else if (browse_) SetBrowse(false);
        else if (fullscreen_) ToggleFullscreen();
                else ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
            }
            pressedCaption_ = 0;
            return 0;
        }
        break;
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE) return 0;
        break;
    case WM_LBUTTONDOWN:
        OnLButtonDown(wp, lp);
        return 0;
    case WM_CONTEXTMENU:
        if (browse_ && dialog_ == Dialog::None) { ShowContextMenu(lp); return 0; }
        break;
    case WM_LBUTTONUP:
        OnLButtonUp(lp);
        return 0;
    case WM_COPYDATA: {
        // Quick edit's Explorer button: show this image in Explorer, in this window.
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (!data || data->dwData != kCopyDataExplore || !data->lpData || data->cbData < sizeof(wchar_t) ||
            data->cbData > 32768 * sizeof(wchar_t))
            return FALSE;
        const std::wstring path(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
        if (dialog_ != Dialog::None) CloseDialog();
        SetMenuOpen(false);
        comparison_.clear();
        if (const int i = IndexOfPath(path); i >= 0) GoTo(i);
        else Open(path);
        SetBrowse(true);
        EnsureCurrentVisible();
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
        Invalidate();
        return TRUE;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (const int split = SplitterAt(ToDip(pt))) {
            if (split == 1) folderWidth_ = kLibraryWidth;
            else if (split == 2) detailsWidth_ = kDetailsWidth;
            else { infoFraction_ = 0.60f; infoScroll_ = 0; }
            SavePanelLayout();
            RequestThumbs();
            Invalidate();
            return 0;
        }
        int index;
        const Hot target = HitUi(ToDip(pt), &index);
        if (browse_ && !menuOpen_ && dialog_ == Dialog::None && target == Hot::Thumb) {
            ClickThumb(index, false, false);
            Execute(Cmd::Edit);
        } else if (menuOpen_ || dialog_ != Dialog::None || target != Hot::None) OnLButtonDown(wp, lp);
        else if (ShowingCurrent()) {
            const Entry* e = Shown();
            const float k = scale_ * 96.f / dpi_;
            const float width = (e->orient.SwapsAxes() ? e->storedH : e->storedW) * k;
            const float height = (e->orient.SwapsAxes() ? e->storedW : e->storedH) * k;
            if (Contains({ center_.x - width / 2, center_.y - height / 2,
                           center_.x + width / 2, center_.y + height / 2 }, ToDip(pt))) {
                // Double-clicking the photo opens Explorer around it, in this window.
                dragging_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                SetBrowse(true);
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        OnMouseWheel(wp, lp, false);
        return 0;
    case WM_MOUSEHWHEEL:
        OnMouseWheel(wp, lp, true);
        return 0;
    case WM_KEYDOWN:
        if (OnKeyDown(wp)) return 0;
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) {  // Alt+Enter
            ToggleFullscreen();
            return 0;
        }
        if (wp == VK_UP && dialog_ == Dialog::None && comparison_.empty()) {  // Alt+Up, as in File Explorer
            SetMenuOpen(false);
            OpenParentFolder();
            return 0;
        }
        break;
    case WM_DEVICECHANGE:  // a drive was added or removed: refresh the folder tree
        if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
            driveNames_.clear();
            libRowsDirty_ = true;
            Invalidate();
        }
        break;
    case WM_TIMER:
        if (wp == kTimerGif) TickGif();
        else if (wp == kTimerAnim) Animate();
        else if (wp == kTimerIdle) UpdateChromeVisibility();
        else if (wp == kTimerFolder) {
            KillTimer(hwnd_, kTimerFolder);
            ReconcileFolder();
        }
        return 0;
    case WM_APP_DRAG_QUERY:
    case WM_APP_DRAG_DROP:
        return lp ? HandleFileDrag(*reinterpret_cast<const FileDragEvent*>(lp), msg == WM_APP_DRAG_DROP) : DROPEFFECT_NONE;
    case WM_APP_DRAG_LEAVE:
        dropFolderRow_ = -1; Invalidate(); return 0;
    case WM_APP_DROP_PATHS:
        return lp && OpenDropped(*reinterpret_cast<const std::vector<std::wstring>*>(lp));
    case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(wp);
        auto paths = ReadDropPaths(drop);
        DragFinish(drop);
        OpenDropped(paths);
        return 0;
    }
    case WM_APP_DECODED:
        OnDecoded();
        return 0;
    case WM_APP_THUMBS:
        OnThumbs();
        return 0;
    case WM_APP_FOLDER_LISTED: OnFolderListed(); return 0;
    case WM_APP_FOLDER_CHANGED:
        SetTimer(hwnd_, kTimerFolder, 250, nullptr);  // let bursts of changes settle
        return 0;
    case WM_APP_FILE_OP_DONE:
        OnFileOpsDone();
        return 0;
    case WM_APP_EXPORT_DONE:
        OnExportDone();
        return 0;
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lp) == field_) {
            const auto gdi = [](UINT32 c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); };
            const HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, gdi(kInk));
            SetBkColor(dc, gdi(kField));
            return reinterpret_cast<LRESULT>(fieldBrush_);
        }
        break;
    case WM_COMMAND:
        if (reinterpret_cast<HWND>(lp) == field_ && HIWORD(wp) == EN_CHANGE) {
            dialogError_.clear();
            if (dialog_ == Dialog::Rename || dialog_ == Dialog::NewFolder || dialog_ == Dialog::NewText) PlaceField();
            Invalidate();  // e.g. the export size preview follows the typed value
            return 0;
        }
        break;
    case WM_APP_ASSOC_CHECKED: {
        std::unique_ptr<std::vector<std::wstring>> missing(reinterpret_cast<std::vector<std::wstring>*>(lp));
        OnAssociationsChecked(std::move(*missing));
        return 0;
    }
    case WM_ACTIVATEAPP:
        if (wp && (awaitingSettings_ || bannerVisible_)) StartAssociationCheck(false);  // back from Settings?
        break;
    case WM_CLOSE:
        LeaveCurrent();  // save a pending rotation
        SavePlacement();
        DestroyWindow(hwnd_);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;  // never block shutdown or an installer
    case WM_ENDSESSION:
        // Windows is shutting down, or an installer asked Velo to close. The
        // process may end right after this returns, so save now.
        if (wp) {
            LeaveCurrent();
            SavePlacement();
            fileWorker_.Stop();  // finishes writing the rotation
        }
        return 0;
    case WM_DESTROY:
        DisableFileDrops(hwnd_);
        KillTimer(hwnd_, kTimerAnim);
        KillTimer(hwnd_, kTimerIdle);
        KillTimer(hwnd_, kTimerFolder);
        KillTimer(hwnd_, kTimerGif);
        watcher_.Stop();
        scanner_.Cancel(); folderLoading_ = false;
        scanner_.Stop();
        decoder_.Stop();
        thumbs_.Stop();
        fileWorker_.Stop();  // finishes writing queued rotations
        exporter_.Wait();    // and any export in progress
        if (fieldFont_) DeleteObject(fieldFont_);
        if (fieldBrush_) DeleteObject(fieldBrush_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

LRESULT Viewer::HitTest(LPARAM lp)
{
    POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd_, &pt);
    RECT rc;
    GetClientRect(hwnd_, &rc);

    if (!fullscreen_ && !IsZoomed(hwnd_)) {
        const int b = static_cast<int>(std::lround(kResizeBorder * dpi_ / 96.f));
        const bool left = pt.x < b, right = pt.x >= rc.right - b, top = pt.y < b, bottom = pt.y >= rc.bottom - b;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }

    const D2D1_POINT_2F p = ToDip(pt);
    if (menuOpen_ && Contains(MenuRect(), p)) return HTCLIENT;
    if (Contains(BarRect(), p)) {
        if (Contains(CaptionRect(0), p)) return HTMINBUTTON;
        if (Contains(CaptionRect(1), p)) return HTMAXBUTTON;  // also gives Windows 11 snap layouts
        if (Contains(CaptionRect(2), p)) return HTCLOSE;
        if (Contains(VeloRect(), p) || Contains(EditButtonRect(), p)) return HTCLIENT;
        return fullscreen_ ? HTCLIENT : HTCAPTION;
    }
    return HTCLIENT;
}

void Viewer::OnMouseMove(LPARAM lp)
{
    const POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    if (pendingImageDrag_ >= 0 && (GetKeyState(VK_LBUTTON) & 0x8000) &&
        (std::abs(pt.x - imageDragStart_.x) >= GetSystemMetrics(SM_CXDRAG) ||
         std::abs(pt.y - imageDragStart_.y) >= GetSystemMetrics(SM_CYDRAG))) {
        pendingImageDrag_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        StartImageDrag(); return;
    }
    const bool moved = pt.x != lastMouse_.x || pt.y != lastMouse_.y;
    lastMouse_ = pt;
    if (!trackingClient_) {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd_, 0 };
        TrackMouseEvent(&track);
        trackingClient_ = true;
    }
    const D2D1_POINT_2F p = ToDip(pt);
    if (splitterDrag_) {
        const auto c = ClientDip();
        const auto widths = PanelWidths();
        if (splitterDrag_ == 1) {
            detailsWidth_ = widths.second;
            folderWidth_ = std::clamp(splitterInitial_ + p.x - splitterStart_.x, 160.f,
                std::max(160.f, std::min(600.f, c.width - 2 * kEdge - 280.f - kGap -
                    (DetailsVisible() ? detailsWidth_ + kGap : 0.f))));
        } else if (splitterDrag_ == 2) {
            folderWidth_ = widths.first;
            detailsWidth_ = std::clamp(splitterInitial_ - p.x + splitterStart_.x, 200.f,
                std::max(200.f, std::min(700.f, c.width - 2 * kEdge - 280.f - kGap -
                    (LibraryVisible() ? folderWidth_ + kGap : 0.f))));
        } else {
            const auto panel = Details().panel;
            const float height = panel.bottom - panel.top;
            infoFraction_ = std::clamp(splitterInitial_ + (p.y - splitterStart_.y) / height,
                88.f / height, std::max(88.f / height, (height - 110.f) / height));
        }
        stripScroll_ = std::clamp(stripScroll_, 0.f, MaxStripScroll());
        libScroll_ = std::clamp(libScroll_, 0.f, std::max(0.f, LibraryContentHeight() -
            (LibraryRect().bottom - LibraryRect().top)));
        Invalidate();
        return;
    }
    if (dragging_) {
        center_.x += p.x - dragLast_.x;
        center_.y += p.y - dragLast_.y;
        dragLast_ = p;
        ClampView();
        Invalidate();
    }
    int index;
    const Hot hot = HitUi(p, &index);
    SetHot(hot == Hot::Panel ? Hot::None : hot, index);
    pointerInBar_ = Contains(BarRect(), p);
    if (moved) NoteActivity();
}

void Viewer::OnLButtonDown(WPARAM wp, LPARAM lp)
{
    const D2D1_POINT_2F p = ToDip({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    if (const int split = SplitterAt(p)) {
        splitterDrag_ = split;
        splitterStart_ = p;
        const auto widths = PanelWidths();
        splitterInitial_ = split == 1 ? widths.first : split == 2 ? widths.second :
            ((Details().divider.top + 4 - Details().panel.top) / (Details().panel.bottom - Details().panel.top));
        dragging_ = false;
        SetCapture(hwnd_);
        Invalidate();
        return;
    }
    if (dialog_ != Dialog::None) {
        int index;
        if (HitUi(p, &index) == Hot::Dialog) {
            pressedDialog_ = index;
            Invalidate();
        } else if (!Contains(BuildDialog().card, p)) {
            CloseDialog();  // a click outside cancels
        }
        return;
    }
    if (menuOpen_) {
        const int item = MenuItemAt(p);
        if (item >= 0) {
            pressedMenu_ = item;
            Invalidate();
            return;
        }
        SetMenuOpen(false);  // a click outside the menu only closes it
        return;
    }
    int index;
    switch (HitUi(p, &index)) {
    case Hot::Velo:
        SetMenuOpen(true);
        return;
    case Hot::EditButton:
        Execute(Cmd::Edit);
        return;
    case Hot::BannerSet:
        awaitingSettings_ = true;
        OpenDefaultAppsSettings();
        return;
    case Hot::BannerLater:
        bannerDismissed_ = true;
        SetBannerVisible(false);
        return;
    case Hot::BannerNever:
        WriteSetting(L"Associations", L"DontAsk", 1);
        SetBannerVisible(false);
        ShowToast(L"You can still set Velo as the default from the VELO menu.");
        return;
    case Hot::WorkspaceAction:
        if (index == 3) SelectAll();
        else if (index == 4) SetBrowse(false);
        else if (index_ >= 0) Execute(index == 0 ? Cmd::Edit : index == 1 ? Cmd::Rename : Cmd::Export);
        return;
    case Hot::Thumb:
        collapseDragSelection_ = !(wp & (MK_CONTROL | MK_SHIFT)) && selected_.count(PathAt(index));
        if (!collapseDragSelection_) ClickThumb(index, (wp & MK_CONTROL) != 0, (wp & MK_SHIFT) != 0);
        pendingImageDrag_ = index;
        imageDragStart_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        SetCapture(hwnd_);
        return;
    case Hot::LibraryRow: {
        const LibRow row = libRows_[static_cast<size_t>(index)];
        if (row.kind == RowKind::Folder && row.expandable && Contains(LibraryChevronRect(index), p)) {
            const std::wstring key = FolderKey(row.path);
            if (row.expanded) expanded_.erase(key);
            else expanded_.insert(key);
            libRowsDirty_ = true;
            Invalidate();
            return;
        }
        if (row.kind == RowKind::Favorites) OpenFavorites();
        else if (row.kind == RowKind::Document) ShellExecuteW(hwnd_, L"open", row.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (!row.path.empty() && !(row.active && collection_ == Collection::Folder)) Open(row.path);
        return;
    }
    case Hot::DetailsFavorite:
        ToggleFavorite();
        return;
    case Hot::DetailsFolder:
        Execute(Cmd::ShowInFolder);
        return;
    case Hot::Panel:
        return;
    default:
        break;
    }
    if (CanPan()) {
        dragging_ = true;
        dragLast_ = p;
        SetCapture(hwnd_);
    }
}

void Viewer::ShowContextMenu(LPARAM position)
{
    if (splitterDrag_ || dialog_ != Dialog::None) return;
    SetMenuOpen(false);
    POINT screen{ GET_X_LPARAM(position), GET_Y_LPARAM(position) };
    const bool keyboard = screen.x == -1 && screen.y == -1;
    POINT client = screen;
    std::vector<std::wstring> paths;
    std::wstring destination = collection_ == Collection::Folder ? dir_ : L"";
    bool images = false;
    if (keyboard) {
        paths = Targets();
        images = !paths.empty();
        const auto cells = StripCells();
        client = { static_cast<LONG>((cells.left + 30) * dpi_ / 96), static_cast<LONG>((cells.top + 30) * dpi_ / 96) };
        screen = client;
        ClientToScreen(hwnd_, &screen);
    } else {
        ScreenToClient(hwnd_, &client);
        int index = -1;
        const auto hot = HitUi(ToDip(client), &index);
        if (hot == Hot::Thumb) {
            if (!selected_.count(PathAt(index))) ClickThumb(index, false, false);
            paths = Targets();
            images = true;
        } else if (hot == Hot::LibraryRow) {
            const auto row = libRows_[static_cast<size_t>(index)];
            if (!row.path.empty()) {
                paths.push_back(row.path);
                destination = row.kind == RowKind::Document ? DirOf(row.path) : row.path;
            } else destination.clear();
        }
    }
    enum { Copy = 1, Paste, Delete, Folder, Text, Compare };
    HMENU menu = CreatePopupMenu(), create = CreatePopupMenu();
    if (!menu || !create) {
        if (menu) DestroyMenu(menu);
        if (create) DestroyMenu(create);
        return;
    }
    const DWORD attributes = destination.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(destination.c_str());
    const bool canWrite = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    const UINT hasSelection = paths.empty() ? MF_GRAYED : MF_ENABLED;
    AppendMenuW(menu, MF_STRING | (images && paths.size() >= 2 && paths.size() <= 4 ? MF_ENABLED : MF_GRAYED),
                Compare, L"Compare selected photos\tC");
    AppendMenuW(menu, MF_STRING | hasSelection, Copy, L"Copy\tCtrl+C");
    AppendMenuW(menu, MF_STRING | (canWrite && IsClipboardFormatAvailable(CF_HDROP) ? MF_ENABLED : MF_GRAYED), Paste, L"Paste\tCtrl+V");
    const bool root = paths.size() == 1 && (DirOf(paths[0]).empty() || SamePath(DirOf(paths[0]), paths[0]));
    AppendMenuW(menu, MF_STRING | (root ? MF_GRAYED : hasSelection), Delete, L"Delete\tDel");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(create, MF_STRING, Folder, L"Folder...");
    AppendMenuW(create, MF_STRING, Text, L"Text document...");
    AppendMenuW(menu, MF_POPUP | (canWrite ? MF_ENABLED : MF_GRAYED), reinterpret_cast<UINT_PTR>(create), L"New");
    SetForegroundWindow(hwnd_);
    const UINT chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, hwnd_, nullptr);
    DestroyMenu(menu);  // also destroys the New submenu
    if (chosen == Compare) ToggleComparison();
    else if (chosen == Copy) {
        LeaveCurrent();
        for (const auto& path : paths) WaitUntilSaved(path);
        ShowToast(CopyExplorerFiles(hwnd_, paths) ? L"Copied " + std::to_wstring(paths.size()) + L" item(s)." : L"Couldn't copy to the clipboard. Try again.");
    } else if (chosen == Paste) PasteInto(destination);
    else if (chosen == Folder || chosen == Text) StartNewItem(chosen == Folder, destination);
    else if (chosen == Delete) {
        if (images) DeleteSelectedOrCurrent();
        else {
            LeaveCurrent();
            for (const auto& path : paths) WaitUntilSaved(path);
            const auto result = RecycleFiles(hwnd_, paths);
            favorites_.RemoveMissing();
            libRowsDirty_ = true;
            if (!dir_.empty() && GetFileAttributesW(dir_.c_str()) == INVALID_FILE_ATTRIBUTES) {
                std::wstring parent = DirOf(dir_);
                while (!parent.empty() && GetFileAttributesW(parent.c_str()) == INVALID_FILE_ATTRIBUTES) {
                    const auto next = DirOf(parent);
                    if (SamePath(next, parent)) break;
                    parent = next;
                }
                if (!parent.empty()) Open(parent);
            } else ReconcileFolder();
            ShowToast(!result.recycled.empty() ? L"Moved to the Recycle Bin." :
                result.noRecycleBin ? L"This item can't be sent to the Recycle Bin, so it was kept." : L"Couldn't delete this item.");
        }
    }
    Invalidate();
}

void Viewer::CopySelection()
{
    const auto paths = Targets();
    if (paths.empty()) return;
    LeaveCurrent();
    for (const auto& path : paths) WaitUntilSaved(path);
    ShowToast(CopyExplorerFiles(hwnd_, paths) ? L"Copied " + std::to_wstring(paths.size()) + L" item(s)." : L"Couldn't copy to the clipboard. Try again.");
}

void Viewer::PasteInto(const std::wstring& directory)
{
    if (directory.empty()) { ShowToast(L"Open a folder before pasting files."); return; }
    const auto paths = ExplorerClipboardFiles(hwnd_);
    if (paths.empty()) { ShowToast(L"Copy files or folders to the clipboard first."); return; }
    const HRESULT hr = PasteExplorerFiles(hwnd_, paths, directory);
    libRowsDirty_ = true;
    ReconcileFolder();
    ShowToast(SUCCEEDED(hr) ? L"Pasted into " + FileNameOf(directory) + L"." :
        hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? L"Paste stopped before all items were copied." :
        L"Couldn't finish pasting. " + SystemMessage(hr));
}

void Viewer::StartNewItem(bool folder, const std::wstring& directory)
{
    newItemDirectory_ = directory;
    EnsureField(false);
    if (!field_) return;
    const std::wstring base = folder ? L"New folder" : L"New text document";
    const std::wstring extension = folder ? L"" : L".txt";
    std::wstring name = base + extension;
    for (int n = 2; GetFileAttributesW(JoinPath(directory, name).c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
        name = base + L" (" + std::to_wstring(n) + L")" + extension;
    SetWindowTextW(field_, name.c_str());
    OpenDialog(folder ? Dialog::NewFolder : Dialog::NewText);
    SendMessageW(field_, EM_SETSEL, 0, static_cast<LPARAM>(name.size() - extension.size()));
}

void Viewer::ConfirmNewItem()
{
    std::wstring created;
    const HRESULT hr = CreateExplorerItem(newItemDirectory_, FieldText(), dialog_ == Dialog::NewFolder, created);
    if (FAILED(hr)) {
        dialogError_ = hr == E_INVALIDARG ? L"Enter a valid name without slashes or reserved characters." :
            hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) || hr == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) ?
                L"That name is already in use. Choose another name." : SystemMessage(hr);
        PlaceField();
        Invalidate();
        return;
    }
    CloseDialog();
    libRowsDirty_ = true;
    ReconcileFolder();
    EnsureLibraryRows();
    for (int i = 0; i < static_cast<int>(libRows_.size()); ++i) {
        if (!SamePath(libRows_[static_cast<size_t>(i)].path, created)) continue;
        const auto r = LibraryRowRect(i), panel = LibraryRect();
        if (r.top < panel.top) libScroll_ -= panel.top - r.top;
        else if (r.bottom > panel.bottom) libScroll_ += r.bottom - panel.bottom;
        libScroll_ = std::clamp(libScroll_, 0.f, std::max(0.f, LibraryContentHeight() - (panel.bottom - panel.top)));
        break;
    }
    ShowToast(L"Created " + FileNameOf(created));
}

void Viewer::OnLButtonUp(LPARAM lp)
{
    if (pendingImageDrag_ >= 0) {
        const int index = pendingImageDrag_;
        pendingImageDrag_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (collapseDragSelection_) ClickThumb(index, false, false);
        collapseDragSelection_ = false;
        return;
    }
    if (splitterDrag_) {
        splitterDrag_ = 0;
        if (GetCapture() == hwnd_) ReleaseCapture();
        SavePanelLayout();
        RequestThumbs();
        Invalidate();
        return;
    }
    const D2D1_POINT_2F p = ToDip({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    if (dragging_) {
        dragging_ = false;
        ReleaseCapture();
    }
    if (pressedDialog_ >= 0) {
        const int pressed = pressedDialog_;
        pressedDialog_ = -1;
        int index;
        if (dialog_ != Dialog::None && HitUi(p, &index) == Hot::Dialog && index == pressed) {
            const DlgLayout layout = BuildDialog();
            DialogClick(layout.items[static_cast<size_t>(pressed)].id);
        }
        Invalidate();
        return;
    }
    if (pressedMenu_ >= 0) {
        const int pressed = pressedMenu_;
        pressedMenu_ = -1;
        if (MenuItemAt(p) == pressed && Enabled(kMenu[pressed].cmd)) {
            SetMenuOpen(false);
            Execute(kMenu[pressed].cmd);
        }
        Invalidate();
    }
}

void Viewer::OnMouseWheel(WPARAM wp, LPARAM lp, bool horizontal)
{
    POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd_, &pt);
    const D2D1_POINT_2F p = ToDip(pt);
    const int delta = GET_WHEEL_DELTA_WPARAM(wp);
    if (dialog_ != Dialog::None) return;

    // Over a panel, the wheel scrolls the panel instead of changing images.
    if (browse_ && Contains(StripRect(), p)) {
        const float step = (kThumbW + kThumbGap) * 1.5f * delta / WHEEL_DELTA;
        stripScroll_ = std::clamp(stripScroll_ + (horizontal ? step : -step), 0.f, MaxStripScroll());
        RequestThumbs();
        Invalidate();
        return;
    }
    if (horizontal) return;
    if (LibraryVisible() && Contains(LibraryRect(), p)) {
        const float max = std::max(0.f, LibraryContentHeight() - (LibraryRect().bottom - LibraryRect().top));
        libScroll_ = std::clamp(libScroll_ - 56.f * delta / WHEEL_DELTA, 0.f, max);
        Invalidate();
        return;
    }
    if (DetailsVisible() && Contains(Details().panel, p)) {
        const auto d = Details();
        if (Contains(d.info, p)) {
            infoScroll_ = std::clamp(infoScroll_ - 48.f * delta / WHEEL_DELTA, 0.f, d.maxScroll);
            Invalidate();
        }
        return;
    }

    if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
        ZoomBy(std::pow(1.2f, delta / 120.f), p);
        return;
    }
    if (menuOpen_) return;
    // Scrolling down moves forward, unless Settings says otherwise. Partial
    // deltas from precision touchpads add up.
    const int forward = wheelDownGoesBack_ ? -1 : +1;
    wheelAccum_ += delta;
    while (wheelAccum_ >= WHEEL_DELTA) {
        wheelAccum_ -= WHEEL_DELTA;
        Step(-forward);
    }
    while (wheelAccum_ <= -WHEEL_DELTA) {
        wheelAccum_ += WHEEL_DELTA;
        Step(+forward);
    }
}

bool Viewer::OnKeyDown(WPARAM key)
{
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    NoteActivity();

    if (!comparison_.empty()) {
        if (key == VK_ESCAPE || key == 'C' || key == VK_RETURN) ToggleComparison();
        else if (key == VK_F11) ToggleFullscreen();
        return true;
    }
    if (dialog_ != Dialog::None) {
        if (key == VK_ESCAPE) CloseDialog();
        else if (key == VK_RETURN) DialogConfirm();
        return true;  // nothing else happens behind a dialog
    }

    if (menuOpen_) {
        auto move = [&](int dir) {
            int i = hot_ == Hot::Menu ? hotIndex_ : -1;
            for (int n = 0; n < kMenuCount; ++n) {
                i = (i + dir + kMenuCount) % kMenuCount;
                if (kMenu[i].cmd != Cmd::None && Enabled(kMenu[i].cmd)) break;
            }
            SetHot(Hot::Menu, i);
        };
        switch (key) {
        case VK_ESCAPE: SetMenuOpen(false); return true;
        case VK_DOWN: move(+1); return true;
        case VK_UP: move(-1); return true;
        case VK_RETURN:
        case VK_SPACE:
            if (hot_ == Hot::Menu && hotIndex_ >= 0 && Enabled(kMenu[hotIndex_].cmd)) {
                const Cmd cmd = kMenu[hotIndex_].cmd;
                SetMenuOpen(false);
                Execute(cmd);
            }
            return true;
        default: SetMenuOpen(false); break;
        }
    }

    const D2D1_SIZE_F c = ClientDip();
    const D2D1_POINT_2F middle{ c.width / 2, c.height / 2 };
    switch (key) {
    case VK_RIGHT: Step(+1); return true;
    case VK_LEFT: Step(-1); return true;
    case VK_DOWN: if (browse_) Step(GridColumns()); return true;
    case VK_UP: if (browse_) Step(-GridColumns()); return true;
    case VK_RETURN: if (browse_ && index_ >= 0) Execute(Cmd::Edit); return true;
    case VK_HOME: if (index_ >= 0) { lastDir_ = 1; GoTo(0); } return true;
    case VK_END: if (index_ >= 0) { lastDir_ = -1; GoTo(static_cast<int>(items_.size()) - 1); } return true;
    case VK_PRIOR: ChangePage(-1); return true;
    case VK_NEXT: ChangePage(+1); return true;
    case VK_DELETE: DeleteSelectedOrCurrent(); return true;  // Shift+Delete also goes to the Recycle Bin
    case VK_TAB: SetBrowse(!browse_); return true;
    case VK_F11: ToggleFullscreen(); return true;
    case VK_F5: ReconcileFolder(); return true;
    case VK_F2: Execute(Cmd::Rename); return true;
    case VK_ESCAPE:
        if (!selected_.empty()) ClearSelection();
        else if (fullscreen_) ToggleFullscreen();
        return true;
    }
    if (!ctrl && key == VK_SPACE && Current() && Current()->animation.size() > 1) {
        animationPaused_ = !animationPaused_; animationDue_ = 0;
        if (!animationPaused_) {
            if (Current()->animationLoops && animationCycle_ >= Current()->animationLoops) animationKey_.clear();
            SetTimer(hwnd_, kTimerGif, 16, nullptr);
        }
        ShowToast(animationPaused_ ? L"Animation paused - Space to play" : L"Animation playing - Space to pause");
        return true;
    }
    if (!ctrl && key == 'C') { ToggleComparison(); return true; }
    if (!ctrl && key == 'F') {
        ToggleFavorite();
        return true;
    }
    if (!ctrl && key == 'E') {
        Execute(Cmd::Edit);
        return true;
    }
    if (ctrl) {
        switch (key) {
        case 'C': if (browse_) CopySelection(); return true;
        case 'V': if (browse_) PasteInto(collection_ == Collection::Folder ? dir_ : L""); return true;
        case 'R': Rotate(!shift); return true;
        case 'O': ShowOpenDialog(shift); return true;
        case 'A': SelectAll(); return true;
        case 'S': Execute(Cmd::Export); return true;
        case 'P': Execute(Cmd::Print); return true;
        case VK_OEM_COMMA: Execute(Cmd::Settings); return true;
        case VK_OEM_PLUS:
        case VK_ADD: ZoomBy(1.25f, middle); return true;
        case VK_OEM_MINUS:
        case VK_SUBTRACT: ZoomBy(1 / 1.25f, middle); return true;
        case '0':
        case VK_NUMPAD0: Execute(Cmd::ZoomFit); return true;
        case '1':
        case VK_NUMPAD1: Execute(Cmd::ZoomActual); return true;
        }
    }
    return false;
}

void Viewer::ToggleFullscreen()
{
    if (!fullscreen_) {
        savedPlacement_.length = sizeof(savedPlacement_);
        GetWindowPlacement(hwnd_, &savedPlacement_);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
        fullscreen_ = true;
        SetWindowPos(hwnd_, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        fullscreen_ = false;
        cursorHidden_ = false;
        SetWindowPlacement(hwnd_, &savedPlacement_);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    ResetView();
    NoteActivity();
    Invalidate();
}

void Viewer::LoadPlacement(int show)
{
    if (ReadSetting(L"Window", L"Width", 0) > 0) {
        WINDOWPLACEMENT wp{ sizeof(wp) };
        const int left = ReadSetting(L"Window", L"Left", 0), top = ReadSetting(L"Window", L"Top", 0);
        wp.rcNormalPosition = { left, top, left + ReadSetting(L"Window", L"Width", 1280),
                                top + ReadSetting(L"Window", L"Height", 800) };
        wp.showCmd = ReadSetting(L"Window", L"Maximized", 0) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        if (benchStage_) wp.showCmd = SW_SHOWNOACTIVATE;  // don't take focus during benchmark runs
        if (MonitorFromRect(&wp.rcNormalPosition, MONITOR_DEFAULTTONULL)) {
            SetWindowPlacement(hwnd_, &wp);
            return;
        }
    }
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT& work = mi.rcWork;
    const int w = (work.right - work.left) * 3 / 4, h = (work.bottom - work.top) * 3 / 4;
    SetWindowPos(hwnd_, nullptr, work.left + (work.right - work.left - w) / 2, work.top + (work.bottom - work.top - h) / 2,
                 w, h, SWP_NOZORDER);
    ShowWindow(hwnd_, benchStage_ ? SW_SHOWNOACTIVATE : show);
}

void Viewer::SavePlacement()
{
    if (benchStage_) return;
    WINDOWPLACEMENT wp{ sizeof(wp) };
    if (fullscreen_) wp = savedPlacement_;
    else GetWindowPlacement(hwnd_, &wp);
    const RECT& r = wp.rcNormalPosition;
    WriteSetting(L"Window", L"Left", r.left);
    WriteSetting(L"Window", L"Top", r.top);
    WriteSetting(L"Window", L"Width", r.right - r.left);
    WriteSetting(L"Window", L"Height", r.bottom - r.top);
    WriteSetting(L"Window", L"Maximized", wp.showCmd == SW_SHOWMAXIMIZED || (wp.flags & WPF_RESTORETOMAXIMIZED) ? 1 : 0);
}

// ---------------------------------------------------------------------------
// Folder and images

std::wstring Viewer::CollectionName() const
{
    if (collection_ == Collection::Favorites) return L"Favorites";
    if (collection_ == Collection::Dropped) return L"Dropped images";
    std::wstring name = FileNameOf(dir_);
    return name.empty() ? dir_ : name;
}

void Viewer::Open(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        ShowToast(L"Couldn't find " + path);
        return;
    }
    LeaveCurrent();
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
        SetFolder(path, L"");
        return;
    }
    // Start decoding the chosen image before listing the rest of the folder.
    const auto [mw, mh] = MonitorPixels();
    decoder_.Request({ { path, 0, false, mw, mh, true } });
    SetFolder(DirOf(path), path);
}

void Viewer::StartImageDrag()
{
    const auto paths = Targets();
    if (paths.empty()) return;
    LeaveCurrent();
    for (const auto& path : paths) WaitUntilSaved(path);
    ComPtr<IDataObject> data;
    if (FAILED(ImageDragData(paths, &data))) { ShowToast(L"Couldn't start dragging these images."); return; }
    ComPtr<IDropSource> source;
    source.Attach(new ImageDragSource);
    sourceDrag_ = true;
    DWORD effect = 0;
    DoDragDrop(data.Get(), source.Get(), DROPEFFECT_COPY | DROPEFFECT_MOVE, &effect);
    sourceDrag_ = false; collapseDragSelection_ = false; dropFolderRow_ = -1;
    ReconcileFolder(); Invalidate();
}

DWORD Viewer::HandleFileDrag(const FileDragEvent& event, bool commit)
{
    if (dialog_ != Dialog::None) return DROPEFFECT_NONE;
    POINT point{event.screen.x, event.screen.y};
    ScreenToClient(hwnd_, &point);
    const auto p = ToDip(point);
    const int row = browse_ && LibraryVisible() ? LibraryRowAt(p) : -1;
    std::wstring destination;
    if (row >= 0) {
        const auto& item = libRows_[static_cast<size_t>(row)];
        if (item.kind == RowKind::Folder || item.kind == RowKind::Recent) destination = item.path;
    }
    if (dropFolderRow_ != (destination.empty() ? -1 : row)) {
        dropFolderRow_ = destination.empty() ? -1 : row; Invalidate();
    }
    if (destination.empty()) {
        if (sourceDrag_) return DROPEFFECT_NONE;
        if (!(event.allowed & DROPEFFECT_COPY)) return DROPEFFECT_NONE;
        return !commit || OpenDropped(event.paths) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    }
    // Folder targets transfer image files only; dropping a folder on the canvas opens it.
    for (const auto& path : event.paths) {
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) || !IsSupportedImage(path)) return DROPEFFECT_NONE;
    }
    const DWORD effect = (event.keys & MK_SHIFT) && !(event.keys & MK_CONTROL) ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    if (!(event.allowed & effect) || event.paths.empty()) return DROPEFFECT_NONE;
    if (effect == DROPEFFECT_MOVE && std::all_of(event.paths.begin(), event.paths.end(),
        [&](const auto& path) { return SamePath(DirOf(path), destination); })) return DROPEFFECT_NONE;
    if (!commit) return effect;
    LeaveCurrent();
    for (const auto& path : event.paths) WaitUntilSaved(path);
    const HRESULT hr = TransferExplorerFiles(hwnd_, event.paths, destination, effect == DROPEFFECT_MOVE);
    libRowsDirty_ = true;
    ReconcileFolder();
    ShowToast(SUCCEEDED(hr) ? (effect == DROPEFFECT_MOVE ? L"Moved images to " : L"Copied images to ") +
        FileNameOf(destination) + L"." : L"Couldn't finish transferring all images. " + SystemMessage(hr));
    return SUCCEEDED(hr) ? effect : DROPEFFECT_NONE;
}

bool Viewer::OpenDropped(const std::vector<std::wstring>& paths)
{
    if (dialog_ != Dialog::None) { ShowToast(L"Close the dialog before dropping images."); return false; }
    if (paths.size() == 1) {
        const DWORD attrs = GetFileAttributesW(paths[0].c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            Open(paths[0]); SetBrowse(true); return true;
        }
    }
    auto images = DroppedImages(paths);
    if (images.empty()) { ShowToast(L"Drop supported image files or a folder containing images."); return false; }
    if (paths.size() == 1 && images.size() == 1) { Open(images.front()); return true; }
    LeaveCurrent();
    watcher_.Stop();
    scanner_.Cancel(); folderLoading_ = false;
    collection_ = Collection::Dropped;
    dir_.clear();
    treeDir_ = DirOf(images.front());
    RevealInTree(treeDir_);
    libRowsDirty_ = true;
    selected_.clear(); thumbCache_.clear();
    stripScroll_ = libScroll_ = 0;
    SetItems(std::move(images));
    index_ = -1; currentKey_.clear();
    SetBrowse(true);
    GoTo(0, false);
    for (const auto& path : items_) selected_.insert(path);
    RequestThumbs(); Invalidate();
    return true;
}

void Viewer::ShowOpenDialog(bool folders)
{
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    if (folders) {
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS);
    } else {
        const COMDLG_FILTERSPEC filters[] = { { L"Images", OpenDialogPattern() }, { L"All files", L"*.*" } };
        dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    }
    const std::wstring start = dir_.empty() ? treeDir_ : dir_;
    if (!start.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
    }
    ComPtr<IShellItem> result;
    PWSTR path = nullptr;
    if (SUCCEEDED(dialog->Show(hwnd_)) && SUCCEEDED(dialog->GetResult(&result)) &&
        SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        const std::wstring chosen = path;
        CoTaskMemFree(path);
        Open(chosen);
        if (folders) SetBrowse(true);
    }
}

void Viewer::OpenParentFolder()
{
    const std::wstring from = collection_ == Collection::Folder && !dir_.empty() ? dir_ : treeDir_;
    const std::wstring parent = DirOf(from);
    if (from.empty() || parent.empty() || SamePath(parent, from)) return;  // already at a drive root
    const DWORD attributes = GetFileAttributesW(parent.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return;  // e.g. \\server above a share
    Open(parent);
    SetBrowse(true);
}

void Viewer::SetItems(std::vector<std::wstring> items)
{
    comparison_.clear();
    items_ = std::move(items);
    indexOf_.clear();
    for (int i = 0; i < static_cast<int>(items_.size()); ++i) indexOf_[items_[static_cast<size_t>(i)]] = i;
    // Keep only selected images that are still here.
    for (auto it = selected_.begin(); it != selected_.end();)
        it = indexOf_.count(*it) ? std::next(it) : selected_.erase(it);
}

int Viewer::IndexOfPath(const std::wstring& path) const
{
    if (auto it = indexOf_.find(path); it != indexOf_.end()) return it->second;
    for (int i = 0; i < static_cast<int>(items_.size()); ++i)
        if (SamePath(items_[static_cast<size_t>(i)], path)) return i;
    return -1;
}

void Viewer::SetFolder(const std::wstring& dir, const std::wstring& select)
{
    const bool sameFolder = collection_ == Collection::Folder && SamePath(dir, dir_);
    if (!sameFolder) {
        // Keep the picture on screen until the new one is ready.
        for (auto it = cache_.begin(); it != cache_.end();)
            it = it->first == shownKey_ ? std::next(it) : cache_.erase(it);
        thumbCache_.clear();
        selected_.clear();
        stripScroll_ = 0;
        libScroll_ = 0;
        collection_ = Collection::Folder;
        dir_ = dir;
        treeDir_ = dir;
        RevealInTree(dir);
        watcher_.Start(dir_, hwnd_);
        if (!benchStage_) {
            AddRecentFolder(dir_);
            recent_ = LoadRecentFolders();
        }
        libRowsDirty_ = true;
    }
    if (scanner_.Started()) {
        folderLoading_ = true;
        SetItems({}); index_ = -1; currentKey_.clear();
        scanner_.Request(dir_, sort_, select, true); UpdateTitle(); Invalidate(); return;
    }
    std::vector<std::wstring> paths;
    for (const auto& name : ListImages(dir_, sort_)) paths.push_back(JoinPath(dir_, name));
    ApplyFolder(std::move(paths), select, true);
}

void Viewer::OnFolderListed()
{
    auto result = scanner_.Take();
    if (!result || collection_ != Collection::Folder || !SamePath(result->directory, dir_)) return;
    if (result->order.key != sort_.key || result->order.descending != sort_.descending) {
        scanner_.Request(dir_, sort_, result->select, result->initial); return;
    }
    folderLoading_ = false;
    if (result->initial && !result->select.empty() && GetFileAttributesW(result->select.c_str()) == INVALID_FILE_ATTRIBUTES)
        result->select.clear();
    ApplyFolder(std::move(result->paths), result->select, result->initial);
}

void Viewer::ApplyFolder(std::vector<std::wstring> paths, const std::wstring& select, bool initial)
{
    if (initial) {
        int index = 0;
        if (!select.empty()) {
            index = IndexOfName(paths, select);
            if (index < 0) {  // opened explicitly, so browse it even if hidden or unusually named
                paths.push_back(select);
                SortPaths(paths, sort_);
                index = IndexOfName(paths, select);
            }
        }
        SetItems(std::move(paths));
        index_ = -1;
        currentKey_.clear();
        if (items_.empty()) {
            shownKey_.clear();
            decoder_.Request({});
            RequestThumbs();
            UpdateTitle();
            Invalidate();
            return;
        }
        GoTo(index, false);
        return;
    }
    const std::wstring currentPath = index_ >= 0 ? PathAt(index_) : L"";
    const int oldIndex = index_;
    if (!currentPath.empty() && IndexOfName(paths, currentPath) < 0 &&
        GetFileAttributesW(currentPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        paths.push_back(currentPath); SortPaths(paths, sort_);
    }
    libRowsDirty_ = true;
    SetItems(std::move(paths));

    // Reload anything changed on disk by another program.
    for (auto it = cache_.begin(); it != cache_.end();) {
        FILETIME time;
        if (IsSaving(it->second.path)) {
            ++it;
        } else if (!GetLastWriteTime(it->second.path, time)) {
            it = cache_.erase(it);
        } else {
            if (!SameTime(time, it->second.lastWrite)) it->second.stale = true;
            ++it;
        }
    }
    for (auto it = thumbCache_.begin(); it != thumbCache_.end();) {
        FILETIME time;
        const bool fresh = !indexOf_.count(it->first) ? false
                           : IsSaving(it->first)     ? true
                                                     : GetLastWriteTime(it->first, time) &&
                                                       SameTime(time, it->second.lastWrite);
        it = fresh ? std::next(it) : thumbCache_.erase(it);
    }

    if (items_.empty()) {
        index_ = -1;
        currentKey_.clear();
        shownKey_.clear();
        decoder_.Request({});
        UpdateTitle();
        Invalidate();
        return;
    }
    const int pos = currentPath.empty() ? -1 : IndexOfPath(currentPath);
    if (pos >= 0) {
        index_ = pos;
        Evict();
        RequestDecodes();
        stripScroll_ = std::clamp(stripScroll_, 0.f, MaxStripScroll());
        RequestThumbs();
        UpdateTitle();
        Invalidate();
    } else {
        // The current image is gone: show the one that took its place.
        index_ = -1;
        GoTo(std::min(std::max(oldIndex, 0), static_cast<int>(items_.size()) - 1), false);
    }

}

void Viewer::OpenFavorites()
{
    LeaveCurrent();
    favorites_.RemoveMissing();
    for (auto it = cache_.begin(); it != cache_.end();)
        it = it->first == shownKey_ ? std::next(it) : cache_.erase(it);
    thumbCache_.clear();
    selected_.clear();
    stripScroll_ = 0;
    collection_ = Collection::Favorites;
    dir_.clear();
    watcher_.Stop();
    scanner_.Cancel(); folderLoading_ = false;
    libRowsDirty_ = true;
    std::vector<std::wstring> list = favorites_.List();
    SortPaths(list, sort_);
    SetItems(std::move(list));
    index_ = -1;
    currentKey_.clear();
    if (items_.empty()) {
        shownKey_.clear();
        decoder_.Request({});
        RequestThumbs();
        UpdateTitle();
        Invalidate();
        return;
    }
    GoTo(0, false);
}

void Viewer::GoTo(int index, bool saveRotation)
{
    if (items_.empty()) return;
    index = std::clamp(index, 0, static_cast<int>(items_.size()) - 1);
    if (saveRotation && index == index_) return;
    if (saveRotation) LeaveCurrent();
    index_ = index;
    page_ = 0;
    animationKey_.clear(); animationPaused_ = false; SetTimer(hwnd_, kTimerGif, 16, nullptr);
    currentKey_ = KeyFor(PathAt(index_), 0);
    if (Entry* e = Current(); e && !e->stale) {
        shownKey_ = currentKey_;
        ResetView();
    }
    Evict();
    RequestDecodes();
    EnsureCurrentVisible();
    RequestThumbs();
    UpdateTitle();
    Invalidate();
}

void Viewer::Step(int delta)
{
    if (index_ < 0) return;
    const int next = Neighbor(delta);
    if (next < 0 || next == index_) return;  // at the end, and looping is off
    lastDir_ = delta > 0 ? 1 : -1;
    GoTo(next);
}

int Viewer::Neighbor(int delta) const
{
    const int count = static_cast<int>(items_.size());
    if (index_ < 0 || count == 0) return -1;
    const int i = index_ + delta;
    if (i >= 0 && i < count) return i;
    if (!loop_) return -1;
    return ((i % count) + count) % count;
}

void Viewer::ChangePage(int delta)
{
    Entry* e = Current();
    if (!e || e->pageCount <= 1) return;
    const int page = std::clamp(static_cast<int>(page_) + delta, 0, static_cast<int>(e->pageCount) - 1);
    if (page == static_cast<int>(page_)) return;
    LeaveCurrent();
    page_ = static_cast<UINT>(page);
    currentKey_ = KeyFor(PathAt(index_), page_);
    if (Entry* next = Current(); next && !next->stale) {
        shownKey_ = currentKey_;
        ResetView();
    }
    Evict();
    RequestDecodes();
    Invalidate();
}

// Saves an unsaved rotation of the current image. Called whenever the user
// moves away from it.
void Viewer::LeaveCurrent()
{
    Entry* e = Current();
    if (!e || !e->bitmap || e->orient == e->fileOrient) return;
    const Orient delta = e->fileOrient.Inverse().Then(e->orient);
    e->fileOrient = e->orient;
    fileWorker_.Queue({ e->path, delta });
}

std::pair<UINT, UINT> Viewer::MonitorPixels() const
{
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    return { static_cast<UINT>(mi.rcMonitor.right - mi.rcMonitor.left),
             static_cast<UINT>(mi.rcMonitor.bottom - mi.rcMonitor.top) };
}

void Viewer::RequestDecodes()
{
    if (index_ < 0) {
        decoder_.Request({});
        return;
    }
    const auto [mw, mh] = MonitorPixels();
    std::vector<DecodeRequest> requests;
    auto want = [&](int i, UINT page) {
        if (i < 0 || i >= static_cast<int>(items_.size())) return;
        const std::wstring path = PathAt(i);
        Entry* e = Find(KeyFor(path, page));
        const bool animation = i == index_ && LowerExt(path) == L"gif";
        if (!e || e->stale || (animation && !e->animationChecked))
            requests.push_back({ path, page, false, mw, mh, true, false, animation });
    };
    want(index_, page_);
    for (const auto& path : comparison_) want(IndexOfPath(path), 0);
    if (Entry* e = Current(); e && e->bitmap && !e->full && !e->stale && ShowingCurrent() && LowerExt(e->path) != L"gif" && NeedsFull(*e)) {
        const UINT max = MaxBitmapSize();
        requests.push_back({ e->path, e->page, true, max, max, false });
    }
    // Prefetch in the direction the user is moving first.
    want(Neighbor(lastDir_), 0);
    want(Neighbor(-lastDir_), 0);
    want(Neighbor(2 * lastDir_), 0);
    want(Neighbor(-2 * lastDir_), 0);
    decoder_.Request(requests);
}

void Viewer::Evict()
{
    std::set<std::wstring> keep{ shownKey_ };
    for (const auto& path : comparison_) keep.insert(KeyFor(path, 0));
    for (int d = -2; d <= 2; ++d) {
        const int i = d == 0 ? index_ : Neighbor(d);
        if (i >= 0) keep.insert(KeyFor(PathAt(i), d == 0 ? page_ : 0));
    }
    for (auto it = cache_.begin(); it != cache_.end();) {
        const bool kept = keep.count(it->first) > 0;
        // Full-resolution bitmaps are large: keep one only for the current image.
        const bool dropFull = it->second.full && it->first != currentKey_ && it->first != shownKey_;
        it = (!kept || dropFull) ? cache_.erase(it) : std::next(it);
    }
}

Entry* Viewer::Find(const std::wstring& key)
{
    auto it = cache_.find(key);
    return it == cache_.end() ? nullptr : &it->second;
}

int Viewer::IndexNear(const std::wstring& path) const
{
    for (int d = -2; d <= 2; ++d) {
        const int i = d == 0 ? index_ : Neighbor(d);
        if (i >= 0 && PathAt(i) == path) return i;
    }
    return -1;
}

void Viewer::OnDecoded()
{
    for (DecodeResult& r : decoder_.TakeResults()) {
        if (IndexNear(r.path) < 0 && std::find(comparison_.begin(), comparison_.end(), r.path) == comparison_.end()) continue;  // the user has moved on
        const std::wstring key = KeyFor(r.path, r.page);
        Entry* existing = Find(key);

        ComPtr<ID2D1Bitmap1> bitmap;
        HRESULT hr = r.hr;
        if (SUCCEEDED(hr)) {
            hr = dc_ ? dc_->CreateBitmap(D2D1::SizeU(r.pixW, r.pixH), r.pixels.data(), r.pixW * 4,
                                         D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                                                   D2D1_ALPHA_MODE_PREMULTIPLIED)),
                                         &bitmap)
                     : E_FAIL;
            if (FAILED(hr)) r.error = DescribeDecodeError(E_OUTOFMEMORY, r.path);
        }

        bool replaced = false;
        if (r.animationChecked && existing && !existing->stale) {
            existing->bitmap = bitmap; existing->pixW = r.pixW; existing->pixH = r.pixH;
            existing->animation = std::move(r.animation); existing->animationLoops = r.animationLoops;
            existing->animationChecked = true; existing->info = r.info;
            animationKey_.clear(); SetTimer(hwnd_, kTimerGif, 16, nullptr); Invalidate(); continue;
        }
        if (r.full) {
            // Upgrade the preview in place, keeping any rotation the user made.
            if (!existing || existing->stale || FAILED(hr)) continue;
            existing->bitmap = bitmap;
            existing->pixW = r.pixW;
            existing->pixH = r.pixH;
            existing->full = true;
        } else {
            if (existing && !existing->stale) continue;
            Entry e;
            e.animation = std::move(r.animation); e.animationLoops = r.animationLoops;
            e.animationChecked = r.animationChecked;
            if (!e.animation.empty()) SetTimer(hwnd_, kTimerGif, 16, nullptr);
            e.path = r.path;
            e.page = r.page;
            e.hr = hr;
            e.error = r.error;
            e.lastWrite = r.lastWrite;
            e.fileSize = r.fileSize;
            e.info = r.info;
            if (SUCCEEDED(hr)) {
                e.bitmap = bitmap;
                e.storedW = r.storedW;
                e.storedH = r.storedH;
                e.pixW = r.pixW;
                e.pixH = r.pixH;
                e.pageCount = r.pageCount;
                e.orient = e.fileOrient = r.orient;
            }
            replaced = existing != nullptr;
            cache_[key] = std::move(e);
        }

        if (benchStage_ == 1 && key == currentKey_ && !r.full) benchDecodeMs_ = r.decodeMs;
        if (key == currentKey_ && (shownKey_ != currentKey_ || replaced)) {
            shownKey_ = currentKey_;
            ResetView();
            Evict();
            RequestDecodes();
        }
        Invalidate();
    }
    if (benchStage_ == 2) BenchmarkCheckPrefetch();
}

void Viewer::OnFileOpsDone()
{
    for (const RotateResult& r : fileWorker_.TakeResults()) {
        for (auto& [key, e] : cache_) {
            if (e.path != r.path) continue;
            if (r.saved) e.lastWrite = r.lastWrite;
            else if (!r.unsupported) e.fileOrient = e.fileOrient.Then(r.delta.Inverse());  // nothing was written
        }
        if (!r.saved && !r.message.empty()) ShowToast(r.message);
    }
}

void Viewer::ReconcileFolder()
{
    if (collection_ == Collection::Folder && dir_.empty()) return;
    if (collection_ == Collection::Folder && scanner_.Started()) {
        if (!folderLoading_) scanner_.Request(dir_, sort_, L"", false);
        return;
    }
    std::vector<std::wstring> paths;
    if (collection_ == Collection::Folder) {
        for (const auto& name : ListImages(dir_, sort_)) paths.push_back(JoinPath(dir_, name));
    } else {
        for (const auto& path : items_)
            if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) paths.push_back(path);
        SortPaths(paths, sort_);
    }
    ApplyFolder(std::move(paths), L"", false);
}

void Viewer::DeleteSelectedOrCurrent()
{
    if (index_ < 0) return;
    std::vector<std::wstring> targets;
    if (!selected_.empty()) {
        for (const auto& p : items_)
            if (selected_.count(p)) targets.push_back(p);
    } else {
        targets.push_back(PathAt(index_));
    }
    const std::wstring currentPath = PathAt(index_);
    if (Entry* e = Current()) e->orient = e->fileOrient;  // don't save a rotation for a file being deleted

    const RecycleResult result = RecycleFiles(hwnd_, targets);
    const std::set<std::wstring> gone(result.recycled.begin(), result.recycled.end());
    if (!gone.empty()) {
        int removedBefore = 0;
        for (int i = 0; i < index_; ++i)
            if (gone.count(items_[static_cast<size_t>(i)])) ++removedBefore;
        const bool currentGone = gone.count(currentPath) > 0;
        std::vector<std::wstring> remaining;
        for (const auto& p : items_)
            if (!gone.count(p)) remaining.push_back(p);
        for (const auto& p : gone) {
            favorites_.Remove(p);
            thumbCache_.erase(p);
            selected_.erase(p);
            for (auto it = cache_.begin(); it != cache_.end();)
                it = it->second.path == p ? cache_.erase(it) : std::next(it);
        }
        libRowsDirty_ = true;
        const int next = index_ - removedBefore;
        SetItems(std::move(remaining));
        SelectionChanged();
        index_ = -1;
        if (currentGone) currentKey_.clear();
        if (items_.empty()) {
            currentKey_.clear();
            shownKey_.clear();
            decoder_.Request({});
            UpdateTitle();
            Invalidate();
        } else {
            GoTo(std::min(next, static_cast<int>(items_.size()) - 1), false);
        }
    }

    const size_t kept = targets.size() - gone.size();
    std::wstring message;
    if (gone.size() == 1) message = L"Moved " + FileNameOf(*gone.begin()) + L" to the Recycle Bin.";
    else if (gone.size() > 1) message = L"Moved " + std::to_wstring(gone.size()) + L" images to the Recycle Bin.";
    if (kept > 0) {
        const std::wstring what = kept == 1 && targets.size() == 1 ? FileNameOf(targets[0])
                                                                   : std::to_wstring(kept) + L" images";
        if (!message.empty()) message += L" ";
        message += result.noRecycleBin ? what + L" stayed: the drive has no Recycle Bin, so Velo didn't delete it."
                                       : L"Couldn't move " + what + L" to the Recycle Bin.";
    }
    if (!message.empty()) ShowToast(message);
}

void Viewer::UpdateTitle()
{
    const std::wstring title = browse_ ? CollectionName() + L" - Velo Explorer" : index_ >= 0 ? FileNameOf(PathAt(index_)) + L" - Velo" : L"Velo";
    SetWindowTextW(hwnd_, title.c_str());
}

// ---------------------------------------------------------------------------
// Thumbnails, selection, favorites

void Viewer::RequestThumbs()
{
    if (!browse_ || items_.empty() || benchStage_) {
        thumbs_.Request({});
        return;
    }
    stripScroll_ = std::clamp(stripScroll_, 0.f, MaxStripScroll());
    const int count = static_cast<int>(items_.size());
    const auto [first, last] = VisibleThumbs();
    const int focus = (index_ >= first && index_ <= last) ? index_ : (first + last) / 2;

    // Visible thumbnails first, nearest the current image first; then a margin either side.
    std::vector<int> order;
    for (int i = first; i <= last; ++i) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return std::abs(a - focus) < std::abs(b - focus); });
    for (int d = 1; d <= 8; ++d) {
        if (last + d < count) order.push_back(last + d);
        if (first - d >= 0) order.push_back(first - d);
    }

    // Big enough to cover a cell for images up to 2:1, at this display's density.
    const UINT size = static_cast<UINT>(std::ceil(2 * 180.f * dpi_ / 96.f));
    std::vector<DecodeRequest> requests;
    for (int i : order) {
        const std::wstring& path = items_[static_cast<size_t>(i)];
        if (!thumbCache_.count(path)) requests.push_back({ path, 0, false, size, size, false });
    }
    thumbs_.Request(requests);
}

void Viewer::OnThumbs()
{
    for (DecodeResult& r : thumbs_.TakeResults()) {
        if (!indexOf_.count(r.path)) continue;
        Thumb t;
        t.lastWrite = r.lastWrite;
        t.orient = r.orient;
        if (SUCCEEDED(r.hr) && dc_ &&
            SUCCEEDED(dc_->CreateBitmap(D2D1::SizeU(r.pixW, r.pixH), r.pixels.data(), r.pixW * 4,
                                        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                                                  D2D1_ALPHA_MODE_PREMULTIPLIED)),
                                        &t.bitmap))) {
            t.pixW = r.pixW;
            t.pixH = r.pixH;
        } else {
            t.failed = true;
        }
        // A rotation made on screen but not yet reflected in the file.
        const std::wstring key = KeyFor(r.path, 0);
        if (Entry* e = Find(key); e && e->bitmap) t.orient = t.orient.Then(e->fileOrient.Inverse().Then(e->orient));
        thumbCache_[r.path] = std::move(t);
    }
    EvictThumbs();
    if (browse_) Invalidate();
}

void Viewer::EvictThumbs()
{
    if (thumbCache_.size() <= kMaxThumbs) return;
    const auto [first, last] = VisibleThumbs();
    const int middle = (first + last) / 2;
    for (auto it = thumbCache_.begin(); it != thumbCache_.end();) {
        auto found = indexOf_.find(it->first);
        const bool distant =
            found == indexOf_.end() || std::abs(found->second - middle) > static_cast<int>(kMaxThumbs / 3);
        it = distant ? thumbCache_.erase(it) : std::next(it);
    }
}

void Viewer::ClickThumb(int index, bool ctrl, bool shift)
{
    if (!ctrl && !shift) {
        ClearSelection();
        anchor_ = index;
        if (index != index_) {
            lastDir_ = index > index_ ? 1 : -1;
            GoTo(index);
        }
        return;
    }
    // Like File Explorer: the image you're on counts as selected when you start.
    if (selected_.empty() && index_ >= 0) selected_.insert(PathAt(index_));
    if (shift) {
        const int from = anchor_ >= 0 && anchor_ < static_cast<int>(items_.size()) ? anchor_ : std::max(index_, 0);
        selected_.clear();
        for (int i = std::min(from, index); i <= std::max(from, index); ++i) selected_.insert(items_[static_cast<size_t>(i)]);
    } else {
        const std::wstring& path = items_[static_cast<size_t>(index)];
        if (!selected_.erase(path)) selected_.insert(path);
        anchor_ = index;
    }
    SelectionChanged();
}

void Viewer::SelectAll()
{
    if (!browse_ || items_.empty()) return;  // only where the selection can be seen
    selected_ = std::set<std::wstring>(items_.begin(), items_.end());
    anchor_ = index_;
    SelectionChanged();
}

void Viewer::ClearSelection()
{
    if (selected_.empty()) return;
    selected_.clear();
    SelectionChanged();
}

void Viewer::SelectionChanged()
{
    selectedBytes_ = 0;
    for (const auto& p : selected_) {
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &data))
            selectedBytes_ += (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    }
    Invalidate();
}

void Viewer::ToggleFavorite()
{
    if (index_ < 0) return;
    const std::wstring path = PathAt(index_);
    const bool favorite = !favorites_.Contains(path);
    favorites_.Set(path, favorite);
    libRowsDirty_ = true;
    ShowToast(favorite ? L"Added to favorites" : L"Removed from favorites");
    Invalidate();
}

void Viewer::SetBrowse(bool on)
{
    if (browse_ == on) return;
    browse_ = on;
    UpdateTitle();
    WriteSetting(L"View", L"Library", on ? 1 : 0);
    if (on) {
        EnsureCurrentVisible();
        RequestThumbs();
    } else {
        ClearSelection();
        thumbs_.Request({});
    }
    NoteActivity();
    Invalidate();
}

// ---------------------------------------------------------------------------
// View

D2D1_SIZE_F Viewer::OrientedPixels(const Entry& e) const
{
    return e.orient.SwapsAxes() ? D2D1::SizeF(static_cast<float>(e.storedH), static_cast<float>(e.storedW))
                                : D2D1::SizeF(static_cast<float>(e.storedW), static_cast<float>(e.storedH));
}

float Viewer::FitScale(const Entry& e) const
{
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const D2D1_SIZE_F o = OrientedPixels(e);
    if (o.width <= 0 || o.height <= 0) return 1.f;
    return std::min({ 1.f, rc.right / o.width, rc.bottom / o.height });  // never enlarge small images to fit
}

bool Viewer::NeedsFull(const Entry& e) const
{
    return e.pixW < e.storedW && scale_ > (static_cast<float>(e.pixW) / e.storedW) * 1.02f;
}

void Viewer::ResetView()
{
    fit_ = true;
    if (Entry* e = Shown(); e && e->bitmap) scale_ = FitScale(*e);
    const D2D1_SIZE_F c = ClientDip();
    center_ = { c.width / 2, c.height / 2 };
}

void Viewer::ClampView()
{
    Entry* e = Shown();
    if (!e || !e->bitmap || fit_) {
        ResetView();
        return;
    }
    const D2D1_SIZE_F c = ClientDip();
    const D2D1_SIZE_F o = OrientedPixels(*e);
    const float k = scale_ * 96.f / dpi_;
    const float w = o.width * k, h = o.height * k;
    center_.x = w <= c.width ? c.width / 2 : std::clamp(center_.x, c.width - w / 2, w / 2);
    center_.y = h <= c.height ? c.height / 2 : std::clamp(center_.y, c.height - h / 2, h / 2);
}

void Viewer::ZoomTo(float scale, D2D1_POINT_2F anchor)
{
    if (!ShowingCurrent()) return;
    Entry* e = Shown();
    const float fit = FitScale(*e);
    scale = std::clamp(scale, std::min(fit, 0.1f), 32.f);
    // Keep the point under the anchor still.
    center_.x = anchor.x - (anchor.x - center_.x) * (scale / scale_);
    center_.y = anchor.y - (anchor.y - center_.y) * (scale / scale_);
    scale_ = scale;
    fit_ = std::fabs(scale - fit) < 1e-4f;
    ClampView();
    RequestDecodes();
    NoteActivity();
    Invalidate();
}

void Viewer::ZoomBy(float factor, D2D1_POINT_2F anchor)
{
    if (!ShowingCurrent()) return;
    float scale = scale_ * factor;
    // Stop at 100% and at fit on the way past them.
    for (const float stop : { 1.f, FitScale(*Shown()) }) {
        if ((scale_ < stop - 1e-4f && scale > stop + 1e-4f) || (scale_ > stop + 1e-4f && scale < stop - 1e-4f)) {
            scale = stop;
            break;
        }
    }
    ZoomTo(scale, anchor);
}

bool Viewer::CanPan()
{
    if (!ShowingCurrent() || fit_) return false;
    const D2D1_SIZE_F c = ClientDip();
    const D2D1_SIZE_F o = OrientedPixels(*Shown());
    const float k = scale_ * 96.f / dpi_;
    return o.width * k > c.width + 0.5f || o.height * k > c.height + 0.5f;
}

void Viewer::Rotate(bool clockwise)
{
    if (!ShowingCurrent()) return;
    Entry* e = Current();
    const Orient turn = clockwise ? Orient::RotateCW() : Orient::RotateCCW();
    e->orient = e->orient.Then(turn);
    if (auto it = thumbCache_.find(e->path); it != thumbCache_.end()) it->second.orient = it->second.orient.Then(turn);
    ResetView();
    RequestDecodes();
    Invalidate();
}

// ---------------------------------------------------------------------------
// Chrome

bool Viewer::Enabled(Cmd cmd)
{
    switch (cmd) {
    case Cmd::RotateLeft:
    case Cmd::RotateRight:
    case Cmd::ZoomFit:
    case Cmd::ZoomActual: return ShowingCurrent();
    case Cmd::Edit:
    case Cmd::Rename:
    case Cmd::Export:
    case Cmd::Print:
    case Cmd::Favorite:
    case Cmd::ShowInFolder:
    case Cmd::Delete: return index_ >= 0;
    default: return true;
    }
}

std::wstring Viewer::MenuLabel(int i)
{
    const MenuItem& item = kMenu[i];
    switch (item.cmd) {
    case Cmd::Favorite: return IsFavorite() ? L"Remove from favorites" : L"Add to favorites";
    case Cmd::Library: return browse_ ? L"View photo" : L"Open explorer";
    case Cmd::Delete:
        return selected_.size() > 1 ? L"Delete " + std::to_wstring(selected_.size()) + L" images"
                                    : L"Delete to Recycle Bin";
    case Cmd::Export:
        return selected_.size() > 1 ? L"Resize or export " + std::to_wstring(selected_.size()) + L"\x2026"
                                    : L"Resize or export\x2026";
    case Cmd::Print:
        return selected_.size() > 1 ? L"Print " + std::to_wstring(selected_.size()) + L" images\x2026"
                                    : L"Print\x2026";
    default: return item.label ? item.label : L"";
    }
}

void Viewer::Execute(Cmd cmd)
{
    const D2D1_SIZE_F c = ClientDip();
    if (cmd != Cmd::None && !Enabled(cmd)) return;
    switch (cmd) {
    case Cmd::Edit: OpenEditor(); break;
    case Cmd::Rename: StartRename(); break;
    case Cmd::Export: StartExport(); break;
    case Cmd::Print: PrintTargets(); break;
    case Cmd::Settings: OpenDialog(Dialog::Settings); break;
    case Cmd::RotateLeft: Rotate(false); break;
    case Cmd::RotateRight: Rotate(true); break;
    case Cmd::ZoomFit:
        if (ShowingCurrent()) {
            ResetView();
            Invalidate();
        }
        break;
    case Cmd::ZoomActual: ZoomTo(1.f, { c.width / 2, c.height / 2 }); break;
    case Cmd::FullScreen: ToggleFullscreen(); break;
    case Cmd::Favorite: ToggleFavorite(); break;
    case Cmd::Library: SetBrowse(!browse_); break;
    case Cmd::Open: ShowOpenDialog(false); break;
    case Cmd::OpenFolder: ShowOpenDialog(true); break;
    case Cmd::ShowInFolder: OpenContainingFolder(PathAt(index_)); break;
    case Cmd::Delete: DeleteSelectedOrCurrent(); break;
    case Cmd::None: break;
    }
}

void Viewer::SetMenuOpen(bool open)
{
    if (menuOpen_ == open) return;
    menuOpen_ = open;
    if (hot_ == Hot::Menu) SetHot(Hot::None, -1);
    pressedMenu_ = -1;
    NoteActivity();
    StartAnimation();
    Invalidate();
}

void Viewer::SetHot(Hot hot, int index)
{
    if (hot == hot_ && index == hotIndex_) return;
    hot_ = hot;
    hotIndex_ = index;
    Invalidate();
}

void Viewer::NoteActivity()
{
    lastActivity_ = Clock::now();
    UpdateChromeVisibility();
}

void Viewer::UpdateChromeVisibility()
{
    const auto now = Clock::now();
    Entry* shown = Shown();
    const bool show = browse_ || menuOpen_ || dialog_ != Dialog::None || hot_ != Hot::None || pointerInBar_ || !shown || !shown->bitmap ||
                      now - lastActivity_ < kIdleHide;
    const float target = show ? 1.f : 0.f;
    if (target != barTarget_) {
        barTarget_ = target;
        StartAnimation();
    }
    const bool hideCursor = !show && fullscreen_;
    if (hideCursor != cursorHidden_) {
        cursorHidden_ = hideCursor;
        POINT pt;
        GetCursorPos(&pt);
        if (WindowFromPoint(pt) == hwnd_) SetCursor(hideCursor ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
    }
    if (toastAlpha_ > 0.f && now >= toastUntil_) StartAnimation();
}

void Viewer::StartAnimation()
{
    if (animating_) return;
    animating_ = true;
    lastAnim_ = Clock::now();
    SetTimer(hwnd_, kTimerAnim, 15, nullptr);
}

void Viewer::Animate()
{
    const auto now = Clock::now();
    const float dt = std::min(0.05f, std::chrono::duration<float>(now - lastAnim_).count());
    lastAnim_ = now;
    auto approach = [dt](float& value, float target, float perSecond) {
        if (value < target) value = std::min(target, value + dt * perSecond);
        else value = std::max(target, value - dt * perSecond);
        return value != target;
    };
    bool active = false;
    active |= approach(barAlpha_, barTarget_, barTarget_ > barAlpha_ ? 7.f : 3.f);
    active |= approach(menuT_, menuOpen_ ? 1.f : 0.f, 6.5f);
    active |= approach(toastAlpha_, now < toastUntil_ ? 1.f : 0.f, 5.f);
    active |= approach(bannerAlpha_, bannerVisible_ ? 1.f : 0.f, 5.f);
    if (!active) {
        KillTimer(hwnd_, kTimerAnim);
        animating_ = false;
    }
    Invalidate();
}

void Viewer::ShowToast(const std::wstring& text)
{
    toast_ = text;
    toastUntil_ = Clock::now() + kToastTime;
    StartAnimation();
}

// ---------------------------------------------------------------------------
// Dialogs

DlgLayout Viewer::BuildDialog()
{
    DlgLayout layout;
    const D2D1_SIZE_F c = ClientDip();
    const float width = std::min(c.width - 32, dialog_ == Dialog::Rename ? 440.f : 500.f);
    const float x0 = 22, x1 = width - 22;
    float y = 18;
    auto add = [&](DlgKind kind, D2D1_RECT_F r, int id = kIdNone, std::wstring text = L"", bool on = false,
                   bool enabled = true) { layout.items.push_back({ kind, r, id, std::move(text), on, enabled }); };
    auto title = [&](const std::wstring& text) {
        add(DlgKind::Title, { x0, y, x1 - 40, y + 26 }, kIdNone, text);
        add(DlgKind::Close, { width - 48, 12, width - 12, 46 }, kIdClose);
        y += 40;
    };
    auto label = [&](const std::wstring& text) {
        add(DlgKind::Label, { x0, y, x1, y + 14 }, kIdNone, text);
        y += 22;
    };
    auto line = [&](const std::wstring& text, DlgKind kind = DlgKind::Text) {
        add(kind, { x0, y, x1, y + 18 }, kIdNone, text);
        y += 24;
    };
    auto chips = [&](int base, const std::vector<std::wstring>& names, int selected, bool enabled = true) {
        float x = x0;
        for (int i = 0; i < static_cast<int>(names.size()); ++i) {
            const float w = MeasureLabel(names[static_cast<size_t>(i)], uiFormat_.Get()) + 28;
            if (x > x0 && x + w > x1) {  // wrap
                x = x0;
                y += 36;
            }
            add(DlgKind::Chip, { x, y, x + w, y + 30 }, base + i, names[static_cast<size_t>(i)], i == selected, enabled);
            x += w + 6;
        }
        y += 30 + 16;
    };
    auto field = [&](float right) {
        layout.field = static_cast<int>(layout.items.size());
        add(DlgKind::Field, { x0, y, right, y + 36 });
    };
    auto buttons = [&](const std::wstring& ok) {
        y += 4;
        const float okWidth = MeasureLabel(ok, uiFormat_.Get()) + 40;
        const float cancelWidth = MeasureLabel(L"Cancel", uiFormat_.Get()) + 36;
        add(DlgKind::Primary, { x1 - okWidth, y, x1, y + 34 }, kIdOk, ok);
        add(DlgKind::Button, { x1 - okWidth - 8 - cancelWidth, y, x1 - okWidth - 8, y + 34 }, kIdCancel, L"Cancel");
        y += 34;
    };

    switch (dialog_) {
    case Dialog::NewFolder:
    case Dialog::NewText:
        title(dialog_ == Dialog::NewFolder ? L"New folder" : L"New text document");
        label(L"NAME");
        field(x1);
        y += 46;
        line(L"In " + newItemDirectory_);
        if (dialog_ == Dialog::NewText) line(L"Creates an empty .txt document.");
        if (!dialogError_.empty()) line(dialogError_, DlgKind::Error);
        buttons(L"Create");
        break;
    case Dialog::Rename:
        title(renameTargets_.size() > 1 ? L"Rename " + std::to_wstring(renameTargets_.size()) + L" images" : L"Rename");
        field(x1);
        y += 46;
        if (renameTargets_.size() > 1) {
            line(L"{n} = 001, 002, ...    {name} = original name");
            std::vector<RenamePair> plan;
            std::wstring error;
            if (PlanBatchRename(renameTargets_, FieldText(), plan, error)) {
                label(L"PREVIEW");
                for (size_t i = 0; i < std::min<size_t>(plan.size(), 3); ++i)
                    line(FileNameOf(plan[i].from) + L"  \x2192  " + FileNameOf(plan[i].to));
                if (plan.size() > 3) line(L"And " + std::to_wstring(plan.size() - 3) + L" more images.");
            } else line(error, DlgKind::Error);
            if (!dialogError_.empty()) line(dialogError_, DlgKind::Error);
            line(L"Original extensions are kept. Existing files are never replaced.");
        }
        else if (!dialogError_.empty()) line(dialogError_, DlgKind::Error);
        else line(L"Renames " + FileNameOf(renamePath_) + L" in its folder.");
        buttons(L"Rename");
        break;

    case Dialog::Export: {
        const size_t count = exportTargets_.size();
        title(count > 1 ? L"Resize or export " + std::to_wstring(count) + L" images" : L"Resize or export");
        // The size of the one image, as seen on screen, when Velo knows it.
        UINT ow = 0, oh = 0;
        if (count == 1) {
            if (Entry* e = Find(KeyFor(exportTargets_[0], 0)); e && e->storedW) {
                const bool swap = e->orient.SwapsAxes();
                ow = swap ? e->storedH : e->storedW;
                oh = swap ? e->storedW : e->storedH;
            }
            line(FileNameOf(exportTargets_[0]) +
                 (ow ? L"  \x00B7  " + std::to_wstring(ow) + L" \x00D7 " + std::to_wstring(oh) : L""));
        } else {
            line(L"Each copy is saved beside the others in the folder you choose.");
        }
        y += 4;
        label(L"FORMAT");
        chips(kIdFormat, { L"JPEG", L"PNG", L"TIFF" }, static_cast<int>(exportFormat_));
        label(L"SIZE  \x00B7  LONG EDGE");
        chips(kIdSize, { L"Original", L"3840", L"2560", L"1920", L"1280", L"Custom" }, exportSize_);
        UINT longEdge = exportSize_ == kSizeCustom ? 0 : kSizePresets[exportSize_];
        if (exportSize_ == kSizeCustom) {
            y -= 6;
            field(x0 + 110);
            add(DlgKind::Text, { x0 + 122, y, x1, y + 36 }, kIdNone, L"pixels");
            if (field_) longEdge = static_cast<UINT>(std::max(0, _wtoi(FieldText().c_str())));
            y += 46;
        }
        if (!dialogError_.empty()) {
            line(dialogError_, DlgKind::Error);
        } else if (ow && oh) {
            const UINT longest = std::max(ow, oh);
            const double s = longEdge && longEdge < longest ? static_cast<double>(longEdge) / longest : 1.0;
            const UINT w = std::max(1u, static_cast<UINT>(std::lround(ow * s)));
            const UINT h = std::max(1u, static_cast<UINT>(std::lround(oh * s)));
            const std::wstring size = std::to_wstring(w) + L" \x00D7 " + std::to_wstring(h);
            line(s < 1.0 ? L"The copy will be " + size + L"." : L"The copy keeps the original size, " + size + L".");
        } else if (longEdge) {
            line(L"Smaller images keep their size; Velo never enlarges them.");
        }
        if (exportFormat_ == ExportFormat::Jpeg) {
            y += 4;
            label(L"QUALITY");
            chips(kIdQuality, { kQualityNames[0], kQualityNames[1], kQualityNames[2], kQualityNames[3] },
                  exportQuality_);
        } else {
            y += 8;
        }
        line(exportFormat_ == ExportFormat::Png ? L"Copies are sRGB and leave out camera details."
                                                : L"Copies are sRGB. Date taken and camera details are kept; location isn't.");
        buttons(count > 1 ? L"Choose folder\x2026" : L"Save copy\x2026");
        break;
    }

    case Dialog::Settings: {
        title(L"Settings");
        label(L"SORT IMAGES BY");
        chips(kIdSort, { L"Name", L"Date modified", L"Size", L"Type" }, static_cast<int>(sort_.key));
        label(L"ORDER");
        chips(kIdOrder, { L"Ascending", L"Descending" }, sort_.descending ? 1 : 0);
        label(L"AFTER THE LAST IMAGE");
        chips(kIdLoop, { L"Stop", L"Loop back to the first" }, loop_ ? 1 : 0);
        label(L"SCROLLING DOWN SHOWS");
        chips(kIdWheel, { L"The next image", L"The previous image" }, wheelDownGoesBack_ ? 1 : 0);
        label(L"DEFAULT APP");
        if (!installedCopy_) line(L"Install Velo to make it your default image viewer.");
        else if (!assocKnown_) line(L"Checking which image types open with Velo\x2026");
        else if (assocMissing_.empty()) line(L"Velo opens all supported image types.");
        else line(L"Velo isn't the default for " + DescribeImageTypes(assocMissing_) + L".");
        if (installedCopy_) {
            const float w = MeasureLabel(L"Set as default viewer\x2026", uiFormat_.Get()) + 36;
            add(DlgKind::Button, { x0, y, x0 + w, y + 32 }, kIdSetDefault, L"Set as default viewer\x2026");
            y += 32 + 16;
            label(L"REMIND ME AT STARTUP");
            chips(kIdAsk, { L"Yes", L"No" }, askAtStartup_ ? 0 : 1);
        }
        y -= 8;
        break;
    }

    case Dialog::None: break;
    }

    // Centre the card, below the bar where there's room.
    const float height = y + 20;
    const float left = std::floor((c.width - width) / 2);
    const float top = std::floor(std::max(BarRect().bottom + 12, (c.height - height) / 2));
    layout.card = { left, top, left + width, top + height };
    for (auto& item : layout.items) {
        item.r.left += left;
        item.r.right += left;
        item.r.top += top;
        item.r.bottom += top;
    }
    return layout;
}

void Viewer::DrawDialog()
{
    const DlgLayout layout = BuildDialog();
    const D2D1_SIZE_F c = ClientDip();
    brush_->SetColor(Color(0x000000, 0.40f));
    dc_->FillRectangle({ 0, 0, c.width, c.height }, brush_.Get());
    PushGlass(layout.card, 16, 1.f);
    for (int i = 0; i < static_cast<int>(layout.items.size()); ++i) {
        const DlgItem& item = layout.items[static_cast<size_t>(i)];
        const bool hot = hot_ == Hot::Dialog && hotIndex_ == i;
        const bool pressed = pressedDialog_ == i;
        const float a = item.enabled ? 1.f : 0.38f;
        switch (item.kind) {
        case DlgKind::Title: DrawLabel(item.text, messageFormat_.Get(), item.r, Color(0xFFFFFF)); break;
        case DlgKind::Text: DrawLabel(item.text, uiFormat_.Get(), item.r, Color(kMuted)); break;
        case DlgKind::Error: DrawLabel(item.text, uiFormat_.Get(), item.r, Color(kErrorText)); break;
        case DlgKind::Label:
            DrawLabel(item.text, sectionFormat_.Get(), item.r, Color(kDim), DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
            break;
        case DlgKind::Chip:
            if (item.on) {
                FillRound(item.r, 8, Color(kMint, a));
            } else {
                FillRound(item.r, 8, Color(0xFFFFFF, (pressed ? 0.16f : hot ? 0.12f : 0.06f) * a));
                brush_->SetColor(Color(0xFFFFFF, 0.10f * a));
                dc_->DrawRoundedRectangle(D2D1::RoundedRect(Deflate(item.r, 0.5f), 7.5f, 7.5f), brush_.Get(), 1.f);
            }
            DrawLabel(item.text, uiFormat_.Get(), item.r, Color(item.on ? kOnMint : kInk, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        case DlgKind::Button:
            FillRound(item.r, 8, Color(0xFFFFFF, (pressed ? 0.18f : hot ? 0.14f : 0.08f) * a));
            DrawLabel(item.text, uiFormat_.Get(), item.r, Color(kInk, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        case DlgKind::Primary:
            FillRound(item.r, 8, Color(pressed ? 0xB4E56F : hot ? 0xD3FA9E : kMint, a));
            DrawLabel(item.text, uiFormat_.Get(), item.r, Color(kOnMint, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        case DlgKind::Field: {
            FillRound(item.r, 8, Color(kField));
            const bool focused = field_ && GetFocus() == field_;
            brush_->SetColor(focused ? Color(kMint, 0.9f) : Color(0xFFFFFF, 0.2f));
            dc_->DrawRoundedRectangle(D2D1::RoundedRect(Deflate(item.r, 0.5f), 7.5f, 7.5f), brush_.Get(), 1.f);
            break;
        }
        case DlgKind::Close:
            if (hot) FillRound(item.r, 8, Color(0xFFFFFF, 0.10f));
            DrawLabel(L"\xE8BB", iconFormat_.Get(), item.r, Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
    }
    dc_->PopLayer();
}

void Viewer::EnsureField(bool numeric)
{
    if (!fieldBrush_) fieldBrush_ = CreateSolidBrush(RGB((kField >> 16) & 0xFF, (kField >> 8) & 0xFF, kField & 0xFF));
    if (!fieldFont_) {
        LOGFONTW font{};
        font.lfHeight = -MulDiv(14, static_cast<int>(dpi_), 96);
        font.lfWeight = FW_NORMAL;
        font.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(font.lfFaceName, PickFont({ L"Segoe UI Variable Text", L"Segoe UI" }).c_str());
        fieldFont_ = CreateFontIndirectW(&font);
        if (field_) SendMessageW(field_, WM_SETFONT, reinterpret_cast<WPARAM>(fieldFont_), TRUE);
    }
    if (!field_) {
        field_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(1)), instance_, nullptr);
        if (!field_) return;
        SetWindowSubclass(field_, FieldProc, 1, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(field_, WM_SETFONT, reinterpret_cast<WPARAM>(fieldFont_), FALSE);
        SendMessageW(field_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        SendMessageW(field_, EM_SETLIMITTEXT, 255, 0);
    }
    LONG_PTR style = GetWindowLongPtrW(field_, GWL_STYLE);
    style = numeric ? (style | ES_NUMBER) : (style & ~static_cast<LONG_PTR>(ES_NUMBER));
    SetWindowLongPtrW(field_, GWL_STYLE, style);
    fieldNumeric_ = numeric;
}

void Viewer::PlaceField()
{
    if (!field_) return;
    const DlgLayout layout = dialog_ == Dialog::None ? DlgLayout{} : BuildDialog();
    if (layout.field < 0) {
        ShowWindow(field_, SW_HIDE);
        return;
    }
    const D2D1_RECT_F r = layout.items[static_cast<size_t>(layout.field)].r;
    const float k = dpi_ / 96.f;
    const int textHeight = MulDiv(20, static_cast<int>(dpi_), 96);
    const int left = static_cast<int>(std::lround((r.left + 12) * k));
    const int right = static_cast<int>(std::lround((r.right - 12) * k));
    const int middle = static_cast<int>(std::lround((r.top + r.bottom) / 2 * k));
    SetWindowPos(field_, HWND_TOP, left, middle - textHeight / 2, right - left, textHeight,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
}

std::wstring Viewer::FieldText() const
{
    if (!field_) return L"";
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(field_)) + 1, L'\0');
    text.resize(static_cast<size_t>(GetWindowTextW(field_, text.data(), static_cast<int>(text.size()))));
    return text;
}

LRESULT CALLBACK Viewer::FieldProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
{
    auto* self = reinterpret_cast<Viewer*>(ref);
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            self->DialogConfirm();
            return 0;
        }
        if (wp == VK_ESCAPE) {
            self->CloseDialog();
            return 0;
        }
        break;
    case WM_CHAR:
        if (wp == L'\r' || wp == L'\n' || wp == 27) return 0;  // handled above; no beep
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        self->Invalidate();  // the field's outline shows focus
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void Viewer::OpenDialog(Dialog dialog)
{
    SetMenuOpen(false);
    dialog_ = dialog;
    dialogError_.clear();
    pressedDialog_ = -1;
    SetHot(Hot::None, -1);
    if (dialog == Dialog::Settings) askAtStartup_ = ReadSetting(L"Associations", L"DontAsk", 0) == 0;
    if (dialog == Dialog::Export && exportSize_ == kSizeCustom) {
        EnsureField(true);
        SetWindowTextW(field_, exportCustom_.c_str());
    }
    const DlgLayout layout = BuildDialog();
    PlaceField();
    if (layout.field >= 0 && field_) {
        SetFocus(field_);
        if (dialog == Dialog::Export) SendMessageW(field_, EM_SETSEL, 0, -1);
    }
    NoteActivity();
    Invalidate();
}

void Viewer::CloseDialog()
{
    if (dialog_ == Dialog::None) return;
    if (dialog_ == Dialog::Export && exportSize_ == kSizeCustom && field_) exportCustom_ = FieldText();
    dialog_ = Dialog::None;
    dialogError_.clear();
    pressedDialog_ = -1;
    if (field_) ShowWindow(field_, SW_HIDE);
    SetFocus(hwnd_);
    SetHot(Hot::None, -1);
    NoteActivity();
    Invalidate();
}

void Viewer::DialogConfirm()
{
    switch (dialog_) {
    case Dialog::NewFolder:
    case Dialog::NewText: ConfirmNewItem(); break;
    case Dialog::Rename: ConfirmRename(); break;
    case Dialog::Export: ConfirmExport(); break;
    default: CloseDialog(); break;
    }
}

void Viewer::DialogClick(int id)
{
    dialogError_.clear();
    if (id == kIdClose || id == kIdCancel) {
        CloseDialog();
        return;
    }
    if (id == kIdOk) {
        DialogConfirm();
        return;
    }
    if (id == kIdSetDefault) {
        awaitingSettings_ = true;
        OpenDefaultAppsSettings();
        return;
    }
    if (id >= kIdSort && id < kIdSort + 4) {
        sort_.key = static_cast<SortKey>(id - kIdSort);
        ApplySort();
    } else if (id == kIdOrder || id == kIdOrder + 1) {
        sort_.descending = id == kIdOrder + 1;
        ApplySort();
    } else if (id == kIdLoop || id == kIdLoop + 1) {
        loop_ = id == kIdLoop + 1;
        WriteSetting(L"Browse", L"Loop", loop_ ? 1 : 0);
        Evict();
        RequestDecodes();  // prefetch across the end of the folder
    } else if (id == kIdWheel || id == kIdWheel + 1) {
        wheelDownGoesBack_ = id == kIdWheel + 1;
        WriteSetting(L"Browse", L"WheelDownGoesBack", wheelDownGoesBack_ ? 1 : 0);
    } else if (id == kIdAsk || id == kIdAsk + 1) {
        askAtStartup_ = id == kIdAsk;
        WriteSetting(L"Associations", L"DontAsk", askAtStartup_ ? 0 : 1);
        if (askAtStartup_) bannerDismissed_ = false;
    } else if (id >= kIdFormat && id < kIdFormat + 3) {
        exportFormat_ = static_cast<ExportFormat>(id - kIdFormat);
    } else if (id >= kIdSize && id <= kIdSize + kSizeCustom) {
        if (exportSize_ == kSizeCustom && field_) exportCustom_ = FieldText();
        exportSize_ = id - kIdSize;
        if (exportSize_ == kSizeCustom) {
            EnsureField(true);
            SetWindowTextW(field_, exportCustom_.c_str());
        }
    } else if (id >= kIdQuality && id < kIdQuality + static_cast<int>(std::size(kQualityPresets))) {
        exportQuality_ = id - kIdQuality;
    }
    PlaceField();  // the layout may have changed
    if (dialog_ == Dialog::Export && exportSize_ == kSizeCustom && id == kIdSize + kSizeCustom && field_) {
        SetFocus(field_);
        SendMessageW(field_, EM_SETSEL, 0, -1);
    }
    Invalidate();
}

// ---------------------------------------------------------------------------
// Quick actions

std::vector<std::wstring> Viewer::Targets() const
{
    std::vector<std::wstring> targets;
    if (!selected_.empty()) {
        for (const auto& p : items_)
            if (selected_.count(p)) targets.push_back(p);
    } else if (index_ >= 0) {
        targets.push_back(PathAt(index_));
    }
    return targets;
}

void Viewer::LoadPreferences()
{
    folderWidth_ = static_cast<float>(std::clamp(ReadSetting(L"Explorer", L"FolderWidth", 224), 160, 600));
    detailsWidth_ = static_cast<float>(std::clamp(ReadSetting(L"Explorer", L"InfoWidth", 248), 200, 700));
    infoFraction_ = std::clamp(ReadSetting(L"Explorer", L"InfoSplit", 600), 100, 900) / 1000.f;
    const std::wstring key = ReadSettingString(L"Browse", L"SortBy");
    sort_.key = key == L"modified" ? SortKey::Modified
                : key == L"size"   ? SortKey::Size
                : key == L"type"   ? SortKey::Type
                                   : SortKey::Name;
    sort_.descending = ReadSetting(L"Browse", L"Descending", 0) != 0;
    loop_ = ReadSetting(L"Browse", L"Loop", 0) != 0;
    wheelDownGoesBack_ = ReadSetting(L"Browse", L"WheelDownGoesBack", 0) != 0;

    exportSize_ = std::clamp(ReadSetting(L"Export", L"Size", 0), 0, kSizeCustom);
    exportQuality_ = std::clamp(ReadSetting(L"Export", L"Quality", 1), 0, static_cast<int>(std::size(kQualityPresets)) - 1);
    const std::wstring custom = ReadSettingString(L"Export", L"Custom");
    if (!custom.empty()) exportCustom_ = custom;
}

void Viewer::ApplySort()
{
    const wchar_t* const names[] = { L"name", L"modified", L"size", L"type" };
    WriteSettingString(L"Browse", L"SortBy", names[static_cast<int>(sort_.key)]);
    WriteSetting(L"Browse", L"Descending", sort_.descending ? 1 : 0);
    ReconcileFolder();  // re-lists in the new order and stays on the same image
    EnsureCurrentVisible();
    RequestThumbs();
    Invalidate();
}

void Viewer::OpenEditor()
{
    LeaveCurrent();  // Edit mode sees the rotation the user made here
    wchar_t module[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    const std::wstring editor = JoinPath(DirOf(module), L"VeloEdit.exe");
    if (GetFileAttributesW(editor.c_str()) == INVALID_FILE_ATTRIBUTES) {
        ShowToast(L"Edit mode is missing: VeloEdit.exe isn't next to Velo. Reinstalling Velo puts it back.");
        return;
    }
    const auto targets = Targets();
    if (targets.empty()) return;
    for (const auto& path : targets) WaitUntilSaved(path);
    const std::wstring list = targets.size() > 1 ? WritePathList(targets) : L"";
    if (targets.size() > 1 && list.empty()) { ShowToast(L"Couldn't prepare the selected images for editing."); return; }
    std::wstring commandLine = L"\"" + editor + L"\" " +
        (list.empty() ? L"\"" + targets.front() + L"\"" : L"--batch \"" + list + L"\"");
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(editor.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        if (!list.empty()) DeleteFileW(list.c_str());
        ShowToast(L"Couldn't open Edit mode. " + SystemMessage(HRESULT_FROM_WIN32(GetLastError())));
    }
}

void Viewer::StartRename()
{
    LeaveCurrent();  // save a rotation under the current name first
    renameTargets_ = Targets();
    if (renameTargets_.empty()) return;
    renamePath_ = renameTargets_.front();
    EnsureField(false);
    if (!field_) return;
    const std::wstring name = renameTargets_.size() > 1 ? L"Photo {n}" : FileNameOf(renamePath_);
    SetWindowTextW(field_, name.c_str());
    OpenDialog(Dialog::Rename);
    // Like File Explorer: select the name, not the extension.
    const size_t dot = name.find_last_of(L'.');
    SendMessageW(field_, EM_SETSEL, 0, dot == std::wstring::npos || dot == 0 ? -1 : static_cast<LPARAM>(dot));
}

void Viewer::ConfirmRename()
{
    if (renameTargets_.size() > 1) {
        std::vector<RenamePair> plan;
        if (!PlanBatchRename(renameTargets_, FieldText(), plan, dialogError_)) { Invalidate(); return; }
        for (const auto& item : plan) {
            if (GetFileAttributesW(item.from.c_str()) == INVALID_FILE_ATTRIBUTES) {
                dialogError_ = L"A selected image is no longer available. Refresh the folder and try again.";
                Invalidate();
                return;
            }
            WaitUntilSaved(item.from);
        }
        size_t completed = 0;
        DWORD error = ERROR_SUCCESS;
        for (const auto& item : plan) {
            if (item.from == item.to) { ++completed; continue; }
            for (int attempt = 0; attempt < 10; ++attempt) {
                if (MoveFileExW(item.from.c_str(), item.to.c_str(), 0)) { error = ERROR_SUCCESS; break; }
                error = GetLastError();
                if (error != ERROR_SHARING_VIOLATION) break;
                Sleep(50);
            }
            if (error != ERROR_SUCCESS) break;
            ++completed;
        }
        CloseDialog();
        for (size_t i = 0; i < completed; ++i)
            if (plan[i].from != plan[i].to) ApplyRename(plan[i].from, plan[i].to, false);
        ReconcileFolder();
        SelectionChanged();
        ShowToast(L"Renamed " + std::to_wstring(completed) + L" of " + std::to_wstring(plan.size()) + L" images." +
                  (error ? L" Stopped: " + SystemMessage(HRESULT_FROM_WIN32(error)) : L""));
        return;
    }
    std::wstring name = FieldText();
    while (!name.empty() && name.front() == L' ') name.erase(name.begin());
    const std::wstring oldName = FileNameOf(renamePath_);
    auto fail = [&](const std::wstring& message) {
        dialogError_ = message;
        Invalidate();
    };
    if (name.empty()) return fail(L"Type a name for the file.");
    if (name == oldName) return CloseDialog();
    if (name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; }))
        return fail(L"A file name can't contain any of these: \\ / : * ? \" < > |");
    if (name.back() == L'.' || name.back() == L' ') return fail(L"A file name can't end with a period or a space.");
    {
        const std::wstring stem = Upper(name.substr(0, name.find(L'.')));
        static const wchar_t* const reserved[] = { L"CON", L"PRN", L"AUX", L"NUL" };
        bool isReserved = std::any_of(std::begin(reserved), std::end(reserved), [&](const wchar_t* r) { return stem == r; });
        if (stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) && stem[3] >= L'1' && stem[3] <= L'9')
            isReserved = true;
        if (isReserved) return fail(L"Windows reserves that name. Try another one.");
    }
    if (!IsSupportedImage(name))
        return fail(L"Keep an image extension, such as ." + LowerExt(oldName) + L". Renaming doesn't convert the image.");

    const std::wstring target = JoinPath(DirOf(renamePath_), name);
    if (!SamePath(target, renamePath_) && GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES)
        return fail(L"There's already a file called " + name + L" here.");

    WaitUntilSaved(renamePath_);
    DWORD error = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MoveFileExW(renamePath_.c_str(), target.c_str(), 0)) {
            error = ERROR_SUCCESS;
            break;
        }
        error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION) break;
        Sleep(50);  // a thumbnail may be reading it for a moment
    }
    if (error == ERROR_SHARING_VIOLATION) return fail(L"Another program is using this file. Close it, then try again.");
    if (error == ERROR_ACCESS_DENIED) return fail(L"Velo doesn't have permission to rename this file.");
    if (error == ERROR_FILE_NOT_FOUND) return fail(L"The file isn't there any more.");
    if (error != ERROR_SUCCESS) return fail(SystemMessage(HRESULT_FROM_WIN32(error)));

    const std::wstring from = renamePath_;
    CloseDialog();
    ApplyRename(from, target);
    ShowToast(L"Renamed to " + name);
}

void Viewer::ApplyRename(const std::wstring& from, const std::wstring& to, bool reconcile)
{
    // Keep decoded pictures and thumbnails, under the new name.
    std::vector<std::pair<std::wstring, Entry>> moved;
    for (auto it = cache_.begin(); it != cache_.end();) {
        if (!SamePath(it->second.path, from)) {
            ++it;
            continue;
        }
        Entry e = std::move(it->second);
        e.path = to;
        const std::wstring key = KeyFor(to, e.page);
        if (shownKey_ == it->first) shownKey_ = key;
        moved.emplace_back(key, std::move(e));
        it = cache_.erase(it);
    }
    for (auto& [key, e] : moved) cache_[key] = std::move(e);
    if (index_ >= 0 && SamePath(PathAt(index_), from)) currentKey_ = KeyFor(to, page_);
    for (auto it = thumbCache_.begin(); it != thumbCache_.end(); ++it) {
        if (!SamePath(it->first, from)) continue;
        Thumb t = std::move(it->second);
        thumbCache_.erase(it);
        thumbCache_[to] = std::move(t);
        break;
    }
    if (favorites_.Contains(from)) {
        favorites_.Remove(from);
        favorites_.Set(to, true);
        libRowsDirty_ = true;
    }
    for (auto it = selected_.begin(); it != selected_.end(); ++it) {
        if (!SamePath(*it, from)) continue;
        selected_.erase(it);
        selected_.insert(to);
        break;
    }
    std::vector<std::wstring> items = items_;
    for (auto& p : items)
        if (SamePath(p, from)) p = to;
    SetItems(std::move(items));
    if (reconcile) ReconcileFolder();  // puts the new name in its sorted place and stays on it
    EnsureCurrentVisible();
    RequestThumbs();
    UpdateTitle();
    Invalidate();
}

void Viewer::StartExport()
{
    exportTargets_ = Targets();
    // A rotation that can't be saved to the file still belongs in the copy.
    exportExtra_ = {};
    if (Entry* e = Current(); e && e->bitmap) {
        const std::wstring ext = LowerExt(e->path);
        const bool savesRotation = ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif" || ext == L"tif" ||
                                   ext == L"tiff" || ext == L"png" || ext == L"bmp";
        if (!savesRotation) exportExtra_ = e->fileOrient.Inverse().Then(e->orient);
    }
    LeaveCurrent();
    const int remembered = ReadSetting(L"Export", L"Format", -1);
    if (remembered >= 0 && remembered <= 2) {
        exportFormat_ = static_cast<ExportFormat>(remembered);
    } else {
        const std::wstring ext = LowerExt(exportTargets_.front());
        exportFormat_ = ext == L"png" ? ExportFormat::Png : (ext == L"tif" || ext == L"tiff") ? ExportFormat::Tiff
                                                                                              : ExportFormat::Jpeg;
    }
    OpenDialog(Dialog::Export);
}

void Viewer::ConfirmExport()
{
    if (exporter_.Busy()) {
        dialogError_ = L"Velo is still saving the last export. Try again in a moment.";
        Invalidate();
        return;
    }
    UINT longEdge = 0;
    if (exportSize_ == kSizeCustom) {
        exportCustom_ = FieldText();
        const int value = _wtoi(exportCustom_.c_str());
        if (value < 16 || value > 30000) {
            dialogError_ = L"Enter a size from 16 to 30000 pixels.";
            Invalidate();
            if (field_) SetFocus(field_);
            return;
        }
        longEdge = static_cast<UINT>(value);
    } else {
        longEdge = kSizePresets[exportSize_];
    }
    const ExportOptions options{ exportFormat_, longEdge, kQualityPresets[exportQuality_] };
    WriteSetting(L"Export", L"Format", static_cast<int>(exportFormat_));
    WriteSetting(L"Export", L"Size", exportSize_);
    WriteSetting(L"Export", L"Quality", exportQuality_);
    WriteSettingString(L"Export", L"Custom", exportCustom_);

    const std::vector<std::wstring> sources = exportTargets_;
    const std::wstring currentPath = index_ >= 0 ? PathAt(index_) : L"";
    CloseDialog();

    const std::wstring ext = ExportExtension(options.format);
    const std::wstring suffix = longEdge ? L"-" + std::to_wstring(longEdge) : L" copy";
    auto stemOf = [](const std::wstring& path) {
        const std::wstring name = FileNameOf(path);
        const size_t dot = name.find_last_of(L'.');
        return dot == std::wstring::npos ? name : name.substr(0, dot);
    };
    const wchar_t* filterName = options.format == ExportFormat::Png    ? L"PNG image"
                                : options.format == ExportFormat::Tiff ? L"TIFF image"
                                                                       : L"JPEG image";
    const std::wstring filterSpec = L"*." + ext;

    std::vector<ExportItem> items;
    if (sources.size() == 1) {
        ComPtr<IFileSaveDialog> save;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&save)))) return;
        const COMDLG_FILTERSPEC filter{ filterName, filterSpec.c_str() };
        save->SetFileTypes(1, &filter);
        save->SetDefaultExtension(ext.c_str());
        save->SetTitle(L"Save a copy");
        save->SetFileName((stemOf(sources[0]) + suffix).c_str());
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(DirOf(sources[0]).c_str(), nullptr, IID_PPV_ARGS(&folder))))
            save->SetFolder(folder.Get());
        FILEOPENDIALOGOPTIONS flags = 0;
        save->GetOptions(&flags);
        save->SetOptions(flags | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM | FOS_STRICTFILETYPES | FOS_NOREADONLYRETURN);
        ComPtr<IShellItem> result;
        PWSTR chosen = nullptr;
        if (FAILED(save->Show(hwnd_)) || FAILED(save->GetResult(&result)) ||
            FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen)))
            return;
        const std::wstring target = chosen;
        CoTaskMemFree(chosen);
        if (SamePath(target, sources[0])) {
            ShowToast(L"Velo doesn't replace the original. Choose another name for the copy.");
            return;
        }
        const bool current = SamePath(sources[0], currentPath);
        items.push_back({ sources[0], current ? page_ : 0u, current ? exportExtra_ : Orient{}, target });
    } else {
        ComPtr<IFileOpenDialog> pick;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pick)))) return;
        FILEOPENDIALOGOPTIONS flags = 0;
        pick->GetOptions(&flags);
        pick->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        pick->SetTitle((L"Choose a folder for " + std::to_wstring(sources.size()) + L" copies").c_str());
        pick->SetOkButtonLabel(L"Export here");
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(DirOf(sources[0]).c_str(), nullptr, IID_PPV_ARGS(&folder))))
            pick->SetFolder(folder.Get());
        ComPtr<IShellItem> result;
        PWSTR chosen = nullptr;
        if (FAILED(pick->Show(hwnd_)) || FAILED(pick->GetResult(&result)) ||
            FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen)))
            return;
        const std::wstring dir = chosen;
        CoTaskMemFree(chosen);
        // Never overwrite: number any name that's taken, by a file or by another copy.
        std::set<std::wstring> planned;
        for (const auto& source : sources) {
            const std::wstring base = stemOf(source) + (SamePath(DirOf(source), dir) ? suffix : L"");
            std::wstring target = JoinPath(dir, base + L"." + ext);
            for (int n = 2; GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES || planned.count(ToLower(target));
                 ++n)
                target = JoinPath(dir, base + L" (" + std::to_wstring(n) + L")." + ext);
            planned.insert(ToLower(target));
            const bool current = SamePath(source, currentPath);
            items.push_back({ source, current ? page_ : 0u, current ? exportExtra_ : Orient{}, target });
        }
    }
    const size_t count = items.size();
    exporter_.Start(hwnd_, std::move(items), options);
    ShowToast(count == 1 ? L"Saving a copy\x2026" : L"Exporting " + std::to_wstring(count) + L" images\x2026");
}

void Viewer::OnExportDone()
{
    const ExportResult r = exporter_.TakeResult();
    if (printing_) {
        printing_ = false;
        if (r.written.size() != r.total) {
            ShowToast(L"Couldn't prepare " + r.failedName + L" for printing. " + r.error);
            return;
        }
        const HRESULT hr = PrintImages(std::exchange(printQueue_, {}));
        if (FAILED(hr)) ShowToast(L"Couldn't open Print Pictures. " + SystemMessage(hr));
        return;
    }
    std::wstring message;
    if (!r.written.empty() && r.written.size() == r.total) {
        message = r.total == 1 ? L"Saved " + FileNameOf(r.written[0])
                               : L"Exported " + std::to_wstring(r.total) + L" images to " +
                                     FileNameOf(DirOf(r.written[0]));
    } else if (r.written.empty()) {
        message = L"Couldn't export " + r.failedName + L". " + r.error;
    } else {
        message = L"Exported " + std::to_wstring(r.written.size()) + L" of " + std::to_wstring(r.total) +
                  L" images. Couldn't export " + r.failedName + L". " + r.error;
    }
    ShowToast(message);
}

void Viewer::PrintTargets()
{
    if (exporter_.Busy()) {
        ShowToast(L"Velo is still saving an export. Try again in a moment.");
        return;
    }
    const std::vector<std::wstring> targets = Targets();
    // An unsaved rotation (formats Velo can't rotate in place) still belongs on paper.
    Orient extra;
    if (Entry* e = Current(); e && e->bitmap) extra = e->fileOrient.Inverse().Then(e->orient);
    const std::wstring currentPath = PathAt(index_);
    LeaveCurrent();  // print what's on screen, rotation included

    // Print Pictures follows the orientation tag, so saved rotations print as
    // shown. A rotation Velo couldn't save (WebP, HEIC, ...) gets an upright copy.
    wchar_t tempRoot[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempRoot);
    const std::wstring tempDir = JoinPath(tempRoot, L"Velo Print");
    CreateDirectoryW(tempDir.c_str(), nullptr);
    {
        // Copies from earlier prints, once the print dialog is surely done with them.
        WIN32_FIND_DATAW data;
        HANDLE find = FindFirstFileW(JoinPath(tempDir, L"*").c_str(), &data);
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const auto ticks = [](const FILETIME& t) { return (static_cast<int64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    ticks(now) - ticks(data.ftLastWriteTime) > 6LL * 3600 * 10000000)
                    DeleteFileW(JoinPath(tempDir, data.cFileName).c_str());
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    }

    std::vector<std::wstring> files;
    std::vector<ExportItem> copies;
    for (const auto& path : targets) {
        WaitUntilSaved(path);
        const bool current = SamePath(path, currentPath);
        const std::wstring ext = LowerExt(path);
        const bool savesRotation = ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif" ||
                                   ext == L"tif" || ext == L"tiff" || ext == L"png" || ext == L"bmp";
        const Orient unsaved = current && !savesRotation ? extra : Orient{};
        if (unsaved == Orient{}) {
            files.push_back(path);
            continue;
        }
        std::wstring stem = FileNameOf(path);
        stem = stem.substr(0, stem.find_last_of(L'.'));
        std::wstring target = JoinPath(tempDir, stem + L".jpg");
        for (int n = 2; GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
            target = JoinPath(tempDir, stem + L" (" + std::to_wstring(n) + L").jpg");
        copies.push_back({ path, current ? page_ : 0u, unsaved, target });
        files.push_back(target);
    }
    if (copies.empty()) {
        const HRESULT hr = PrintImages(files);
        if (FAILED(hr)) ShowToast(L"Couldn't open Print Pictures. " + SystemMessage(hr));
        return;
    }
    printing_ = true;
    printQueue_ = std::move(files);
    exporter_.Start(hwnd_, std::move(copies), { ExportFormat::Jpeg, 0, 95 });
    ShowToast(L"Preparing to print\x2026");
}

// ---------------------------------------------------------------------------
// Default app

void Viewer::StartAssociationCheck(bool registerFirst)
{
    if (assocChecking_ || !installedCopy_) return;
    assocChecking_ = true;
    const HWND hwnd = hwnd_;
    std::thread([hwnd, registerFirst] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        if (registerFirst) Sleep(1500);  // stay out of the way of the first image
        if (!IsInstalledCopy()) return;  // development build: leave file types alone
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (registerFirst) RegisterVelo();
        auto* missing = new std::vector<std::wstring>(ExtensionsNotUsingVelo());
        CoUninitialize();
        if (!PostMessageW(hwnd, WM_APP_ASSOC_CHECKED, 0, reinterpret_cast<LPARAM>(missing))) delete missing;
    }).detach();
}

void Viewer::OnAssociationsChecked(std::vector<std::wstring> missing)
{
    assocChecking_ = false;
    assocKnown_ = true;
    assocMissing_ = missing;
    if (dialog_ == Dialog::Settings) Invalidate();
    const bool wasAsking = bannerVisible_ || awaitingSettings_;
    if (missing.empty()) {
        if (wasAsking) ShowToast(L"Velo is now your default image viewer.");
        awaitingSettings_ = false;
        SetBannerVisible(false);
        return;
    }
    const size_t total = SupportedExtensions().size();
    bannerText_ = missing.size() == total
                      ? L"Velo isn't your default image viewer yet."
                      : L"Velo isn't the default app for " + DescribeImageTypes(missing) + L".";
    const bool ask = !bannerDismissed_ && ReadSetting(L"Associations", L"DontAsk", 0) == 0;
    SetBannerVisible(ask || (awaitingSettings_ && bannerVisible_));
}

void Viewer::SetBannerVisible(bool visible)
{
    if (bannerVisible_ == visible) return;
    bannerVisible_ = visible;
    if (!visible && (hot_ == Hot::BannerSet || hot_ == Hot::BannerLater || hot_ == Hot::BannerNever))
        hot_ = Hot::None;
    StartAnimation();
    Invalidate();
}

// ---------------------------------------------------------------------------
// Benchmark: Velo.exe --benchmark <file> <image>
// Records time to window, time to the first image on screen, the first decode,
// and how long a step to an already-prefetched image takes. Then exits.

void Viewer::BenchmarkAfterPresent()
{
    if (benchStage_ == 1 && ShowingCurrent()) {
        benchFirstMs_ = MsSinceProcessStart();
        benchStage_ = 2;
        BenchmarkCheckPrefetch();
    } else if (benchStage_ == 3 && ShowingCurrent()) {
        const double nextMs = QpcMs() - benchStepStart_;
        Entry* e = Current();
        FILE* f = nullptr;
        if (_wfopen_s(&f, benchmarkFile_.c_str(), L"a") == 0 && f) {
            fwprintf(f, L"window_ms=%.1f first_image_ms=%.1f first_decode_ms=%.1f next_prefetched_ms=%.1f size=%ux%u\n",
                     benchWindowMs_, benchFirstMs_, benchDecodeMs_, nextMs, e ? e->storedW : 0, e ? e->storedH : 0);
            fclose(f);
        }
        benchStage_ = 4;
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
    }
}

void Viewer::BenchmarkCheckPrefetch()
{
    if (benchStage_ != 2) return;
    if (index_ + 1 >= static_cast<int>(items_.size())) {
        benchStepStart_ = QpcMs();
        benchStage_ = 3;  // nothing to step to; record the step as zero
        Invalidate();
        return;
    }
    Entry* next = Find(KeyFor(PathAt(index_ + 1), 0));
    if (!next || !next->bitmap) return;  // wait for the prefetch
    benchStepStart_ = QpcMs();
    benchStage_ = 3;
    Step(+1);
}

}  // namespace

int RunViewer(HINSTANCE instance, const ViewerOptions& options, int showCommand)
{
    Viewer viewer;
    return viewer.Run(instance, options, showCommand);
}
