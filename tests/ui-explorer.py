import ctypes as c
from ctypes import wintypes as w
import pathlib, struct, subprocess, time, os

root = pathlib.Path(__file__).resolve().parent.parent / 'build'
folder = root / ('ui-test-' + str(os.getpid()))
folder.mkdir()
photo = folder / 'double-click-test.bmp'
pixels = bytes([80, 140, 220]) * 200 * 200
photo.write_bytes(struct.pack('<2sIHHI', b'BM', 54 + len(pixels), 0, 0, 54) +
                 struct.pack('<IiiHHIIiiII', 40, 200, 200, 1, 24, 0, len(pixels), 0, 0, 0, 0) + pixels)
(folder / 'second.bmp').write_bytes(photo.read_bytes())
# The app reads the user's real settings. Run against a known layout (default
# panels, a normal window, Explorer left open last time) and put theirs back after.
settings = pathlib.Path(os.environ['APPDATA']) / 'Velo' / 'settings.ini'
saved_settings = settings.read_bytes() if settings.exists() else None
settings.parent.mkdir(exist_ok=True)
settings.write_text('[View]\nLibrary=1\n[Associations]\nDontAsk=1\n', encoding='ascii')
u = c.WinDLL('user32', use_last_error=True)
u.SetProcessDPIAware()
u.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.SendMessageW.restype = w.LPARAM
u.GetClientRect.argtypes = [w.HWND, c.POINTER(w.RECT)]
u.GetWindowThreadProcessId.argtypes = [w.HWND, c.POINTER(w.DWORD)]
u.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, c.c_int]
u.GetDpiForWindow.argtypes = [w.HWND]
u.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
def windows():
    result = []
    @callback
    def visit(hwnd, _):
        title = c.create_unicode_buffer(1024)
        pid = w.DWORD()
        u.GetWindowTextW(hwnd, title, len(title))
        u.GetWindowThreadProcessId(hwnd, c.byref(pid))
        result.append((hwnd, pid.value, title.value))
        return True
    u.EnumWindows(visit, 0)
    return result
def wait_for(find):
    for _ in range(200):
        found = find()
        if found:
            return found
        time.sleep(.05)
    raise RuntimeError('Timed out waiting for window')
startup = subprocess.STARTUPINFO()
startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
startup.wShowWindow = 0
process = subprocess.Popen([str(root / 'x64/Release/Velo.exe'), str(photo)], startupinfo=startup)
viewer = editor = None
try:
    viewer = wait_for(lambda: next((h for h, p, t in windows() if p == process.pid and 'Velo' in t), None))
    scale = u.GetDpiForWindow(viewer) / 96  # the action positions below are in 96-DPI units
    u.SetWindowPos(viewer, None, 0, 0, int(1280 * scale), int(800 * scale), 6)
    time.sleep(2)
    # An image always opens in Quick View, even if Explorer was open last time.
    if any(h == viewer and 'Explorer' in t for h, p, t in windows()):
        raise RuntimeError('opening an image should start in Quick View, not Explorer')
    print('PASS: an opened image starts in Quick View')
    rect = w.RECT()
    u.GetClientRect(viewer, c.byref(rect))
    point = (rect.right // 2) | ((rect.bottom // 2) << 16)
    u.SendMessageW(viewer, 0x201, 1, point)
    u.SendMessageW(viewer, 0x202, 0, point)
    u.SendMessageW(viewer, 0x203, 1, point)
    u.SendMessageW(viewer, 0x202, 0, point)
    wait_for(lambda: any(h == viewer and 'Explorer' in t for h, p, t in windows()))
    print('PASS: double-click opens Explorer in the viewer window')
    dpi = u.GetDpiForWindow(viewer)
    print('Viewer geometry:', rect.right, rect.bottom, 'DPI:', dpi, flush=True)
    width = rect.right * 96 / dpi
    left = 242 if width >= 900 else 10
    right = width - 266 if width >= 1200 else width - 10
    cols = max(1, min(5, int((right - left - 24) / 112)))
    def action(i):
        x = int((left + 12 + (i % cols) * 112 + 53) * dpi / 96)
        y = int((58 + 44 + (i // cols) * 38 + 16) * dpi / 96)
        point = x | (y << 16)
        u.SendMessageW(viewer, 0x201, 1, point)
        u.SendMessageW(viewer, 0x202, 0, point)
    action(3)
    action(0)
    editor = wait_for(lambda: next((h for h, p, t in windows() if p != process.pid and 'Velo Edit' in t and '2 selected images' in t), None))
    print('PASS: Select all and Edit launch one shared session for both images')
    u.SendMessageW(editor, 0x10, 0, 0)
    editor = None
    # Quick edit's Explorer button hands its image to this window (WM_COPYDATA).
    u.SendMessageW(viewer, 0x100, 9, 0)
    wait_for(lambda: any(h == viewer and t.endswith(' - Velo') for h, p, t in windows()))
    class COPYDATASTRUCT(c.Structure):
        _fields_ = [('dwData', c.c_size_t), ('cbData', w.DWORD), ('lpData', c.c_void_p)]
    target = c.create_unicode_buffer(str(folder / 'second.bmp'))
    data = COPYDATASTRUCT(0x56455850, len(str(folder / 'second.bmp')) * 2, c.cast(target, c.c_void_p))
    u.SendMessageW(viewer, 0x4A, 0, c.addressof(data))
    wait_for(lambda: any(h == viewer and 'Explorer' in t for h, p, t in windows()))
    print('PASS: Quick edit hands its image back to Explorer in the same window')
finally:
    if editor:
        u.SendMessageW(editor, 0x10, 0, 0)
    if viewer:
        u.SendMessageW(viewer, 0x10, 0, 0)
    process.wait(timeout=10)
    if saved_settings is None:
        settings.unlink(missing_ok=True)
    else:
        settings.write_bytes(saved_settings)
