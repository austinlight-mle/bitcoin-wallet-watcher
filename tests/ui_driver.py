"""Small Win32 UI driver used by the end-to-end tests (test-only helper)."""
import ctypes
import ctypes.wintypes as wt
import time

import win32con
import win32gui
import win32process
from PIL import ImageGrab

user32 = ctypes.windll.user32
WM_COMMAND = 0x0111
WM_LBUTTONDOWN = 0x0201
WM_LBUTTONUP = 0x0202
WM_MOUSEMOVE = 0x0200
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WM_CLOSE = 0x0010
WM_APP_TRAY = 0x8000 + 2
WM_APP_RESTORE = 0x8000 + 3
MK_LBUTTON = 0x0001


def MAKELONG(lo, hi):
    return ((int(hi) & 0xFFFF) << 16) | (int(lo) & 0xFFFF)

CMD_IMPORT = 1001
CMD_START = 1002
CMD_STOP = 1003
CMD_SETTINGS = 1004
CMD_EXIT = 1005
CMD_ABOUT = 1006
WM_RBUTTONUP = 0x0205
WM_LBUTTONDBLCLK = 0x0203


def find_main(timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        h = win32gui.FindWindow("BtcWalletWatcherMainWnd", None)
        if h:
            return h
        time.sleep(0.1)
    return 0


def find_window(cls, title=None, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        h = win32gui.FindWindow(cls, title)
        if h:
            return h
        time.sleep(0.1)
    return 0


def wait_gone(hwnd, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if not win32gui.IsWindow(hwnd):
            return True
        time.sleep(0.05)
    return not win32gui.IsWindow(hwnd)


def client_origin(hwnd):
    x, y = win32gui.ClientToScreen(hwnd, (0, 0))
    return x, y


def client_size(hwnd):
    l, t, r, b = win32gui.GetClientRect(hwnd)
    return r - l, b - t


def click_client(hwnd, x, y, hover=True, pause=0.15):
    lp = MAKELONG(int(x), int(y))
    if hover:
        win32gui.PostMessage(hwnd, WM_MOUSEMOVE, 0, lp)
        time.sleep(0.05)
    win32gui.PostMessage(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, lp)
    time.sleep(0.08)
    win32gui.PostMessage(hwnd, WM_LBUTTONUP, 0, lp)
    time.sleep(pause)


def dblclick_client(hwnd, x, y):
    click_client(hwnd, x, y, pause=0.05)
    click_client(hwnd, x, y, pause=0.2)


def wheel_client(hwnd, x, y, delta):
    pt = win32gui.ClientToScreen(hwnd, (int(x), int(y)))
    lp = MAKELONG(pt[0], pt[1])
    win32gui.SendMessage(hwnd, 0x020A, MAKELONG(0, delta & 0xFFFF), lp)
    time.sleep(0.2)


def key_client(hwnd, vk, ctrl=False):
    win32gui.SendMessage(hwnd, WM_KEYDOWN, vk, 0)
    win32gui.SendMessage(hwnd, WM_KEYUP, vk, 0)
    time.sleep(0.1)


def command(hwnd, cmd):
    win32gui.PostMessage(hwnd, WM_COMMAND, cmd, 0)
    time.sleep(0.25)


def click_control(dlg, ctrl_id, x, y):
    """Click a custom-drawn button in an owned dialog (client coords)."""
    lp = MAKELONG(int(x), int(y))
    win32gui.PostMessage(dlg, WM_MOUSEMOVE, 0, lp)
    time.sleep(0.05)
    win32gui.PostMessage(dlg, WM_LBUTTONDOWN, MK_LBUTTON, lp)
    time.sleep(0.08)
    win32gui.PostMessage(dlg, WM_LBUTTONUP, 0, lp)
    time.sleep(0.25)


def set_text(hwnd, text):
    win32gui.SendMessage(hwnd, win32con.WM_SETTEXT, 0, text)


def get_text(hwnd):
    return win32gui.GetWindowText(hwnd)


def shot_window(hwnd, path, pad=0):
    win32gui.SetForegroundWindow(hwnd)
    time.sleep(0.3)
    l, t, r, b = win32gui.GetWindowRect(hwnd)
    img = ImageGrab.grab(bbox=(max(0, l - pad), max(0, t - pad), r + pad, b + pad))
    img.save(path)
    return img.size


def shot_region(x, y, w, h, path):
    img = ImageGrab.grab(bbox=(x, y, x + w, y + h))
    img.save(path)
    return img.size


def find_child(parent, cls, ctrl_id=None, text=None):
    result = []

    def cb(h, _):
        if cls is not None and win32gui.GetClassName(h) != cls and win32gui.GetClassName(h).lower() != cls.lower():
            return True
        if ctrl_id is not None and win32gui.GetDlgCtrlID(h) != ctrl_id:
            return True
        if text is not None and win32gui.GetWindowText(h) != text:
            return True
        result.append(h)
        return True

    win32gui.EnumChildWindows(parent, cb, None)
    return result[0] if result else 0
