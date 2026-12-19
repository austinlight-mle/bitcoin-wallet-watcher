#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>

#include "ui_main.h"

#include "api.h"
#include "import.h"
#include "util.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ui {

using namespace Gdiplus;

namespace {

const wchar_t* kMainClass = L"BtcWalletWatcherMainWnd";
const UINT kTrayIconId = 1;
const UINT_PTR kTimerId = 1;

enum CommandId {
    CMD_IMPORT = 1001,
    CMD_START = 1002,
    CMD_STOP = 1003,
    CMD_SETTINGS = 1004,
    CMD_EXIT = 1005,
    CMD_ABOUT = 1006,
    CMD_TRAY_OPEN = 1101,
    CMD_TRAY_EXIT = 1102,
    CMD_CTX_COPY_ADDR = 1201,
    CMD_CTX_COPY_TXID = 1202,
    CMD_CTX_REMOVE = 1203,
};

enum HotId {
    H_NONE = 0,
    H_IMPORT = 1,
    H_START = 2,
    H_EMPTY_IMPORT = 3,
    H_REMOVE = 4,
    H_CLEAR_ALL = 5,
    H_LOG_CLEAR = 6,
};

struct DoubleBuffer {
    HWND hwnd = nullptr;
    PAINTSTRUCT ps{};
    HDC hdc = nullptr, mem = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    int w = 0, h = 0;
    std::unique_ptr<Graphics> g;
    explicit DoubleBuffer(HWND hwndIn) : hwnd(hwndIn) {
        hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        w = std::max<int>(1, rc.right - rc.left);
        h = std::max<int>(1, rc.bottom - rc.top);
        mem = CreateCompatibleDC(hdc);
        bmp = CreateCompatibleBitmap(hdc, w, h);
        old = SelectObject(mem, bmp);
        g = std::make_unique<Graphics>(mem);
        PrepareGraphics(*g);
    }
    ~DoubleBuffer() {
        g.reset();
        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
    }
};

struct StatusPill {
    std::wstring text;
    Color bg, fg;
};

StatusPill StatusPillFor(watcher::RunStatus st) {
    switch (st) {
        case watcher::RunStatus::Watching: return {L"Watching", col::BlueSoft, col::BlueText};
        case watcher::RunStatus::Sweeping: return {L"Sweeping...", col::AmberSoft, col::AmberText};
        case watcher::RunStatus::Swept: return {L"Swept", col::GreenSoft, col::GreenText};
        case watcher::RunStatus::BelowFee: return {L"Below fee", col::AmberSoft, col::AmberText};
        case watcher::RunStatus::WatchOnly: return {L"Watch-only", col::IndigoSoft, col::IndigoText};
        case watcher::RunStatus::WatchOnlyFunded: return {L"Watch-only \x00B7 funded", col::AmberSoft, col::AmberText};
        case watcher::RunStatus::Error: return {L"Error", col::RedSoft, col::RedText};
        case watcher::RunStatus::Idle:
        default: return {L"Idle", col::GraySoft, col::GrayText};
    }
}

Color LogColor(watcher::LogLevel level) {
    switch (level) {
        case watcher::LogLevel::Success: return col::GreenDark;
        case watcher::LogLevel::Warning: return col::AmberText;
        case watcher::LogLevel::Error: return col::RedText;
        default: return Rgb(0x334155);
    }
}

Color LogDotColor(watcher::LogLevel level) {
    switch (level) {
        case watcher::LogLevel::Success: return col::Green;
        case watcher::LogLevel::Warning: return col::Amber;
        case watcher::LogLevel::Error: return col::Red;
        default: return col::TextMuted;
    }
}

const char* LogLevelName(watcher::LogLevel level) {
    switch (level) {
        case watcher::LogLevel::Success: return "OK";
        case watcher::LogLevel::Warning: return "WARN";
        case watcher::LogLevel::Error: return "ERROR";
        default: return "INFO";
    }
}

void DrawBalanceIcon(Graphics& g, float cx, float cy, float s, const Color& color) {
    Pen pen(color, 1.8f * s);
    g.DrawEllipse(&pen, cx - 8.5f * s, cy - 8.5f * s, 17.0f * s, 17.0f * s);
    Font f(L"Segoe UI", 11.0f * s, FontStyleBold, UnitPixel);
    DrawTextG(g, L"B", f, RectF(cx - 8.5f * s, cy - 9.0f * s, 17.0f * s, 17.0f * s), color, StringAlignmentCenter,
             StringAlignmentCenter, false);
}

void DrawWalletIcon(Graphics& g, float cx, float cy, float s, const Color& color, float stroke) {
    Pen pen(color, stroke * s);
    GraphicsPath p(FillModeWinding);
    MakeRoundRect(p, RectF(cx - 9.0f * s, cy - 6.5f * s, 18.0f * s, 13.0f * s), 3.0f * s);
    g.DrawPath(&pen, &p);
    SolidBrush b(color);
    g.FillEllipse(&b, cx + 3.4f * s, cy - 1.4f * s, 3.2f * s, 3.2f * s);
}

void DrawRuleIcon(Graphics& g, float cx, float cy, float s, const Color& color) {
    Pen pen(color, 2.0f * s);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    g.DrawLine(&pen, cx - 7.0f * s, cy - 4.5f * s, cx + 7.0f * s, cy - 4.5f * s);
    g.DrawLine(&pen, cx - 7.0f * s, cy, cx + 2.0f * s, cy);
    g.DrawLine(&pen, cx - 7.0f * s, cy + 4.5f * s, cx - 2.5f * s, cy + 4.5f * s);
}

bool IsValidBech32Chars(const std::string& s) {
    for (unsigned char c : s)
        if (c < 33 || c > 126) return false;
    return true;
}

}  // namespace

// ===========================================================================
// Layout
// ===========================================================================
struct MainWindow::Layout {
    float W = 0, H = 0, s = 1;
    RectF header, logo, btnImport, btnStart;
    RectF cards[4];
    RectF tableCard, tableRows, logCard, logRows, footer;
    RectF btnEmptyImport, btnClearAll, btnRemove, btnLogClear;
    // Columns: 0 "#", 1 address, 2 key, 3 balance, 4 status, 5 last checked, 6 last sweep.
    float colX[7] = {};
    float colW[7] = {};
    float colLeft = 0, colRight = 0;
    float rowH = 38, logRowH = 20;
    int visibleTableRows = 1, visibleLogRows = 1;
    float tableScrollX = 0, tableScrollW = 5, tableScrollTop = 0, tableScrollH = 0;
    float logScrollX = 0, logScrollW = 5, logScrollTop = 0, logScrollH = 0;
};

MainWindow::Layout MainWindow::ComputeLayout() const {
    Layout L;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    const float s = fonts_.scale;
    L.s = s;
    L.W = (float)std::max<LONG>(1, rc.right);
    L.H = (float)std::max<LONG>(1, rc.bottom);
    const float pad = 16.0f * s;

    // Compact header.
    L.header = RectF(0, 0, L.W, 64.0f * s);
    L.logo = RectF(pad, 15.0f * s, 34.0f * s, 34.0f * s);
    float btnH = 34.0f * s, btnY = 15.0f * s;
    L.btnStart = RectF(L.W - pad - 172.0f * s, btnY, 172.0f * s, btnH);
    L.btnImport = RectF(L.btnStart.X - 8.0f * s - 138.0f * s, btnY, 138.0f * s, btnH);

    // Summary cards.
    float cardY = 76.0f * s, cardH = 76.0f * s, gap = 10.0f * s;
    float cardW = (L.W - 2.0f * pad - 3.0f * gap) / 4.0f;
    for (int i = 0; i < 4; ++i) L.cards[i] = RectF(pad + i * (cardW + gap), cardY, cardW, cardH);

    float tableTop = cardY + cardH + 12.0f * s;
    float footerH = 22.0f * s;
    L.footer = RectF(pad, L.H - footerH, L.W - 2.0f * pad, footerH);
    float contentBottom = L.H - footerH - 4.0f * s;
    float avail = std::max(200.0f * s, contentBottom - tableTop - 10.0f * s);
    float logH = std::clamp(avail * 0.30f, 96.0f * s, 170.0f * s);
    float tableH = avail - logH;
    L.tableCard = RectF(pad, tableTop, L.W - 2.0f * pad, tableH);
    L.logCard = RectF(pad, tableTop + tableH + 10.0f * s, L.W - 2.0f * pad, logH);

    // Table: 36 px card header + 26 px column header.
    L.tableRows = RectF(L.tableCard.X, L.tableCard.Y + 36.0f * s + 26.0f * s + 1.0f * s, L.tableCard.Width,
                        L.tableCard.Height - 36.0f * s - 26.0f * s - 2.0f * s);
    L.colLeft = L.tableCard.X + 16.0f * s;
    L.colRight = L.tableCard.GetRight() - 16.0f * s - 6.0f * s;
    float innerW = L.colRight - L.colLeft;
    float wNum = 32.0f * s, wKey = 92.0f * s, wBal = 110.0f * s, wStatus = 148.0f * s, wChecked = 130.0f * s,
          wSweep = 120.0f * s;
    float wAddr = std::max(140.0f * s, innerW - (wNum + wKey + wBal + wStatus + wChecked + wSweep));
    const float widths[7] = {wNum, wAddr, wKey, wBal, wStatus, wChecked, wSweep};
    L.colX[0] = L.colLeft;
    for (int i = 0; i < 7; ++i) {
        L.colW[i] = widths[i];
        if (i > 0) L.colX[i] = L.colX[i - 1] + widths[i - 1];
    }
    L.rowH = 38.0f * s;
    L.visibleTableRows = std::max(1, (int)std::floor(L.tableRows.Height / L.rowH));
    L.tableScrollX = L.tableCard.GetRight() - 12.0f * s;
    L.tableScrollW = 5.0f * s;
    L.tableScrollTop = L.tableRows.Y + 1.0f * s;
    L.tableScrollH = std::max(8.0f * s, L.tableRows.Height - 2.0f * s);

    L.btnEmptyImport = RectF(L.tableCard.X + L.tableCard.Width * 0.5f - 72.0f * s,
                             L.tableRows.Y + L.tableRows.Height * 0.5f + 26.0f * s, 144.0f * s, 32.0f * s);
    // "Clear wallets" is a visible outlined action; both buttons are enabled only while stopped.
    L.btnClearAll = RectF(L.tableCard.GetRight() - 14.0f * s - 104.0f * s, L.tableCard.Y + 6.0f * s, 104.0f * s, 24.0f * s);
    L.btnRemove = RectF(L.btnClearAll.X - 4.0f * s - 62.0f * s, L.tableCard.Y + 6.0f * s, 62.0f * s, 24.0f * s);

    L.logRows = RectF(L.logCard.X, L.logCard.Y + 32.0f * s + 3.0f * s, L.logCard.Width,
                      std::max(20.0f * s, L.logCard.Height - 32.0f * s - 6.0f * s));
    L.logRowH = 20.0f * s;
    L.visibleLogRows = std::max(1, (int)std::floor(L.logRows.Height / L.logRowH));
    L.btnLogClear = RectF(L.logCard.GetRight() - 14.0f * s - 46.0f * s, L.logCard.Y + 5.0f * s, 46.0f * s, 22.0f * s);
    L.logScrollX = L.logCard.GetRight() - 12.0f * s;
    L.logScrollW = 5.0f * s;
    L.logScrollTop = L.logRows.Y;
    L.logScrollH = std::max(8.0f * s, L.logRows.Height);
    return L;
}

void MainWindow::ClampScroll(const Layout& L) {
    int n = (int)rows_.size();
    int maxTop = std::max(0, n - L.visibleTableRows);
    tableTopRow_ = std::clamp(tableTopRow_, 0, maxTop);
    if (rows_.empty())
        selectedRow_ = -1;
    else
        selectedRow_ = std::clamp(selectedRow_, -1, (int)rows_.size() - 1);
    int maxLog = std::max(0, (int)logs_.size() - L.visibleLogRows);
    logScrollFromBottom_ = std::clamp(logScrollFromBottom_, 0, maxLog);
}

RectF MainWindow::TableThumbRect(const Layout& L) const {
    int n = (int)rows_.size();
    if (n <= L.visibleTableRows) return RectF();
    float trackH = L.tableScrollH;
    float thumbH = std::max(22.0f * L.s, trackH * (float)L.visibleTableRows / (float)n);
    int maxTop = std::max(1, n - L.visibleTableRows);
    float frac = (float)std::clamp(tableTopRow_, 0, maxTop) / (float)maxTop;
    float y = L.tableScrollTop + (trackH - thumbH) * frac;
    return RectF(L.tableScrollX, y, L.tableScrollW, thumbH);
}

RectF MainWindow::LogThumbRect(const Layout& L) const {
    int n = (int)logs_.size();
    if (n <= L.visibleLogRows) return RectF();
    float trackH = L.logScrollH;
    float thumbH = std::max(18.0f * L.s, trackH * (float)L.visibleLogRows / (float)n);
    int maxScroll = std::max(1, n - L.visibleLogRows);
    float frac = (float)std::clamp(maxScroll - logScrollFromBottom_, 0, maxScroll) / (float)maxScroll;
    float y = L.logScrollTop + (trackH - thumbH) * frac;
    return RectF(L.logScrollX, y, L.logScrollW, thumbH);
}

// ===========================================================================
// Construction & window lifecycle
// ===========================================================================
MainWindow::MainWindow(HINSTANCE hInst, ConfigStore* store, const AppData& initial,
                       std::vector<std::string> startupWarnings)
    : hInst_(hInst), store_(store), cfg_(initial.config), startupWarnings_(std::move(startupWarnings)) {
    for (const auto& w : initial.wallets) {
        Row r;
        r.wallet = w;
        rows_.push_back(std::move(r));
    }
    if (!rows_.empty()) selectedRow_ = 0;
    RebuildIndex();
    dpi_ = 96;
    int sysDpi = (int)GetDpiForSystem();
    if (sysDpi >= 96) dpi_ = sysDpi;
    fonts_.Init(dpi_);
}

MainWindow::~MainWindow() {
    engine_.RequestStop();
    engine_.Join();
    if (accel_) DestroyAcceleratorTable(accel_);
    if (menu_) DestroyMenu(menu_);
}

ATOM MainWindow::g_classAtom = 0;

bool MainWindow::RegisterWindowClass() {
    if (g_classAtom) return true;
    iconLarge_ = (HICON)LoadImageW(hInst_, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                   GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    iconSmall_ = (HICON)LoadImageW(hInst_, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!iconLarge_) iconLarge_ = LoadIconW(nullptr, IDI_APPLICATION);
    if (!iconSmall_) iconSmall_ = LoadIconW(nullptr, IDI_APPLICATION);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = Thunk;
    wc.hInstance = hInst_;
    wc.hIcon = iconLarge_;
    wc.hIconSm = iconSmall_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMainClass;
    g_classAtom = RegisterClassExW(&wc);
    if (!g_classAtom) {
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wc.hIconSm = wc.hIcon;
        g_classAtom = RegisterClassExW(&wc);
    }
    return g_classAtom != 0;
}

bool MainWindow::Create(int nCmdShow) {
    RegisterDialogWindowClasses(hInst_);
    if (!RegisterWindowClass()) return false;
    const float s = fonts_.scale;
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc{0, 0, (int)(1020.0f * s), (int)(660.0f * s)};
    AdjustWindowRectEx(&rc, style, TRUE, 0);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
    if (ww > workW) ww = workW;
    if (wh > workH) wh = workH;
    int x = mi.rcWork.left + (workW - ww) / 2;
    int y = mi.rcWork.top + (workH - wh) / 2;
    hwnd_ = CreateWindowExW(0, kMainClass, L"Bitcoin Wallet Watcher", style, x, y, ww, wh, nullptr, nullptr, hInst_,
                            this);
    if (!hwnd_) return false;
    dpi_ = (int)GetDpiForWindow(hwnd_);
    if (dpi_ < 96) dpi_ = 96;
    fonts_.Init(dpi_);
    logsDir_ = store_->LogsDir();
    logFilePath_ = util::JoinPath(logsDir_, L"app.log");

    BuildMenu();
    accel_ = BuildAccelerators();
    timerId_ = SetTimer(hwnd_, kTimerId, 1000, nullptr);
    CreateTrayIcon();
    UpdateMenu();
    UpdateWindowTitle();

    for (const auto& w : startupWarnings_) AppendLog(watcher::LogLevel::Warning, w);
    AppendLog(watcher::LogLevel::Info, std::string("Bitcoin Wallet Watcher v") + APP_VERSION_STRING + " started.");
    if (!rows_.empty()) {
        AppendLog(watcher::LogLevel::Info,
                  "Loaded " + std::to_string(rows_.size()) + " saved wallet" + (rows_.size() == 1 ? "" : "s") + " for " +
                      bitcoin::GetNetworkInfo(cfg_.network).displayName + ".");
    } else {
        AppendLog(watcher::LogLevel::Info,
                  "Ready. Import an Excel or CSV file with wallet addresses and private keys, then click Start Monitoring.");
    }

    ShowWindow(hwnd_, nCmdShow == SW_HIDE ? SW_SHOWNORMAL : nCmdShow);
    UpdateWindow(hwnd_);
    return true;
}

void MainWindow::BuildMenu() {
    menu_ = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, CMD_IMPORT, L"&Import Wallets...\tCtrl+O");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CMD_START, L"&Start Monitoring\tF5");
    AppendMenuW(file, MF_STRING, CMD_STOP, L"&Stop Monitoring");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CMD_EXIT, L"E&xit");
    HMENU settings = CreatePopupMenu();
    AppendMenuW(settings, MF_STRING, CMD_SETTINGS, L"&Settings...\tCtrl+,");
    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, CMD_ABOUT, L"&About Bitcoin Wallet Watcher");
    AppendMenuW(menu_, MF_POPUP, (UINT_PTR)file, L"&File");
    AppendMenuW(menu_, MF_POPUP, (UINT_PTR)settings, L"&Settings");
    AppendMenuW(menu_, MF_POPUP, (UINT_PTR)help, L"&Help");
    SetMenu(hwnd_, menu_);
    DrawMenuBar(hwnd_);
}

HACCEL MainWindow::BuildAccelerators() {
    ACCEL a[3];
    a[0].fVirt = FCONTROL | FVIRTKEY;
    a[0].key = 'O';
    a[0].cmd = CMD_IMPORT;
    a[1].fVirt = FVIRTKEY;
    a[1].key = VK_F5;
    a[1].cmd = CMD_START;
    a[2].fVirt = FCONTROL | FVIRTKEY;
    a[2].key = VK_OEM_COMMA;
    a[2].cmd = CMD_SETTINGS;
    return CreateAcceleratorTableW(a, 3);
}

bool MainWindow::TranslateAcceleratorMsg(MSG& msg) {
    if (!accel_ || !hwnd_ || !IsWindowEnabled(hwnd_)) return false;
    return TranslateAcceleratorW(hwnd_, accel_, &msg) != 0;
}

void MainWindow::UpdateMenu() {
    if (!menu_ || !hwnd_) return;
    bool stopped = runState_ == RunState::Stopped;
    EnableMenuItem(menu_, CMD_IMPORT, MF_BYCOMMAND | (stopped ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu_, CMD_START, MF_BYCOMMAND | (stopped && !rows_.empty() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu_, CMD_STOP, MF_BYCOMMAND | (runState_ == RunState::Running ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu_, CMD_SETTINGS, MF_BYCOMMAND | MF_ENABLED);
    EnableMenuItem(menu_, CMD_EXIT, MF_BYCOMMAND | MF_ENABLED);
    DrawMenuBar(hwnd_);
    UpdateWindowTitle();
}

void MainWindow::UpdateWindowTitle() {
    if (!hwnd_) return;
    const wchar_t* title = L"Bitcoin Wallet Watcher";
    if (runState_ == RunState::Running) title = L"Bitcoin Wallet Watcher  -  Monitoring";
    else if (runState_ == RunState::Stopping) title = L"Bitcoin Wallet Watcher  -  Stopping";
    SetWindowTextW(hwnd_, title);
}

void MainWindow::CreateTrayIcon() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = iconSmall_ ? iconSmall_ : iconLarge_;
    wcscpy_s(nid.szTip, L"Bitcoin Wallet Watcher");
    if (Shell_NotifyIconW(NIM_ADD, &nid)) trayAdded_ = true;
}

void MainWindow::RemoveTrayIcon() {
    if (!trayAdded_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void MainWindow::ShowTrayBalloon() {
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcscpy_s(nid.szInfoTitle, L"Wallet Watcher is still running");
    wcscpy_s(nid.szInfo, L"Monitoring continues in the background. Right-click the tray icon to open or exit.");
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void MainWindow::HideToTray() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_HIDE);
    if (!trayBalloonShown_) {
        trayBalloonShown_ = true;
        ShowTrayBalloon();
    }
}

void MainWindow::ShowFromTray() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
    HWND dlg = ActiveDialogWindow();
    if (dlg && IsWindow(dlg)) {
        ShowWindow(dlg, SW_SHOW);
        SetForegroundWindow(dlg);
    }
}

void MainWindow::ShowTrayMenu() {
    if (!hwnd_) return;
    SetForegroundWindow(hwnd_);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_TRAY_OPEN, L"&Open");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_TRAY_EXIT, L"E&xit");
    SetMenuDefaultItem(m, CMD_TRAY_OPEN, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    int cmd = (int)TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd) HandleTrayCommand(cmd);
}

void MainWindow::HandleTrayCommand(int cmd) {
    if (cmd == CMD_TRAY_OPEN) {
        ShowFromTray();
    } else if (cmd == CMD_TRAY_EXIT) {
        ExitApp();
    }
}

void MainWindow::ExitApp() {
    if (exiting_) return;
    exiting_ = true;
    pendingRestart_ = false;
    if (runState_ != RunState::Stopped) {
        runState_ = RunState::Stopping;
        engine_.RequestStop();
    }
    if (hwnd_) DestroyWindow(hwnd_);
}

void MainWindow::OnDestroy() {
    if (timerId_) {
        KillTimer(hwnd_, kTimerId);
        timerId_ = 0;
    }
    RemoveTrayIcon();
    engine_.RequestStop();
    engine_.Join();
    settingsDlg_.reset();
    mappingDlg_.reset();
    hwnd_ = nullptr;
    PostQuitMessage(0);
}

void MainWindow::OnDpiChanged(int newDpi, const RECT* suggested) {
    if (newDpi < 96) newDpi = 96;
    dpi_ = newDpi;
    fonts_.Init(dpi_);
    if (suggested) SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                                suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    ClampScroll(ComputeLayout());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK MainWindow::Thunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = (MainWindow*)((CREATESTRUCTW*)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = hwnd;
    } else {
        self = (MainWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->Proc(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MainWindow::Proc(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED && hwnd_) {
                ClampScroll(ComputeLayout());
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            RECT r{0, 0, (int)(900.0f * fonts_.scale), (int)(580.0f * fonts_.scale)};
            AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, TRUE, 0);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
            return 0;
        }
        case WM_DPICHANGED:
            OnDpiChanged((int)HIWORD(wParam), (const RECT*)lParam);
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            switch (id) {
                case CMD_IMPORT: OnImport(); return 0;
                case CMD_START: OnStartClicked(); return 0;
                case CMD_STOP: OnStopClicked(); return 0;
                case CMD_SETTINGS: OnSettings(); return 0;
                case CMD_EXIT:
                case CMD_TRAY_EXIT: ExitApp(); return 0;
                case CMD_TRAY_OPEN: ShowFromTray(); return 0;
                case CMD_ABOUT: {
                    std::wstring text = L"Bitcoin Wallet Watcher v" + U(APP_VERSION_STRING) + L"\n\n" +
                        L"Watches your imported P2TR wallets through an Esplora-compatible Bitcoin API and sweeps "
                        L"balances above your threshold to a cold wallet, signing locally with each wallet's private key.\n\n"
                        L"Private keys never leave this computer. Saved secrets are encrypted with Windows DPAPI for "
                        L"the current user.";
                    MessageBoxW(hwnd_, text.c_str(), L"About Bitcoin Wallet Watcher", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                default: break;
            }
            return 0;
        }
        case WM_TIMER:
            if (wParam == kTimerId && runState_ == RunState::Running && hwnd_) {
                Layout L = ComputeLayout();
                RECT rc{(LONG)L.footer.X, (LONG)L.footer.Y, (LONG)(L.footer.X + L.footer.Width + 10), (LONG)(L.footer.Y + L.footer.Height)};
                InvalidateRect(hwnd_, &rc, FALSE);
            }
            return 0;
        case WM_APP_ENGINE_EVENT:
            OnEngineEvent(reinterpret_cast<watcher::EngineEvent*>(lParam));
            return 0;
        case WM_APP_TRAY:
            HandleTrayEvent(wParam, lParam);
            return 0;
        case WM_APP_RESTORE:
            ShowFromTray();
            return 0;
        case WM_CLOSE:
            if (exiting_)
                DestroyWindow(hwnd_);
            else
                HideToTray();
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam) {
                exiting_ = true;
                pendingRestart_ = false;
                engine_.RequestStop();
            }
            return 0;
        case WM_DESTROY:
            OnDestroy();
            return 0;
        case WM_MOUSEMOVE: {
            float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
            mouseX_ = x;
            mouseY_ = y;
            Layout L = ComputeLayout();
            if (draggingTableScroll_) {
                float thumb = TableThumbRect(L).Height;
                float usable = std::max(1.0f, L.tableScrollH - thumb);
                int maxTop = std::max(0, (int)rows_.size() - L.visibleTableRows);
                float dy = y - dragStartY_;
                int delta = (int)std::lround(dy / usable * (float)maxTop);
                int newTop = std::clamp(dragStartTop_ + delta, 0, maxTop);
                if (newTop != tableTopRow_) {
                    tableTopRow_ = newTop;
                    hotRow_ = -1;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            }
            UpdateHover(L, x, y);
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hotButton_ || hotRow_ >= 0 || hotScroll_) {
                hotButton_ = 0;
                hotRow_ = -1;
                hotScroll_ = 0;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
            Layout L = ComputeLayout();
            SetFocus(hwnd_);
            if (!rows_.empty() && (int)rows_.size() > L.visibleTableRows) {
                RectF hitTrack(L.tableScrollX - 5.0f * L.s, L.tableScrollTop, L.tableScrollW + 10.0f * L.s, L.tableScrollH);
                if (hitTrack.Contains(PointF(x, y))) {
                    RectF thumb = TableThumbRect(L);
                    if (y >= thumb.Y && y <= thumb.GetBottom()) {
                        draggingTableScroll_ = true;
                        dragStartY_ = y;
                        dragStartTop_ = tableTopRow_;
                        SetCapture(hwnd_);
                        hotScroll_ = 1;
                    } else {
                        int maxTop = std::max(0, (int)rows_.size() - L.visibleTableRows);
                        tableTopRow_ = std::clamp(tableTopRow_ + (y < thumb.Y ? -L.visibleTableRows : L.visibleTableRows), 0, maxTop);
                        hotRow_ = -1;
                    }
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return 0;
                }
            }
            int b = ButtonAt(L, x, y);
            if (b) {
                pressedButton_ = b;
                hotButton_ = b;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            int row = RowAt(L, x, y);
            if (row >= 0) {
                if (selectedRow_ != row) {
                    selectedRow_ = row;
                    if (runState_ == RunState::Stopped) UpdateMenu();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
            Layout L = ComputeLayout();
            if (draggingTableScroll_) {
                draggingTableScroll_ = false;
                ReleaseCapture();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (pressedButton_) {
                int action = pressedButton_;
                pressedButton_ = 0;
                ReleaseCapture();
                UpdateHover(L, x, y);
                if (hotButton_ == action) {
                    HandleButton(action);
                    return 0;
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
            Layout L = ComputeLayout();
            int row = RowAt(L, x, y);
            if (row >= 0) {
                selectedRow_ = row;
                CopySelectedAddress();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            float x = (float)GET_X_LPARAM(lParam), y = (float)GET_Y_LPARAM(lParam);
            Layout L = ComputeLayout();
            int row = RowAt(L, x, y);
            if (row >= 0) {
                POINT pt{(LONG)x, (LONG)y};
                ClientToScreen(hwnd_, &pt);
                ShowRowContextMenu((float)pt.x, (float)pt.y, row);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd_, &pt);
            Layout L = ComputeLayout();
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            int steps = delta / WHEEL_DELTA;
            if (steps == 0) steps = delta > 0 ? 1 : -1;
            if (L.tableCard.Contains(PointF((float)pt.x, (float)pt.y)) && !rows_.empty()) {
                int maxTop = std::max(0, (int)rows_.size() - L.visibleTableRows);
                tableTopRow_ = std::clamp(tableTopRow_ - steps * 3, 0, maxTop);
                hotRow_ = -1;
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (L.logCard.Contains(PointF((float)pt.x, (float)pt.y))) {
                int maxScroll = std::max(0, (int)logs_.size() - L.visibleLogRows);
                logScrollFromBottom_ = std::clamp(logScrollFromBottom_ + steps * 3, 0, maxScroll);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, hotButton_ || hotScroll_ ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_KEYDOWN: {
            Layout L = ComputeLayout();
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_UP || wParam == VK_DOWN) {
                if (rows_.empty()) return 0;
                int n = (int)rows_.size();
                if (selectedRow_ < 0) selectedRow_ = tableTopRow_;
                else selectedRow_ = std::clamp(selectedRow_ + (wParam == VK_UP ? -1 : 1), 0, n - 1);
                if (selectedRow_ < tableTopRow_) tableTopRow_ = selectedRow_;
                if (selectedRow_ >= tableTopRow_ + L.visibleTableRows) tableTopRow_ = selectedRow_ - L.visibleTableRows + 1;
                ClampScroll(L);
                UpdateMenu();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == VK_PRIOR || wParam == VK_NEXT) {
                if (rows_.empty()) return 0;
                int dir = wParam == VK_PRIOR ? -1 : 1;
                int maxTop = std::max(0, (int)rows_.size() - L.visibleTableRows);
                tableTopRow_ = std::clamp(tableTopRow_ + dir * L.visibleTableRows, 0, maxTop);
                if (selectedRow_ >= 0) selectedRow_ = std::clamp(selectedRow_ + dir * L.visibleTableRows, 0, (int)rows_.size() - 1);
                UpdateMenu();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == VK_HOME || wParam == VK_END) {
                if (rows_.empty()) return 0;
                tableTopRow_ = 0;
                selectedRow_ = wParam == VK_HOME ? 0 : (int)rows_.size() - 1;
                if (selectedRow_ >= L.visibleTableRows) tableTopRow_ = selectedRow_ - L.visibleTableRows + 1;
                ClampScroll(L);
                UpdateMenu();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == VK_DELETE) {
                RemoveSelected();
                return 0;
            }
            if (ctrl && (wParam == 'C')) {
                CopySelectedAddress();
                return 0;
            }
            break;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

// ===========================================================================
// Painting
// ===========================================================================
void MainWindow::Paint() {
    DoubleBuffer db(hwnd_);
    Graphics& g = *db.g;
    g.Clear(col::Bg);
    Layout L = ComputeLayout();
    PaintHeader(g, L);
    PaintCards(g, L);
    PaintTable(g, L);
    PaintLog(g, L);
    PaintFooter(g, L);
    PaintTooltip(g, L);
}

void MainWindow::PaintHeader(Graphics& g, const Layout& L) {
    const float s = L.s;
    SolidBrush white(col::Surface);
    g.FillRectangle(&white, L.header);
    StrokeLine(g, 0, L.header.GetBottom() - 0.5f, L.W, L.header.GetBottom() - 0.5f, col::Border, 1.0f);

    // Logo: orange gradient rounded square with a white B.
    GraphicsPath logoPath(FillModeWinding);
    MakeRoundRect(logoPath, L.logo, 9.0f * s);
    LinearGradientBrush lg(PointF(L.logo.X, L.logo.Y), PointF(L.logo.GetRight(), L.logo.GetBottom()), col::Accent,
                           col::AccentDark);
    g.FillPath(&lg, &logoPath);
    DrawTextG(g, L"B", *fonts_.logo, RectF(L.logo.X, L.logo.Y - 1.0f * s, L.logo.Width, L.logo.Height), col::White,
             StringAlignmentCenter, StringAlignmentCenter, false);

    float textX = L.logo.GetRight() + 10.0f * s;
    float maxTextW = std::max(100.0f * s, L.btnImport.X - textX - 10.0f * s);
    DrawTextG(g, L"Wallet Watcher", *fonts_.title, RectF(textX, 7.0f * s, maxTextW, 26.0f * s), col::Text,
             StringAlignmentNear, StringAlignmentCenter);
    DrawTextG(g, L"Automatic sweeps from your P2TR wallets to cold storage", *fonts_.smallFont,
             RectF(textX, 31.0f * s, maxTextW, 18.0f * s), col::TextSecondary, StringAlignmentNear,
             StringAlignmentCenter);

    bool running = runState_ != RunState::Stopped;
    bool canImport = runState_ == RunState::Stopped;
    DrawButton(g, L.btnImport, L"Import Wallets", ButtonStyle::Secondary, hotButton_ == H_IMPORT && canImport,
               pressedButton_ == H_IMPORT, !canImport, fonts_, Glyph::Import);

    if (runState_ == RunState::Stopped) {
        bool disabled = rows_.empty();
        DrawButton(g, L.btnStart, L"Start Monitoring", ButtonStyle::Primary, hotButton_ == H_START && !disabled,
                   pressedButton_ == H_START, disabled, fonts_, Glyph::Play);
    } else if (runState_ == RunState::Running) {
        DrawButton(g, L.btnStart, L"Stop Monitoring", ButtonStyle::Danger, hotButton_ == H_START,
                   pressedButton_ == H_START, false, fonts_, Glyph::Stop);
    } else {
        DrawButton(g, L.btnStart, L"Stopping...", ButtonStyle::Danger, false, false, true, fonts_, Glyph::Stop);
    }
    (void)running;
}

void MainWindow::PaintCards(Graphics& g, const Layout& L) {
    const float s = L.s;
    int64_t totalSats = 0;
    int funded = 0, verified = 0, watchOnly = 0;
    RowCountForSummary(totalSats, funded, verified, watchOnly);
    int totalWallets = (int)rows_.size();

    struct CardData {
        std::wstring label, value, sub;
        Color soft, accent;
    };
    CardData cards[4];
    cards[0].label = L"WALLETS";
    cards[0].value = std::to_wstring(totalWallets);
    cards[0].sub = totalWallets == 0 ? L"Import a file to get started"
                                     : std::to_wstring(verified) + L" verified  \x00B7  " + std::to_wstring(watchOnly) +
                                           L" watch-only";
    cards[0].soft = col::BlueSoft;
    cards[0].accent = col::Blue;

    cards[1].label = L"TOTAL BALANCE";
    cards[1].value = U(util::FormatBtcGrouped(totalSats)) + L" BTC";
    if (totalWallets == 0)
        cards[1].sub = L"No wallets imported";
    else if (funded == 0)
        cards[1].sub = L"No balance data yet";
    else
        cards[1].sub = L"Across " + std::to_wstring(funded) + (funded == 1 ? L" wallet" : L" wallets");
    cards[1].soft = col::AccentSoft;
    cards[1].accent = col::AccentDark;

    cards[2].label = L"SWEEP RULE";
    cards[2].value = L"> " + U(util::FormatBtc(cfg_.thresholdSats)) + L" BTC";
    cards[2].sub = L"Every " + std::to_wstring(cfg_.intervalSeconds) + L"s  \x00B7  " +
                   (cfg_.feeRateSatVb > 0 ? std::to_wstring(cfg_.feeRateSatVb) + L" sat/vB fee" : L"automatic fee");
    cards[2].soft = col::IndigoSoft;
    cards[2].accent = col::IndigoText;

    cards[3].label = L"SWEPT THIS SESSION";
    cards[3].value = U(util::FormatBtcGrouped(sweptTotalSats_)) + L" BTC";
    cards[3].sub = sweptCount_ == 0 ? L"No sweeps yet"
                                    : std::to_wstring(sweptCount_) + (sweptCount_ == 1 ? L" sweep  \x00B7  to " : L" sweeps  \x00B7  to ") +
                                          U(util::Shorten(util::Trim(cfg_.destinationAddress), 8, 6));
    cards[3].soft = col::GreenSoft;
    cards[3].accent = col::Green;

    for (int i = 0; i < 4; ++i) {
        const RectF& c = L.cards[i];
        FillRoundRect(g, c, 10.0f * s, col::Surface);
        StrokeRoundRect(g, c, 10.0f * s, col::Border, 1.0f);

        // Icon disc
        float cx = c.GetRight() - 14.0f * s - 13.0f * s, cy = c.Y + 27.0f * s;
        FillCircle(g, cx, cy, 13.0f * s, cards[i].soft);
        const float is = 0.82f * s;
        if (i == 0) {
            DrawWalletIcon(g, cx, cy, is, cards[i].accent, 1.8f);
        } else if (i == 1) {
            DrawBalanceIcon(g, cx, cy, is, cards[i].accent);
        } else if (i == 2) {
            DrawRuleIcon(g, cx, cy, is, cards[i].accent);
        } else {
            DrawGlyph(g, Glyph::Check, RectF(cx - 6.5f * s, cy - 6.5f * s, 13.0f * s, 13.0f * s), cards[i].accent,
                      2.0f * s);
        }

        DrawTextG(g, cards[i].label, *fonts_.label, RectF(c.X + 14.0f * s, c.Y + 8.0f * s, c.Width - 48.0f * s, 13.0f * s),
                 col::TextSecondary, StringAlignmentNear, StringAlignmentCenter, false);
        float maxValueW = c.Width - 28.0f * s - 34.0f * s;
        const Font* valueFont = fonts_.cardValue.get();
        if (MeasureText(g, cards[i].value, *valueFont) > maxValueW) valueFont = fonts_.cardValueSmall.get();
        DrawTextG(g, cards[i].value, *valueFont, RectF(c.X + 14.0f * s, c.Y + 21.0f * s, maxValueW + 4.0f * s, 27.0f * s),
                 col::Text, StringAlignmentNear, StringAlignmentCenter);
        DrawTextG(g, cards[i].sub, *fonts_.tiny, RectF(c.X + 14.0f * s, c.Y + 50.0f * s, c.Width - 28.0f * s, 15.0f * s),
                 col::TextMuted, StringAlignmentNear, StringAlignmentCenter);
    }
}

void MainWindow::PaintTable(Graphics& g, const Layout& L) {
    const float s = L.s;
    FillRoundRect(g, L.tableCard, 10.0f * s, col::Surface);
    StrokeRoundRect(g, L.tableCard, 10.0f * s, col::Border, 1.0f);

    // Card title + count chip
    float titleX = L.tableCard.X + 16.0f * s;
    float titleY = L.tableCard.Y + 6.0f * s;
    DrawTextG(g, L"Wallets", *fonts_.h2, RectF(titleX, titleY, 100.0f * s, 24.0f * s), col::Text,
             StringAlignmentNear, StringAlignmentCenter, false);
    float titleW = MeasureText(g, L"Wallets", *fonts_.h2);
    DrawPill(g, titleX + titleW + 8.0f * s, titleY + 12.0f * s, std::to_wstring(rows_.size()), *fonts_.pill,
             col::GraySoft, col::GrayText, 18.0f * s, 7.0f * s);

    // Header buttons: Remove (selected row) and the clearly outlined Clear wallets action.
    // Both are only active while monitoring is stopped.
    if (!rows_.empty()) {
        bool stopped = runState_ == RunState::Stopped;
        bool removeEnabled = stopped && selectedRow_ >= 0;
        bool clearEnabled = stopped;
        DrawButton(g, L.btnRemove, L"Remove", ButtonStyle::Ghost, hotButton_ == H_REMOVE && removeEnabled,
                   pressedButton_ == H_REMOVE, !removeEnabled, fonts_);
        DrawButton(g, L.btnClearAll, L"Clear wallets", ButtonStyle::DangerOutline,
                   hotButton_ == H_CLEAR_ALL && clearEnabled, pressedButton_ == H_CLEAR_ALL, !clearEnabled, fonts_);
    }

    // Column headers: #, ADDRESS, KEY, BALANCE (BTC), STATUS, LAST CHECKED, LAST SWEEP
    float hy = L.tableCard.Y + 36.0f * s;
    float hh = 26.0f * s;
    const wchar_t* labels[7] = {L"#", L"ADDRESS", L"KEY", L"BALANCE (BTC)", L"STATUS", L"LAST CHECKED", L"LAST SWEEP"};
    for (int i = 0; i < 7; ++i) {
        if (i == 3) {
            DrawTextG(g, labels[i], *fonts_.label, RectF(L.colX[i], hy, L.colW[i] - 10.0f * s, hh),
                     col::TextSecondary, StringAlignmentFar, StringAlignmentCenter, false);
        } else {
            DrawTextG(g, labels[i], *fonts_.label, RectF(L.colX[i], hy, L.colW[i] - (i == 6 ? 0.0f : 4.0f * s), hh),
                     col::TextSecondary, StringAlignmentNear, StringAlignmentCenter, false);
        }
    }
    StrokeLine(g, L.tableCard.X + 12.0f * s, hy + hh - 0.5f, L.tableCard.GetRight() - 12.0f * s, hy + hh - 0.5f,
               col::Divider, 1.0f);

    // Rows
    GraphicsState state = g.Save();
    g.SetClip(L.tableRows);
    if (rows_.empty()) {
        float cx = L.tableCard.X + L.tableCard.Width * 0.5f;
        float cy = L.tableRows.Y + L.tableRows.Height * 0.5f;
        FillCircle(g, cx, cy - 38.0f * s, 22.0f * s, col::AccentSoft);
        DrawWalletIcon(g, cx, cy - 38.0f * s, 1.0f * s, col::Accent, 2.0f);
        DrawTextG(g, L"No wallets imported yet", *fonts_.h2, RectF(L.tableCard.X, cy - 12.0f * s, L.tableCard.Width, 22.0f * s),
                 col::Text, StringAlignmentCenter, StringAlignmentCenter, false);
        DrawTextG(g, L"Import an Excel or CSV file with your wallet addresses and private keys to begin.",
                 *fonts_.smallFont, RectF(L.tableCard.X + 24.0f * s, cy + 9.0f * s, L.tableCard.Width - 48.0f * s, 18.0f * s),
                 col::TextSecondary, StringAlignmentCenter, StringAlignmentCenter);
        DrawButton(g, L.btnEmptyImport, L"Import Wallets", ButtonStyle::Primary, hotButton_ == H_EMPTY_IMPORT,
                   pressedButton_ == H_EMPTY_IMPORT, false, fonts_, Glyph::Import);
    } else {
        int top = std::clamp(tableTopRow_, 0, std::max(0, (int)rows_.size() - L.visibleTableRows));
        for (int k = 0; k < L.visibleTableRows; ++k) {
            int idx = top + k;
            if (idx >= (int)rows_.size()) break;
            const Row& row = rows_[(size_t)idx];
            float y = L.tableRows.Y + k * L.rowH;
            float cy = y + L.rowH * 0.5f;
            if (idx == selectedRow_) {
                FillRoundRect(g, RectF(L.tableCard.X + 5.0f * s, y + 1.0f * s, L.tableCard.Width - 10.0f * s, L.rowH - 2.0f * s),
                              7.0f * s, col::SelectedRow);
            } else if (idx == hotRow_) {
                FillRoundRect(g, RectF(L.tableCard.X + 5.0f * s, y + 1.0f * s, L.tableCard.Width - 10.0f * s, L.rowH - 2.0f * s),
                              7.0f * s, col::HoverRow);
            }
            // Row number (#): 1-based position in the imported wallet list.
            DrawTextG(g, std::to_wstring(idx + 1), *fonts_.smallFont, RectF(L.colX[0], y, L.colW[0] - 2.0f * s, L.rowH),
                     col::TextMuted, StringAlignmentNear, StringAlignmentCenter, false);
            DrawTextG(g, U(util::Shorten(row.wallet.address, 12, 8)), *fonts_.addr,
                     RectF(L.colX[1], y, L.colW[1] - 8.0f * s, L.rowH), col::Text, StringAlignmentNear,
                     StringAlignmentCenter);
            if (row.wallet.verified) {
                DrawPill(g, L.colX[2], cy, L"Verified", *fonts_.pill, col::GreenSoft, col::GreenText, 19.0f * s, 8.0f * s);
            } else {
                DrawPill(g, L.colX[2], cy, L"Watch-only", *fonts_.pill, col::AmberSoft, col::AmberText, 19.0f * s,
                         8.0f * s);
            }
            std::wstring bal = row.hasBalance ? U(util::FormatBtc(row.balanceSats)) : L"\x2014";
            DrawTextG(g, bal, *fonts_.body, RectF(L.colX[3], y, L.colW[3] - 10.0f * s, L.rowH),
                     row.hasBalance && row.balanceSats > 0 ? col::Text : col::TextSecondary, StringAlignmentFar,
                     StringAlignmentCenter, false);
            StatusPill sp = StatusPillFor(row.status);
            DrawPill(g, L.colX[4], cy, sp.text, *fonts_.pill, sp.bg, sp.fg, 19.0f * s, 8.0f * s);
            std::wstring checkedText =
                row.lastChecked > 0 ? U(util::FormatLocalTime(row.lastChecked, "%Y-%m-%d %H:%M:%S")) : L"\x2014";
            DrawTextG(g, checkedText, *fonts_.smallFont, RectF(L.colX[5], y, L.colW[5], L.rowH), col::TextSecondary,
                     StringAlignmentNear, StringAlignmentCenter, false);
            if (!row.lastSweepTxid.empty()) {
                DrawTextG(g, U(util::Shorten(row.lastSweepTxid, 8, 6)), *fonts_.monoSmall,
                         RectF(L.colX[6], y, L.colW[6], L.rowH), col::GreenDark, StringAlignmentNear,
                         StringAlignmentCenter, false);
            } else {
                DrawTextG(g, L"\x2014", *fonts_.monoSmall, RectF(L.colX[6], y, L.colW[6], L.rowH), col::TextMuted,
                         StringAlignmentNear, StringAlignmentCenter, false);
            }
            if (idx + 1 < (int)rows_.size()) {
                StrokeLine(g, L.tableCard.X + 12.0f * s, y + L.rowH - 0.5f, L.tableCard.GetRight() - 12.0f * s,
                           y + L.rowH - 0.5f, col::Divider, 1.0f);
            }
        }
    }
    g.Restore(state);

    // Scrollbar
    int n = (int)rows_.size();
    if (n > L.visibleTableRows) {
        FillRoundRect(g, RectF(L.tableScrollX, L.tableScrollTop, L.tableScrollW, L.tableScrollH), L.tableScrollW * 0.5f,
                      col::GraySoft);
        RectF thumb = TableThumbRect(L);
        Color tc = (hotScroll_ == 1 || draggingTableScroll_) ? col::TextMuted : col::BorderStrong;
        FillRoundRect(g, thumb, L.tableScrollW * 0.5f, tc);
    }
}

void MainWindow::PaintLog(Graphics& g, const Layout& L) {
    const float s = L.s;
    FillRoundRect(g, L.logCard, 10.0f * s, col::Surface);
    StrokeRoundRect(g, L.logCard, 10.0f * s, col::Border, 1.0f);
    DrawTextG(g, L"Activity", *fonts_.h2, RectF(L.logCard.X + 16.0f * s, L.logCard.Y + 4.0f * s, 140.0f * s, 24.0f * s),
             col::Text, StringAlignmentNear, StringAlignmentCenter, false);
    bool canClear = !logs_.empty();
    DrawButton(g, L.btnLogClear, L"Clear", ButtonStyle::Ghost, hotButton_ == H_LOG_CLEAR && canClear,
               pressedButton_ == H_LOG_CLEAR, !canClear, fonts_);

    if (logs_.empty()) {
        DrawTextG(g, L"Events and sweep activity will appear here.", *fonts_.smallFont,
                 RectF(L.logCard.X, L.logRows.Y, L.logCard.Width, L.logRows.Height), col::TextMuted,
                 StringAlignmentCenter, StringAlignmentCenter, false);
        return;
    }

    int total = (int)logs_.size();
    int scroll = std::clamp(logScrollFromBottom_, 0, std::max(0, total - L.visibleLogRows));
    int start = std::max(0, total - L.visibleLogRows - scroll);
    GraphicsState state = g.Save();
    g.SetClip(L.logRows);
    for (int r = 0; r < L.visibleLogRows; ++r) {
        int idx = start + r;
        if (idx >= total) break;
        const LogEntry& e = logs_[(size_t)idx];
        float y = L.logRows.Y + r * L.logRowH;
        float cy = y + L.logRowH * 0.5f;
        DrawTextG(g, U(util::FormatLocalTime(e.timestamp, "%Y-%m-%d %H:%M:%S")), *fonts_.monoSmall,
                 RectF(L.logRows.X + 16.0f * s, y, 126.0f * s, L.logRowH), col::TextMuted, StringAlignmentNear,
                 StringAlignmentCenter, false);
        FillCircle(g, L.logRows.X + 149.0f * s, cy, 2.8f * s, LogDotColor(e.level));
        float msgX = L.logRows.X + 159.0f * s;
        DrawTextG(g, U(e.text), *fonts_.logText,
                 RectF(msgX, y, L.logCard.GetRight() - 16.0f * s - msgX, L.logRowH), LogColor(e.level),
                 StringAlignmentNear, StringAlignmentCenter);
    }
    g.Restore(state);
    if (total > L.visibleLogRows) {
        FillRoundRect(g, RectF(L.logScrollX, L.logScrollTop, L.logScrollW, L.logScrollH), L.logScrollW * 0.5f,
                      Color(0, 0, 0, 0));
        FillRoundRect(g, LogThumbRect(L), L.logScrollW * 0.5f, col::BorderStrong);
    }
}

void MainWindow::PaintFooter(Graphics& g, const Layout& L) {
    const float s = L.s;
    Color dot = col::TextMuted;
    std::wstring left;
    int64_t now = util::NowUnixSeconds();
    if (runState_ == RunState::Running) {
        dot = col::Green;
        if (cycleInfoValid_ && nextCheckEpoch_ > 0) {
            int64_t remain = nextCheckEpoch_ - now;
            if (remain > 0) left = L"Monitoring  \x00B7  next check in " + std::to_wstring(remain) + L"s";
            else left = L"Monitoring  \x00B7  checking now...";
        } else {
            left = L"Monitoring  \x00B7  running first check...";
        }
    } else if (runState_ == RunState::Stopping) {
        dot = col::Amber;
        left = L"Stopping  \x00B7  waiting for the current request to finish...";
    } else {
        dot = col::TextMuted;
        left = L"Idle  \x00B7  not monitoring";
        if (cycleInfoValid_ && lastCycleAt_ > 0)
            left += L"  \x00B7  last cycle " + U(util::FormatLocalTime(lastCycleAt_, "%Y-%m-%d %H:%M:%S"));
    }
    float cy = L.footer.Y + L.footer.Height * 0.5f;
    FillCircle(g, L.footer.X + 3.0f * s, cy, 3.0f * s, dot);
    DrawTextG(g, left, *fonts_.tiny,
             RectF(L.footer.X + 10.0f * s, L.footer.Y, L.footer.Width * 0.62f, L.footer.Height), col::TextSecondary,
             StringAlignmentNear, StringAlignmentCenter);
    std::wstring right = U(bitcoin::GetNetworkInfo(cfg_.network).displayName) + L"  \x00B7  " + U(ApiDisplayText());
    DrawTextG(g, right, *fonts_.tiny,
             RectF(L.footer.X + L.footer.Width * 0.4f, L.footer.Y, L.footer.Width * 0.6f, L.footer.Height),
             col::TextSecondary, StringAlignmentFar, StringAlignmentCenter);
}

void MainWindow::PaintTooltip(Graphics& g, const Layout& L) {
    if (hotRow_ < 0 || hotRow_ >= (int)rows_.size() || draggingTableScroll_ || hotButton_ != 0) return;
    const Row& row = rows_[(size_t)hotRow_];
    std::vector<std::wstring> lines;
    lines.push_back(U(row.wallet.address));
    StatusPill sp = StatusPillFor(row.status);
    std::wstring stateLine = sp.text;
    if (row.hasBalance) stateLine += L"  \x00B7  " + U(util::FormatBtc(row.balanceSats)) + L" BTC";
    if (row.wallet.verified) {
        stateLine += row.wallet.taprootMode == bitcoin::TaprootMode::Direct
                         ? L"  \x00B7  key verified (direct P2TR)"
                         : L"  \x00B7  key verified (BIP86)";
    } else {
        stateLine += L"  \x00B7  key does not control this address";
    }
    lines.push_back(stateLine);
    if (!row.error.empty()) lines.push_back(L"Last error: " + U(row.error));
    if (!row.lastSweepTxid.empty()) lines.push_back(L"Last sweep txid: " + U(row.lastSweepTxid));
    lines.push_back(L"Double-click to copy address  \x00B7  Right-click for more");

    const float s = L.s;
    float padX = 10.0f * s, padY = 8.0f * s;
    float lineH = 17.0f * s;
    float maxW = 0;
    for (const auto& ln : lines) maxW = std::max(maxW, MeasureText(g, ln, *fonts_.smallFont));
    float boxW = std::min(maxW + padX * 2.0f, L.W - 16.0f * s);
    float boxH = padY * 2.0f + lineH * (float)lines.size();
    float x = tooltipX_ + 12.0f * s, y = tooltipY_ + 16.0f * s;
    if (x + boxW > L.W - 8.0f * s) x = L.W - 8.0f * s - boxW;
    if (y + boxH > L.H - 8.0f * s) y = tooltipY_ - boxH - 10.0f * s;
    x = std::max(8.0f * s, x);
    y = std::max(8.0f * s, y);
    RectF box(x, y, boxW, boxH);
    FillRoundRect(g, box, 7.0f * s, Color(246, 15, 23, 42));
    for (size_t i = 0; i < lines.size(); ++i) {
        Color c = (i == 0) ? col::White : Rgb(0xCBD5E1);
        DrawTextG(g, lines[i], *fonts_.smallFont, RectF(x + padX, y + padY + i * lineH - 1.0f * s, boxW - padX * 2.0f, lineH), c,
                 StringAlignmentNear, StringAlignmentCenter, i == 0);
    }
}

// ===========================================================================
// Hit testing & hover
// ===========================================================================
int MainWindow::ButtonAt(const Layout& L, float x, float y) const {
    PointF p(x, y);
    bool stopped = runState_ == RunState::Stopped;
    if (rows_.empty() && stopped && L.btnEmptyImport.Contains(p)) return H_EMPTY_IMPORT;
    if (stopped && L.btnImport.Contains(p)) return H_IMPORT;
    if (runState_ != RunState::Stopping && L.btnStart.Contains(p) && !(stopped && rows_.empty())) return H_START;
    if (!rows_.empty() && stopped) {
        if (L.btnClearAll.Contains(p)) return H_CLEAR_ALL;
        if (selectedRow_ >= 0 && L.btnRemove.Contains(p)) return H_REMOVE;
    }
    if (!logs_.empty() && L.btnLogClear.Contains(p)) return H_LOG_CLEAR;
    return H_NONE;
}

int MainWindow::RowAt(const Layout& L, float x, float y) const {
    if (rows_.empty()) return -1;
    if (x < L.tableCard.X + 6.0f * L.s || x > L.tableCard.GetRight() - 6.0f * L.s) return -1;
    if (y < L.tableRows.Y || y >= L.tableRows.Y + L.visibleTableRows * L.rowH) return -1;
    int k = (int)std::floor((y - L.tableRows.Y) / L.rowH);
    int idx = tableTopRow_ + k;
    if (idx < 0 || idx >= (int)rows_.size()) return -1;
    return idx;
}

void MainWindow::UpdateHover(const Layout& L, float x, float y) {
    int newBtn = ButtonAt(L, x, y);
    int newRow = RowAt(L, x, y);
    int newScroll = 0;
    PointF p(x, y);
    if (!rows_.empty() && (int)rows_.size() > L.visibleTableRows) {
        RectF track(L.tableScrollX - 5.0f * L.s, L.tableScrollTop, L.tableScrollW + 10.0f * L.s, L.tableScrollH);
        if (track.Contains(p)) newScroll = 1;
    }
    if (!newScroll && (int)logs_.size() > L.visibleLogRows) {
        RectF track(L.logScrollX - 5.0f * L.s, L.logScrollTop, L.logScrollW + 10.0f * L.s, L.logScrollH);
        if (track.Contains(p)) newScroll = 2;
    }
    int prevRow = hotRow_;
    bool changed = (newBtn != hotButton_) || (newRow != hotRow_) || (newScroll != hotScroll_);
    hotButton_ = newBtn;
    hotScroll_ = newScroll;
    hotRow_ = newBtn ? -1 : newRow;
    if (newRow != prevRow) {
        tooltipX_ = x;
        tooltipY_ = y;
        changed = true;
    }
    if (!trackingMouse_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        trackingMouse_ = true;
    }
    if (changed) InvalidateRect(hwnd_, nullptr, FALSE);
}

// ===========================================================================
// Actions
// ===========================================================================
void MainWindow::RebuildIndex() {
    rowIndex_.clear();
    for (size_t i = 0; i < rows_.size(); ++i) rowIndex_[rows_[i].wallet.address] = i;
}

size_t MainWindow::RowCountForSummary(int64_t& totalSats, int& funded, int& verified, int& watchOnly) const {
    totalSats = 0;
    funded = 0;
    verified = 0;
    watchOnly = 0;
    for (const auto& r : rows_) {
        if (r.wallet.verified) ++verified;
        else ++watchOnly;
        if (r.hasBalance) {
            ++funded;
            if (totalSats <= 2100000000000000LL - r.balanceSats) totalSats += r.balanceSats;
        }
    }
    return rows_.size();
}

bool MainWindow::DataHasVerified(const Wallet& w) const { return w.verified && !w.privateKeyHex.empty(); }

void MainWindow::SaveData() {
    AppData d;
    d.config = cfg_;
    d.wallets.reserve(rows_.size());
    for (const auto& r : rows_) d.wallets.push_back(r.wallet);
    std::string err;
    if (!store_->Save(d, err)) {
        AppendLog(watcher::LogLevel::Error, "Could not save configuration: " + err);
    }
}

void MainWindow::CopyToClipboard(const std::string& text) {
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    std::wstring w = U(text);
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* dst = GlobalLock(mem);
        if (dst) {
            std::memcpy(dst, w.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void MainWindow::CopySelectedAddress() {
    if (selectedRow_ < 0 || selectedRow_ >= (int)rows_.size()) return;
    const auto& row = rows_[(size_t)selectedRow_];
    CopyToClipboard(row.wallet.address);
    AppendLog(watcher::LogLevel::Info, "Copied address " + util::Shorten(row.wallet.address, 12, 8) + " to the clipboard.");
}

void MainWindow::CopySelectedTxid() {
    if (selectedRow_ < 0 || selectedRow_ >= (int)rows_.size()) return;
    const auto& row = rows_[(size_t)selectedRow_];
    if (row.lastSweepTxid.empty()) return;
    CopyToClipboard(row.lastSweepTxid);
    AppendLog(watcher::LogLevel::Info, "Copied sweep txid " + util::Shorten(row.lastSweepTxid, 10, 8) + " to the clipboard.");
}

void MainWindow::ShowRowContextMenu(float screenX, float screenY, int row) {
    if (row < 0 || row >= (int)rows_.size()) return;
    selectedRow_ = row;
    InvalidateRect(hwnd_, nullptr, FALSE);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_CTX_COPY_ADDR, L"Copy Address");
    AppendMenuW(m, MF_STRING | (rows_[(size_t)row].lastSweepTxid.empty() ? MF_GRAYED : MF_ENABLED), CMD_CTX_COPY_TXID,
                L"Copy Last Sweep TxID");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (runState_ == RunState::Stopped ? MF_ENABLED : MF_GRAYED), CMD_CTX_REMOVE, L"Remove Wallet");
    int cmd = (int)TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, (int)screenX, (int)screenY, 0, hwnd_,
                                  nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == CMD_CTX_COPY_ADDR) CopySelectedAddress();
    else if (cmd == CMD_CTX_COPY_TXID) CopySelectedTxid();
    else if (cmd == CMD_CTX_REMOVE) RemoveSelected();
}

void MainWindow::HandleButton(int id) {
    switch (id) {
        case H_IMPORT:
        case H_EMPTY_IMPORT: OnImport(); break;
        case H_START: OnToggleClicked(); break;
        case H_REMOVE: RemoveSelected(); break;
        case H_CLEAR_ALL: ClearAllWallets(); break;
        case H_LOG_CLEAR:
            logs_.clear();
            logScrollFromBottom_ = 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        default: break;
    }
}

void MainWindow::OnImport() {
    if (runState_ != RunState::Stopped || mappingDlg_ || settingsDlg_) return;
    wchar_t fileBuf[32768] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter =
        L"Wallet files (*.xlsx;*.xls;*.csv)\0*.xlsx;*.xls;*.csv\0Excel workbooks (*.xlsx;*.xls)\0*.xlsx;*.xls\0CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = (DWORD)_countof(fileBuf);
    ofn.lpstrTitle = L"Import wallet file";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    ofn.lpstrDefExt = L"xlsx";
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring path = fileBuf;

    spreadsheet::Table table;
    std::string err;
    HCURSOR oldCursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    bool ok = spreadsheet::LoadTable(path, table, err);
    SetCursor(oldCursor);
    if (!ok) {
        MessageBoxW(hwnd_, (L"Could not read " + U(util::FileNameUtf8(path)) + L":\n\n" + U(err)).c_str(),
                    L"Import failed", MB_OK | MB_ICONERROR);
        return;
    }
    if (table.rows.empty()) {
        MessageBoxW(hwnd_, L"The file has a header row but no wallet rows to import.", L"Import failed",
                    MB_OK | MB_ICONWARNING);
        return;
    }
    std::string fileName = util::FileNameUtf8(path);
    mappingDlg_ = std::make_unique<MappingDialog>(
        hInst_, hwnd_, table, fileName, cfg_.network,
        [this](const importer::Report& report, bool includeMismatches) { OnImportConfirmed(report, includeMismatches); },
        [this]() {
            mappingDlg_.reset();
            UpdateMenu();
            InvalidateRect(hwnd_, nullptr, FALSE);
        });
    if (!mappingDlg_->Create()) {
        mappingDlg_.reset();
        MessageBoxW(hwnd_, L"Could not open the column mapping window.", L"Import failed", MB_OK | MB_ICONERROR);
    }
}

void MainWindow::OnImportConfirmed(const importer::Report& report, bool includeMismatches) {
    std::vector<Wallet> wallets = importer::BuildWallets(report, includeMismatches, cfg_.network);
    int addedVerified = 0, addedBip86 = 0, addedDirect = 0, addedWatchOnly = 0, skippedExisting = 0;
    for (auto& w : wallets) {
        if (rowIndex_.count(w.address)) {
            ++skippedExisting;
            util::SecureZero(w.privateKeyHex);
            continue;
        }
        Row r;
        r.wallet = w;
        rows_.push_back(std::move(r));
        rowIndex_[w.address] = rows_.size() - 1;
        if (w.verified) {
            ++addedVerified;
            if (w.taprootMode == bitcoin::TaprootMode::Direct) ++addedDirect;
            else ++addedBip86;
        } else {
            ++addedWatchOnly;
        }
        util::SecureZero(w.privateKeyHex);
    }
    int added = addedVerified + addedWatchOnly;
    if (added > 0 && selectedRow_ < 0) selectedRow_ = 0;
    if (added > 0 && tableTopRow_ > 0) tableTopRow_ = std::max(0, (int)rows_.size() - added);
    ClampScroll(ComputeLayout());
    if (added > 0) SaveData();

    if (added > 0) {
        std::string msg = "Imported " + std::to_string(addedVerified) + " verified wallet" +
                          (addedVerified == 1 ? "" : "s");
        if (addedVerified > 0) {
            msg += " (" + std::to_string(addedBip86) + " BIP86, " + std::to_string(addedDirect) + " direct P2TR)";
        }
        msg += " and " + std::to_string(addedWatchOnly) + " watch-only wallet" + (addedWatchOnly == 1 ? "" : "s") + ".";
        AppendLog(addedVerified > 0 ? watcher::LogLevel::Success : watcher::LogLevel::Warning, msg);
        if (report.verified == 0 && addedWatchOnly > 0) {
            AppendLog(watcher::LogLevel::Warning,
                      "No wallets can be swept: every mismatched row is watch-only because its key does not control the address (BIP86 output key differs).");
        }
        int invalid = report.totalRows - report.verified - report.mismatch - report.duplicates;
        if (invalid > 0) {
            AppendLog(watcher::LogLevel::Warning,
                      "Skipped " + std::to_string(invalid) + " invalid row" + (invalid == 1 ? "" : "s") + ".");
        }
    }
    if (skippedExisting > 0) {
        AppendLog(watcher::LogLevel::Info,
                  "Skipped " + std::to_string(skippedExisting) + " wallet" + (skippedExisting == 1 ? "" : "s") +
                      " already in the list.");
    }
    if (added == 0) {
        AppendLog(watcher::LogLevel::Warning, "No new wallets were added.");
    }
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnSettings() {
    if (settingsDlg_ || mappingDlg_) return;
    settingsDlg_ = std::make_unique<SettingsDialog>(
        hInst_, hwnd_, cfg_, [this](const AppConfig& next) { OnSettingsSaved(next); },
        [this]() {
            settingsDlg_.reset();
            UpdateMenu();
            InvalidateRect(hwnd_, nullptr, FALSE);
        },
        [this](bool ok, const std::string& text) {
            AppendLog(ok ? watcher::LogLevel::Success : watcher::LogLevel::Warning, "Telegram test: " + text);
        });
    if (!settingsDlg_->Create()) {
        settingsDlg_.reset();
        MessageBoxW(hwnd_, L"Could not open the Settings window.", L"Settings", MB_OK | MB_ICONERROR);
    }
}

void MainWindow::OnSettingsSaved(const AppConfig& next) {
    bitcoin::Network oldNet = cfg_.network;
    cfg_ = next;
    SaveData();
    AppendLog(watcher::LogLevel::Info, "Settings saved.");
    if (oldNet != cfg_.network) {
        if (!rows_.empty()) {
            AppendLog(watcher::LogLevel::Warning,
                      std::string("Network changed from ") + bitcoin::GetNetworkInfo(oldNet).displayName + " to " +
                          bitcoin::GetNetworkInfo(cfg_.network).displayName +
                          ". Wallets imported for the previous network are skipped until you re-import them on the new network.");
            if (runState_ == RunState::Stopped) {
                for (auto& r : rows_) {
                    r.status = watcher::RunStatus::Idle;
                    r.error.clear();
                }
            }
        }
    }
    if (runState_ == RunState::Running) {
        pendingRestart_ = true;
        runState_ = RunState::Stopping;
        engine_.RequestStop();
        AppendLog(watcher::LogLevel::Info, "Applying new settings - restarting monitoring...");
        UpdateWindowTitle();
    } else if (runState_ == RunState::Stopping) {
        pendingRestart_ = true;
        AppendLog(watcher::LogLevel::Info, "New settings will be applied when monitoring stops.");
    }
    ClampScroll(ComputeLayout());
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnToggleClicked() {
    if (runState_ == RunState::Stopped)
        OnStartClicked();
    else if (runState_ == RunState::Running)
        OnStopClicked();
}

void MainWindow::OnStartClicked() {
    if (runState_ != RunState::Stopped) return;
    if (rows_.empty()) {
        MessageBoxW(hwnd_, L"Import a wallet file before starting monitoring.", L"Start Monitoring",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::string err;
    int64_t total = 0;
    int funded = 0, verified = 0, watchOnly = 0;
    RowCountForSummary(total, funded, verified, watchOnly);
    (void)verified;
    AppConfig check = cfg_;
    if (!ValidateConfig(check, err, true)) {
        MessageBoxW(hwnd_, (L"Cannot start monitoring:\n\n" + U(err) + L"\n\nOpen Settings to fix this.").c_str(),
                    L"Start Monitoring", MB_OK | MB_ICONWARNING);
        OnSettings();
        return;
    }
    StartEngine();
}

bool MainWindow::StartEngine() {
    std::string err;
    AppConfig cfg = cfg_;
    std::vector<Wallet> wallets;
    wallets.reserve(rows_.size());
    for (const auto& r : rows_) wallets.push_back(r.wallet);
    nextCheckEpoch_ = 0;
    cycleInfoValid_ = false;
    HWND hwnd = hwnd_;
    watcher::EventCallback cb = [hwnd](std::unique_ptr<watcher::EngineEvent> ev) {
        watcher::EngineEvent* raw = ev.release();
        if (!raw) return;
        if (!PostMessageW(hwnd, WM_APP_ENGINE_EVENT, 0, (LPARAM)raw)) delete raw;
    };
    if (!engine_.Start(cfg, wallets, cb, err)) {
        AppendLog(watcher::LogLevel::Error, "Could not start monitoring: " + err);
        MessageBoxW(hwnd_, (L"Could not start monitoring:\n\n" + U(err)).c_str(), L"Start Monitoring",
                    MB_OK | MB_ICONERROR);
        runState_ = RunState::Stopped;
        UpdateMenu();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return false;
    }
    for (auto& r : rows_) {
        if (r.status == watcher::RunStatus::Error) r.error.clear();
        r.status = watcher::RunStatus::Idle;
    }
    runState_ = RunState::Running;
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
}

void MainWindow::OnStopClicked() {
    if (runState_ != RunState::Running) return;
    pendingRestart_ = false;
    runState_ = RunState::Stopping;
    engine_.RequestStop();
    AppendLog(watcher::LogLevel::Info, "Stopping monitoring...");
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnEngineStopped() {
    for (auto& r : rows_) {
        r.status = watcher::RunStatus::Idle;
        r.error.clear();
    }
    nextCheckEpoch_ = 0;
    if (pendingRestart_) {
        pendingRestart_ = false;
        if (!StartEngine()) return;
        return;
    }
    runState_ = RunState::Stopped;
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OnEngineEvent(watcher::EngineEvent* raw) {
    std::unique_ptr<watcher::EngineEvent> ev(raw);
    if (!ev) return;
    switch (ev->type) {
        case watcher::EngineEvent::Type::WalletUpdated: {
            auto it = rowIndex_.find(ev->wallet.address);
            if (it != rowIndex_.end() && it->second < rows_.size()) {
                Row& r = rows_[it->second];
                r.status = ev->wallet.status;
                if (ev->wallet.hasBalance) {
                    r.balanceSats = ev->wallet.balanceSats;
                    r.hasBalance = true;
                }
                if (ev->wallet.lastChecked > 0) r.lastChecked = ev->wallet.lastChecked;
                r.error = ev->wallet.error;
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        }
        case watcher::EngineEvent::Type::SweepSucceeded: {
            auto it = rowIndex_.find(ev->sweep.address);
            if (it != rowIndex_.end() && it->second < rows_.size()) {
                rows_[it->second].lastSweepTxid = ev->sweep.txid;
            }
            sweptTotalSats_ += ev->sweep.outputSats;
            sweptCount_++;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        }
        case watcher::EngineEvent::Type::Log: {
            AppendLog(ev->level, ev->message, ev->timestamp);
            break;
        }
        case watcher::EngineEvent::Type::CycleCompleted: {
            cycleInfoValid_ = true;
            lastCycleAt_ = ev->cycle.timestamp;
            nextCheckEpoch_ = ev->cycle.nextCheckEpoch;
            Layout L = ComputeLayout();
            RECT rc{(LONG)L.footer.X, (LONG)L.footer.Y, (LONG)(L.footer.X + L.footer.Width + 10), (LONG)(L.footer.Y + L.footer.Height)};
            InvalidateRect(hwnd_, &rc, FALSE);
            break;
        }
        case watcher::EngineEvent::Type::Stopped:
            OnEngineStopped();
            break;
    }
}

void MainWindow::RemoveSelected() {
    if (runState_ != RunState::Stopped) return;
    if (selectedRow_ < 0 || selectedRow_ >= (int)rows_.size()) return;
    std::string addr = rows_[(size_t)selectedRow_].wallet.address;
    util::SecureZero(rows_[(size_t)selectedRow_].wallet.privateKeyHex);
    rows_.erase(rows_.begin() + selectedRow_);
    if (rows_.empty())
        selectedRow_ = -1;
    else if (selectedRow_ >= (int)rows_.size())
        selectedRow_ = (int)rows_.size() - 1;
    RebuildIndex();
    ClampScroll(ComputeLayout());
    SaveData();
    AppendLog(watcher::LogLevel::Info, "Removed wallet " + util::Shorten(addr, 12, 8) + ".");
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::ClearAllWallets() {
    if (runState_ != RunState::Stopped || rows_.empty()) return;
    std::wstring msg = L"Remove all " + std::to_wstring(rows_.size()) +
                       L" wallets from Wallet Watcher?\n\nThe imported file is not changed. Private keys saved by the app are removed.";
    if (MessageBoxW(hwnd_, msg.c_str(), L"Clear Wallets", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    for (auto& r : rows_) util::SecureZero(r.wallet.privateKeyHex);
    rows_.clear();
    rowIndex_.clear();
    selectedRow_ = -1;
    tableTopRow_ = 0;
    hotRow_ = -1;
    SaveData();
    AppendLog(watcher::LogLevel::Warning, "Removed all wallets from the list.");
    UpdateMenu();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ===========================================================================
// Logging
// ===========================================================================
void MainWindow::AppendLog(watcher::LogLevel level, const std::string& text, int64_t ts) {
    if (ts == 0) ts = util::NowUnixSeconds();
    LogEntry e{ts, level, text};
    if (logs_.size() >= 600) logs_.pop_front();
    if (logScrollFromBottom_ > 0) logScrollFromBottom_++;
    logs_.push_back(e);
    AppendLogFile(e);
    Layout L = ComputeLayout();
    int maxScroll = std::max(0, (int)logs_.size() - L.visibleLogRows);
    logScrollFromBottom_ = std::clamp(logScrollFromBottom_, 0, maxScroll);
    if (hwnd_) {
        RECT rc{(LONG)L.logCard.X, (LONG)L.logCard.Y, (LONG)(L.logCard.X + L.logCard.Width), (LONG)(L.logCard.Y + L.logCard.Height)};
        InvalidateRect(hwnd_, &rc, FALSE);
    }
}

void MainWindow::AppendLogFile(const LogEntry& e) {
    if (logFilePath_.empty()) return;
    if (!logsDirReady_) {
        std::string err;
        if (!util::EnsureDirectory(logsDir_, err)) return;
        logsDirReady_ = true;
    }
    HANDLE h = CreateFileW(logFilePath_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 5LL * 1024 * 1024) {
        CloseHandle(h);
        std::wstring old = logFilePath_ + L".1";
        MoveFileExW(logFilePath_.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        h = CreateFileW(logFilePath_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
    }
    std::string line = util::FormatLocalTime(e.timestamp, "%Y-%m-%d %H:%M:%S") + " [" + LogLevelName(e.level) + "] " +
                       e.text + "\r\n";
    DWORD written = 0;
    WriteFile(h, line.data(), (DWORD)line.size(), &written, nullptr);
    CloseHandle(h);
}

std::string MainWindow::ApiDisplayText() const {
    std::string url = cfg_.EffectiveApiUrl();
    const std::string https = "https://", http = "http://";
    if (util::StartsWith(url, https)) url = url.substr(https.size());
    else if (util::StartsWith(url, http)) url = url.substr(http.size());
    if (util::StartsWith(url, "www.")) url = url.substr(4);
    while (!url.empty() && url.back() == '/') url.pop_back();
    if (url.size() > 46) url = util::Shorten(url, 24, 18);
    return url;
}

// ===========================================================================
// Tray handling
// ===========================================================================
void MainWindow::HandleTrayEvent(WPARAM /*wParam*/, LPARAM lParam) {
    switch ((UINT)lParam) {
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowTrayMenu();
            break;
        case WM_LBUTTONDBLCLK:
            ShowFromTray();
            break;
        case NIN_BALLOONUSERCLICK:
            ShowFromTray();
            break;
        default:
            break;
    }
}

}  // namespace ui
