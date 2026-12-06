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
    u.SetWindowPos(viewer, None, 0, 0, 1280, 800, 6)
    time.sleep(2)
    if any(h == viewer and 'Explorer' in t for h, p, t in windows()):
        u.SendMessageW(viewer, 0x100, 9, 0)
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
finally:
    if editor:
        u.SendMessageW(editor, 0x10, 0, 0)
    if viewer:
        u.SendMessageW(viewer, 0x10, 0, 0)
    process.wait(timeout=10)
