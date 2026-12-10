#include "editor.h"

#include "decoder.h"
#include "exporter.h"
#include "fileops.h"
#include "folder.h"
#include "dropfiles.h"
#include "inspection.h"
#include "geometry.h"
#include "glass.h"
#include "settings.h"

#include <d2d1effects_2.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <chrono>
#include <cmath>
#include <thread>

namespace {

using namespace glass;
using Clock = std::chrono::steady_clock;

// Layout, in DIPs.
constexpr float kInset = 10.f;
constexpr float kBarHeight = 40.f;
constexpr float kBarRadius = 12.f;
constexpr float kVeloWidth = 96.f;
constexpr float kCaptionWidth = 42.f;
constexpr float kRailWidth = 272.f;
constexpr float kToolSize = 40.f;
constexpr float kSliderRow = 46.f;
constexpr float kMenuWidth = 250.f;

constexpr UINT_PTR kTimerAnim = 1;
constexpr auto kToastTime = std::chrono::milliseconds(3500);

struct SliderSpec {
    const wchar_t* name;
    float min, max;
    int decimals;
    const wchar_t* unit;
};
// Exposure is in stops; the others are -100 to 100.
const SliderSpec kSliders[kAdjustCount] = {
    { L"Exposure", -2.f, 2.f, 2, L"" },    { L"Contrast", -100.f, 100.f, 0, L"" },
    { L"Highlights", -100.f, 100.f, 0, L"" }, { L"Shadows", -100.f, 100.f, 0, L"" },
    { L"Temperature", -100.f, 100.f, 0, L"" }, { L"Tint", -100.f, 100.f, 0, L"" },
    { L"Saturation", -100.f, 100.f, 0, L"" },
};
constexpr int kLightCount = 4;  // the first four sliders are "Light"; the rest "Color"
const SliderSpec kStraighten = { L"Straighten", -45.f, 45.f, 1, L"\x00B0" };

const UINT kSizes[] = { 0, 3840, 2560, 1920, 1280 };
const wchar_t* const kSizeNames[] = { L"Original", L"3840", L"2560", L"1920", L"1280" };
const wchar_t* const kAspectNames[kAspectCount] = { L"Free", L"Original", L"1:1", L"4:3", L"3:2", L"16:9" };
const wchar_t* const kChannelNames[] = { L"Color", L"R", L"G", L"B", L"A" };

enum Id : int {
    kIdNone = 0, kIdVelo, kIdMin, kIdMax, kIdClose, kIdExplorer,
    kIdChannel = 10,
    kIdUndo = 20, kIdRedo, kIdCompare, kIdSave,
    kIdTool = 30,
    kIdResetLight = 40, kIdResetColor, kIdResetCrop, kIdDone, kIdRotateLeft, kIdRotateRight, kIdFlip,
    kIdSlider = 50, kIdStraighten = 60, kIdAspect = 70, kIdSize = 80,
    kIdZoomOut = 90, kIdZoom, kIdZoomIn,
    kIdMenu = 100,
    kIdClipping = 130, kIdOutputFormat = 140, kIdQuality = 150,
    kIdPromptSave = 120, kIdPromptDiscard, kIdPromptCancel,
};

enum MenuCmd : int { kMenuSave, kMenuSaveAs, kMenuRevert, kMenuOpen, kMenuClose, kMenuCount };
struct MenuEntry {
    const wchar_t* glyph;
    const wchar_t* label;
    const wchar_t* shortcut;
    bool separatorBefore;
};
const MenuEntry kMenu[kMenuCount] = {
    { L"\xE74E", L"Save copy", L"Ctrl+S", false },
    { L"\xE792", L"Save as\x2026", L"Ctrl+Shift+S", false },
    { L"\xE7A7", L"Revert to original", L"", true },
    { L"\xE8E5", L"Open\x2026", L"Ctrl+O", true },
    { L"\xE8BB", L"Close Edit mode", L"", false },
};

enum class K {
    Bar, Panel, Group, Scrim, Velo, Name, Caption, Text, Muted, Error, Title, Section, Link, Button, Primary, Icon, Seg,
    Chip, Slider, MenuItem, Separator, Histogram,
};

struct Item {
    K kind;
    D2D1_RECT_F r{};
    int id = kIdNone;
    std::wstring text;
    const wchar_t* glyph = nullptr;
    bool on = false;
    bool enabled = true;
    float value = 0, min = 0, max = 0;
    std::wstring detail;  // slider value, shortcut, or the file name in the bar
};

bool Interactive(K k)
{
    switch (k) {
    case K::Velo: case K::Caption: case K::Link: case K::Button: case K::Primary: case K::Icon: case K::Seg: case K::Chip:
    case K::Slider: case K::MenuItem: return true;
    default: return false;
    }
}

enum class Tool { Adjust, Crop, Resize, Inspect, Export };

// Crop handles: edges as bits, or the whole box.
constexpr int kLeft = 1, kTop = 2, kRight = 4, kBottom = 8, kMove = 16;

std::wstring FormatValue(float v, int decimals, const wchar_t* unit)
{
    wchar_t buffer[32];
    if (decimals == 0) swprintf_s(buffer, L"%d", static_cast<int>(std::lround(v)));
    else swprintf_s(buffer, L"%.*f", decimals, std::fabs(v) < 0.5f * std::pow(10.f, -decimals) ? 0.f : v);
    std::wstring s = buffer;
    if (!s.empty() && s[0] == L'-') s[0] = L'\x2212';  // a real minus sign
    else if (s.find_first_not_of(L"0.") != std::wstring::npos) s = L"+" + s;
    return s + unit;
}

float Snap(float v, const SliderSpec& spec)
{
    const float range = spec.max - spec.min;
    if (std::fabs(v) < range * 0.015f) return 0.f;  // easy to land back on zero
    const float step = std::pow(10.f, -static_cast<float>(spec.decimals));
    return std::clamp(std::round(v / step) * step, spec.min, spec.max);
}

class Editor {
public:
    int Run(HINSTANCE instance, const std::wstring& path, int show, const std::vector<std::wstring>& batch);

private:
    static LRESULT CALLBACK Thunk(HWND, UINT, WPARAM, LPARAM);
    LRESULT Proc(UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HitTest(LPARAM lp);
    void OnMouseMove(LPARAM lp);
    void OnButtonDown(LPARAM lp, bool doubleClick);
    void OnButtonUp(LPARAM lp);
    void OnWheel(WPARAM wp, LPARAM lp);
    bool OnKey(WPARAM key, bool down, LPARAM lp);
    void Click(int id);

    // Interface
    std::vector<Item> BuildUi();
    int ItemAt(const std::vector<Item>& items, D2D1_POINT_2F p) const;
    void Render();
    void DrawScene();
    void DrawItem(const Item& item, bool hot, bool pressed);
    void DrawToast();
    void Invalidate() { InvalidateRect(hwnd_, nullptr, FALSE); }
    void ShowToast(const std::wstring& text);
    void StartAnimation();
    void Animate();
    void SetMenuOpen(bool open);
    void UpdateTitle();
    void LoadPlacement(int show);
    void SavePlacement();

    // Image
    void Load(const std::wstring& path);
    void OnDecoded();
    void CreateEffects();
    void CreateBitmaps();
    ComPtr<ID2D1Image> Graph(ID2D1Bitmap1* source, const Adjust& adjust, int channel);

    // Geometry and view
    const EditState& Shown() const { return compare_ ? original_ : state_; }
    Orient Total(const EditState& s) const { return base_.Then(s.orient); }
    D2D1_SIZE_F OrientedSize(const EditState& s) const { return geo::Oriented(w_, h_, Total(s)); }
    Box Crop(const EditState& s) const;
    D2D1_RECT_F CropArea();
    void CropMapping(float& k, D2D1_POINT_2F& center);
    float FitK();
    float ViewK() { return fit_ ? FitK() : k_; }
    void ZoomBy(float factor, D2D1_POINT_2F anchor);
    void ZoomTo(float k, D2D1_POINT_2F anchor);
    void ClampPan();
    D2D1_RECT_F CropScreenRect();  // crop tool: the crop box on screen
    int CropHandleAt(D2D1_POINT_2F p);
    void DragCrop(D2D1_POINT_2F p);

    // Edits
    void Apply(const EditState& next);  // a discrete change, with undo
    void BeginContinuous() { before_ = state_; }
    void EndContinuous();
    void Undo();
    void Redo();
    void Rotate(bool clockwise);
    void Flip();
    void SetAspect(Aspect aspect);
    void SetAngle(EditState& s, float angle, const EditState& base);
    void SetTool(Tool tool);
    bool Dirty() const { return loaded() && !(state_ == saved_); }
    bool loaded() const { return static_cast<bool>(full_); }

    // Saving
    void Save(bool chooseName);
    void SaveOne(bool chooseName);
    void StartBatch(bool chooseFolder);
    void FinishBatchImage(HRESULT hr);
    bool RenderOutput(std::vector<uint16_t>& pixels, UINT& w, UINT& h, std::wstring& error, UINT inspectionEdge = 0);
    void RefreshInspection();
    std::wstring DefaultTarget(ExportFormat& format) const;
    void OnSaved(HRESULT hr);
    void RequestClose();
    void ShowOpenDialog();
    bool OpenDropped(const std::vector<std::wstring>& paths);

    HWND hwnd_ = nullptr;
    Surface ui_;
    Decoder decoder_;

    std::wstring path_;
    std::wstring error_;
    bool loading_ = false;
    ImageInspection inspection_;
    EditState inspectionState_{};
    bool inspectionValid_ = false, showClipping_ = false;
    ComPtr<ID2D1Bitmap1> clippingBitmap_;
    int outputFormat_ = -1, outputQuality_ = 92;
    std::vector<uint16_t> pixels_;  // kept to rebuild bitmaps after a lost device
    UINT w_ = 0, h_ = 0;           // stored size
    Orient base_;                  // the file's orientation
    bool hasAlpha_ = false;
    ComPtr<ID2D1Bitmap1> full_, preview_;
    float previewScale_ = 1.f;     // preview pixels per image pixel
    ComPtr<ID2D1Effect> dpiFx_, toLinear_, toSrgb_, exposure_, shadows_, contrast_, temperature_, saturation_, channelFx_;

    EditState state_, before_, saved_, original_;
    std::vector<EditState> undo_, redo_;
    Tool tool_ = Tool::Adjust;
    int channel_ = 0;
    bool compare_ = false;

    bool fit_ = true;
    float k_ = 1.f;                // DIPs per image pixel when not fitted
    D2D1_POINT_2F pan_{};

    // Pointer
    int hot_ = kIdNone;
    int pressed_ = kIdNone;
    int sliderDrag_ = kIdNone;
    D2D1_RECT_F sliderTrack_{};
    int cropDrag_ = 0;
    D2D1_POINT_2F dragStart_{};
    Box dragBox_;
    bool panning_ = false;
    D2D1_POINT_2F panLast_{};
    WPARAM pressedCaption_ = 0;
    bool trackingClient_ = false, trackingNc_ = false;

    bool menuOpen_ = false;
    float menuT_ = 0.f;
    bool prompt_ = false;
    std::wstring toast_;
    float toastAlpha_ = 0.f;
    Clock::time_point toastUntil_{};
    Clock::time_point lastAnim_{};
    bool animating_ = false;

    bool saving_ = false;
    bool closeAfterSave_ = false;
    bool exploreOnClose_ = false;  // the Explorer button: hand the image to Velo's Explorer once closed
    void OpenExplorer();
    EditState savingState_;
    std::wstring saveTarget_;
    std::vector<std::wstring> batchPaths_;
    bool batchActive_ = false, batchRestore_ = false;
    size_t batchIndex_ = 0, batchWritten_ = 0;
    EditState batchRecipe_;
    std::wstring batchFolder_, batchError_;
    std::thread saveThread_;
};

// ---------------------------------------------------------------------------
// Startup

int Editor::Run(HINSTANCE instance, const std::wstring& path, int show, const std::vector<std::wstring>& batch)
{
    batchPaths_ = batch;
    if (FAILED(OleInitialize(nullptr))) return 1;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = Thunk;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), 0));
    wc.lpszClassName = L"VeloEditor";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"Velo Edit", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280,
                            800, nullptr, nullptr, instance, this);
    if (!hwnd_) return 1;
    MakeFrameless(hwnd_);
    EnableFileDrops(hwnd_);
    decoder_.Start(hwnd_, WM_APP_DECODED, 1);
    if (!path.empty()) Load(path);
    if (!ui_.Create(hwnd_)) {
        MessageBoxW(hwnd_, L"Velo couldn't start the graphics device.", L"Velo Edit", MB_ICONERROR);
        return 1;
    }
    CreateEffects();
    LoadPlacement(show);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    OleUninitialize();
    return static_cast<int>(msg.wParam);
}

void Editor::LoadPlacement(int show)
{
    // Edit mode remembers its own window; the first time, it matches Quick View's.
    const wchar_t* section = ReadSetting(L"EditWindow", L"Width", 0) > 0 ? L"EditWindow" : L"Window";
    if (ReadSetting(section, L"Width", 0) > 0) {
        WINDOWPLACEMENT wp{ sizeof(wp) };
        const int left = ReadSetting(section, L"Left", 0), top = ReadSetting(section, L"Top", 0);
        wp.rcNormalPosition = { left, top, left + ReadSetting(section, L"Width", 1280),
                                top + ReadSetting(section, L"Height", 800) };
        wp.showCmd = ReadSetting(section, L"Maximized", 0) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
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
    ShowWindow(hwnd_, show);
}

void Editor::SavePlacement()
{
    WINDOWPLACEMENT wp{ sizeof(wp) };
    GetWindowPlacement(hwnd_, &wp);
    const RECT& r = wp.rcNormalPosition;
    WriteSetting(L"EditWindow", L"Left", r.left);
    WriteSetting(L"EditWindow", L"Top", r.top);
    WriteSetting(L"EditWindow", L"Width", r.right - r.left);
    WriteSetting(L"EditWindow", L"Height", r.bottom - r.top);
    WriteSetting(L"EditWindow", L"Maximized",
                 wp.showCmd == SW_SHOWMAXIMIZED || (wp.flags & WPF_RESTORETOMAXIMIZED) ? 1 : 0);
}

void Editor::UpdateTitle()
{
    std::wstring title = L"Velo Edit";
    if (!path_.empty()) title = (Dirty() ? L"\x2022 " : L"") + FileNameOf(path_) + L" - Velo Edit";
    if (batchPaths_.size() > 1) title += L" / " + std::to_wstring(batchPaths_.size()) + L" selected images";
    if (IsRawImage(path_)) title += L" / RAW (Windows codec)";
    SetWindowTextW(hwnd_, title.c_str());
}

// ---------------------------------------------------------------------------
// Image

void Editor::Load(const std::wstring& path)
{
    path_ = path;
    error_.clear();
    loading_ = true;
    full_.Reset();
    preview_.Reset();
    pixels_.clear();
    inspectionValid_ = false; clippingBitmap_.Reset();
    state_ = saved_ = original_ = EditState{};
    undo_.clear();
    redo_.clear();
    fit_ = true;
    pan_ = {};
    channel_ = 0;
    // Full resolution: editing works on every pixel.
    decoder_.Request({ { path, 0, true, 0xFFFFFFFFu, 0xFFFFFFFFu, false, true } });
    UpdateTitle();
    Invalidate();
}

void Editor::OnDecoded()
{
    for (DecodeResult& r : decoder_.TakeResults()) {
        if (r.path != path_) continue;
        loading_ = false;
        if (FAILED(r.hr)) {
            error_ = r.error;
            continue;
        }
        w_ = r.pixW;
        h_ = r.pixH;
        base_ = r.orient;
        pixels_ = std::move(r.pixels16);
        hasAlpha_ = false;
        for (size_t i = 3; i < pixels_.size(); i += 4)
            if (pixels_[i] != 0xFFFF) {
                hasAlpha_ = true;
                break;
            }
        CreateBitmaps();
    }
    if (loading_ || saving_) return;  // ignore stale decoder notifications
    if (batchActive_) {
        if (!loaded()) { FinishBatchImage(E_FAIL); return; }
        state_ = batchRecipe_;
        SaveOne(false);
        if (!saving_) FinishBatchImage(E_FAIL);
    } else if (batchRestore_) {
        batchRestore_ = false;
        state_ = batchRecipe_;
        if (batchWritten_ == batchPaths_.size()) saved_ = state_;
        ShowToast(L"Saved " + std::to_wstring(batchWritten_) + L" of " + std::to_wstring(batchPaths_.size()) +
                  L" edited copies." + (batchError_.empty() ? L"" : L" Couldn't save " + batchError_ + L"."));
        if (closeAfterSave_ && batchWritten_ == batchPaths_.size()) {
            closeAfterSave_ = false;
            RequestClose();
            return;
        }
        closeAfterSave_ = exploreOnClose_ = false;
    }
    UpdateTitle();
    Invalidate();
}

void Editor::CreateEffects()
{
    ID2D1DeviceContext* dc = ui_.Dc();
    if (!dc) return;
    dc->CreateEffect(CLSID_D2D1DpiCompensation, &dpiFx_);
    if (dpiFx_) dpiFx_->SetValue(D2D1_DPICOMPENSATION_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    dc->CreateEffect(CLSID_D2D1Exposure, &exposure_);
    toLinear_.Reset(); toSrgb_.Reset();
    ComPtr<ID2D1ColorContext> srgb, linear;
    if (SUCCEEDED(dc->CreateColorContext(D2D1_COLOR_SPACE_SRGB, nullptr, 0, &srgb)) &&
        SUCCEEDED(dc->CreateColorContext(D2D1_COLOR_SPACE_SCRGB, nullptr, 0, &linear))) {
        dc->CreateEffect(CLSID_D2D1ColorManagement, &toLinear_);
        dc->CreateEffect(CLSID_D2D1ColorManagement, &toSrgb_);
        if (toLinear_ && toSrgb_) {
            if (FAILED(toLinear_->SetValue(D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, srgb.Get())) ||
                FAILED(toLinear_->SetValue(D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, linear.Get())) ||
                FAILED(toSrgb_->SetValue(D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, linear.Get())) ||
                FAILED(toSrgb_->SetValue(D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, srgb.Get()))) {
                toLinear_.Reset(); toSrgb_.Reset();
            }
        }
    }
    dc->CreateEffect(CLSID_D2D1HighlightsShadows, &shadows_);
    if (shadows_)
        shadows_->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_INPUT_GAMMA, D2D1_HIGHLIGHTSANDSHADOWS_INPUT_GAMMA_SRGB);
    dc->CreateEffect(CLSID_D2D1Contrast, &contrast_);
    dc->CreateEffect(CLSID_D2D1TemperatureTint, &temperature_);
    dc->CreateEffect(CLSID_D2D1Saturation, &saturation_);
    dc->CreateEffect(CLSID_D2D1ColorMatrix, &channelFx_);
}

void Editor::CreateBitmaps()
{
    full_.Reset();
    preview_.Reset();
    inspectionValid_ = false; clippingBitmap_.Reset();
    ID2D1DeviceContext* dc = ui_.Dc();
    if (!dc || pixels_.empty()) return;
    if (!dpiFx_ || !toLinear_ || !toSrgb_ || !exposure_ || !shadows_ || !contrast_ || !temperature_ || !saturation_ || !channelFx_ ||
        !dc->IsBufferPrecisionSupported(D2D1_BUFFER_PRECISION_32BPC_FLOAT)) {
        error_ = L"The graphics device does not support Velo's high-precision editing effects.";
        return;
    }
    const UINT max = ui_.MaxBitmapSize();
    if (w_ > max || h_ > max) {
        error_ = L"This image is larger than Edit mode can open yet (" + std::to_wstring(max) + L" pixels on a side).";
        return;
    }
    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                               D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(w_, h_), pixels_.data(), w_ * 8, props, &full_))) {
        error_ = L"This image is too large to edit on this computer.";
        return;
    }
    // A screen-sized copy keeps sliders fast; it has the same size in DIPs, so
    // every transform and effect treats the two alike.
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    const float screen = static_cast<float>(std::max(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top));
    const float longest = static_cast<float>(std::max(w_, h_));
    preview_ = full_;
    previewScale_ = 1.f;
    if (longest > screen * 1.25f) {
        previewScale_ = screen / longest;
        const UINT pw = std::max(1u, static_cast<UINT>(std::lround(w_ * previewScale_)));
        const UINT ph = std::max(1u, static_cast<UINT>(std::lround(h_ * previewScale_)));
        const float dpiX = 96.f * pw / w_, dpiY = 96.f * ph / h_;
        ComPtr<ID2D1Bitmap1> reduced;
        if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(pw, ph), nullptr, 0,
                                       D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                                               D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_UNORM,
                                                                                 D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                               dpiX, dpiY),
                                       &reduced))) {
            dc->SetTarget(reduced.Get());
            dc->SetDpi(dpiX, dpiY);
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            dc->DrawBitmap(full_.Get(), D2D1::RectF(0, 0, static_cast<float>(w_), static_cast<float>(h_)), 1.f,
                           D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            if (SUCCEEDED(dc->EndDraw())) preview_ = reduced;
            dc->SetTarget(nullptr);
        }
        if (preview_ == full_) previewScale_ = 1.f;
    }
}

ComPtr<ID2D1Image> Editor::Graph(ID2D1Bitmap1* source, const Adjust& a, int channel)
{
    ComPtr<ID2D1Image> current = source;
    auto chain = [&](ID2D1Effect* effect) {
        if (!effect) return;
        effect->SetInput(0, current.Get());
        ComPtr<ID2D1Image> out;
        effect->GetOutput(&out);
        current = out;
    };
    // Effects consume bitmap pixels, while direct drawing honors bitmap DPI.
    // Preserve image-space dimensions for reduced previews and scaled displays.
    if ((a.Any() || channel > 0) && dpiFx_) {
        D2D1_VECTOR_2F dpi;
        source->GetDpi(&dpi.x, &dpi.y);
        dpiFx_->SetValue(D2D1_DPICOMPENSATION_PROP_INPUT_DPI, dpi);
        chain(dpiFx_.Get());
    }
    const float* v = a.values;
    if (v[0] != 0) {
        // Exposure is a gain on linear light: +1 EV doubles light, not encoded sRGB.
        chain(toLinear_.Get());
        exposure_->SetValue(D2D1_EXPOSURE_PROP_EXPOSURE_VALUE, v[0]);
        chain(exposure_.Get());
        chain(toSrgb_.Get());
    }
    if (v[2] != 0 || v[3] != 0) {
        shadows_->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_HIGHLIGHTS, v[2] / 100.f);
        shadows_->SetValue(D2D1_HIGHLIGHTSANDSHADOWS_PROP_SHADOWS, v[3] / 100.f);
        chain(shadows_.Get());
    }
    if (v[1] != 0) {
        contrast_->SetValue(D2D1_CONTRAST_PROP_CONTRAST, v[1] / 100.f);
        chain(contrast_.Get());
    }
    if (v[4] != 0 || v[5] != 0) {
        temperature_->SetValue(D2D1_TEMPERATUREANDTINT_PROP_TEMPERATURE, v[4] / 100.f);
        temperature_->SetValue(D2D1_TEMPERATUREANDTINT_PROP_TINT, v[5] / 100.f);
        chain(temperature_.Get());
    }
    if (v[6] != 0) {
        saturation_->SetValue(D2D1_SATURATION_PROP_SATURATION, 1.f + v[6] / 100.f);
        chain(saturation_.Get());
    }
    if (channel > 0) {
        // One channel as grey: rows are inputs (r, g, b, a, 1), columns outputs.
        D2D1_MATRIX_5X4_F m{};
        const int input = channel - 1;  // 0 r, 1 g, 2 b, 3 a
        m.m[input][0] = m.m[input][1] = m.m[input][2] = 1.f;
        if (input == 3) m.m[4][3] = 1.f;  // alpha view is opaque
        else m.m[3][3] = 1.f;
        channelFx_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, m);
        chain(channelFx_.Get());
    }
    return current;
}

// ---------------------------------------------------------------------------
// Geometry and view

Box Editor::Crop(const EditState& s) const
{
    const D2D1_SIZE_F o = OrientedSize(s);
    return geo::EffectiveCrop(s, o.width, o.height);
}

D2D1_RECT_F Editor::CropArea()
{
    const D2D1_SIZE_F c = ui_.ClientDip();
    return { kInset + kToolSize + 40, kInset + kBarHeight + 40, std::max(kInset + kToolSize + 140, c.width - kRailWidth - 50),
             std::max(kInset + kBarHeight + 140, c.height - 90) };
}

void Editor::CropMapping(float& k, D2D1_POINT_2F& center)
{
    const EditState& s = state_;
    const D2D1_SIZE_F o = OrientedSize(s);
    const float a = s.angle * geo::kPi / 180.f, cs = std::fabs(std::cos(a)), sn = std::fabs(std::sin(a));
    const float bw = cs * o.width + sn * o.height, bh = sn * o.width + cs * o.height;  // straightened bounds
    const D2D1_RECT_F area = CropArea();
    k = std::min((area.right - area.left) / bw, (area.bottom - area.top) / bh);
    center = { (area.left + area.right) / 2, (area.top + area.bottom) / 2 };
}

float Editor::FitK()
{
    const Box crop = Crop(Shown());
    const D2D1_SIZE_F c = ui_.ClientDip();
    if (crop.W() <= 0 || crop.H() <= 0) return 1.f;
    // Never enlarge past one image pixel per screen pixel to fit.
    return std::min({ c.width / crop.W(), c.height / crop.H(), 96.f / ui_.Dpi() });
}

void Editor::ZoomTo(float k, D2D1_POINT_2F anchor)
{
    if (!loaded() || tool_ == Tool::Crop) return;
    const float current = ViewK();
    const float fit = FitK();
    k = std::clamp(k, std::min(fit, 0.05f), 32.f * 96.f / ui_.Dpi());
    const D2D1_SIZE_F c = ui_.ClientDip();
    const D2D1_POINT_2F mid{ c.width / 2, c.height / 2 };
    // Keep the point under the anchor still.
    pan_.x = anchor.x - mid.x - (anchor.x - mid.x - pan_.x) * (k / current);
    pan_.y = anchor.y - mid.y - (anchor.y - mid.y - pan_.y) * (k / current);
    k_ = k;
    fit_ = std::fabs(k - fit) < 1e-5f;
    if (fit_) pan_ = {};
    ClampPan();
    Invalidate();
}

void Editor::ZoomBy(float factor, D2D1_POINT_2F anchor)
{
    const float current = ViewK();
    float k = current * factor;
    const float one = 96.f / ui_.Dpi();
    for (const float stop : { one, FitK() })  // stop at 100% and at fit on the way past
        if ((current < stop - 1e-5f && k > stop + 1e-5f) || (current > stop + 1e-5f && k < stop - 1e-5f)) {
            k = stop;
            break;
        }
    ZoomTo(k, anchor);
}

void Editor::ClampPan()
{
    const Box crop = Crop(Shown());
    const D2D1_SIZE_F c = ui_.ClientDip();
    const float k = ViewK();
    const float spareX = std::max(0.f, (crop.W() * k - c.width) / 2), spareY = std::max(0.f, (crop.H() * k - c.height) / 2);
    pan_.x = std::clamp(pan_.x, -spareX, spareX);
    pan_.y = std::clamp(pan_.y, -spareY, spareY);
}

D2D1_RECT_F Editor::CropScreenRect()
{
    float k;
    D2D1_POINT_2F center;
    CropMapping(k, center);
    const Box crop = Crop(state_);
    return { center.x + crop.l * k, center.y + crop.t * k, center.x + crop.r * k, center.y + crop.b * k };
}

int Editor::CropHandleAt(D2D1_POINT_2F p)
{
    const D2D1_RECT_F r = CropScreenRect();
    const float grab = 12.f;
    if (p.x < r.left - grab || p.x > r.right + grab || p.y < r.top - grab || p.y > r.bottom + grab) return 0;
    int edges = 0;
    if (std::fabs(p.x - r.left) <= grab) edges |= kLeft;
    else if (std::fabs(p.x - r.right) <= grab) edges |= kRight;
    if (std::fabs(p.y - r.top) <= grab) edges |= kTop;
    else if (std::fabs(p.y - r.bottom) <= grab) edges |= kBottom;
    if (edges) return edges;
    return Contains(r, p) ? kMove : 0;
}

void Editor::DragCrop(D2D1_POINT_2F p)
{
    float k;
    D2D1_POINT_2F center;
    CropMapping(k, center);
    const float dx = (p.x - dragStart_.x) / k, dy = (p.y - dragStart_.y) / k;
    const D2D1_SIZE_F o = OrientedSize(state_);
    const Box start = dragBox_;
    Box next = start;
    constexpr float kMin = 16.f;
    if (cropDrag_ == kMove) {
        next = { start.l + dx, start.t + dy, start.r + dx, start.b + dy };
    } else {
        if (cropDrag_ & kLeft) next.l = std::min(start.l + dx, start.r - kMin);
        if (cropDrag_ & kRight) next.r = std::max(start.r + dx, start.l + kMin);
        if (cropDrag_ & kTop) next.t = std::min(start.t + dy, start.b - kMin);
        if (cropDrag_ & kBottom) next.b = std::max(start.b + dy, start.t + kMin);
        if (state_.aspect != Aspect::Free) {
            // Keep the chosen shape, anchored on the opposite side.
            const float ratio = start.W() / start.H();
            const bool horizontal = (cropDrag_ & (kLeft | kRight)) != 0, vertical = (cropDrag_ & (kTop | kBottom)) != 0;
            float w = next.W(), h = next.H();
            if (horizontal && vertical) {
                if (w / h > ratio) h = w / ratio;
                else w = h * ratio;
            } else if (horizontal) {
                h = w / ratio;
            } else {
                w = h * ratio;
            }
            if (cropDrag_ & kLeft) next.l = next.r - w;
            else if (cropDrag_ & kRight) next.r = next.l + w;
            else { next.l = start.Cx() - w / 2; next.r = start.Cx() + w / 2; }
            if (cropDrag_ & kTop) next.t = next.b - h;
            else if (cropDrag_ & kBottom) next.b = next.t + h;
            else { next.t = start.Cy() - h / 2; next.b = start.Cy() + h / 2; }
        }
    }
    if (!geo::Inside(next, o.width, o.height, state_.angle)) {
        // Go as far as the image allows, between the last good box and the wanted one.
        const Box last = state_.crop;
        auto lerp = [&](float t) {
            return Box{ last.l + (next.l - last.l) * t, last.t + (next.t - last.t) * t, last.r + (next.r - last.r) * t,
                        last.b + (next.b - last.b) * t };
        };
        float lo = 0, hi = 1;
        for (int i = 0; i < 16; ++i) {
            const float m = (lo + hi) / 2;
            (geo::Inside(lerp(m), o.width, o.height, state_.angle) ? lo : hi) = m;
        }
        next = lerp(lo);
    }
    state_.crop = next;
    state_.cropped = true;
    Invalidate();
}

// ---------------------------------------------------------------------------
// Edits

void Editor::Apply(const EditState& next)
{
    if (next == state_) return;
    undo_.push_back(state_);
    redo_.clear();
    state_ = next;
    if (fit_) pan_ = {};
    ClampPan();
    UpdateTitle();
    Invalidate();
}

void Editor::EndContinuous()
{
    if (state_ == before_) return;
    undo_.push_back(before_);
    redo_.clear();
    UpdateTitle();
}

void Editor::Undo()
{
    if (undo_.empty()) return;
    redo_.push_back(state_);
    state_ = undo_.back();
    undo_.pop_back();
    ClampPan();
    UpdateTitle();
    Invalidate();
}

void Editor::Redo()
{
    if (redo_.empty()) return;
    undo_.push_back(state_);
    state_ = redo_.back();
    redo_.pop_back();
    ClampPan();
    UpdateTitle();
    Invalidate();
}

void Editor::Rotate(bool clockwise)
{
    if (!loaded()) return;
    EditState s = state_;
    s.orient = s.orient.Then(clockwise ? Orient::RotateCW() : Orient::RotateCCW());
    if (s.cropped) s.crop = clockwise ? geo::TurnCW(s.crop) : geo::TurnCCW(s.crop);
    Apply(s);
}

void Editor::Flip()
{
    if (!loaded()) return;
    EditState s = state_;
    s.orient = s.orient.Then({ -1, 0, 0, 1 });
    s.angle = -s.angle;  // a mirror turns the other way
    if (s.cropped) s.crop = geo::FlipX(s.crop);
    Apply(s);
}

void Editor::SetAspect(Aspect aspect)
{
    EditState s = state_;
    s.aspect = aspect;
    if (aspect != Aspect::Free) {
        const D2D1_SIZE_F o = OrientedSize(s);
        float ratio = geo::AspectRatio(aspect, o.width, o.height);
        const Box current = Crop(s);
        if (aspect != Aspect::Original && current.H() > current.W()) ratio = 1.f / ratio;  // keep a portrait crop portrait
        s.crop = geo::MaxInscribed(ratio, o.width, o.height, s.angle);
        s.cropped = true;
    }
    Apply(s);
}

void Editor::SetAngle(EditState& s, float angle, const EditState& base)
{
    s.angle = angle;
    if (base.cropped) {
        const D2D1_SIZE_F o = OrientedSize(base);
        s.crop = geo::FitInside(base.crop, o.width, o.height, angle);
    }
}

void Editor::SetTool(Tool tool)
{
    if (batchPaths_.size() > 1 && tool == Tool::Crop) {
        ShowToast(L"Crop and straighten one image at a time. Batch sessions apply light, color and resize to all selected images.");
        return;
    }
    tool_ = tool;
    compare_ = false;
    Invalidate();
}

// ---------------------------------------------------------------------------
// Interface layout

std::vector<Item> Editor::BuildUi()
{
    std::vector<Item> v;
    const D2D1_SIZE_F c = ui_.ClientDip();
    auto add = [&](K kind, D2D1_RECT_F r, int id = kIdNone, std::wstring text = L"") -> Item& {
        v.push_back({ kind, r, id, std::move(text) });
        return v.back();
    };
    const bool ready = loaded() && !batchActive_ && !batchRestore_;

    // Top bar.
    const D2D1_RECT_F bar{ kInset, kInset, std::max(kInset + 420, c.width - kInset), kInset + kBarHeight };
    const float mid = (bar.top + bar.bottom) / 2;
    add(K::Bar, bar);
    add(K::Velo, { bar.left + 5, bar.top + 5, bar.left + 5 + kVeloWidth, bar.bottom - 5 }, kIdVelo).on = menuOpen_;
    for (int i = 0; i < 3; ++i) {
        const float left = bar.right - 4 - 3 * kCaptionWidth + i * kCaptionWidth;
        Item& cap = add(K::Caption, { left, bar.top + 4, left + kCaptionWidth, bar.bottom - 4 }, kIdMin + i);
        cap.glyph = CaptionGlyph(i, IsZoomed(hwnd_) != 0);
    }
    float x = bar.right - 4 - 3 * kCaptionWidth - 12;
    auto rightButton = [&](K kind, int id, const wchar_t* glyph, const std::wstring& text, bool enabled, bool on = false) {
        const float w = (text.empty() ? 0 : ui_.Measure(text, ui_.ui.Get()) + 26) + (glyph ? (text.empty() ? 32 : 20) : 0);
        Item& item = add(kind, { x - w, mid - 15, x, mid + 15 }, id, text);
        item.glyph = glyph;
        item.enabled = enabled;
        item.on = on;
        x -= w + 6;
    };
    rightButton(K::Primary, kIdSave, nullptr, batchPaths_.size() > 1 ? L"Save " + std::to_wstring(batchPaths_.size()) + L" copies" : L"Save copy", ready && !saving_);
    rightButton(K::Button, kIdCompare, L"\xE7B3", L"Compare", ready && tool_ != Tool::Crop, compare_);
    rightButton(K::Button, kIdRedo, L"\xE7A6", L"", !redo_.empty());
    rightButton(K::Button, kIdUndo, L"\xE7A7", L"Undo", !undo_.empty());
    x -= 8;
    // Up a level, to the full Explorer and its folders.
    rightButton(K::Button, kIdExplorer, L"\xE8F1", L"Explorer", !path_.empty() && !batchActive_ && !batchRestore_);
    x -= 8;
    // Channel view.
    float segWidth = 0;
    for (const wchar_t* name : kChannelNames) segWidth += ui_.Measure(name, ui_.ui.Get()) + 20;
    const D2D1_RECT_F group{ x - segWidth - 4, mid - 15, x, mid + 15 };
    add(K::Group, group);
    float sx = group.left + 2;
    for (int i = 0; i < 5; ++i) {
        const float w = ui_.Measure(kChannelNames[i], ui_.ui.Get()) + 20;
        Item& seg = add(K::Seg, { sx, group.top + 2, sx + w, group.bottom - 2 }, kIdChannel + i, kChannelNames[i]);
        seg.on = channel_ == i;
        seg.enabled = ready && (i != 4 || hasAlpha_);
        sx += w;
    }
    const float separator = bar.left + 5 + kVeloWidth + 10;
    Item& name = add(K::Name, { separator + 13, bar.top, group.left - 16, bar.bottom }, kIdNone, L"Quick edit  /  ");
    name.detail = path_.empty() ? L"" : FileNameOf(path_);

    if (ready) {
        // Tool switcher, floating on the left.
        const float toolsHeight = 5 * kToolSize + 4 * 4 + 12;
        const D2D1_RECT_F tools{ kInset, (c.height - toolsHeight) / 2, kInset + kToolSize + 12,
                                 (c.height + toolsHeight) / 2 };
        add(K::Panel, tools);
        const wchar_t* glyphs[] = { L"\xE706", L"\xE7A8", L"\xE740", L"\xE9D9", L"\xE74E" };
        for (int i = 0; i < 5; ++i) {
            const float y = tools.top + 6 + i * (kToolSize + 4);
            Item& t = add(K::Icon, { tools.left + 6, y, tools.left + 6 + kToolSize, y + kToolSize }, kIdTool + i);
            t.glyph = glyphs[i];
            t.on = static_cast<int>(tool_) == i;
        }

        // The rail on the right for the chosen tool.
        const float railLeft = c.width - kInset - kRailWidth;
        const size_t panelIndex = v.size();
        add(K::Panel, { railLeft, bar.bottom + 8, c.width - kInset, bar.bottom + 8 });
        const float x0 = railLeft + 16, x1 = c.width - kInset - 16;
        float y = bar.bottom + 8 + 12;
        auto section = [&](const std::wstring& title, int resetId, bool resetEnabled) {
            add(K::Section, { x0, y, x1 - 60, y + 24 }, kIdNone, title);
            if (resetId) {
                Item& reset = add(K::Link, { x1 - 52, y, x1, y + 24 }, resetId, L"RESET");
                reset.enabled = resetEnabled;
            }
            y += 30;
        };
        auto slider = [&](int id, const SliderSpec& spec, float value) {
            Item& s = add(K::Slider, { x0, y, x1, y + kSliderRow - 6 }, id, spec.name);
            s.value = value;
            s.min = spec.min;
            s.max = spec.max;
            s.detail = FormatValue(value, spec.decimals, spec.unit);
            y += kSliderRow;
        };
        auto chips = [&](int base, const wchar_t* const* names, int count, int selected) {
            float cx = x0;
            for (int i = 0; i < count; ++i) {
                const float w = ui_.Measure(names[i], ui_.ui.Get()) + 24;
                if (cx > x0 && cx + w > x1) {
                    cx = x0;
                    y += 36;
                }
                add(K::Chip, { cx, y, cx + w, y + 30 }, base + i, names[i]).on = i == selected;
                cx += w + 6;
            }
            y += 30 + 14;
        };
        auto text = [&](const std::wstring& s, K kind = K::Muted) {
            add(kind, { x0, y, x1, y + 18 }, kIdNone, s);
            y += 22;
        };

        const Adjust& a = state_.adjust;
        switch (tool_) {
        case Tool::Adjust: {
            if (batchPaths_.size() > 1) text(L"Applies to all " + std::to_wstring(batchPaths_.size()) + L" selected images.");
            bool light = false, color = false;
            for (int i = 0; i < kAdjustCount; ++i) (i < kLightCount ? light : color) |= a.values[i] != 0;
            section(L"LIGHT", kIdResetLight, light);
            for (int i = 0; i < kLightCount; ++i) slider(kIdSlider + i, kSliders[i], a.values[i]);
            y += 6;
            section(L"COLOR", kIdResetColor, color);
            for (int i = kLightCount; i < kAdjustCount; ++i) slider(kIdSlider + i, kSliders[i], a.values[i]);
            break;
        }
        case Tool::Crop: {
            const bool changed = state_.cropped || state_.angle != 0 || !(state_.orient == Orient{});
            section(L"CROP & STRAIGHTEN", kIdResetCrop, changed);
            chips(kIdAspect, kAspectNames, kAspectCount, static_cast<int>(state_.aspect));
            slider(kIdStraighten, kStraighten, state_.angle);
            const struct { int id; const wchar_t* glyph; const wchar_t* label; } turns[] = {
                { kIdRotateLeft, L"\xE7AD", L"Left" }, { kIdRotateRight, L"\xE7AD", L"Right" }, { kIdFlip, L"\xE8AB", L"Flip" } };
            const float w = (x1 - x0 - 12) / 3;
            for (int i = 0; i < 3; ++i) {
                Item& b = add(K::Button, { x0 + i * (w + 6), y, x0 + i * (w + 6) + w, y + 32 }, turns[i].id, turns[i].label);
                b.glyph = turns[i].glyph;  // "Left" draws the rotate glyph mirrored
            }
            y += 32 + 14;
            text(L"Drag the edges or corners to crop.");
            y += 4;
            add(K::Primary, { x0, y, x1, y + 34 }, kIdDone, L"Done");
            y += 34;
            break;
        }
        case Tool::Inspect: {
            section(L"RGB HISTOGRAM", 0, false);
            add(K::Histogram, {x0, y, x1, y + 110}); y += 124;
            text(L"Edited crop - sampled preview");
            if (inspectionValid_) {
                wchar_t counts[96];
                const double n = static_cast<double>(std::max(size_t(1), inspection_.visible));
                swprintf_s(counts, L"Black: %.1f%%   Clipped: %.1f%%", inspection_.shadows * 100.0 / n, inspection_.highlights * 100.0 / n);
                text(counts);
            } else text(L"Inspection unavailable for this image.");
            add(K::Button, {x0, y, x1, y + 32}, kIdClipping, showClipping_ ? L"Hide clipping overlay (J)" : L"Show clipping overlay (J)").on = showClipping_; y += 42;
            text(L"Blue: black. Red: clipped channel.");
            text(L"Transparent pixels are excluded.");
            break;
        }
        case Tool::Export: {
            section(L"EXPORT COPY", 0, false);
            const wchar_t* formats[] = {L"Auto", L"JPEG", L"PNG", L"TIFF"};
            chips(kIdOutputFormat, formats, 4, outputFormat_ + 1);
            ExportFormat format; const auto target = DefaultTarget(format);
            if (format == ExportFormat::Jpeg) {
                const wchar_t* qualities[] = {L"100", L"92", L"80", L"70"};
                const int values[] = {100, 92, 80, 70};
                int selected = 1; for (int i = 0; i < 4; ++i) if (values[i] == outputQuality_) selected = i;
                section(L"JPEG QUALITY", 0, false); chips(kIdQuality, qualities, 4, selected);
                text(L"8-bit sRGB; transparency on white.");
            } else text(L"16-bit sRGB; transparency preserved.");
            const Box crop = Crop(state_);
            const float edge = std::max(crop.W(), crop.H());
            const float scale = state_.longEdge && state_.longEdge < edge ? state_.longEdge / edge : 1.f;
            text(std::to_wstring(std::lround(crop.W() * scale)) + L" x " + std::to_wstring(std::lround(crop.H() * scale)), K::Text);
            text(FileNameOf(target), K::Text);
            text(batchPaths_.size() > 1 ? L"Applies to the selected batch." : L"Saves beside the original.");
            text(L"Use Save as to choose a destination.");
            break;
        }
        case Tool::Resize: {
            section(L"RESIZE  \x00B7  LONG EDGE", 0, false);
            int selected = 0;
            for (int i = 0; i < static_cast<int>(std::size(kSizes)); ++i)
                if (kSizes[i] == state_.longEdge) selected = i;
            chips(kIdSize, kSizeNames, static_cast<int>(std::size(kSizes)), selected);
            const Box crop = Crop(state_);
            const float longest = std::max(crop.W(), crop.H());
            const float s = state_.longEdge && state_.longEdge < longest ? state_.longEdge / longest : 1.f;
            text(L"Saves " + std::to_wstring(std::lround(crop.W() * s)) + L" \x00D7 " +
                     std::to_wstring(std::lround(crop.H() * s)) + (s < 1 ? L"." : L", the full size."),
                 K::Text);
            text(L"Images are never enlarged.");
            break;
        }
        }
        v[panelIndex].r.bottom = y + 14;

        // Bottom: output size and zoom.
        const Box crop = Crop(state_);
        const float longest = std::max(crop.W(), crop.H());
        const float s = state_.longEdge && state_.longEdge < longest ? state_.longEdge / longest : 1.f;
        const std::wstring size = std::to_wstring(std::lround(crop.W() * s)) + L" \x00D7 " + std::to_wstring(std::lround(crop.H() * s));
        const std::wstring zoom = std::to_wstring(std::lround(ViewK() * ui_.Dpi() / 96.f * 100)) + L"%";
        const float sizeW = ui_.Measure(size, ui_.mono.Get()) + 24;
        const float zoomW = ui_.Measure(L"100%", ui_.mono.Get()) + 28;
        const float pillW = sizeW + 32 + zoomW + 32 + 16;
        const D2D1_RECT_F pill{ (c.width - pillW) / 2, c.height - kInset - 40, (c.width + pillW) / 2, c.height - kInset };
        add(K::Panel, pill);
        add(K::Muted, { pill.left + 12, pill.top, pill.left + 12 + sizeW, pill.bottom }, kIdNone, size);
        const bool canZoom = tool_ != Tool::Crop;
        float zx = pill.left + 12 + sizeW;
        Item& out = add(K::Icon, { zx, pill.top + 5, zx + 30, pill.bottom - 5 }, kIdZoomOut);
        out.glyph = L"\xE738";
        out.enabled = canZoom;
        zx += 32;
        add(K::Button, { zx, pill.top + 5, zx + zoomW, pill.bottom - 5 }, kIdZoom, canZoom ? zoom : L"Fit").enabled = canZoom;
        zx += zoomW + 2;
        Item& in = add(K::Icon, { zx, pill.top + 5, zx + 30, pill.bottom - 5 }, kIdZoomIn);
        in.glyph = L"\xE710";
        in.enabled = canZoom;
    }

    // The VELO menu.
    if (menuT_ > 0.004f) {
        float y = bar.bottom + 6 + 6;
        const size_t panelIndex = v.size();
        add(K::Panel, { bar.left, bar.bottom + 6, bar.left + kMenuWidth, bar.bottom + 6 });
        for (int i = 0; i < kMenuCount; ++i) {
            if (kMenu[i].separatorBefore) {
                add(K::Separator, { bar.left + 10, y + 4, bar.left + kMenuWidth - 10, y + 5 });
                y += 9;
            }
            Item& m = add(K::MenuItem, { bar.left + 6, y, bar.left + kMenuWidth - 6, y + 32 }, kIdMenu + i, kMenu[i].label);
            m.glyph = kMenu[i].glyph;
            m.detail = kMenu[i].shortcut;
            m.enabled = (i == kMenuSave || i == kMenuSaveAs) ? ready && !saving_ : i == kMenuRevert ? Dirty() || !undo_.empty() : true;
            y += 32;
        }
        v[panelIndex].r.bottom = y + 6;
        const float dy = (1 - menuT_) * -6.f;
        for (size_t i = panelIndex; i < v.size(); ++i) {
            v[i].r.top += dy;
            v[i].r.bottom += dy;
        }
    }

    // Unsaved edits when closing.
    if (prompt_) {
        add(K::Scrim, { 0, 0, c.width, c.height });
        const float w = std::min(c.width - 32, 440.f), h = 168;
        const D2D1_RECT_F card{ (c.width - w) / 2, (c.height - h) / 2, (c.width + w) / 2, (c.height + h) / 2 };
        add(K::Panel, card);
        add(K::Title, { card.left + 22, card.top + 18, card.right - 22, card.top + 44 }, kIdNone, L"Save your edits?");
        add(K::Muted, { card.left + 22, card.top + 54, card.right - 22, card.top + 72 }, kIdNone,
            L"Velo saves them as a copy; the original stays as it is.");
        const float by = card.bottom - 22 - 34;
        const float saveW = ui_.Measure(L"Save copy", ui_.ui.Get()) + 40, discardW = ui_.Measure(L"Don't save", ui_.ui.Get()) + 36,
                    cancelW = ui_.Measure(L"Cancel", ui_.ui.Get()) + 36;
        add(K::Primary, { card.right - 22 - saveW, by, card.right - 22, by + 34 }, kIdPromptSave, L"Save copy");
        add(K::Button, { card.right - 22 - saveW - 8 - discardW, by, card.right - 30 - saveW, by + 34 }, kIdPromptDiscard,
            L"Don't save");
        add(K::Button, { card.left + 22, by, card.left + 22 + cancelW, by + 34 }, kIdPromptCancel, L"Cancel");
    }
    return v;
}

int Editor::ItemAt(const std::vector<Item>& items, D2D1_POINT_2F p) const
{
    // Topmost first; a scrim blocks everything beneath it.
    for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i) {
        const Item& item = items[static_cast<size_t>(i)];
        if (item.kind == K::Scrim) return -1;
        if (Interactive(item.kind) && item.enabled && Contains(item.r, p)) return i;
        if (item.kind == K::Panel && Contains(item.r, p)) {
            // Inside a panel but not on a control: keep looking only for controls drawn after it.
            bool later = false;
            for (size_t j = static_cast<size_t>(i) + 1; j < items.size(); ++j)
                if (Interactive(items[j].kind) && Contains(items[j].r, p)) later = true;
            if (!later) return -2;  // the panel itself
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Rendering

void Editor::RefreshInspection()
{
    if (!loaded() || (tool_ != Tool::Inspect && !showClipping_)) return;
    if (inspectionValid_ && inspectionState_ == state_) return;
    std::vector<uint16_t> sample; UINT w = 0, h = 0; std::wstring error;
    inspectionValid_ = false; clippingBitmap_.Reset();
    if (!RenderOutput(sample, w, h, error, 384)) return;
    inspection_ = InspectPixels(sample);
    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    ui_.Dc()->CreateBitmap(D2D1::SizeU(w, h), inspection_.clipping.data(), w * 4, props, &clippingBitmap_);
    inspectionState_ = state_; inspectionValid_ = true;
}

void Editor::Render()
{
    RefreshInspection();
    if (!ui_.BeginScene()) return;
    D2D1_RENDERING_CONTROLS controls{};
    ui_.Dc()->GetRenderingControls(&controls);
    controls.bufferPrecision = D2D1_BUFFER_PRECISION_32BPC_FLOAT;
    ui_.Dc()->SetRenderingControls(controls);
    DrawScene();
    ui_.BeginOverlay();
    const std::vector<Item> items = BuildUi();
    for (const Item& item : items) DrawItem(item, item.id != kIdNone && item.id == hot_, item.id != kIdNone && item.id == pressed_);
    DrawToast();
    if (!ui_.Present()) {  // the device was lost: rebuild what lived on it
        CreateEffects();
        CreateBitmaps();
        Invalidate();
    }
}

void Editor::DrawScene()
{
    ID2D1DeviceContext* dc = ui_.Dc();
    const D2D1_SIZE_F c = ui_.ClientDip();
    if (!loaded()) {
        const std::wstring title = loading_ ? L"Opening " + FileNameOf(path_) + L"\x2026"
                                   : !error_.empty() ? L"Can't edit " + FileNameOf(path_)
                                                     : L"Open an image to edit";
        const std::wstring sub = loading_ ? L"" : !error_.empty() ? error_ : L"Press Ctrl+O, or choose Edit image in Velo.";
        ui_.Label(title, ui_.message.Get(), { 40, c.height / 2 - 32, c.width - 40, c.height / 2 }, Color(kInk),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        ui_.Label(sub, ui_.ui.Get(), { 40, c.height / 2 + 2, c.width - 40, c.height / 2 + 28 }, Color(kMuted),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }
    const bool cropping = tool_ == Tool::Crop;
    const EditState& s = cropping ? state_ : Shown();
    const Box crop = Crop(s);
    float k;
    D2D1_POINT_2F origin;  // where straightened (0, 0) lands
    if (cropping) {
        CropMapping(k, origin);
    } else {
        k = ViewK();
        origin = { c.width / 2 + pan_.x - crop.Cx() * k, c.height / 2 + pan_.y - crop.Cy() * k };
    }
    // The screen-sized copy is enough until zoomed in past it.
    const bool needFull = k * ui_.Dpi() / 96.f > previewScale_ * 1.01f;
    ID2D1Bitmap1* source = needFull ? full_.Get() : preview_.Get();
    const ComPtr<ID2D1Image> image = Graph(source, s.adjust, channel_);
    const D2D1::Matrix3x2F m = geo::ToStraightened(w_, h_, Total(s), s.angle) * D2D1::Matrix3x2F::Scale(k, k) *
                               D2D1::Matrix3x2F::Translation(origin.x, origin.y);
    const D2D1_RECT_F screenCrop{ origin.x + crop.l * k, origin.y + crop.t * k, origin.x + crop.r * k, origin.y + crop.b * k };
    const float devicePerPixel = k * ui_.Dpi() / 96.f / (needFull ? 1.f : previewScale_);
    const D2D1_INTERPOLATION_MODE mode = devicePerPixel < 0.999f ? D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC
                                         : devicePerPixel <= 2.01f ? D2D1_INTERPOLATION_MODE_LINEAR
                                                                  : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
    if (!cropping) dc->PushAxisAlignedClip(screenCrop, D2D1_ANTIALIAS_MODE_ALIASED);
    dc->SetTransform(m);
    dc->DrawImage(image.Get(), nullptr, nullptr, mode);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    if (!cropping) {
        if (showClipping_ && !compare_ && channel_ == 0 && inspectionValid_ && clippingBitmap_)
            dc->DrawBitmap(clippingBitmap_.Get(), screenCrop, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        dc->PopAxisAlignedClip();
        return;
    }

    // Crop tool: dim what's cut away, with a rule-of-thirds grid and handles.
    // Whole device pixels, so the four shading rectangles meet without a seam.
    const float toDevice = ui_.Dpi() / 96.f;
    auto snap = [toDevice](float v) { return std::round(v * toDevice) / toDevice; };
    const D2D1_RECT_F r{ snap(screenCrop.left), snap(screenCrop.top), snap(screenCrop.right), snap(screenCrop.bottom) };
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    ID2D1SolidColorBrush* shade = ui_.Brush(Color(0x000000, 0.58f));
    dc->FillRectangle({ 0, 0, c.width, r.top }, shade);
    dc->FillRectangle({ 0, r.bottom, c.width, c.height }, shade);
    dc->FillRectangle({ 0, r.top, r.left, r.bottom }, shade);
    dc->FillRectangle({ r.right, r.top, c.width, r.bottom }, shade);
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    ID2D1SolidColorBrush* line = ui_.Brush(Color(0xFFFFFF, cropDrag_ ? 0.45f : 0.22f));
    for (int i = 1; i <= 2; ++i) {
        const float gx = r.left + (r.right - r.left) * i / 3, gy = r.top + (r.bottom - r.top) * i / 3;
        dc->DrawLine({ gx, r.top }, { gx, r.bottom }, line, 1.f);
        dc->DrawLine({ r.left, gy }, { r.right, gy }, line, 1.f);
    }
    dc->DrawRectangle(r, ui_.Brush(Color(0xFFFFFF, 0.9f)), 1.f);
    ID2D1SolidColorBrush* mint = ui_.Brush(Color(kMint));
    const float len = 16, wgt = 3;
    const D2D1_POINT_2F corners[] = { { r.left, r.top }, { r.right, r.top }, { r.left, r.bottom }, { r.right, r.bottom } };
    for (int i = 0; i < 4; ++i) {
        const float sx = i % 2 ? -1.f : 1.f, sy = i / 2 ? -1.f : 1.f;
        const D2D1_POINT_2F p = corners[i];
        dc->FillRectangle(D2D1::RectF(std::min(p.x, p.x + sx * len), std::min(p.y, p.y + sy * wgt) - (sy < 0 ? 0 : 1),
                                      std::max(p.x, p.x + sx * len), std::max(p.y, p.y + sy * wgt)),
                          mint);
        dc->FillRectangle(D2D1::RectF(std::min(p.x, p.x + sx * wgt), std::min(p.y, p.y + sy * len),
                                      std::max(p.x, p.x + sx * wgt), std::max(p.y, p.y + sy * len)),
                          mint);
    }
}

void Editor::DrawItem(const Item& item, bool hot, bool pressed)
{
    ID2D1DeviceContext* dc = ui_.Dc();
    const float a = item.enabled ? 1.f : 0.38f;
    const D2D1_RECT_F& r = item.r;
    const float mid = (r.top + r.bottom) / 2;
    switch (item.kind) {
    case K::Bar: ui_.Panel(r, kBarRadius); break;
    case K::Panel: ui_.Panel(r, 14); break;
    case K::Scrim: dc->FillRectangle(r, ui_.Brush(Color(0x000000, 0.42f))); break;
    case K::Group: ui_.FillRound(r, 9, Color(0xFFFFFF, 0.06f)); break;
    case K::Velo: {
        if (item.on || hot) ui_.FillRound(r, 8, Color(0xFFFFFF, item.on ? 0.13f : 0.08f));
        ui_.DrawMark({ r.left + 15, mid });
        ui_.Label(L"VELO", ui_.brand.Get(), { r.left + 29, r.top, r.right - 20, r.bottom }, Color(kInk),
                  DWRITE_TEXT_ALIGNMENT_LEADING, 1.9f);
        const D2D1_POINT_2F chevron{ r.right - 13, mid };
        dc->SetTransform(D2D1::Matrix3x2F::Rotation(90.f * menuT_, chevron));
        ui_.Label(L"\x203A", ui_.chevron.Get(), { chevron.x - 10, chevron.y - 13, chevron.x + 10, chevron.y + 11 },
                  Color(kChevron), DWRITE_TEXT_ALIGNMENT_CENTER);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        ui_.FillRound({ r.right + 10, mid - 9, r.right + 11, mid + 9 }, 0, Color(0xFFFFFF, 0.16f));
        break;
    }
    case K::Name: {
        const float w = ui_.Label(item.text, ui_.ui.Get(), r, Color(kMuted));
        ui_.Label(item.detail, ui_.uiBold.Get(), { r.left + w, r.top, r.right, r.bottom }, Color(0xFFFFFF));
        break;
    }
    case K::Caption:
        if (hot) ui_.FillRound(r, 8, item.id == kIdClose ? Color(kCloseRed) : Color(0xFFFFFF, 0.10f));
        ui_.Label(item.glyph, ui_.icon.Get(), r, Color(hot && item.id == kIdClose ? 0xFFFFFF : kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
        break;
    case K::Histogram: {
        ui_.FillRound(r, 4, Color(0x050709));
        const UINT32 colors[] = {0xFF7777, 0x77FF99, 0x77AAFF};
        for (size_t c = 0; c < 3; ++c) {
            const auto& bins = inspection_.rgb[c];
            const unsigned peak = *std::max_element(bins.begin(), bins.end());
            if (!peak || !inspectionValid_) continue;
            for (int i = 1; i < 256; ++i) {
                auto point = [&](int index) { return D2D1::Point2F(r.left + (r.right - r.left) * index / 255.f,
                    r.bottom - 2 - (r.bottom - r.top - 4) * std::log1p(float(bins[index])) / std::log1p(float(peak))); };
                dc->DrawLine(point(i - 1), point(i), ui_.Brush(Color(colors[c], 0.8f)), 1.f);
            }
        }
        break;
    }
    case K::Text: ui_.Label(item.text, ui_.ui.Get(), r, Color(kInk)); break;
    case K::Muted: ui_.Label(item.text, ui_.ui.Get(), r, Color(kMuted)); break;
    case K::Error: ui_.Label(item.text, ui_.ui.Get(), r, Color(kErrorText)); break;
    case K::Title: ui_.Label(item.text, ui_.message.Get(), r, Color(0xFFFFFF)); break;
    case K::Section:
        ui_.Label(item.text, ui_.section.Get(), r, Color(kMuted), DWRITE_TEXT_ALIGNMENT_LEADING, 1.4f);
        break;
    case K::Link:
        ui_.Label(item.text, ui_.section.Get(), r, Color(hot ? kMint : kDim, item.enabled ? 1.f : 0.45f),
                  DWRITE_TEXT_ALIGNMENT_TRAILING, 1.2f);
        break;
    case K::Button:
    case K::Primary: {
        const bool primary = item.kind == K::Primary;
        if (primary) ui_.FillRound(r, 8, Color(pressed ? 0xB4E56F : hot ? 0xD3FA9E : kMint, a));
        else ui_.FillRound(r, 8, Color(0xFFFFFF, (item.on && item.id == kIdCompare ? 0.2f : pressed ? 0.18f : hot ? 0.13f : 0.07f) * a));
        const D2D1_COLOR_F ink = Color(primary ? kOnMint : kInk, a);
        if (item.glyph && item.text.empty()) {
            ui_.Label(item.glyph, ui_.menuIcon.Get(), r, Color(kChevron, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (item.glyph) {
            const float textW = ui_.Measure(item.text, ui_.ui.Get());
            const float left = (r.left + r.right - textW - 22) / 2;
            const D2D1_RECT_F icon{ left, r.top, left + 16, r.bottom };
            const bool mirror = item.id == kIdRotateLeft;
            if (mirror) dc->SetTransform(D2D1::Matrix3x2F::Scale(-1, 1, { (icon.left + icon.right) / 2, 0 }));
            ui_.Label(item.glyph, ui_.menuIcon.Get(), icon, Color(kChevron, a), DWRITE_TEXT_ALIGNMENT_CENTER);
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
            ui_.Label(item.text, ui_.ui.Get(), { left + 22, r.top, r.right, r.bottom }, ink);
        } else {
            ui_.Label(item.text, primary ? ui_.uiBold.Get() : ui_.ui.Get(), r, ink, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        break;
    }
    case K::Icon:
        if (item.on) ui_.FillRound(r, 9, Color(0xFFFFFF, 0.14f));
        else if (hot || pressed) ui_.FillRound(r, 9, Color(0xFFFFFF, pressed ? 0.14f : 0.08f));
        ui_.Label(item.glyph, ui_.menuIcon.Get(), r, Color(item.on ? kMint : kInk, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        break;
    case K::Seg:
        if (item.on) ui_.FillRound(r, 7, Color(kMint, a));
        else if (hot) ui_.FillRound(r, 7, Color(0xFFFFFF, 0.10f));
        ui_.Label(item.text, ui_.ui.Get(), r, Color(item.on ? kOnMint : kInk, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        break;
    case K::Chip:
        if (item.on) {
            ui_.FillRound(r, 8, Color(kMint, a));
        } else {
            ui_.FillRound(r, 8, Color(0xFFFFFF, (pressed ? 0.16f : hot ? 0.12f : 0.06f) * a));
            ui_.StrokeRound(r, 8, Color(0xFFFFFF, 0.10f * a));
        }
        ui_.Label(item.text, ui_.ui.Get(), r, Color(item.on ? kOnMint : kInk, a), DWRITE_TEXT_ALIGNMENT_CENTER);
        break;
    case K::Slider: {
        const bool active = sliderDrag_ == item.id;
        ui_.Label(item.text, ui_.ui.Get(), { r.left, r.top, r.right - 70, r.top + 18 }, Color(kInk));
        ui_.Label(item.detail, ui_.mono.Get(), { r.right - 70, r.top, r.right, r.top + 18 },
                  Color(item.value != 0 ? kChevron : kDim), DWRITE_TEXT_ALIGNMENT_TRAILING);
        const float ty = r.bottom - 9;
        const float t = (item.value - item.min) / (item.max - item.min);
        const float zero = r.left + (0 - item.min) / (item.max - item.min) * (r.right - r.left);
        const float knob = r.left + t * (r.right - r.left);
        ui_.FillRound({ r.left, ty - 1.5f, r.right, ty + 1.5f }, 1.5f, Color(0xFFFFFF, 0.16f));
        ui_.FillRound({ std::min(zero, knob), ty - 1.5f, std::max(zero, knob), ty + 1.5f }, 1.5f, Color(kMint, 0.85f));
        ui_.FillRound({ zero - 0.5f, ty - 4, zero + 0.5f, ty + 4 }, 0, Color(0xFFFFFF, 0.35f));
        const float radius = active || hot ? 7.f : 6.f;
        dc->FillEllipse(D2D1::Ellipse({ knob, ty }, radius, radius), ui_.Brush(Color(active ? 0xFFFFFF : kInk)));
        break;
    }
    case K::MenuItem: {
        if (hot && item.enabled) ui_.FillRound(r, 7, Color(0xFFFFFF, pressed ? 0.14f : 0.09f));
        ui_.Label(item.glyph, ui_.menuIcon.Get(), { r.left + 6, r.top, r.left + 30, r.bottom }, Color(kChevron, a),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
        const bool shortcut = !item.detail.empty();
        ui_.Label(item.text, ui_.ui.Get(), { r.left + 38, r.top, r.right - (shortcut ? 100 : 10), r.bottom }, Color(kInk, a));
        if (shortcut)
            ui_.Label(item.detail, ui_.mono.Get(), { r.right - 110, r.top, r.right - 10, r.bottom }, Color(kDim, a),
                      DWRITE_TEXT_ALIGNMENT_TRAILING);
        break;
    }
    case K::Separator: ui_.FillRound(r, 0, Color(0xFFFFFF, 0.14f)); break;
    }
}

void Editor::DrawToast()
{
    if (toastAlpha_ <= 0.004f || toast_.empty()) return;
    const D2D1_SIZE_F c = ui_.ClientDip();
    const float width = std::min(c.width - 32, ui_.Measure(toast_, ui_.ui.Get()) + 36);
    const float bottom = c.height - kInset - 40 - 12;
    const D2D1_RECT_F r{ (c.width - width) / 2, bottom - 38, (c.width + width) / 2, bottom };
    ui_.PushGlass(r, 12, toastAlpha_);
    ui_.Label(toast_, ui_.ui.Get(), r, Color(kInk), DWRITE_TEXT_ALIGNMENT_CENTER);
    ui_.Dc()->PopLayer();
}

void Editor::ShowToast(const std::wstring& text)
{
    toast_ = text;
    toastUntil_ = Clock::now() + kToastTime;
    StartAnimation();
}

void Editor::StartAnimation()
{
    if (animating_) return;
    animating_ = true;
    lastAnim_ = Clock::now();
    SetTimer(hwnd_, kTimerAnim, 15, nullptr);
}

void Editor::Animate()
{
    const auto now = Clock::now();
    const float dt = std::min(0.05f, std::chrono::duration<float>(now - lastAnim_).count());
    lastAnim_ = now;
    auto approach = [dt](float& value, float target, float perSecond) {
        value = value < target ? std::min(target, value + dt * perSecond) : std::max(target, value - dt * perSecond);
        return value != target;
    };
    bool active = approach(menuT_, menuOpen_ ? 1.f : 0.f, 6.5f);
    active |= approach(toastAlpha_, now < toastUntil_ ? 1.f : 0.f, 5.f);
    if (!active && now >= toastUntil_) {
        KillTimer(hwnd_, kTimerAnim);
        animating_ = false;
    }
    Invalidate();
}

void Editor::SetMenuOpen(bool open)
{
    if (menuOpen_ == open) return;
    menuOpen_ = open;
    StartAnimation();
    Invalidate();
}

// ---------------------------------------------------------------------------
// Window

LRESULT CALLBACK Editor::Thunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Editor* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Editor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return self ? self->Proc(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Editor::Proc(UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT result = 0;
    if (HandleFrame(hwnd_, msg, wp, lp, false, &result)) return result;
    switch (msg) {
    case WM_NCHITTEST:
        return HitTest(lp);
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
            ui_.Resize();
            ClampPan();
            Invalidate();
        }
        return 0;
    case WM_DPICHANGED: {
        ui_.SetDpi(HIWORD(wp));
        const RECT* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        ui_.Resize();
        Invalidate();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        const int dpi = static_cast<int>(GetDpiForWindow(hwnd_));
        info->ptMinTrackSize = { MulDiv(760, dpi, 96), MulDiv(520, dpi, 96) };
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd_, &pt);
            const D2D1_POINT_2F p = ui_.ToDip(pt);
            LPCWSTR cursor = IDC_ARROW;
            const std::vector<Item> items = BuildUi();
            if (ItemAt(items, p) == -1 && loaded() && !prompt_ && !menuOpen_) {
                if (tool_ == Tool::Crop) {
                    const int h = cropDrag_ ? cropDrag_ : CropHandleAt(p);
                    if (h == kMove) cursor = IDC_SIZEALL;
                    else if (h == (kLeft | kTop) || h == (kRight | kBottom)) cursor = IDC_SIZENWSE;
                    else if (h == (kRight | kTop) || h == (kLeft | kBottom)) cursor = IDC_SIZENESW;
                    else if (h & (kLeft | kRight)) cursor = IDC_SIZEWE;
                    else if (h & (kTop | kBottom)) cursor = IDC_SIZENS;
                } else if (panning_ || (!fit_ && ViewK() > FitK() + 1e-5f)) {
                    cursor = IDC_SIZEALL;
                }
            }
            SetCursor(LoadCursorW(nullptr, cursor));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        OnMouseMove(lp);
        return 0;
    case WM_MOUSELEAVE:
        trackingClient_ = false;
        if (hot_ != kIdMin && hot_ != kIdMax && hot_ != kIdClose) {
            hot_ = kIdNone;
            Invalidate();
        }
        return 0;
    case WM_NCMOUSEMOVE: {
        const int hot = wp == HTMINBUTTON ? kIdMin : wp == HTMAXBUTTON ? kIdMax : wp == HTCLOSE ? kIdClose : kIdNone;
        if (!trackingNc_) {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_NONCLIENT, hwnd_, 0 };
            TrackMouseEvent(&track);
            trackingNc_ = true;
        }
        if (hot != hot_) {
            hot_ = hot;
            Invalidate();
        }
        if (hot != kIdNone) return 0;
        break;
    }
    case WM_NCMOUSELEAVE:
        trackingNc_ = false;
        if (hot_ == kIdMin || hot_ == kIdMax || hot_ == kIdClose) {
            hot_ = kIdNone;
            Invalidate();
        }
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
        OnButtonDown(lp, false);
        return 0;
    case WM_LBUTTONDBLCLK:
        OnButtonDown(lp, true);
        return 0;
    case WM_LBUTTONUP:
        OnButtonUp(lp);
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(wp, lp);
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (OnKey(wp, true, lp)) return 0;
        break;
    case WM_KEYUP:
        if (OnKey(wp, false, lp)) return 0;
        break;
    case WM_TIMER:
        if (wp == kTimerAnim) Animate();
        return 0;
    case WM_APP_DRAG_QUERY:
        return !saving_ && !loading_ && !batchActive_ && !batchRestore_ && !Dirty() ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    case WM_APP_DRAG_DROP:
        return lp && OpenDropped(reinterpret_cast<const FileDragEvent*>(lp)->paths) ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    case WM_APP_DRAG_LEAVE: return 0;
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
    case WM_APP_EXPORT_DONE:
        OnSaved(static_cast<HRESULT>(wp));
        return 0;
    case WM_CLOSE:
        RequestClose();
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_DESTROY:
        DisableFileDrops(hwnd_);
        KillTimer(hwnd_, kTimerAnim);
        decoder_.Stop();
        if (saveThread_.joinable()) saveThread_.join();
        if (exploreOnClose_) OpenExplorer();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

LRESULT Editor::HitTest(LPARAM lp)
{
    POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd_, &pt);
    if (const LRESULT edge = ResizeEdge(hwnd_, pt, ui_.Dpi()); edge != HTNOWHERE) return edge;
    const D2D1_POINT_2F p = ui_.ToDip(pt);
    const std::vector<Item> items = BuildUi();
    const int i = ItemAt(items, p);
    if (i >= 0) {
        switch (items[static_cast<size_t>(i)].id) {
        case kIdMin: return HTMINBUTTON;
        case kIdMax: return HTMAXBUTTON;  // also gives Windows 11 snap layouts
        case kIdClose: return HTCLOSE;
        default: return HTCLIENT;
        }
    }
    if (!prompt_ && !items.empty() && items[0].kind == K::Bar && Contains(items[0].r, p) && !menuOpen_) return HTCAPTION;
    return HTCLIENT;
}

void Editor::OnMouseMove(LPARAM lp)
{
    if (!trackingClient_) {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd_, 0 };
        TrackMouseEvent(&track);
        trackingClient_ = true;
    }
    const D2D1_POINT_2F p = ui_.ToDip({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    if (sliderDrag_) {
        const float t = std::clamp((p.x - sliderTrack_.left) / (sliderTrack_.right - sliderTrack_.left), 0.f, 1.f);
        if (sliderDrag_ == kIdStraighten) {
            const float angle = Snap(kStraighten.min + t * (kStraighten.max - kStraighten.min), kStraighten);
            SetAngle(state_, angle, before_);
        } else {
            const int i = sliderDrag_ - kIdSlider;
            state_.adjust.values[i] = Snap(kSliders[i].min + t * (kSliders[i].max - kSliders[i].min), kSliders[i]);
        }
        if (fit_) pan_ = {};
        Invalidate();
        return;
    }
    if (cropDrag_) {
        DragCrop(p);
        return;
    }
    if (panning_) {
        pan_.x += p.x - panLast_.x;
        pan_.y += p.y - panLast_.y;
        panLast_ = p;
        ClampPan();
        Invalidate();
        return;
    }
    const std::vector<Item> items = BuildUi();
    const int i = ItemAt(items, p);
    const int hot = i >= 0 ? items[static_cast<size_t>(i)].id : kIdNone;
    if (hot != hot_) {
        hot_ = hot;
        Invalidate();
    }
}

void Editor::OnButtonDown(LPARAM lp, bool doubleClick)
{
    if (batchActive_ || batchRestore_) return;
    const D2D1_POINT_2F p = ui_.ToDip({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    const std::vector<Item> items = BuildUi();
    const int i = ItemAt(items, p);
    const Item* item = i >= 0 ? &items[static_cast<size_t>(i)] : nullptr;

    if (menuOpen_ && !(item && (item->kind == K::MenuItem || item->id == kIdVelo))) {
        SetMenuOpen(false);  // a click outside the menu only closes it
        return;
    }
    if (item) {
        if (item->kind == K::Slider) {
            if (doubleClick) {  // back to zero
                BeginContinuous();
                if (item->id == kIdStraighten) SetAngle(state_, 0, before_);
                else state_.adjust.values[item->id - kIdSlider] = 0;
                EndContinuous();
                Invalidate();
                return;
            }
            BeginContinuous();
            sliderDrag_ = item->id;
            sliderTrack_ = item->r;
            SetCapture(hwnd_);
            OnMouseMove(lp);
            return;
        }
        if (item->id == kIdCompare) {  // press and hold
            compare_ = true;
            pressed_ = kIdCompare;
            SetCapture(hwnd_);
            Invalidate();
            return;
        }
        pressed_ = item->id;
        SetCapture(hwnd_);
        Invalidate();
        return;
    }
    if (i == -2 || prompt_ || !loaded()) return;  // a panel's background, or nothing to edit

    // The canvas.
    if (tool_ == Tool::Crop) {
        const int handle = CropHandleAt(p);
        if (!handle) return;
        BeginContinuous();
        if (!state_.cropped) {
            state_.crop = Crop(state_);
            state_.cropped = true;
        }
        cropDrag_ = handle;
        dragStart_ = p;
        dragBox_ = state_.crop;
        SetCapture(hwnd_);
        Invalidate();
        return;
    }
    if (doubleClick) {
        if (fit_) ZoomTo(96.f / ui_.Dpi(), p);
        else {
            fit_ = true;
            pan_ = {};
            Invalidate();
        }
        return;
    }
    if (!fit_ && ViewK() > FitK() + 1e-5f) {
        panning_ = true;
        panLast_ = p;
        SetCapture(hwnd_);
    }
}

void Editor::OnButtonUp(LPARAM lp)
{
    const D2D1_POINT_2F p = ui_.ToDip({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (sliderDrag_) {
        sliderDrag_ = kIdNone;
        EndContinuous();
        Invalidate();
        return;
    }
    if (cropDrag_) {
        cropDrag_ = 0;
        EndContinuous();
        Invalidate();
        return;
    }
    panning_ = false;
    if (pressed_ == kIdCompare) {
        compare_ = false;
        pressed_ = kIdNone;
        Invalidate();
        return;
    }
    if (pressed_) {
        const int pressed = pressed_;
        pressed_ = kIdNone;
        const std::vector<Item> items = BuildUi();
        const int i = ItemAt(items, p);
        if (i >= 0 && items[static_cast<size_t>(i)].id == pressed) Click(pressed);
        Invalidate();
    }
}

void Editor::OnWheel(WPARAM wp, LPARAM lp)
{
    POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(hwnd_, &pt);
    const D2D1_POINT_2F p = ui_.ToDip(pt);
    if (prompt_ || menuOpen_ || tool_ == Tool::Crop) return;
    const std::vector<Item> items = BuildUi();
    if (ItemAt(items, p) != -1) return;  // over a panel
    // The wheel zooms here: there is no next image to move to in Edit mode.
    ZoomBy(std::pow(1.2f, GET_WHEEL_DELTA_WPARAM(wp) / 120.f), p);
}

bool Editor::OnKey(WPARAM key, bool down, LPARAM lp)
{
    if (batchActive_ || batchRestore_) return true;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const bool repeat = (lp & (1 << 30)) != 0;
    if (key == VK_OEM_5) {  // backslash: hold to compare with the original
        if (down && !repeat && loaded() && tool_ != Tool::Crop) compare_ = true;
        if (!down) compare_ = false;
        Invalidate();
        return true;
    }
    if (!down) return false;
    if (prompt_) {
        if (key == VK_ESCAPE) Click(kIdPromptCancel);
        else if (key == VK_RETURN) Click(kIdPromptSave);
        return true;
    }
    if (menuOpen_ && key == VK_ESCAPE) {
        SetMenuOpen(false);
        return true;
    }
    const D2D1_SIZE_F c = ui_.ClientDip();
    const D2D1_POINT_2F middle{ c.width / 2, c.height / 2 };
    if (ctrl) {
        switch (key) {
        case 'Z': shift ? Redo() : Undo(); return true;
        case 'Y': Redo(); return true;
        case 'S': Save(shift); return true;
        case 'O': ShowOpenDialog(); return true;
        case 'R': Rotate(!shift); return true;
        case '0':
        case VK_NUMPAD0: fit_ = true; pan_ = {}; Invalidate(); return true;
        case '1':
        case VK_NUMPAD1: ZoomTo(96.f / ui_.Dpi(), middle); return true;
        case VK_OEM_PLUS:
        case VK_ADD: ZoomBy(1.25f, middle); return true;
        case VK_OEM_MINUS:
        case VK_SUBTRACT: ZoomBy(1 / 1.25f, middle); return true;
        }
        return false;
    }
    switch (key) {
    case 'H': if (loaded()) SetTool(Tool::Inspect); return true;
    case 'J': if (loaded()) { showClipping_ = !showClipping_; Invalidate(); } return true;
    case 'C': if (loaded()) SetTool(tool_ == Tool::Crop ? Tool::Adjust : Tool::Crop); return true;
    case VK_RETURN:
    case VK_ESCAPE:
        if (tool_ == Tool::Crop) SetTool(Tool::Adjust);
        return true;
    }
    return false;
}

void Editor::Click(int id)
{
    if (batchActive_ || batchRestore_) return;
    if (id >= kIdMenu && id < kIdMenu + static_cast<int>(kMenuCount)) {
        SetMenuOpen(false);
        switch (id - kIdMenu) {
        case kMenuSave: Save(false); break;
        case kMenuSaveAs: Save(true); break;
        case kMenuRevert: Apply(original_); break;
        case kMenuOpen: ShowOpenDialog(); break;
        case kMenuClose: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
        }
        return;
    }
    if (id == kIdClipping) { showClipping_ = !showClipping_; Invalidate(); return; }
    if (id >= kIdOutputFormat && id < kIdOutputFormat + 4) { outputFormat_ = id - kIdOutputFormat - 1; Invalidate(); return; }
    if (id >= kIdQuality && id < kIdQuality + 4) { const int values[] = {100, 92, 80, 70}; outputQuality_ = values[id - kIdQuality]; Invalidate(); return; }
    if (id >= kIdChannel && id < kIdChannel + 5) {
        channel_ = id - kIdChannel;
        Invalidate();
        return;
    }
    if (id >= kIdTool && id < kIdTool + 5) {
        SetTool(static_cast<Tool>(id - kIdTool));
        return;
    }
    if (id >= kIdAspect && id < kIdAspect + kAspectCount) {
        SetAspect(static_cast<Aspect>(id - kIdAspect));
        return;
    }
    if (id >= kIdSize && id < kIdSize + static_cast<int>(std::size(kSizes))) {
        EditState s = state_;
        s.longEdge = kSizes[id - kIdSize];
        Apply(s);
        return;
    }
    EditState s = state_;
    switch (id) {
    case kIdVelo: SetMenuOpen(!menuOpen_); break;
    case kIdExplorer:
        // Close Quick edit the usual way (asking about unsaved edits), then open Explorer.
        exploreOnClose_ = true;
        RequestClose();
        break;
    case kIdUndo: Undo(); break;
    case kIdRedo: Redo(); break;
    case kIdSave: Save(false); break;
    case kIdResetLight:
        for (int i = 0; i < kLightCount; ++i) s.adjust.values[i] = 0;
        Apply(s);
        break;
    case kIdResetColor:
        for (int i = kLightCount; i < kAdjustCount; ++i) s.adjust.values[i] = 0;
        Apply(s);
        break;
    case kIdResetCrop:
        s.orient = {};
        s.angle = 0;
        s.cropped = false;
        s.crop = {};
        s.aspect = Aspect::Free;
        Apply(s);
        break;
    case kIdDone: SetTool(Tool::Adjust); break;
    case kIdRotateLeft: Rotate(false); break;
    case kIdRotateRight: Rotate(true); break;
    case kIdFlip: Flip(); break;
    case kIdZoomOut: ZoomBy(1 / 1.25f, { ui_.ClientDip().width / 2, ui_.ClientDip().height / 2 }); break;
    case kIdZoomIn: ZoomBy(1.25f, { ui_.ClientDip().width / 2, ui_.ClientDip().height / 2 }); break;
    case kIdZoom:
        if (fit_) ZoomTo(96.f / ui_.Dpi(), { ui_.ClientDip().width / 2, ui_.ClientDip().height / 2 });
        else {
            fit_ = true;
            pan_ = {};
            Invalidate();
        }
        break;
    case kIdPromptSave:
        prompt_ = false;
        closeAfterSave_ = true;
        Save(false);
        break;
    case kIdPromptDiscard:
        prompt_ = false;
        SavePlacement();
        DestroyWindow(hwnd_);
        break;
    case kIdPromptCancel:
        prompt_ = false;
        exploreOnClose_ = false;
        Invalidate();
        break;
    }
}

// ---------------------------------------------------------------------------
// Saving

std::wstring Editor::DefaultTarget(ExportFormat& format) const
{
    const std::wstring ext = LowerExt(path_);
    std::wstring outExt = L"jpg";
    format = ExportFormat::Jpeg;
    if (ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif") outExt = ext;
    else if (ext == L"png") { format = ExportFormat::Png; outExt = L"png"; }
    else if (ext == L"tif" || ext == L"tiff") { format = ExportFormat::Tiff; outExt = ext; }
    std::wstring stem = FileNameOf(path_);
    if (outputFormat_ >= 0) { format = static_cast<ExportFormat>(outputFormat_); outExt = ExportExtension(format); }
    stem = stem.substr(0, stem.find_last_of(L'.'));
    const std::wstring dir = batchActive_ && !batchFolder_.empty() ? batchFolder_ : DirOf(path_);
    std::wstring target = JoinPath(dir, stem + L" edited." + outExt);
    for (int n = 2; GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
        target = JoinPath(dir, stem + L" edited " + std::to_wstring(n) + L"." + outExt);
    return target;
}

bool Editor::RenderOutput(std::vector<uint16_t>& pixels, UINT& outW, UINT& outH, std::wstring& error, UINT inspectionEdge)
{
    ID2D1DeviceContext* dc = ui_.Dc();
    const EditState& s = state_;
    const Box crop = Crop(s);
    const float longest = std::max(crop.W(), crop.H());
    const UINT limit = inspectionEdge ? inspectionEdge : s.longEdge;
    const float scale = limit && limit < longest ? limit / longest : 1.f;
    outW = std::max(1u, static_cast<UINT>(std::lround(crop.W() * scale)));
    outH = std::max(1u, static_cast<UINT>(std::lround(crop.H() * scale)));
    if (outW > ui_.MaxBitmapSize() || outH > ui_.MaxBitmapSize()) {
        error = L"The result is too large to save on this computer.";
        return false;
    }
    ComPtr<ID2D1Bitmap1> target, readable;
    const auto format = D2D1::PixelFormat(DXGI_FORMAT_R16G16B16A16_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(outW, outH), nullptr, 0,
                                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, 96, 96), &target)) ||
        FAILED(dc->CreateBitmap(D2D1::SizeU(outW, outH), nullptr, 0,
                                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                        format, 96, 96),
                                &readable))) {
        error = L"There isn't enough graphics memory to save this image.";
        return false;
    }
    // Full resolution, with high-precision intermediates so adjustments don't band.
    D2D1_RENDERING_CONTROLS controls{}, precise{};
    dc->GetRenderingControls(&controls);
    precise = controls;
    precise.bufferPrecision = D2D1_BUFFER_PRECISION_32BPC_FLOAT;
    dc->SetRenderingControls(precise);
    dc->SetTarget(target.Get());
    dc->SetDpi(96, 96);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->SetTransform(geo::ToStraightened(w_, h_, Total(s), s.angle) * D2D1::Matrix3x2F::Translation(-crop.l, -crop.t) *
                     D2D1::Matrix3x2F::Scale(scale, scale));
    dc->DrawImage(Graph(inspectionEdge ? preview_.Get() : full_.Get(), s.adjust, 0).Get(), nullptr, nullptr, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    HRESULT hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    dc->SetRenderingControls(controls);
    if (SUCCEEDED(hr)) hr = readable->CopyFromBitmap(nullptr, target.Get(), nullptr);
    D2D1_MAPPED_RECT mapped{};
    if (SUCCEEDED(hr)) hr = readable->Map(D2D1_MAP_OPTIONS_READ, &mapped);
    if (FAILED(hr)) {
        error = L"Velo couldn't render the edited image.";
        return false;
    }
    try { pixels.resize(static_cast<size_t>(outW) * outH * 4); }
    catch (const std::bad_alloc&) {
        readable->Unmap();
        error = L"There isn't enough memory to save this image.";
        return false;
    }
    for (UINT y = 0; y < outH; ++y)
        memcpy(&pixels[static_cast<size_t>(y) * outW * 4], mapped.bits + static_cast<size_t>(y) * mapped.pitch, outW * 8);
    readable->Unmap();
    if (!hasAlpha_)
        for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 0xFFFF;  // an opaque photo stays opaque at its edges
    return true;
}

void Editor::Save(bool chooseName)
{
    if (batchActive_ || batchRestore_) return;
    if (batchPaths_.size() > 1) StartBatch(chooseName);
    else SaveOne(chooseName);
}

void Editor::StartBatch(bool chooseFolder)
{
    if (!loaded() || saving_) return;
    batchFolder_.clear();
    if (chooseFolder) {
        ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
        FILEOPENDIALOGOPTIONS flags = 0;
        dialog->GetOptions(&flags);
        dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dialog->SetTitle(L"Choose a folder for the edited copies");
        ComPtr<IShellItem> result;
        PWSTR chosen = nullptr;
        if (FAILED(dialog->Show(hwnd_)) || FAILED(dialog->GetResult(&result)) ||
            FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) { closeAfterSave_ = exploreOnClose_ = false; return; }
        batchFolder_ = chosen;
        CoTaskMemFree(chosen);
    }
    batchRecipe_ = state_;
    batchIndex_ = batchWritten_ = 0;
    batchError_.clear();
    batchActive_ = true;
    Load(batchPaths_.front());
    ShowToast(L"Saving 1 of " + std::to_wstring(batchPaths_.size()) + L" edited copies...");
}

void Editor::FinishBatchImage(HRESULT hr)
{
    if (SUCCEEDED(hr)) ++batchWritten_;
    else if (batchError_.empty()) batchError_ = FileNameOf(path_);
    if (++batchIndex_ < batchPaths_.size()) {
        Load(batchPaths_[batchIndex_]);
        ShowToast(L"Saving " + std::to_wstring(batchIndex_ + 1) + L" of " + std::to_wstring(batchPaths_.size()) + L" copies...");
    } else {
        batchActive_ = false;
        batchRestore_ = true;
        Load(batchPaths_.front());
    }
}

void Editor::SaveOne(bool chooseName)
{
    if (!loaded()) return;
    if (saving_) {
        ShowToast(L"Still saving the last copy\x2026");
        return;
    }
    ExportFormat format;
    std::wstring target = DefaultTarget(format);
    if (chooseName) {
        ComPtr<IFileSaveDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
        const COMDLG_FILTERSPEC filters[] = { { L"JPEG image", L"*.jpg;*.jpeg" }, { L"PNG image (16-bit)", L"*.png" },
                                              { L"TIFF image (16-bit)", L"*.tif;*.tiff" } };
        dialog->SetFileTypes(3, filters);
        dialog->SetFileTypeIndex(static_cast<UINT>(format) + 1);
        dialog->SetDefaultExtension(ExportExtension(format));
        dialog->SetTitle(L"Save a copy");
        dialog->SetFileName(FileNameOf(target).substr(0, FileNameOf(target).find_last_of(L'.')).c_str());
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(DirOf(path_).c_str(), nullptr, IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM | FOS_STRICTFILETYPES | FOS_NOREADONLYRETURN);
        ComPtr<IShellItem> result;
        PWSTR chosen = nullptr;
        if (FAILED(dialog->Show(hwnd_)) || FAILED(dialog->GetResult(&result)) ||
            FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) {
            closeAfterSave_ = exploreOnClose_ = false;
            return;
        }
        target = chosen;
        CoTaskMemFree(chosen);
        UINT type = 1;
        dialog->GetFileTypeIndex(&type);
        format = static_cast<ExportFormat>(std::clamp<UINT>(type, 1, 3) - 1);
    }
    if (_wcsicmp(target.c_str(), path_.c_str()) == 0) {
        ShowToast(L"Edit mode saves copies, so the original stays safe. Choose another name.");
        closeAfterSave_ = exploreOnClose_ = false;
        return;
    }
    std::vector<uint16_t> pixels;
    UINT w = 0, h = 0;
    std::wstring error;
    if (!RenderOutput(pixels, w, h, error)) {
        ShowToast(error);
        closeAfterSave_ = exploreOnClose_ = false;
        return;
    }
    saving_ = true;
    savingState_ = state_;
    saveTarget_ = target;
    if (saveThread_.joinable()) saveThread_.join();
    const ExportOptions options{ format, 0, outputQuality_ };
    saveThread_ = std::thread([hwnd = hwnd_, pixels = std::move(pixels), w, h, source = path_, options, target]() mutable {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const HRESULT hr = SaveImagePixels16(std::move(pixels), w, h, 0, source, options, target);
        CoUninitialize();
        PostMessageW(hwnd, WM_APP_EXPORT_DONE, static_cast<WPARAM>(hr), 0);
    });
    ShowToast(L"Saving " + FileNameOf(target) + L"\x2026");
    Invalidate();
}

void Editor::OnSaved(HRESULT hr)
{
    if (saveThread_.joinable()) saveThread_.join();
    saving_ = false;
    if (batchActive_) { FinishBatchImage(hr); return; }
    if (SUCCEEDED(hr)) {
        saved_ = savingState_;
        ShowToast(L"Saved " + FileNameOf(saveTarget_));
        if (closeAfterSave_) {
            closeAfterSave_ = false;
            UpdateTitle();
            // The user may have continued editing while this snapshot was saved.
            // Recheck the current state before closing, just like a normal close.
            RequestClose();
            return;
        }
    } else {
        ShowToast(L"Couldn't save " + FileNameOf(saveTarget_) + L". " + DescribeSaveError(hr, saveTarget_));
    }
    closeAfterSave_ = exploreOnClose_ = false;
    UpdateTitle();
    Invalidate();
}

void Editor::RequestClose()
{
    if (batchActive_ || batchRestore_) {
        closeAfterSave_ = true;
        ShowToast(L"Finishing the selected copies before closing...");
        return;
    }
    if (saving_) {
        closeAfterSave_ = true;  // recheck for unsaved edits once the copy is written
        return;
    }
    if (Dirty()) {
        SetMenuOpen(false);
        prompt_ = true;
        Invalidate();
        return;
    }
    SavePlacement();
    DestroyWindow(hwnd_);
}

// Shows the image in Explorer: in the Velo window that's already open if there is
// one (usually the one Quick edit came from), otherwise in a new Velo window.
void Editor::OpenExplorer()
{
    exploreOnClose_ = false;
    if (path_.empty()) return;
    if (HWND viewer = FindWindowW(L"VeloViewer", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(viewer, &pid);
        AllowSetForegroundWindow(pid);
        COPYDATASTRUCT data{ kCopyDataExplore, static_cast<DWORD>(path_.size() * sizeof(wchar_t)),
                             const_cast<wchar_t*>(path_.data()) };
        DWORD_PTR result = 0;
        if (SendMessageTimeoutW(viewer, WM_COPYDATA, reinterpret_cast<WPARAM>(hwnd_), reinterpret_cast<LPARAM>(&data),
                                SMTO_ABORTIFHUNG, 3000, &result) && result)
            return;
    }
    wchar_t module[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    const std::wstring velo = JoinPath(DirOf(module), L"Velo.exe");
    std::wstring commandLine = L"\"" + velo + L"\" --explorer \"" + path_ + L"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(velo.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        MessageBoxW(nullptr, L"Couldn't open Explorer: Velo.exe isn't next to Velo Edit. Reinstalling Velo puts it back.",
                    L"Velo Edit", MB_ICONWARNING);
    }
}

bool Editor::OpenDropped(const std::vector<std::wstring>& paths)
{
    if (saving_ || loading_ || batchActive_ || batchRestore_) {
        ShowToast(L"Wait for the current operation before dropping another image."); return false;
    }
    if (Dirty()) { ShowToast(L"Save or undo your edits before dropping another image."); return false; }
    auto images = DroppedImages(paths);
    if (images.empty()) { ShowToast(L"Drop supported image files or a folder containing images."); return false; }
    batchPaths_ = images.size() > 1 ? images : std::vector<std::wstring>{};
    tool_ = Tool::Adjust;
    Load(images.front());
    return true;
}

void Editor::ShowOpenDialog()
{
    if (batchPaths_.size() > 1) {
        ShowToast(L"Open another selection from Explorer in a new editing session.");
        return;
    }
    if (saving_) {
        ShowToast(L"Wait for the current copy to finish saving before opening another image.");
        return;
    }
    if (Dirty()) {
        ShowToast(L"Save or undo your edits before opening another image.");
        return;
    }
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    const COMDLG_FILTERSPEC filters[] = { { L"Images", OpenDialogPattern() }, { L"All files", L"*.*" } };
    dialog->SetFileTypes(2, filters);
    if (!path_.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(DirOf(path_).c_str(), nullptr, IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
    }
    ComPtr<IShellItem> result;
    PWSTR chosen = nullptr;
    if (SUCCEEDED(dialog->Show(hwnd_)) && SUCCEEDED(dialog->GetResult(&result)) &&
        SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) {
        const std::wstring path = chosen;
        CoTaskMemFree(chosen);
        tool_ = Tool::Adjust;
        Load(path);
    }
}

}  // namespace

int RunEditor(HINSTANCE instance, const std::wstring& path, int showCommand, const std::vector<std::wstring>& batch)
{
    Editor editor;
    return editor.Run(instance, path, showCommand, batch);
}
