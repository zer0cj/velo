#include "fileops.h"

#include "decoder.h"

#include <propvarutil.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>

#include <initguid.h>
#include <propkey.h>

#include <set>

namespace {

std::mutex gSavingMu;
std::multiset<std::wstring> gSaving;

void MarkSaving(const std::wstring& path, bool saving)
{
    std::lock_guard lock(gSavingMu);
    const std::wstring key = ToLower(path);
    if (saving) {
        gSaving.insert(key);
    } else if (auto it = gSaving.find(key); it != gSaving.end()) {
        gSaving.erase(it);
    }
}

// The shell's "Print Pictures" wizard, which accepts images dropped onto it.
const CLSID kPrintPhotosDropTarget = { 0x60fd46de, 0xf830, 0x4894, { 0xa6, 0x28, 0x6f, 0xa8, 0x1b, 0xc0, 0x19, 0x0d } };

// Refuses any delete that would not go to the Recycle Bin.
class RecycleSink final : public IFileOperationProgressSink {
public:
    bool wouldDeletePermanently = false;
    bool recycled = false;

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (riid == IID_IUnknown || riid == __uuidof(IFileOperationProgressSink)) {
            *ppv = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override { return --refs_; }  // lives on the stack

    IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override
    {
        if (!(flags & TSF_DELETE_RECYCLE_IF_POSSIBLE)) {
            wouldDeletePermanently = true;
            return E_ABORT;
        }
        return S_OK;
    }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT hr, IShellItem* created) override
    {
        recycled = SUCCEEDED(hr) && created != nullptr;
        return S_OK;
    }

    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }

private:
    ULONG refs_ = 1;
};

HRESULT ReadFileOrientation(IWICImagingFactory* f, const std::wstring& path, Orient& orient, UINT& frames)
{
    ComPtr<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                                  &decoder));
    RETURN_IF_FAILED(decoder->GetFrameCount(&frames));
    ComPtr<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));
    orient = Orient::FromExif(ReadExifOrientation(frame.Get()));
    return S_OK;
}

// JPEG and TIFF: change only the orientation tag, through the Windows property
// system. The compressed image data is not touched, so there is no quality loss.
HRESULT WriteOrientationTag(const std::wstring& path, int code)
{
    ComPtr<IPropertyStore> store;
    RETURN_IF_FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_READWRITE, IID_PPV_ARGS(&store)));
    PROPVARIANT value;
    RETURN_IF_FAILED(InitPropVariantFromUInt16(static_cast<USHORT>(code), &value));
    const HRESULT hr = store->SetValue(PKEY_Photo_Orientation, value);
    PropVariantClear(&value);
    RETURN_IF_FAILED(hr);
    return store->Commit();
}

// PNG and BMP: re-save the rotated pixels in the same lossless format and pixel
// format, keeping the colour profile.
HRESULT WriteRotatedPixels(IWICImagingFactory* f, const std::wstring& path, const Orient& delta, const std::wstring& temp)
{
    ComPtr<IWICBitmapDecoder> decoder;
    RETURN_IF_FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                                  &decoder));
    GUID container{};
    RETURN_IF_FAILED(decoder->GetContainerFormat(&container));
    ComPtr<IWICBitmapFrameDecode> frame;
    RETURN_IF_FAILED(decoder->GetFrame(0, &frame));

    const Orient total = Orient::FromExif(ReadExifOrientation(frame.Get())).Then(delta);
    UINT w = 0, h = 0;
    RETURN_IF_FAILED(frame->GetSize(&w, &h));
    WICPixelFormatGUID format{};
    RETURN_IF_FAILED(frame->GetPixelFormat(&format));
    UINT bpp = BitsPerPixel(f, format);

    ComPtr<IWICBitmapSource> source = frame;
    ComPtr<IWICPalette> palette;
    if (bpp == 0 || bpp % 8 != 0) {
        // 1, 2 and 4-bit images: widen to 32-bit BGRA, which is still lossless.
        ComPtr<IWICFormatConverter> converter;
        RETURN_IF_FAILED(f->CreateFormatConverter(&converter));
        RETURN_IF_FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                               nullptr, 0, WICBitmapPaletteTypeCustom));
        source = converter;
        format = GUID_WICPixelFormat32bppBGRA;
        bpp = 32;
    } else {
        ComPtr<IWICPalette> p;
        if (SUCCEEDED(f->CreatePalette(&p)) && SUCCEEDED(frame->CopyPalette(p.Get()))) palette = p;
    }

    const UINT bytesPerPixel = bpp / 8;
    const UINT stride = w * bytesPerPixel;
    std::vector<BYTE> in(static_cast<size_t>(stride) * h);
    RETURN_IF_FAILED(source->CopyPixels(nullptr, stride, static_cast<UINT>(in.size()), in.data()));

    const bool swap = total.SwapsAxes();
    const UINT W = swap ? h : w, H = swap ? w : h;
    const UINT outStride = W * bytesPerPixel;
    std::vector<BYTE> out(static_cast<size_t>(outStride) * H);
    for (UINT Y = 0; Y < H; ++Y) {
        for (UINT X = 0; X < W; ++X) {
            // Doubled, centred coordinates keep the mapping exact in integers.
            const int X2 = static_cast<int>(2 * X + 1) - static_cast<int>(W);
            const int Y2 = static_cast<int>(2 * Y + 1) - static_cast<int>(H);
            const int x2 = total.a * X2 + total.c * Y2;  // inverse = transpose
            const int y2 = total.b * X2 + total.d * Y2;
            const UINT x = static_cast<UINT>((x2 + static_cast<int>(w) - 1) / 2);
            const UINT y = static_cast<UINT>((y2 + static_cast<int>(h) - 1) / 2);
            memcpy(&out[static_cast<size_t>(Y) * outStride + static_cast<size_t>(X) * bytesPerPixel],
                   &in[static_cast<size_t>(y) * stride + static_cast<size_t>(x) * bytesPerPixel], bytesPerPixel);
        }
    }

    double dpiX = 0, dpiY = 0;
    frame->GetResolution(&dpiX, &dpiY);

    UINT contextCount = 0;
    std::vector<ComPtr<IWICColorContext>> contexts;
    std::vector<IWICColorContext*> rawContexts;
    if (SUCCEEDED(frame->GetColorContexts(0, nullptr, &contextCount)) && contextCount > 0) {
        contexts.resize(contextCount);
        for (auto& c : contexts) {
            f->CreateColorContext(&c);
            rawContexts.push_back(c.Get());
        }
        if (FAILED(frame->GetColorContexts(contextCount, rawContexts.data(), &contextCount))) rawContexts.clear();
    }

    ComPtr<IWICStream> stream;
    RETURN_IF_FAILED(f->CreateStream(&stream));
    RETURN_IF_FAILED(stream->InitializeFromFilename(temp.c_str(), GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    RETURN_IF_FAILED(f->CreateEncoder(container, nullptr, &encoder));
    RETURN_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frameOut;
    ComPtr<IPropertyBag2> props;
    RETURN_IF_FAILED(encoder->CreateNewFrame(&frameOut, &props));
    RETURN_IF_FAILED(frameOut->Initialize(props.Get()));
    RETURN_IF_FAILED(frameOut->SetSize(W, H));
    if (dpiX > 0 && dpiY > 0) frameOut->SetResolution(swap ? dpiY : dpiX, swap ? dpiX : dpiY);
    WICPixelFormatGUID outFormat = format;
    RETURN_IF_FAILED(frameOut->SetPixelFormat(&outFormat));
    if (palette) frameOut->SetPalette(palette.Get());
    if (!rawContexts.empty()) frameOut->SetColorContexts(static_cast<UINT>(rawContexts.size()), rawContexts.data());

    if (outFormat == format) {
        RETURN_IF_FAILED(frameOut->WritePixels(H, outStride, static_cast<UINT>(out.size()), out.data()));
    } else {
        ComPtr<IWICBitmap> bitmap;
        RETURN_IF_FAILED(f->CreateBitmapFromMemory(W, H, format, outStride, static_cast<UINT>(out.size()), out.data(),
                                                   &bitmap));
        ComPtr<IWICFormatConverter> converter;
        RETURN_IF_FAILED(f->CreateFormatConverter(&converter));
        RETURN_IF_FAILED(converter->Initialize(bitmap.Get(), outFormat, WICBitmapDitherTypeNone, nullptr, 0,
                                               WICBitmapPaletteTypeCustom));
        RETURN_IF_FAILED(frameOut->WriteSource(converter.Get(), nullptr));
    }
    RETURN_IF_FAILED(frameOut->Commit());
    return encoder->Commit();
}

HRESULT ReplaceWithRotated(IWICImagingFactory* f, const std::wstring& path, const Orient& delta)
{
    const std::wstring temp = path + L".velo-tmp";
    HRESULT hr = WriteRotatedPixels(f, path, delta, temp);  // all WIC objects released on return
    if (SUCCEEDED(hr) &&
        !ReplaceFileW(path.c_str(), temp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) &&
        !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(hr)) DeleteFileW(temp.c_str());
    return hr;
}

RotateResult SaveRotation(IWICImagingFactory* f, const RotateJob& job)
{
    RotateResult result{ job.path, job.delta };
    const std::wstring ext = LowerExt(job.path);
    const bool jpeg = ext == L"jpg" || ext == L"jpeg" || ext == L"jpe" || ext == L"jfif";
    const bool tiff = ext == L"tif" || ext == L"tiff";
    const bool lossless = ext == L"png" || ext == L"bmp";

    HRESULT hr = E_FAIL;
    if (jpeg || tiff) {
        Orient current;
        UINT frames = 1;
        hr = ReadFileOrientation(f, job.path, current, frames);
        if (SUCCEEDED(hr) && tiff && frames > 1) {
            result.unsupported = true;
            result.message = L"Rotation isn't saved for multi-page TIFF files yet.";
            return result;
        }
        const Orient target = current.Then(job.delta);
        if (SUCCEEDED(hr)) hr = WriteOrientationTag(job.path, target.ToExif());
        if (SUCCEEDED(hr)) {
            Orient written;
            if (FAILED(ReadFileOrientation(f, job.path, written, frames)) || !(written == target)) hr = E_FAIL;
        }
    } else if (lossless) {
        hr = ReplaceWithRotated(f, job.path, job.delta);
    } else {
        result.unsupported = true;
        result.message = L"Rotation isn't saved for ." + ext +
                         L" files yet, because it would mean re-compressing the image.";
        return result;
    }

    if (SUCCEEDED(hr)) {
        result.saved = true;
        GetLastWriteTime(job.path, result.lastWrite);
    } else {
        result.message = L"Couldn't save the rotation of " + FileNameOf(job.path) + L". " + SystemMessage(hr);
    }
    return result;
}

}  // namespace

std::wstring SystemMessage(HRESULT hr)
{
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   static_cast<DWORD>(hr), 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring message = text ? text : L"";
    LocalFree(text);
    while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r' || message.back() == L' '))
        message.pop_back();
    return message;
}

void WaitUntilSaved(const std::wstring& path, DWORD timeoutMs)
{
    for (DWORD waited = 0; waited < timeoutMs && IsSaving(path); waited += 20) Sleep(20);
}

HRESULT PrintImages(const std::vector<std::wstring>& paths)
{
    if (paths.empty()) return E_INVALIDARG;
    std::vector<PIDLIST_ABSOLUTE> pidls;
    HRESULT hr = S_OK;
    for (const auto& p : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        hr = SHParseDisplayName(p.c_str(), nullptr, &pidl, 0, nullptr);
        if (FAILED(hr)) break;
        pidls.push_back(pidl);
    }
    ComPtr<IShellItemArray> items;
    ComPtr<IDataObject> data;
    ComPtr<IDropTarget> target;
    if (SUCCEEDED(hr))
        hr = SHCreateShellItemArrayFromIDLists(static_cast<UINT>(pidls.size()),
                                               const_cast<PCIDLIST_ABSOLUTE_ARRAY>(pidls.data()), &items);
    for (auto pidl : pidls) CoTaskMemFree(pidl);
    if (SUCCEEDED(hr)) hr = items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(kPrintPhotosDropTarget, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&target));
    if (SUCCEEDED(hr)) {
        DWORD effect = DROPEFFECT_COPY;
        const POINTL origin{ 0, 0 };
        hr = target->DragEnter(data.Get(), MK_LBUTTON, origin, &effect);
        effect = DROPEFFECT_COPY;
        if (SUCCEEDED(hr)) hr = target->Drop(data.Get(), MK_LBUTTON, origin, &effect);
    }
    return hr;
}

bool IsSaving(const std::wstring& path)
{
    std::lock_guard lock(gSavingMu);
    return gSaving.count(ToLower(path)) > 0;
}

RecycleResult RecycleFiles(HWND owner, const std::vector<std::wstring>& paths)
{
    RecycleResult result;
    ComPtr<IFileOperation> op;
    if (paths.empty() || FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))))
        return result;
    // FOF_WANTNUKEWARNING is a second safety net: Windows asks before any
    // permanent delete that slips past the sink.
    op->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI |
                          FOF_WANTNUKEWARNING);
    op->SetOwnerWindow(owner);

    bool queued = false;
    for (const auto& path : paths) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
            SUCCEEDED(op->DeleteItem(item.Get(), nullptr)))
            queued = true;
    }
    if (!queued) return result;

    RecycleSink sink;
    DWORD cookie = 0;
    op->Advise(&sink, &cookie);
    op->PerformOperations();
    op->Unadvise(cookie);

    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    result.noRecycleBin = sink.wouldDeletePermanently || aborted;
    // Report what actually left the folder: an aborted operation may have
    // recycled some files before it stopped.
    for (const auto& path : paths)
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) result.recycled.push_back(path);
    return result;
}

RecycleOutcome RecycleFile(HWND owner, const std::wstring& path)
{
    const RecycleResult r = RecycleFiles(owner, { path });
    if (!r.recycled.empty()) return RecycleOutcome::Recycled;
    return r.noRecycleBin ? RecycleOutcome::NoRecycleBin : RecycleOutcome::Failed;
}

void OpenContainingFolder(const std::wstring& path)
{
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    }
}

FileWorker::~FileWorker() { Stop(); }

void FileWorker::Start(HWND notify)
{
    notify_ = notify;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void FileWorker::Stop()
{
    {
        std::lock_guard lock(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void FileWorker::Queue(RotateJob job)
{
    MarkSaving(job.path, true);
    {
        std::lock_guard lock(mu_);
        jobs_.push_back(std::move(job));
    }
    cv_.notify_all();
}

std::vector<RotateResult> FileWorker::TakeResults()
{
    std::lock_guard lock(mu_);
    return std::exchange(results_, {});
}

void FileWorker::Run()
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        ComPtr<IWICImagingFactory> factory;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        for (;;) {
            RotateJob job;
            {
                std::unique_lock lock(mu_);
                cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
                if (jobs_.empty()) break;  // stopping, and the queue is drained
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            RotateResult result = factory ? SaveRotation(factory.Get(), job) : RotateResult{ job.path, job.delta };
            MarkSaving(job.path, false);
            {
                std::lock_guard lock(mu_);
                results_.push_back(std::move(result));
            }
            PostMessageW(notify_, WM_APP_FILE_OP_DONE, 0, 0);
        }
    }
    CoUninitialize();
}
