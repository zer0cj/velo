#include "../build/viewer-testable.cpp"
#include <stdexcept>

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
    std::printf("PASS: %s\n", message);
}
struct MenuCheck { bool seen = false, commands = false, creation = false, blankSelectionDisabled = false; };
LRESULT CALLBACK InspectContextMenu(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    if (msg == WM_INITMENUPOPUP) {
        auto& check = *reinterpret_cast<MenuCheck*>(data);
        const HMENU menu = reinterpret_cast<HMENU>(wp);
        if (GetMenuItemCount(menu) == 6) {
            check.seen = true;
            wchar_t copy[64]{}, paste[64]{}, remove[64]{};
            GetMenuStringW(menu, 1, copy, 64, MF_BYPOSITION);
            GetMenuStringW(menu, 2, paste, 64, MF_BYPOSITION);
            GetMenuStringW(menu, 3, remove, 64, MF_BYPOSITION);
            check.commands = std::wstring(copy).starts_with(L"Copy") && std::wstring(paste).starts_with(L"Paste") &&
                std::wstring(remove).starts_with(L"Delete");
            const HMENU create = GetSubMenu(menu, 5);
            check.creation = create && GetMenuItemCount(create) == 2;
            check.blankSelectionDisabled = (GetMenuState(menu, 1, MF_BYPOSITION) & MF_GRAYED) &&
                (GetMenuState(menu, 3, MF_BYPOSITION) & MF_GRAYED);
        }
        PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
// Opening test folders adds them to Recent; put the user's list back however the run ends.
struct RestoreRecentFolders {
    std::vector<std::wstring> saved = LoadRecentFolders();
    ~RestoreRecentFolders() {
        for (int i = 0; i < 8; ++i)  // settings.cpp keeps eight recent folders
            WriteSettingString(L"Recent", (L"Folder" + std::to_wstring(i)).c_str(),
                i < static_cast<int>(saved.size()) ? saved[i] : L"");
    }
};
int main() {
    RestoreRecentFolders restoreRecent;
    OleInitialize(nullptr);
    try {
        Viewer v;
        v.instance_ = GetModuleHandleW(nullptr);
        v.hwnd_ = CreateWindowExW(0, L"STATIC", L"Explorer tests", WS_OVERLAPPEDWINDOW,
            0, 0, 1280, 800, nullptr, nullptr, v.instance_, nullptr);
        v.dpi_ = 96;
        v.CreateTextResources();
        Check(v.CreateDevice(), "viewer graphics created");
        wchar_t cwd[4096]; GetCurrentDirectoryW(4096, cwd);
        v.dir_ = JoinPath(cwd, L"build\\explorer-test-" + std::to_wstring(GetCurrentProcessId()));
        CreateDirectoryW(v.dir_.c_str(), nullptr);
        std::vector<std::wstring> paths;
        for (int i = 0; i < 12; ++i) {
            paths.push_back(JoinPath(v.dir_, L"Original " + std::to_wstring(i) + L".png"));
            Check(SUCCEEDED(SaveImagePixels(std::vector<uint32_t>(64 * 48, 0xFF306090 + i * 0x10000), 64, 48, 96,
                L"", {ExportFormat::Png, 0, 92}, paths.back())), "test image created");
        }
        v.SetItems(paths);
        v.index_ = 0;
        Entry entry;
        entry.path = paths[0]; entry.storedW = entry.pixW = 64; entry.storedH = entry.pixH = 48;
        std::vector<uint32_t> pixels(64 * 48, 0xFF306090);
        v.dc_->CreateBitmap(D2D1::SizeU(64, 48), pixels.data(), 64 * 4,
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &entry.bitmap);
        v.currentKey_ = v.shownKey_ = KeyFor(paths[0], 0);
        v.cache_[v.currentKey_] = entry;
        const auto c = v.ClientDip();
        v.center_ = { c.width / 2, c.height / 2 };
        const LPARAM point = MAKELPARAM(static_cast<int>(v.center_.x), static_cast<int>(v.center_.y));
        const auto edit = v.EditButtonRect();
        int hotIndex = -1;
        Check(edit.right > edit.left && edit.left > v.VeloRect().right && edit.right <= v.CaptionRect(0).left,
            "quick view shows a small Edit button in the top bar");
        Check(v.HitUi({ (edit.left + edit.right) / 2, (edit.top + edit.bottom) / 2 }, &hotIndex) == Hot::EditButton,
            "Edit button is clickable");
        v.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON, point);
        Check(v.browse_, "photo double-click opens explorer in the same window");
        Check(v.EditButtonRect().right <= v.EditButtonRect().left, "explorer uses its own Edit action instead");
        for (int width : {600, 900, 1280}) {
            SetWindowPos(v.hwnd_, nullptr, 0, 0, width, 800, SWP_NOMOVE | SWP_NOZORDER);
            v.stripScroll_ = 0;
            const auto cells = v.StripCells();
            Check(cells.right > cells.left && cells.bottom > cells.top, "responsive grid has usable area");
            const auto r = v.ThumbRect(0);
            Check(v.ThumbAt({ (r.left + r.right) / 2, (r.top + r.bottom) / 2 }) == 0, "grid hit testing matches thumbnail");
            for (int i = 0; i < 5; ++i) {
                const auto action = v.WorkspaceActionRect(i);
                Check(action.right <= v.StripRect().right && action.bottom < cells.top, "toolbar fits workspace");
            }
        }
        auto dragDivider = [&](int id, float dx, float dy) {
            const auto r = v.SplitterRect(id);
            const int x = static_cast<int>((r.left + r.right) / 2);
            const int y = static_cast<int>((r.top + r.bottom) / 2);
            Check(v.SplitterAt({static_cast<float>(x), static_cast<float>(y)}) == id, "divider hit test");
            v.OnLButtonDown(MK_LBUTTON, MAKELPARAM(x, y));
            Check(v.splitterDrag_ == id, "divider drag captured");
            const auto destination = MAKELPARAM(x + static_cast<int>(dx), y + static_cast<int>(dy));
            v.OnMouseMove(destination);
            v.OnLButtonUp(destination);
            Check(v.splitterDrag_ == 0, "divider drag released");
        };
        const float folderBefore = v.LibraryRect().right;
        dragDivider(1, 64, 0);
        Check(v.LibraryRect().right > folderBefore + 60, "folder pane widens independently");
        const float rightBefore = v.Details().panel.left;
        dragDivider(2, -80, 0);
        Check(v.Details().panel.left < rightBefore - 75, "info and preview pane widens independently");
        const float previewBefore = v.Details().preview.top;
        dragDivider(3, 0, -140);
        Check(v.Details().preview.top < previewBefore - 135 && v.Details().maxScroll > 0,
            "horizontal divider enlarges preview and makes overflowing info scrollable");
        dragDivider(1, 4000, 0);
        Check(v.StripRect().right - v.StripRect().left >= 279, "drag leaves a usable explorer column");
        dragDivider(3, 0, 4000);
        Check(v.Details().preview.bottom - v.Details().preview.top >= 39, "drag keeps preview visible");
        for (int id = 1; id <= 3; ++id) {
            const auto r = v.SplitterRect(id);
            v.WndProc(WM_LBUTTONDBLCLK, MK_LBUTTON,
                MAKELPARAM(static_cast<int>((r.left + r.right) / 2), static_cast<int>((r.top + r.bottom) / 2)));
        }
        Check(v.folderWidth_ == kLibraryWidth && v.detailsWidth_ == kDetailsWidth && v.infoFraction_ == .60f,
            "double-click restores default divider sizes");
        v.ClickThumb(0, false, false);
        v.ClickThumb(2, true, false);
        Check(v.Targets().size() == 2, "Ctrl-click selects multiple images");
        v.ClickThumb(5, false, true);
        Check(v.Targets().size() == 4, "Shift-click selects a range");
        v.SelectAll();
        Check(v.Targets().size() == 12, "select all targets the whole folder");
        v.StartExport();
        Check(v.exportTargets_.size() == 12 && v.dialog_ == Dialog::Export, "batch resize/save uses entire selection");
        v.CloseDialog();
        // Render the workspace offscreen so its layout can be inspected after testing.
        for (const auto& path : paths) {
            Thumb thumb; thumb.bitmap = entry.bitmap; thumb.pixW = 64; thumb.pixH = 48;
            v.thumbCache_[path] = thumb;
        }
        v.stripScroll_ = 0;
        v.Render();
        const auto size = v.backBuffer_->GetPixelSize();
        const auto format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        ComPtr<ID2D1Bitmap1> target, read;
        Check(SUCCEEDED(v.dc_->CreateBitmap(size, nullptr, 0,
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, 96, 96), &target)), "workspace render target created");
        v.dc_->SetTarget(target.Get()); v.dc_->SetDpi(96, 96);
        v.dc_->BeginDraw(); v.dc_->Clear(Color(kBackground));
        v.DrawStrip();
        if (v.LibraryVisible()) v.DrawLibrary();
        if (v.DetailsVisible()) v.DrawDetails();
        v.DrawSplitters();
        v.DrawBar(1.f);
        Check(SUCCEEDED(v.dc_->EndDraw()), "workspace rendered without graphics errors");
        v.dc_->SetTarget(nullptr);
        v.dc_->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, 96, 96), &read);
        read->CopyFromBitmap(nullptr, target.Get(), nullptr);
        D2D1_MAPPED_RECT mapped{};
        Check(SUCCEEDED(read->Map(D2D1_MAP_OPTIONS_READ, &mapped)), "workspace preview readable");
        std::vector<uint32_t> preview(static_cast<size_t>(size.width) * size.height);
        for (UINT y = 0; y < size.height; ++y)
            memcpy(preview.data() + static_cast<size_t>(y) * size.width, mapped.bits + y * mapped.pitch, size.width * 4);
        read->Unmap();
        Check(SUCCEEDED(SaveImagePixels(std::move(preview), size.width, size.height, 96, L"",
            {ExportFormat::Png, 0, 92}, JoinPath(cwd, L"build\\explorer-preview.png"))), "workspace preview saved");
        std::vector<RenamePair> plan;
        std::wstring error;
        Check(PlanBatchRename(paths, L"Holiday {n}", plan, error), "numbered rename planned");
        Check(FileNameOf(plan[0].to) == L"Holiday 001.png" && FileNameOf(plan[11].to) == L"Holiday 012.png", "numbering and extensions preserved");
        Check(!PlanBatchRename(paths, L"../{n}", plan, error), "rename rejects directory traversal");
        Check(!PlanBatchRename(paths, L"CON.{n}", plan, error), "rename rejects reserved device names");
        Check(!PlanBatchRename(paths, L"Photo", plan, error), "rename requires sequence token");
        v.StartRename();
        SetWindowTextW(v.field_, L"Holiday {n}");
        v.ConfirmRename();
        Check(v.Targets().size() == 12, "batch rename preserves selection");
        for (const auto& path : v.Targets()) Check(FileNameOf(path).starts_with(L"Holiday ") &&
            GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES, "batch rename wrote correct filename");
        Check(!PlanBatchRename(paths, L"Holiday {n}", plan, error), "rename refuses existing destination files");
        MenuCheck menu;
        SetWindowSubclass(v.hwnd_, InspectContextMenu, 42, reinterpret_cast<DWORD_PTR>(&menu));
        const auto background = v.StripRect();
        POINT menuPoint{static_cast<LONG>(background.left + 20), static_cast<LONG>(background.bottom - 12)};
        ClientToScreen(v.hwnd_, &menuPoint);
        v.ShowContextMenu(MAKELPARAM(menuPoint.x, menuPoint.y));
        RemoveWindowSubclass(v.hwnd_, InspectContextMenu, 42);
        Check(menu.seen && menu.commands && menu.creation, "native context menu contains Copy, Paste, Delete and New submenu");
        Check(menu.blankSelectionDisabled, "blank-area menu disables Copy and Delete");
        // Context-menu file operations use isolated files inside this test folder.
        v.treeDir_ = v.dir_;
        v.StartNewItem(true, v.dir_);
        Check(v.dialog_ == Dialog::NewFolder, "New folder opens name dialog");
        SetWindowTextW(v.field_, L"My new folder");
        v.ConfirmNewItem();
        const auto newFolder = JoinPath(v.dir_, L"My new folder");
        Check(GetFileAttributesW(newFolder.c_str()) & FILE_ATTRIBUTE_DIRECTORY, "named folder created");
        v.StartNewItem(false, v.dir_);
        SetWindowTextW(v.field_, L"My notes");
        v.ConfirmNewItem();
        const auto document = JoinPath(v.dir_, L"My notes.txt");
        Check(GetFileAttributesW(document.c_str()) != INVALID_FILE_ATTRIBUTES, "named text document gets txt extension");
        v.EnsureLibraryRows();
        Check(std::any_of(v.libRows_.begin(), v.libRows_.end(), [&](const auto& row) {
            return row.kind == RowKind::Document && row.path == document;
        }), "created document visible in sidebar");
        v.StartNewItem(false, v.dir_);
        SetWindowTextW(v.field_, L"My notes.txt");
        v.ConfirmNewItem();
        Check(v.dialog_ == Dialog::NewText && !v.dialogError_.empty(), "duplicate create rejected without overwrite");
        v.CloseDialog();
        std::wstring created;
        Check(CreateExplorerItem(v.dir_, L"../outside", true, created) == E_INVALIDARG,
            "new item name cannot leave the target folder");
        Check(CreateExplorerItem(v.dir_, L"CON.txt", false, created) == E_INVALIDARG,
            "reserved device filename rejected");
        Check(CreateExplorerItem(v.dir_, L"trailing.", false, created) == E_INVALIDARG,
            "trailing period rejected");
        Check(SUCCEEDED(PasteExplorerFiles(v.hwnd_, { document }, newFolder)), "paste copies files to target folder");
        Check(GetFileAttributesW(document.c_str()) != INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(JoinPath(newFolder, L"My notes.txt").c_str()) != INVALID_FILE_ATTRIBUTES,
            "paste retains source and creates destination");
        Check(SUCCEEDED(PasteExplorerFiles(v.hwnd_, { document }, newFolder)), "paste collision creates another copy");
        WIN32_FIND_DATAW copied{};
        HANDLE scan = FindFirstFileW(JoinPath(newFolder, L"*.txt").c_str(), &copied);
        int copies = 0;
        if (scan != INVALID_HANDLE_VALUE) { do { ++copies; } while (FindNextFileW(scan, &copied)); FindClose(scan); }
        Check(copies == 2, "paste preserves existing file on name collision");
        Check(SUCCEEDED(PasteExplorerFiles(v.hwnd_, { newFolder }, v.dir_)), "folder paste supports duplicate folder names");
        const auto disposable = JoinPath(newFolder, L"My notes.txt");
        const auto recycled = RecycleFiles(v.hwnd_, { disposable });
        Check(!recycled.recycled.empty() || GetFileAttributesW(disposable.c_str()) != INVALID_FILE_ATTRIBUTES,
            "delete recycles test file or leaves it intact when recycling is unavailable");
        v.SetBrowse(false);
        Check(!v.browse_ && v.selected_.empty(), "View photo returns to quick view");
        {
            // Quick edit's Explorer button hands the image back to this window.
            const std::wstring target = v.PathAt(3);
            COPYDATASTRUCT data{ kCopyDataExplore, static_cast<DWORD>(target.size() * sizeof(wchar_t)),
                                 const_cast<wchar_t*>(target.data()) };
            Check(v.WndProc(WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == TRUE && v.browse_ && v.index_ == 3,
                "Quick edit's Explorer button opens Explorer on the same image");
            COPYDATASTRUCT other{ 1, data.cbData, data.lpData };
            Check(v.WndProc(WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&other)) == FALSE, "unrelated copy data ignored");
            v.SetBrowse(false);
        }
        const auto sourceDir = v.dir_;
        const auto dragA = JoinPath(sourceDir, L"Drag A.png"), dragB = JoinPath(sourceDir, L"Drag B.png");
        for (const auto& path : {dragA, dragB})
            Check(SUCCEEDED(SaveImagePixels(std::vector<uint32_t>(4, 0xff408060), 2, 2, 96, L"",
                {ExportFormat::Png, 0, 92}, path)), "drag fixture created");
        Check(v.OpenDropped({dragA, dragB, dragA}), "multiple dropped images accepted");
        Check(v.browse_ && v.items_.size() == 2 && v.selected_.size() == 2, "drop opens deduplicated selected explorer collection");
        Check(!v.OpenDropped({document}), "unsupported document drop rejected");
        Check(v.OpenDropped({sourceDir}), "folder drop opens explorer");
        {
            // The folder tree: places and drives, expanded down to the open folder.
            v.EnsureLibraryRows();
            auto rowOf = [&](const std::wstring& path) {
                for (int i = 0; i < static_cast<int>(v.libRows_.size()); ++i)
                    if (v.libRows_[i].kind == RowKind::Folder && SamePath(v.libRows_[i].path, path)) return i;
                return -1;
            };
            const std::wstring drive = sourceDir.substr(0, 3);
            const int driveRow = rowOf(drive), openRow = rowOf(sourceDir), parentRow = rowOf(DirOf(sourceDir));
            Check(driveRow >= 0 && v.libRows_[driveRow].depth == 0, "folder tree lists drives at the top level");
            Check(openRow > driveRow && v.libRows_[openRow].active && v.libRows_[openRow].expanded,
                "open folder is revealed and expanded in the tree");
            Check(parentRow >= 0 && v.libRows_[parentRow].expanded && v.libRows_[openRow].depth == v.libRows_[parentRow].depth + 1,
                "tree nests folders under their parents");
            Check(rowOf(newFolder) > openRow, "subfolders listed under the open folder");
            v.libScroll_ = 0;
            const auto rowRect = v.LibraryRowRect(parentRow), panel = v.LibraryRect();
            v.libScroll_ = std::max(0.f, rowRect.top - panel.top - 40);
            const auto c2 = v.LibraryChevronRect(parentRow);
            const LPARAM at = MAKELPARAM(static_cast<int>((c2.left + c2.right) / 2), static_cast<int>((c2.top + c2.bottom) / 2));
            v.OnLButtonDown(0, at); v.OnLButtonUp(at);
            v.EnsureLibraryRows();
            Check(rowOf(sourceDir) < 0 && !v.libRows_[rowOf(DirOf(sourceDir))].expanded, "chevron collapses a folder");
            Check(SamePath(v.dir_, sourceDir), "collapsing doesn't change the open folder");
            v.OnLButtonDown(0, at); v.OnLButtonUp(at);
            v.EnsureLibraryRows();
            Check(rowOf(sourceDir) >= 0 && rowOf(newFolder) >= 0, "chevron expands it again");
        }
        v.selected_ = {dragA, dragB};
        const int dragIndex = v.IndexOfPath(dragA);
        const auto thumb = v.ThumbRect(dragIndex);
        const auto press = MAKELPARAM(static_cast<int>((thumb.left + thumb.right) / 2), static_cast<int>((thumb.top + thumb.bottom) / 2));
        v.OnLButtonDown(0, press);
        Check(v.selected_.size() == 2, "starting a drag preserves existing multiple selection");
        v.pendingImageDrag_ = -1; ReleaseCapture();
        v.EnsureLibraryRows();
        int folderRow = -1;
        for (int i = 0; i < static_cast<int>(v.libRows_.size()); ++i)
            if (SamePath(v.libRows_[i].path, newFolder)) folderRow = i;
        Check(folderRow >= 0, "destination folder visible in library model");
        auto row = v.LibraryRowRect(folderRow);
        const auto panel = v.LibraryRect();
        v.libScroll_ += std::max(0.f, row.bottom - panel.bottom + 8);
        row = v.LibraryRowRect(folderRow);
        POINT dropPoint{static_cast<LONG>((row.left + row.right) / 2), static_cast<LONG>((row.top + row.bottom) / 2)};
        ClientToScreen(v.hwnd_, &dropPoint);
        const std::vector<std::wstring> dragPaths{dragA, dragB};
        FileDragEvent drag{dragPaths, {dropPoint.x, dropPoint.y}, 0, DROPEFFECT_COPY | DROPEFFECT_MOVE};
        v.sourceDrag_ = true;
        Check(v.HandleFileDrag(drag, false) == DROPEFFECT_COPY && v.dropFolderRow_ == folderRow,
              "folder hover offers copy and highlights destination");
        // Exercise the OLE data object and target through the actual window message handler.
        auto forwardDrop = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) -> LRESULT {
            if (msg >= WM_APP_DRAG_QUERY && msg <= WM_APP_DRAG_LEAVE)
                return reinterpret_cast<Viewer*>(data)->WndProc(msg, wp, lp);
            return DefSubclassProc(hwnd, msg, wp, lp);
        };
        SetWindowSubclass(v.hwnd_, forwardDrop, 43, reinterpret_cast<DWORD_PTR>(&v));
        ComPtr<IDataObject> data;
        Check(SUCCEEDED(ImageDragData(dragPaths, &data)), "selected images produce shell drag data");
        ComPtr<FileDropTarget> dropTarget; dropTarget.Attach(new FileDropTarget(v.hwnd_));
        Check(SUCCEEDED(RegisterDragDrop(v.hwnd_, dropTarget.Get())), "window registers as OLE drop target");
        DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        dropTarget->DragEnter(data.Get(), MK_LBUTTON, drag.screen, &effect);
        Check(effect == DROPEFFECT_COPY, "OLE cursor reports copy by default");
        effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        dropTarget->Drop(data.Get(), 0, drag.screen, &effect);
        Check(effect == DROPEFFECT_COPY && GetFileAttributesW(dragA.c_str()) != INVALID_FILE_ATTRIBUTES &&
              GetFileAttributesW(JoinPath(newFolder, L"Drag A.png").c_str()) != INVALID_FILE_ATTRIBUTES,
              "OLE drop copies files while retaining originals");
        drag.keys = MK_SHIFT;
        Check(v.HandleFileDrag(drag, false) == DROPEFFECT_MOVE, "Shift-drag offers move");
        effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        dropTarget->Drop(data.Get(), MK_SHIFT, drag.screen, &effect);
        Check(effect == DROPEFFECT_MOVE && GetFileAttributesW(dragA.c_str()) == INVALID_FILE_ATTRIBUTES &&
              GetFileAttributesW(dragB.c_str()) == INVALID_FILE_ATTRIBUTES, "Shift-drop moves every selected source");
        Check(GetFileAttributesW(JoinPath(newFolder, L"Drag A.png").c_str()) != INVALID_FILE_ATTRIBUTES,
              "move collision preserves existing destination");
        Check(v.IndexOfPath(dragA) < 0 && v.IndexOfPath(dragB) < 0, "explorer refresh removes moved sources");
        RevokeDragDrop(v.hwnd_); RemoveWindowSubclass(v.hwnd_, forwardDrop, 43);
        ImageDragSource* dragSource = new ImageDragSource;
        Check(dragSource->QueryContinueDrag(TRUE, MK_LBUTTON) == DRAGDROP_S_CANCEL, "Escape cancels dragging");
        dragSource->Release();
        v.sourceDrag_ = false;
        v.decoder_.Start(v.hwnd_, WM_APP_DECODED, 2);
        v.selected_ = {v.items_.front(), v.items_.back()};
        v.ToggleComparison();
        Check(v.comparison_.size() == 2, "comparison opens selected photos in collection order");
        const auto compareDeadline = GetTickCount64() + 15000;
        while (GetTickCount64() < compareDeadline) {
            v.OnDecoded();
            if (v.Find(KeyFor(v.comparison_.back(), 0))) break;
            Sleep(5);
        }
        Check(v.Find(KeyFor(v.comparison_.back(), 0)) && v.Find(KeyFor(v.comparison_.back(), 0))->bitmap,
              "comparison decodes photos outside normal neighbor prefetch");
        v.Evict();
        Check(v.Find(KeyFor(v.comparison_.back(), 0)), "comparison retains selected previews in cache");
        v.Render();
        v.OnKeyDown(VK_ESCAPE);
        Check(v.comparison_.empty() && v.selected_.size() == 2, "Escape returns from comparison preserving selection");
        const auto scanSourceDir = v.dir_;
        v.scanner_.Start(v.hwnd_);
        v.SetFolder(scanSourceDir, L"");
        v.SetFolder(newFolder, L"");
        const auto scanDeadline = GetTickCount64() + 15000;
        while (v.folderLoading_ && GetTickCount64() < scanDeadline) { Sleep(5); v.OnFolderListed(); }
        Check(!v.folderLoading_ && !v.items_.empty(), "background folder listing completes");
        for (const auto& path : v.items_) Check(SamePath(DirOf(path), newFolder), "stale folder results never replace latest folder");
        const auto animationDeadline = GetTickCount64() + 15000;
        while ((!v.Current() || !v.Current()->bitmap) && GetTickCount64() < animationDeadline) { Sleep(5); v.OnDecoded(); }
        Check(v.Current() && v.Current()->bitmap, "animation test preview ready");
        {
            auto* animated = v.Current();
            AnimationFrame frame; frame.pixels.resize(size_t(animated->pixW) * animated->pixH * 4, 255);
            frame.delayMs = 100; animated->animation = {frame, frame}; animated->animationLoops = 1;
            v.animationKey_.clear(); v.TickGif();
            Check(v.animationFrame_ == 0, "viewer animation starts on first frame");
            v.animationDue_ = 1; v.TickGif();
            Check(v.animationFrame_ == 1, "viewer timer advances animated image");
            v.animationDue_ = 1; v.TickGif();
            Check(v.animationCycle_ == 1 && v.animationFrame_ == 1, "finite animation stops on its last frame");
            v.OnKeyDown(VK_SPACE); Check(v.animationPaused_, "Space pauses animation");
            v.OnKeyDown(VK_SPACE); v.TickGif();
            Check(!v.animationPaused_ && v.animationFrame_ == 0, "Space resumes completed animation from first frame");
        }
        {   // This PC lists every drive by name and letter; Alt+Up goes to the parent folder.
            wchar_t windows[MAX_PATH]{};
            GetWindowsDirectoryW(windows, MAX_PATH);
            const std::wstring systemRoot(windows, 3);  // "C:\"
            v.SetBrowse(true);
            auto driveRow = [&] {
                v.libRowsDirty_ = true;
                v.EnsureLibraryRows();
                for (int i = 0; i < static_cast<int>(v.libRows_.size()); ++i) {
                    const auto& r = v.libRows_[i];
                    if (r.kind == RowKind::Folder && r.depth == 0 && SamePath(r.path, systemRoot)) return i;
                }
                return -1;
            };
            int drive = driveRow();
            Check(drive >= 0 && v.libRows_[drive].label.ends_with(L"(" + systemRoot.substr(0, 2) + L")"),
                "This PC lists the system drive with its name and letter");
            Check(!v.libRows_[drive].active, "drive row is not highlighted while another folder is open");
            v.libScroll_ = 0;
            auto r = v.LibraryRowRect(drive);
            v.libScroll_ = std::max(0.f, r.bottom - v.LibraryRect().bottom + 8);
            r = v.LibraryRowRect(drive);
            const auto click = MAKELPARAM(static_cast<int>(r.right - 20), static_cast<int>((r.top + r.bottom) / 2));
            v.OnLButtonDown(MK_LBUTTON, click);
            v.OnLButtonUp(click);
            Check(SamePath(v.dir_, systemRoot) && SamePath(v.treeDir_, systemRoot), "clicking a drive opens its root");
            drive = driveRow();
            Check(drive >= 0 && v.libRows_[drive].active, "the open drive is highlighted");
            v.WndProc(WM_SYSKEYDOWN, VK_UP, 0);
            Check(SamePath(v.dir_, systemRoot), "Alt+Up at a drive root stays put");
            v.Open(newFolder);
            v.SetBrowse(false);
            v.WndProc(WM_SYSKEYDOWN, VK_UP, 0);
            Check(SamePath(v.dir_, DirOf(newFolder)) && v.browse_, "Alt+Up opens the parent folder in the explorer");
            v.OpenDialog(Dialog::Settings);
            v.WndProc(WM_SYSKEYDOWN, VK_UP, 0);
            Check(SamePath(v.dir_, DirOf(newFolder)), "Alt+Up is ignored while a dialog is open");
            v.CloseDialog();
            v.driveNames_[L'Q'] = L"stale";
            v.WndProc(WM_DEVICECHANGE, DBT_DEVICEARRIVAL, 0);
            Check(v.libRowsDirty_ && v.driveNames_.empty(), "connecting a drive refreshes the folder tree");
        }
        v.scanner_.Stop(); v.decoder_.Stop();
        DestroyWindow(v.hwnd_);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "FAIL: %s\n", ex.what()); return 1;
    }
    OleUninitialize();
}
