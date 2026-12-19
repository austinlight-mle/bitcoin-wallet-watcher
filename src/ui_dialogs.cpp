#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>

#include "ui_dialogs.h"

#include "api.h"
#include "util.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <thread>

namespace ui {

using namespace Gdiplus;

namespace {

HWND g_activeDialog = nullptr;
const wchar_t* kSettingsClass = L"BtcwwSettingsDlg";
const wchar_t* kMappingClass = L"BtcwwMappingDlg";
const UINT WM_APP_TEST_RESULT = WM_APP + 0x41;

enum SettingsId {
    IDC_NETWORK = 101,
    IDC_API = 102,
    IDC_DEST = 103,
    IDC_INTERVAL = 104,
    IDC_THRESHOLD = 105,
    IDC_FEE = 106,
    IDC_TOKEN = 107,
    IDC_SHOW = 108,
    IDC_CHAT = 109,
    IDC_BTN_SAVE = 201,
    IDC_BTN_CANCEL = 202,
    IDC_BTN_TEST = 203,
};

enum MappingId {
    IDM_ADDR_COMBO = 301,
    IDM_KEY_COMBO = 302,
    IDM_MISMATCH_CHECK = 303,
    IDM_BTN_IMPORT = 401,
    IDM_BTN_CANCEL = 402,
};

struct DoubleBuffer {
    HWND hwnd = nullptr;
    PAINTSTRUCT ps{};
    HDC hdc = nullptr;
    HDC mem = nullptr;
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

std::string ReadEditUtf8(HWND edit) {
    int len = GetWindowTextLengthW(edit);
    if (len <= 0) return "";
    std::wstring w((size_t)len + 1, L'\0');
    int got = GetWindowTextW(edit, w.data(), len + 1);
    w.resize((size_t)std::max(0, got));
    return util::Narrow(w);
}

void SetEditUtf8(HWND edit, const std::string& text) {
    SetWindowTextW(edit, U(text).c_str());
}

POINT CenterWindowOnOwner(HWND owner, int clientW, int clientH, DWORD style, DWORD exStyle) {
    RECT rc{0, 0, clientW, clientH};
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    RECT orc{0, 0, 1200, 800};
    if (owner) GetWindowRect(owner, &orc);
    HMONITOR mon = MonitorFromWindow(owner ? owner : GetDesktopWindow(), MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    int x = orc.left + ((orc.right - orc.left) - w) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - h) / 2;
    x = std::max<int>(mi.rcWork.left, std::min<int>(x, mi.rcWork.right - w));
    y = std::max<int>(mi.rcWork.top, std::min<int>(y, mi.rcWork.bottom - h));
    return POINT{x, y};
}

void DrawInputBox(Graphics& g, const RectF& box, bool focused, bool error, float scale) {
    FillRoundRect(g, box, 7.0f * scale, col::Surface);
    Color border = error ? col::Red : focused ? col::Accent : col::BorderStrong;
    StrokeRoundRect(g, box, 7.0f * scale, border, (focused || error) ? 1.6f * scale : 1.0f * scale);
}

void DrawCard(Graphics& g, const RectF& r, const wchar_t* title, const Fonts& fonts) {
    FillRoundRect(g, r, 12.0f * fonts.scale, col::Surface);
    StrokeRoundRect(g, r, 12.0f * fonts.scale, col::Border, 1.0f);
    DrawTextG(g, title, *fonts.h2, RectF(r.X + fonts.P(18), r.Y + fonts.P(10), r.Width - fonts.P(36), fonts.P(24)),
             col::Text, StringAlignmentNear, StringAlignmentCenter, false);
}

std::wstring StatusPillText(bitcoin::KeyAddressStatus st, bool duplicate) {
    if (duplicate) return L"Duplicate";
    switch (st) {
        case bitcoin::KeyAddressStatus::Verified: return L"Verified";
        case bitcoin::KeyAddressStatus::Mismatch: return L"Mismatch";
        case bitcoin::KeyAddressStatus::InvalidKey: return L"Invalid key";
        default: return L"Invalid address";
    }
}

void PillColors(bitcoin::KeyAddressStatus st, bool duplicate, Color& bg, Color& fg) {
    if (duplicate) {
        bg = col::GraySoft;
        fg = col::GrayText;
        return;
    }
    switch (st) {
        case bitcoin::KeyAddressStatus::Verified: bg = col::GreenSoft; fg = col::GreenText; break;
        case bitcoin::KeyAddressStatus::Mismatch: bg = col::AmberSoft; fg = col::AmberText; break;
        case bitcoin::KeyAddressStatus::InvalidKey: bg = col::RedSoft; fg = col::RedText; break;
        default: bg = col::RedSoft; fg = col::RedText; break;
    }
}

std::wstring PreviewDetail(const importer::Candidate& c) {
    if (c.duplicate) return L"Duplicate address (skipped)";
    switch (c.status) {
        case bitcoin::KeyAddressStatus::Verified:
            return c.mode == bitcoin::TaprootMode::Direct ? L"Direct untweaked P2TR key" : L"BIP86 tweaked P2TR key";
        case bitcoin::KeyAddressStatus::Mismatch: return L"Key does not control address";
        case bitcoin::KeyAddressStatus::InvalidKey: return L"Invalid private key";
        default: return L"Invalid P2TR address";
    }
}

std::wstring ColumnItemLabel(const std::string& header, size_t index) {
    return U(header) + L"  (#" + std::to_wstring(index + 1) + L")";
}

}  // namespace

HWND ActiveDialogWindow() { return g_activeDialog; }

bool DispatchActiveDialogMessage(MSG& msg) {
    if (g_activeDialog && IsWindow(g_activeDialog)) {
        return IsDialogMessageW(g_activeDialog, &msg) != FALSE;
    }
    return false;
}

void RegisterDialogWindowClasses(HINSTANCE hInst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SettingsDialog::Thunk;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kSettingsClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = MappingDialog::Thunk;
    wc.lpszClassName = kMappingClass;
    RegisterClassExW(&wc);
    registered = true;
}

// ===========================================================================
// SettingsDialog
// ===========================================================================
struct SettingsDialog::Layout {
    RectF card1, card2, card3;
    RectF net, fee, api, dest, interval, threshold, token, chat;
    RectF showCheck;
    RectF btnTest, btnSave, btnCancel;
    RectF errorLine;
    float inner1X = 0, inner1W = 0;
};

SettingsDialog::SettingsDialog(HINSTANCE hInst, HWND owner, const AppConfig& initial,
                               std::function<void(const AppConfig&)> onSave, std::function<void()> onClosed,
                               std::function<void(bool, const std::string&)> onTestResult)
    : hInst_(hInst), owner_(owner), cfg_(initial), onSave_(std::move(onSave)), onClosed_(std::move(onClosed)),
      onTestResult_(std::move(onTestResult)) {
    int dpi = owner ? (int)GetDpiForWindow(owner) : 96;
    if (dpi < 96) dpi = 96;
    fonts_.Init(dpi);
}

SettingsDialog::~SettingsDialog() {
    if (editFont_) DeleteObject(editFont_);
    if (checkFont_) DeleteObject(checkFont_);
}

SettingsDialog::Layout SettingsDialog::ComputeLayout(float W, float H) const {
    const float s = fonts_.scale;
    Layout L;
    float pad = 24.0f * s;
    float cw = W - pad * 2;
    float y = 76.0f * s;
    L.card1 = RectF(pad, y, cw, 262.0f * s);
    y += L.card1.Height + 12.0f * s;
    L.card2 = RectF(pad, y, cw, 120.0f * s);
    y += L.card2.Height + 12.0f * s;
    L.card3 = RectF(pad, y, cw, 198.0f * s);
    L.inner1X = pad + 18.0f * s;
    L.inner1W = cw - 36.0f * s;
    float ix = L.inner1X, iw = L.inner1W;
    L.net = RectF(ix, L.card1.Y + 58.0f * s, 200.0f * s, 34.0f * s);
    L.fee = RectF(ix + 238.0f * s, L.card1.Y + 58.0f * s, 110.0f * s, 34.0f * s);
    L.api = RectF(ix, L.card1.Y + 120.0f * s, iw, 34.0f * s);
    L.dest = RectF(ix, L.card1.Y + 200.0f * s, iw, 34.0f * s);
    L.interval = RectF(ix, L.card2.Y + 58.0f * s, 150.0f * s, 34.0f * s);
    L.threshold = RectF(ix + 220.0f * s, L.card2.Y + 58.0f * s, 170.0f * s, 34.0f * s);
    L.token = RectF(ix, L.card3.Y + 58.0f * s, iw, 34.0f * s);
    L.chat = RectF(ix, L.card3.Y + 138.0f * s, 230.0f * s, 34.0f * s);
    L.btnTest = RectF(L.chat.GetRight() + 12.0f * s, L.chat.Y, 174.0f * s, 34.0f * s);
    L.showCheck = RectF(ix + iw - 76.0f * s, L.card3.Y + 36.0f * s, 76.0f * s, 22.0f * s);
    L.btnSave = RectF(W - pad - 150.0f * s, H - 16.0f * s - 36.0f * s, 150.0f * s, 36.0f * s);
    L.btnCancel = RectF(L.btnSave.X - 10.0f * s - 100.0f * s, L.btnSave.Y, 100.0f * s, 36.0f * s);
    L.errorLine = RectF(ix, L.btnSave.Y - 24.0f * s, cw - 36.0f * s, 18.0f * s);
    return L;
}

bool SettingsDialog::Create() {
    const float s = fonts_.scale;
    clientW_ = 660.0f * s;
    clientH_ = 768.0f * s;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    POINT pt = CenterWindowOnOwner(owner_, (int)clientW_, (int)clientH_, style, exStyle);
    RECT wr{0, 0, (int)clientW_, (int)clientH_};
    AdjustWindowRectEx(&wr, style, FALSE, exStyle);
    int winW = wr.right - wr.left, winH = wr.bottom - wr.top;
    int dpi = fonts_.dpi;
    editFont_ = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                            L"Segoe UI");
    checkFont_ = CreateFontW(-MulDiv(95, dpi, 720), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                             L"Segoe UI");
    if (owner_) EnableWindow(owner_, FALSE);
    hwnd_ = CreateWindowExW(exStyle, kSettingsClass, L"Settings", style, pt.x, pt.y, winW, winH, owner_, nullptr,
                            hInst_, this);
    if (!hwnd_) {
        if (owner_) EnableWindow(owner_, TRUE);
        return false;
    }
    g_activeDialog = hwnd_;
    CreateChildren();
    LayoutChildren();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
    SetFocus(networkCombo_);
    return true;
}

void SettingsDialog::CreateChildren() {
    auto makeEdit = [&](int id, const std::string& value, DWORD extraStyle, int limit) -> HWND {
        HWND h = CreateWindowExW(0, L"EDIT", U(value).c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle, 0, 0, 10, 10, hwnd_,
                                 (HMENU)(INT_PTR)id, hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)editFont_, TRUE);
        SendMessageW(h, EM_SETLIMITTEXT, (WPARAM)limit, 0);
        return h;
    };
    networkCombo_ = CreateWindowExW(0, L"COMBOBOX", nullptr,
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 10, 10,
                                    hwnd_, (HMENU)(INT_PTR)IDC_NETWORK, hInst_, nullptr);
    SendMessageW(networkCombo_, WM_SETFONT, (WPARAM)editFont_, TRUE);
    SetWindowTheme(networkCombo_, L"Explorer", nullptr);
    int sel = 0, idx = 0;
    for (auto n : bitcoin::AllNetworks()) {
        SendMessageW(networkCombo_, CB_ADDSTRING, 0, (LPARAM)U(bitcoin::GetNetworkInfo(n).displayName).c_str());
        if (n == cfg_.network) sel = idx;
        ++idx;
    }
    SendMessageW(networkCombo_, CB_SETCURSEL, (WPARAM)sel, 0);

    std::string defaultApi = bitcoin::DefaultApiUrl(cfg_.network);
    apiEdit_ = makeEdit(IDC_API, cfg_.apiUrl, 0, 2048);
    SendMessageW(apiEdit_, EM_SETCUEBANNER, TRUE, (LPARAM)U(defaultApi).c_str());
    destEdit_ = makeEdit(IDC_DEST, cfg_.destinationAddress, 0, 256);
    intervalEdit_ = makeEdit(IDC_INTERVAL, std::to_string(cfg_.intervalSeconds), 0, 8);
    thresholdEdit_ = makeEdit(IDC_THRESHOLD, util::FormatBtc(cfg_.thresholdSats), 0, 24);
    feeEdit_ = makeEdit(IDC_FEE, std::to_string(cfg_.feeRateSatVb), 0, 6);
    tokenEdit_ = makeEdit(IDC_TOKEN, cfg_.telegramToken, ES_PASSWORD, 256);
    SendMessageW(tokenEdit_, EM_SETPASSWORDCHAR, (WPARAM)L'\x25CF', 0);
    chatEdit_ = makeEdit(IDC_CHAT, cfg_.telegramChatId, 0, 80);

    showCheck_ = CreateWindowExW(0, L"BUTTON", L"Show",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd_,
                                 (HMENU)(INT_PTR)IDC_SHOW, hInst_, nullptr);
    SendMessageW(showCheck_, WM_SETFONT, (WPARAM)checkFont_, TRUE);
}

void SettingsDialog::LayoutChildren() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    clientW_ = (float)rc.right;
    clientH_ = (float)rc.bottom;
    Layout L = ComputeLayout(clientW_, clientH_);
    const float s = fonts_.scale;
    auto placeEdit = [&](HWND h, const RectF& box) {
        if (!h) return;
        int x = (int)(box.X + 10.0f * s);
        int y = (int)(box.Y + 5.0f * s);
        int w = (int)(box.Width - 20.0f * s);
        int ht = (int)(24.0f * s);
        SetWindowPos(h, nullptr, x, y, std::max(10, w), std::max(10, ht), SWP_NOZORDER | SWP_NOACTIVATE);
    };
    if (networkCombo_)
        SetWindowPos(networkCombo_, nullptr, (int)L.net.X, (int)(L.net.Y + 2.0f * s), (int)L.net.Width,
                     (int)(200.0f * s), SWP_NOZORDER | SWP_NOACTIVATE);
    placeEdit(apiEdit_, L.api);
    placeEdit(destEdit_, L.dest);
    placeEdit(intervalEdit_, L.interval);
    placeEdit(thresholdEdit_, L.threshold);
    placeEdit(feeEdit_, L.fee);
    placeEdit(tokenEdit_, L.token);
    placeEdit(chatEdit_, L.chat);
    if (showCheck_)
        SetWindowPos(showCheck_, nullptr, (int)L.showCheck.X, (int)L.showCheck.Y, (int)L.showCheck.Width,
                     (int)L.showCheck.Height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void SettingsDialog::SetError(int fieldId, const std::string& text) {
    errorFieldId_ = fieldId;
    errorText_ = text;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsDialog::Paint() {
    DoubleBuffer db(hwnd_);
    Graphics& g = *db.g;
    const float s = fonts_.scale;
    float W = (float)db.w, H = (float)db.h;
    Layout L = ComputeLayout(W, H);
    g.Clear(col::Bg);

    // Header
    SolidBrush white(col::Surface);
    g.FillRectangle(&white, RectF(0, 0, W, 64.0f * s));
    StrokeLine(g, 0, 64.0f * s - 0.5f, W, 64.0f * s - 0.5f, col::Border, 1.0f);
    DrawTextG(g, L"Settings", *fonts_.dialogTitle, RectF(28.0f * s, 9.0f * s, W - 56.0f * s, 28.0f * s), col::Text,
             StringAlignmentNear, StringAlignmentCenter, false);
    DrawTextG(g, L"Sweep destination, monitoring cadence and notifications.", *fonts_.smallFont,
             RectF(28.0f * s, 36.0f * s, W - 56.0f * s, 18.0f * s), col::TextSecondary);

    // Cards
    DrawCard(g, L.card1, L"Destination & network", fonts_);
    DrawCard(g, L.card2, L"Monitoring", fonts_);
    DrawCard(g, L.card3, L"Telegram notifications", fonts_);
    float ix = L.inner1X, iw = L.inner1W;

    auto label = [&](const std::wstring& text, float x, float y) {
        DrawTextG(g, text, *fonts_.inputLabel, RectF(x, y, iw, 14.0f * s), col::TextSecondary, StringAlignmentNear,
                 StringAlignmentCenter, false);
    };
    auto helper = [&](const std::wstring& text, float x, float y, float w, const Color& c) {
        DrawTextG(g, text, *fonts_.tiny, RectF(x, y, w, 15.0f * s), c, StringAlignmentNear, StringAlignmentCenter);
    };

    // Card 1: destination & network
    label(L"Network", ix, L.card1.Y + 41.0f * s);
    label(L"Fee rate (sat/vB)", ix + 238.0f * s, L.card1.Y + 41.0f * s);
    helper(L"0 = automatic", L.fee.GetRight() + 10.0f * s, L.fee.Y + 4.0f * s, iw - 238.0f * s - 110.0f * s - 10.0f * s,
           col::TextSecondary);
    DrawInputBox(g, L.fee, focusedId_ == IDC_FEE, errorFieldId_ == IDC_FEE, s);

    label(L"Bitcoin API URL (Esplora-compatible)", ix, L.card1.Y + 103.0f * s);
    DrawInputBox(g, L.api, focusedId_ == IDC_API, errorFieldId_ == IDC_API, s);
    int netSel = (int)SendMessageW(networkCombo_, CB_GETCURSEL, 0, 0);
    auto nets = bitcoin::AllNetworks();
    bitcoin::Network curNet = (netSel >= 0 && netSel < (int)nets.size()) ? nets[netSel] : cfg_.network;
    std::wstring apiHelp = L"Default for " + U(bitcoin::GetNetworkInfo(curNet).displayName) + L": " +
                           U(bitcoin::DefaultApiUrl(curNet)) + L"  -  leave blank to use it.";
    helper(apiHelp, ix, L.api.GetBottom() + 4.0f * s, iw, col::TextMuted);

    label(L"Destination address (cold wallet)", ix, L.card1.Y + 183.0f * s);
    DrawInputBox(g, L.dest, focusedId_ == IDC_DEST, errorFieldId_ == IDC_DEST, s);
    helper(L"Sweeps send the entire balance above the threshold to this address.", ix, L.dest.GetBottom() + 4.0f * s, iw,
           col::TextMuted);

    // Card 2: monitoring
    label(L"Interval (seconds)", ix, L.card2.Y + 41.0f * s);
    label(L"Threshold (BTC)", ix + 220.0f * s, L.card2.Y + 41.0f * s);
    DrawInputBox(g, L.interval, focusedId_ == IDC_INTERVAL, errorFieldId_ == IDC_INTERVAL, s);
    DrawInputBox(g, L.threshold, focusedId_ == IDC_THRESHOLD, errorFieldId_ == IDC_THRESHOLD, s);
    helper(L"Check balances every 5-86400 seconds.", ix, L.interval.GetBottom() + 4.0f * s, 205.0f * s, col::TextMuted);
    helper(L"Sweep when balance is greater than this.", ix + 220.0f * s, L.threshold.GetBottom() + 4.0f * s,
           iw - 220.0f * s, col::TextMuted);

    // Card 3: Telegram
    label(L"Bot token", ix, L.card3.Y + 41.0f * s);
    DrawInputBox(g, L.token, focusedId_ == IDC_TOKEN, errorFieldId_ == IDC_TOKEN, s);
    helper(L"Create a bot with @BotFather. Stored encrypted for this Windows user (DPAPI).", ix,
           L.token.GetBottom() + 4.0f * s, iw, col::TextMuted);

    label(L"Chat ID", ix, L.card3.Y + 121.0f * s);
    DrawInputBox(g, L.chat, focusedId_ == IDC_CHAT, errorFieldId_ == IDC_CHAT, s);
    bool testHover = hotButton_ == IDC_BTN_TEST && !testInProgress_;
    DrawButton(g, L.btnTest, testInProgress_ ? L"Sending..." : L"Send Test Message", ButtonStyle::Secondary, testHover,
               pressedButton_ == IDC_BTN_TEST, testInProgress_, fonts_);
    Color statusCol = col::TextMuted;
    std::wstring status = L"Send a test to confirm your bot and chat ID.";
    if (!testStatus_.empty()) {
        status = U(testStatus_);
        statusCol = testInProgress_ ? col::TextSecondary : testOk_ ? col::GreenText : col::RedText;
    }
    DrawTextG(g, status, *fonts_.tiny, RectF(ix, L.chat.GetBottom() + 5.0f * s, iw - 2.0f * s, 16.0f * s), statusCol,
             StringAlignmentNear, StringAlignmentCenter);

    // Error line
    if (!errorText_.empty()) {
        DrawTextG(g, U(errorText_), *fonts_.smallFont, L.errorLine, col::RedText, StringAlignmentNear,
                 StringAlignmentCenter);
    }

    // Footer buttons
    DrawButton(g, L.btnCancel, L"Cancel", ButtonStyle::Secondary, hotButton_ == IDC_BTN_CANCEL,
               pressedButton_ == IDC_BTN_CANCEL, false, fonts_);
    DrawButton(g, L.btnSave, L"Save Settings", ButtonStyle::Primary, hotButton_ == IDC_BTN_SAVE,
               pressedButton_ == IDC_BTN_SAVE, false, fonts_, Glyph::Check);
}

int SettingsDialog::ButtonAt(float x, float y) const {
    Layout L = ComputeLayout(clientW_, clientH_);
    PointF p(x, y);
    if (L.btnSave.Contains(p)) return IDC_BTN_SAVE;
    if (L.btnCancel.Contains(p)) return IDC_BTN_CANCEL;
    if (L.btnTest.Contains(p)) return IDC_BTN_TEST;
    return 0;
}

bool SettingsDialog::ReadFields(AppConfig& out, int& errField, std::string& err) const {
    out = cfg_;
    auto nets = bitcoin::AllNetworks();
    int sel = (int)SendMessageW(networkCombo_, CB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= (int)nets.size()) sel = 0;
    out.network = nets[(size_t)sel];
    out.apiUrl = util::Trim(ReadEditUtf8(apiEdit_));
    out.destinationAddress = util::Trim(ReadEditUtf8(destEdit_));
    out.telegramToken = util::Trim(ReadEditUtf8(tokenEdit_));
    out.telegramChatId = util::Trim(ReadEditUtf8(chatEdit_));

    int64_t interval = 0;
    std::string t = util::Trim(ReadEditUtf8(intervalEdit_));
    if (!util::ParseInt64(t, interval) || interval < kMinIntervalSeconds || interval > kMaxIntervalSeconds) {
        errField = IDC_INTERVAL;
        err = "Interval must be a whole number between " + std::to_string(kMinIntervalSeconds) + " and " +
              std::to_string(kMaxIntervalSeconds) + " seconds.";
        return false;
    }
    out.intervalSeconds = (int)interval;

    int64_t sats = 0;
    std::string perr;
    t = util::Trim(ReadEditUtf8(thresholdEdit_));
    if (!util::ParseBtcToSats(t, sats, perr)) {
        errField = IDC_THRESHOLD;
        err = "Threshold: " + perr;
        return false;
    }
    out.thresholdSats = sats;

    int64_t fee = 0;
    t = util::Trim(ReadEditUtf8(feeEdit_));
    if (!util::ParseInt64(t, fee) || fee < 0 || fee > kMaxFeeRateSatVb) {
        errField = IDC_FEE;
        err = "Fee rate must be a whole number between 0 (automatic) and " + std::to_string(kMaxFeeRateSatVb) +
              " sat/vB.";
        return false;
    }
    out.feeRateSatVb = (int)fee;

    if (out.destinationAddress.empty()) {
        errField = IDC_DEST;
        err = "Destination address is required.";
        return false;
    }
    std::string normUrl, uerr;
    if (!NormalizeApiUrl(out.apiUrl, out.network, normUrl, uerr)) {
        errField = IDC_API;
        err = uerr;
        return false;
    }
    if (!out.apiUrl.empty()) out.apiUrl = normUrl;

    if (!ValidateConfig(out, err, true)) {
        if (err.find("Destination") != std::string::npos || err.find("destination") != std::string::npos)
            errField = IDC_DEST;
        else if (err.find("API") != std::string::npos)
            errField = IDC_API;
        else if (err.find("Telegram") != std::string::npos) {
            if (out.telegramToken.empty()) errField = IDC_TOKEN;
            else if (!IsValidTelegramToken(out.telegramToken)) errField = IDC_TOKEN;
            else errField = IDC_CHAT;
            if (err.find("both a bot token") != std::string::npos)
                errField = out.telegramToken.empty() ? IDC_TOKEN : IDC_CHAT;
        } else {
            errField = 0;
        }
        return false;
    }
    return true;
}

void SettingsDialog::Save() {
    if (closed_) return;
    AppConfig next;
    int errField = 0;
    std::string err;
    if (!ReadFields(next, errField, err)) {
        SetError(errField, err);
        HWND target = nullptr;
        switch (errField) {
            case IDC_NETWORK: target = networkCombo_; break;
            case IDC_API: target = apiEdit_; break;
            case IDC_DEST: target = destEdit_; break;
            case IDC_INTERVAL: target = intervalEdit_; break;
            case IDC_THRESHOLD: target = thresholdEdit_; break;
            case IDC_FEE: target = feeEdit_; break;
            case IDC_TOKEN: target = tokenEdit_; break;
            case IDC_CHAT: target = chatEdit_; break;
            default: break;
        }
        if (target) SetFocus(target);
        return;
    }
    errorText_.clear();
    errorFieldId_ = 0;
    auto cb = onSave_;
    Close();
    if (cb) cb(next);
}

void SettingsDialog::StartTestMessage() {
    if (testInProgress_) return;
    std::string token = util::Trim(ReadEditUtf8(tokenEdit_));
    std::string chat = util::Trim(ReadEditUtf8(chatEdit_));
    if (token.empty() || chat.empty()) {
        SetError(token.empty() ? IDC_TOKEN : IDC_CHAT, "Enter a bot token and chat ID before sending a test.");
        return;
    }
    if (!IsValidTelegramToken(token)) {
        SetError(IDC_TOKEN, "Bot token format looks invalid (expected digits:letters, e.g. 123456:ABC...).");
        return;
    }
    if (!IsValidTelegramChatId(chat)) {
        SetError(IDC_CHAT, "Chat ID format looks invalid (numeric ID or @channel).");
        return;
    }
    errorFieldId_ = 0;
    errorText_.clear();
    AppConfig tmp = cfg_;
    tmp.telegramToken = token;
    tmp.telegramChatId = chat;
    testInProgress_ = true;
    testOk_ = false;
    testStatus_ = "Sending test message...";
    uint64_t gen = ++testGeneration_;
    HWND hwnd = hwnd_;
    InvalidateRect(hwnd_, nullptr, FALSE);
    std::thread([hwnd, gen, tmp]() {
        std::string err;
        bool ok = TelegramClient::SendTestMessage(tmp, err);
        auto* r = new AsyncTextResult();
        r->generation = gen;
        r->ok = ok;
        r->text = ok ? "Test message sent. Check your Telegram chat." : ("Test failed: " + err);
        if (!PostMessageW(hwnd, WM_APP_TEST_RESULT, 0, (LPARAM)r)) delete r;
    }).detach();
}

void SettingsDialog::HandleButton(int id) {
    if (id == IDC_BTN_SAVE) Save();
    else if (id == IDC_BTN_CANCEL) Close();
    else if (id == IDC_BTN_TEST) StartTestMessage();
}

void SettingsDialog::Close() {
    if (closed_) return;
    closed_ = true;
    if (hwnd_) DestroyWindow(hwnd_);
}

LRESULT CALLBACK SettingsDialog::Thunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsDialog* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = (SettingsDialog*)((CREATESTRUCTW*)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = hwnd;
    } else {
        self = (SettingsDialog*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->Proc(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsDialog::Proc(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_SIZE:
            LayoutChildren();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(15, 23, 42));
            SetBkColor(hdc, RGB(255, 255, 255));
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(100, 116, 139));
            SetBkColor(hdc, RGB(255, 255, 255));
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDOK) {
                Save();
                return 0;
            }
            if (id == IDCANCEL) {
                Close();
                return 0;
            }
            if (code == EN_CHANGE || code == CBN_EDITCHANGE) {
                if (errorFieldId_ == id && !errorText_.empty()) {
                    errorFieldId_ = 0;
                    errorText_.clear();
                }
                if ((id == IDC_TOKEN || id == IDC_CHAT) && !testInProgress_ && !testStatus_.empty()) {
                    testStatus_.clear();
                    testOk_ = false;
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (code == EN_SETFOCUS || code == CBN_SETFOCUS || code == BN_SETFOCUS) {
                focusedId_ = id;
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (code == EN_KILLFOCUS || code == CBN_KILLFOCUS || code == BN_KILLFOCUS) {
                if (focusedId_ == id) {
                    focusedId_ = 0;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            } else if (code == BN_CLICKED) {
                if (id == IDC_SHOW && showCheck_ && tokenEdit_) {
                    bool show = SendMessageW(showCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    SendMessageW(tokenEdit_, EM_SETPASSWORDCHAR, show ? 0 : (WPARAM)L'\x25CF', 0);
                    InvalidateRect(tokenEdit_, nullptr, TRUE);
                }
            } else if (code == CBN_SELCHANGE && id == IDC_NETWORK) {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Close();
                return 0;
            }
            if (wParam == VK_RETURN) {
                Save();
                return 0;
            }
            break;
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int b = ButtonAt((float)pt.x, (float)pt.y);
            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }
            if (b != hotButton_) {
                hotButton_ = b;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hotButton_) {
                hotButton_ = 0;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int b = ButtonAt((float)pt.x, (float)pt.y);
            if (b) {
                pressedButton_ = b;
                hotButton_ = b;
                SetCapture(hwnd_);
                SetFocus(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (pressedButton_) {
                int action = pressedButton_;
                pressedButton_ = 0;
                ReleaseCapture();
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                int b = ButtonAt((float)pt.x, (float)pt.y);
                hotButton_ = b;
                if (b == action) {
                    HandleButton(action);
                    return 0;
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_APP_TEST_RESULT: {
            std::unique_ptr<AsyncTextResult> r((AsyncTextResult*)lParam);
            if (r && testInProgress_ && r->generation == testGeneration_) {
                testInProgress_ = false;
                testOk_ = r->ok;
                testStatus_ = r->text;
                InvalidateRect(hwnd_, nullptr, FALSE);
                if (onTestResult_) onTestResult_(r->ok, r->text);
            }
            return 0;
        }
        case WM_CLOSE:
            Close();
            return 0;
        case WM_NCDESTROY: {
            HWND owner = owner_;
            g_activeDialog = nullptr;
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            if (owner && IsWindow(owner)) {
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }
            hwnd_ = nullptr;
            auto cb = onClosed_;
            onClosed_ = nullptr;
            if (cb) cb();  // owner may delete this object here
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

// ===========================================================================
// MappingDialog
// ===========================================================================
struct MappingDialog::Layout {
    RectF card1, card2, card3;
    RectF addrCombo, keyCombo, mismatchCheck;
    RectF validationPanel;
    RectF btnImport, btnCancel, hintLine;
    float inner1X = 0, inner1W = 0;
};

MappingDialog::MappingDialog(HINSTANCE hInst, HWND owner, spreadsheet::Table table, std::string fileName,
                             bitcoin::Network network,
                             std::function<void(const importer::Report&, bool)> onImport,
                             std::function<void()> onClosed)
    : hInst_(hInst), owner_(owner), table_(std::move(table)), fileName_(std::move(fileName)), network_(network),
      onImport_(std::move(onImport)), onClosed_(std::move(onClosed)) {
    int dpi = owner ? (int)GetDpiForWindow(owner) : 96;
    if (dpi < 96) dpi = 96;
    fonts_.Init(dpi);
}

MappingDialog::~MappingDialog() {
    if (editFont_) DeleteObject(editFont_);
}

MappingDialog::Layout MappingDialog::ComputeLayout(float W, float H) const {
    const float s = fonts_.scale;
    Layout L;
    float pad = 24.0f * s;
    float cw = W - pad * 2;
    L.inner1X = pad + 18.0f * s;
    L.inner1W = cw - 36.0f * s;
    L.card1 = RectF(pad, 76.0f * s, cw, 152.0f * s);
    L.card2 = RectF(pad, 240.0f * s, cw, 108.0f * s);
    // Private key column first (left), address column second (right).
    L.keyCombo = RectF(L.inner1X, L.card1.Y + 60.0f * s, 270.0f * s, 200.0f * s);
    L.addrCombo = RectF(L.inner1X + 282.0f * s, L.card1.Y + 60.0f * s, 270.0f * s, 200.0f * s);
    L.mismatchCheck = RectF(L.inner1X, L.card1.Y + 102.0f * s, 560.0f * s, 22.0f * s);
    L.validationPanel = RectF(L.inner1X, L.card2.Y + 40.0f * s, L.inner1W, 56.0f * s);
    L.btnImport = RectF(W - pad - 190.0f * s, H - 16.0f * s - 36.0f * s, 190.0f * s, 36.0f * s);
    L.btnCancel = RectF(L.btnImport.X - 10.0f * s - 96.0f * s, L.btnImport.Y, 96.0f * s, 36.0f * s);
    L.hintLine = RectF(L.inner1X, L.btnImport.Y - 24.0f * s, cw - 36.0f * s, 18.0f * s);
    float card3Bottom = L.hintLine.Y - 8.0f * s;
    L.card3 = RectF(pad, 360.0f * s, cw, std::max(120.0f * s, card3Bottom - 360.0f * s));
    return L;
}

bool MappingDialog::Create() {
    const float s = fonts_.scale;
    clientW_ = 680.0f * s;
    clientH_ = 660.0f * s;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    POINT pt = CenterWindowOnOwner(owner_, (int)clientW_, (int)clientH_, style, exStyle);
    RECT wr{0, 0, (int)clientW_, (int)clientH_};
    AdjustWindowRectEx(&wr, style, FALSE, exStyle);
    int winW = wr.right - wr.left, winH = wr.bottom - wr.top;
    int dpi = fonts_.dpi;
    editFont_ = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                            L"Segoe UI");
    if (owner_) EnableWindow(owner_, FALSE);
    hwnd_ = CreateWindowExW(exStyle, kMappingClass, L"Map Wallet Columns", style, pt.x, pt.y, winW, winH, owner_,
                            nullptr, hInst_, this);
    if (!hwnd_) {
        if (owner_) EnableWindow(owner_, TRUE);
        return false;
    }
    g_activeDialog = hwnd_;
    CreateChildren();
    LayoutChildren();
    Revalidate();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
    SetFocus(keyCombo_);
    return true;
}

void MappingDialog::CreateChildren() {
    auto makeCombo = [&](int id) -> HWND {
        HWND h = CreateWindowExW(0, L"COMBOBOX", nullptr,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 10, 10,
                                 hwnd_, (HMENU)(INT_PTR)id, hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)editFont_, TRUE);
        SetWindowTheme(h, L"Explorer", nullptr);
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)L"(Select column)");
        for (size_t i = 0; i < table_.headers.size(); ++i) {
            std::wstring item = ColumnItemLabel(table_.headers[i], i);
            SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)item.c_str());
        }
        return h;
    };
    // Creation order defines the Tab order: private key first, then address.
    keyCombo_ = makeCombo(IDM_KEY_COMBO);
    addressCombo_ = makeCombo(IDM_ADDR_COMBO);
    int ac = importer::AutoDetectAddressColumn(table_.headers);
    int kc = importer::AutoDetectKeyColumn(table_.headers);
    SendMessageW(addressCombo_, CB_SETCURSEL, (WPARAM)(ac >= 0 ? ac + 1 : 0), 0);
    SendMessageW(keyCombo_, CB_SETCURSEL, (WPARAM)(kc >= 0 ? kc + 1 : 0), 0);

    mismatchCheck_ = CreateWindowExW(0, L"BUTTON", L"Include mismatched rows as watch-only (monitored, never swept)",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10, hwnd_,
                                     (HMENU)(INT_PTR)IDM_MISMATCH_CHECK, hInst_, nullptr);
    SendMessageW(mismatchCheck_, WM_SETFONT, (WPARAM)editFont_, TRUE);
    SendMessageW(mismatchCheck_, BM_SETCHECK, BST_CHECKED, 0);
}

void MappingDialog::LayoutChildren() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    clientW_ = (float)rc.right;
    clientH_ = (float)rc.bottom;
    Layout L = ComputeLayout(clientW_, clientH_);
    const float s = fonts_.scale;
    if (addressCombo_)
        SetWindowPos(addressCombo_, nullptr, (int)L.addrCombo.X, (int)(L.addrCombo.Y + 2.0f * s), (int)L.addrCombo.Width,
                     (int)(220.0f * s), SWP_NOZORDER | SWP_NOACTIVATE);
    if (keyCombo_)
        SetWindowPos(keyCombo_, nullptr, (int)L.keyCombo.X, (int)(L.keyCombo.Y + 2.0f * s), (int)L.keyCombo.Width,
                     (int)(220.0f * s), SWP_NOZORDER | SWP_NOACTIVATE);
    if (mismatchCheck_)
        SetWindowPos(mismatchCheck_, nullptr, (int)L.mismatchCheck.X, (int)L.mismatchCheck.Y,
                     (int)L.mismatchCheck.Width, (int)L.mismatchCheck.Height, SWP_NOZORDER | SWP_NOACTIVATE);
}

int MappingDialog::SelectedColumn(HWND combo) const {
    int sel = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    return sel > 0 ? sel - 1 : -1;
}

void MappingDialog::Revalidate() {
    int ac = SelectedColumn(addressCombo_);
    int kc = SelectedColumn(keyCombo_);
    report_ = importer::ValidateColumns(table_, ac, kc, network_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MappingDialog::Paint() {
    DoubleBuffer db(hwnd_);
    Graphics& g = *db.g;
    const float s = fonts_.scale;
    float W = (float)db.w, H = (float)db.h;
    Layout L = ComputeLayout(W, H);
    g.Clear(col::Bg);

    // Header
    SolidBrush white(col::Surface);
    g.FillRectangle(&white, RectF(0, 0, W, 64.0f * s));
    StrokeLine(g, 0, 64.0f * s - 0.5f, W, 64.0f * s - 0.5f, col::Border, 1.0f);
    DrawTextG(g, L"Map wallet columns", *fonts_.dialogTitle, RectF(28.0f * s, 9.0f * s, W - 56.0f * s, 28.0f * s),
             col::Text, StringAlignmentNear, StringAlignmentCenter, false);
    std::wstring sub = U(fileName_) + L"  -  " + std::to_wstring(table_.rows.size()) + L" data rows  -  " +
                       std::to_wstring(table_.headers.size()) + L" columns";
    DrawTextG(g, sub, *fonts_.smallFont, RectF(28.0f * s, 36.0f * s, W - 56.0f * s, 18.0f * s), col::TextSecondary);

    // Card 1: mapping
    DrawCard(g, L.card1, L"Column mapping", fonts_);
    float ix = L.inner1X;
    DrawTextG(g, L"Private key column", *fonts_.inputLabel, RectF(ix, L.card1.Y + 40.0f * s, 270.0f * s, 16.0f * s),
             col::TextSecondary, StringAlignmentNear, StringAlignmentCenter, false);
    DrawTextG(g, L"Address column", *fonts_.inputLabel,
             RectF(ix + 282.0f * s, L.card1.Y + 40.0f * s, 270.0f * s, 16.0f * s), col::TextSecondary,
             StringAlignmentNear, StringAlignmentCenter, false);
    DrawTextG(g, L"Keys are checked as BIP86-tweaked or direct (untweaked) P2TR; keys for failed rows are discarded.",
             *fonts_.tiny, RectF(ix, L.card1.Y + 128.0f * s, L.inner1W, 15.0f * s), col::TextMuted);

    // Card 2: validation summary
    DrawCard(g, L.card2, L"Validation", fonts_);
    bool includeMismatch = mismatchCheck_ && SendMessageW(mismatchCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    Color panelBg = col::GraySoft, panelFg = col::Text, panelSub = col::TextSecondary;
    std::wstring headline, detail;
    auto breakdown = [&]() {
        std::wstring d = std::to_wstring(report_.verified) + L" verified  -  " + std::to_wstring(report_.mismatch) +
                         L" mismatched  -  " + std::to_wstring(report_.invalidKey) + L" invalid key  -  " +
                         std::to_wstring(report_.invalidAddress) + L" invalid address";
        if (report_.duplicates > 0) d += L"  -  " + std::to_wstring(report_.duplicates) + L" duplicate";
        return d;
    };
    if (!report_.validMapping) {
        headline = L"Select both columns to validate the file.";
        detail = report_.mappingError.empty() ? L"Choose the address and private key columns above." : U(report_.mappingError);
    } else {
        detail = breakdown();
        if (report_.totalRows == 0) {
            panelBg = col::AmberSoft;
            panelSub = col::AmberText;
            headline = L"No data rows were found in this file.";
        } else if (report_.verified > 0) {
            panelBg = col::GreenSoft;
            panelSub = col::GreenText;
            headline = std::to_wstring(report_.verified) + (report_.verified == 1 ? L" wallet is verified and ready to sweep"
                                                                                 : L" wallets are verified and ready to sweep");
            if (report_.mismatch > 0)
                headline += L"  (" + std::to_wstring(report_.mismatch) + L" mismatched can be watched)";
        } else if (report_.mismatch > 0) {
            panelBg = col::AmberSoft;
            panelSub = col::AmberText;
            headline = L"No sweepable wallets found - every valid address mismatches its key.";
        } else {
            panelBg = col::RedSoft;
            panelSub = col::RedText;
            headline = L"No valid wallet rows were found.";
        }
    }
    FillRoundRect(g, L.validationPanel, 8.0f * s, panelBg);
    DrawTextG(g, headline, *fonts_.bodyBold,
             RectF(L.validationPanel.X + 12.0f * s, L.validationPanel.Y + 7.0f * s, L.validationPanel.Width - 24.0f * s,
                   18.0f * s),
             panelFg, StringAlignmentNear, StringAlignmentCenter);
    DrawTextG(g, detail, *fonts_.tiny,
             RectF(L.validationPanel.X + 12.0f * s, L.validationPanel.Y + 29.0f * s, L.validationPanel.Width - 24.0f * s,
                   16.0f * s),
             panelSub, StringAlignmentNear, StringAlignmentCenter);

    // Card 3: preview
    DrawCard(g, L.card3, L"Preview", fonts_);
    DrawTextG(g, L"first " + std::to_wstring(std::min<size_t>(5, report_.rows.size())) + L" of " +
                    std::to_wstring(report_.rows.size()) + L" rows",
             *fonts_.tiny,
             RectF(L.card3.X + L.card3.Width - 20.0f * s - 200.0f * s, L.card3.Y + 11.0f * s, 200.0f * s, 22.0f * s),
             col::TextMuted, StringAlignmentFar, StringAlignmentCenter, false);
    float pLeft = ix;
    float pRight = ix + L.inner1W;
    float colRow = pLeft;
    float colAddr = pLeft + 34.0f * s;
    float colResult = pLeft + 258.0f * s;
    float colDetail = pLeft + 380.0f * s;
    float headY = L.card3.Y + 38.0f * s;
    DrawTextG(g, L"#", *fonts_.label, RectF(colRow, headY, 24.0f * s, 16.0f * s), col::TextSecondary);
    DrawTextG(g, L"ADDRESS", *fonts_.label, RectF(colAddr, headY, 200.0f * s, 16.0f * s), col::TextSecondary);
    DrawTextG(g, L"RESULT", *fonts_.label, RectF(colResult, headY, 110.0f * s, 16.0f * s), col::TextSecondary);
    DrawTextG(g, L"DETAILS", *fonts_.label, RectF(colDetail, headY, pRight - colDetail, 16.0f * s), col::TextSecondary);
    float divY = headY + 20.0f * s;
    StrokeLine(g, pLeft, divY, pRight, divY, col::Border, 1.0f);
    float rowTop = divY + 3.0f * s;
    float rowH = 29.0f * s;
    if (!report_.validMapping) {
        DrawTextG(g, L"Choose the address and private key columns to preview validation results.", *fonts_.smallFont,
                 RectF(pLeft, rowTop, L.inner1W, 60.0f * s), col::TextMuted, StringAlignmentCenter,
                 StringAlignmentCenter, false);
    } else if (report_.rows.empty()) {
        DrawTextG(g, L"There are no data rows to preview.", *fonts_.smallFont,
                 RectF(pLeft, rowTop, L.inner1W, 60.0f * s), col::TextMuted, StringAlignmentCenter,
                 StringAlignmentCenter, false);
    } else {
        int shown = std::min<int>(5, (int)report_.rows.size());
        for (int i = 0; i < shown; ++i) {
            const auto& c = report_.rows[(size_t)i];
            float y = rowTop + i * rowH;
            float cy = y + rowH * 0.5f;
            DrawTextG(g, std::to_wstring(c.rowNumber), *fonts_.tiny, RectF(colRow, y, 28.0f * s, rowH), col::TextMuted,
                     StringAlignmentNear, StringAlignmentCenter, false);
            std::wstring addr = U(util::Shorten(util::Trim(c.addressRaw), 15, 9));
            DrawTextG(g, addr, *fonts_.monoSmall, RectF(colAddr, y, 220.0f * s, rowH), col::Text,
                     StringAlignmentNear, StringAlignmentCenter);
            Color bg, fg;
            PillColors(c.status, c.duplicate, bg, fg);
            DrawPill(g, colResult, cy, StatusPillText(c.status, c.duplicate), *fonts_.pill, bg, fg, 21.0f * s,
                     8.0f * s);
            DrawTextG(g, PreviewDetail(c), *fonts_.smallFont, RectF(colDetail, y, pRight - colDetail, rowH),
                     col::TextSecondary, StringAlignmentNear, StringAlignmentCenter);
            if (i + 1 < shown) StrokeLine(g, pLeft, y + rowH - 0.5f, pRight, y + rowH - 0.5f, col::Divider, 1.0f);
        }
    }

    // Hint line + buttons
    int importable = report_.validMapping ? report_.ImportableCount(includeMismatch) : 0;
    std::wstring hint;
    Color hintCol = col::TextSecondary;
    if (!report_.validMapping) {
        hint = L"Select both columns to continue.";
        hintCol = col::RedText;
    } else if (importable == 0) {
        hint = L"Nothing can be imported with the current mapping and options.";
        hintCol = col::RedText;
    } else if (report_.verified == 0 && report_.mismatch > 0) {
        hint = L"Mismatched rows are watch-only: their keys cannot spend these addresses, so no sweep is attempted.";
        hintCol = col::AmberText;
    } else if (report_.mismatch > 0) {
        hint = std::to_wstring(report_.verified) + L" verified (" + std::to_wstring(report_.verifiedBip86) + L" BIP86, " +
               std::to_wstring(report_.verifiedDirect) + L" direct P2TR) and " + std::to_wstring(report_.mismatch) +
               L" watch-only will be imported.";
        hintCol = col::TextSecondary;
    } else {
        hint = std::to_wstring(report_.verified) + L" verified (" + std::to_wstring(report_.verifiedBip86) + L" BIP86, " +
               std::to_wstring(report_.verifiedDirect) + L" direct P2TR) " +
               (report_.verified == 1 ? L"wallet will be imported." : L"wallets will be imported.");
        hintCol = col::GreenText;
    }
    DrawTextG(g, hint, *fonts_.tiny, L.hintLine, hintCol, StringAlignmentNear, StringAlignmentCenter);
    DrawButton(g, L.btnCancel, L"Cancel", ButtonStyle::Secondary, hotButton_ == IDM_BTN_CANCEL,
               pressedButton_ == IDM_BTN_CANCEL, false, fonts_);
    std::wstring importLabel = importable > 0 ? (L"Import " + std::to_wstring(importable) +
                                                  (importable == 1 ? L" Wallet" : L" Wallets"))
                                              : L"Import";
    DrawButton(g, L.btnImport, importLabel, ButtonStyle::Primary, hotButton_ == IDM_BTN_IMPORT,
               pressedButton_ == IDM_BTN_IMPORT, importable == 0, fonts_, Glyph::Import);
}

int MappingDialog::ButtonAt(float x, float y) const {
    Layout L = ComputeLayout(clientW_, clientH_);
    PointF p(x, y);
    if (L.btnImport.Contains(p)) return IDM_BTN_IMPORT;
    if (L.btnCancel.Contains(p)) return IDM_BTN_CANCEL;
    return 0;
}

void MappingDialog::HandleButton(int id) {
    if (id == IDM_BTN_CANCEL) {
        Close();
        return;
    }
    if (id == IDM_BTN_IMPORT && !imported_) {
        bool includeMismatch = mismatchCheck_ && SendMessageW(mismatchCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (!report_.validMapping || report_.ImportableCount(includeMismatch) <= 0) return;
        imported_ = true;
        auto cb = onImport_;
        importer::Report rep = report_;
        Close();
        if (cb) cb(rep, includeMismatch);
    }
}

void MappingDialog::Close() {
    if (closed_) return;
    closed_ = true;
    if (hwnd_) DestroyWindow(hwnd_);
}

LRESULT CALLBACK MappingDialog::Thunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MappingDialog* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = (MappingDialog*)((CREATESTRUCTW*)lParam)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = hwnd;
    } else {
        self = (MappingDialog*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->Proc(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT MappingDialog::Proc(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_SIZE:
            LayoutChildren();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(51, 65, 85));
            SetBkColor(hdc, RGB(255, 255, 255));
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDOK) {
                HandleButton(IDM_BTN_IMPORT);
                return 0;
            }
            if (id == IDCANCEL) {
                Close();
                return 0;
            }
            if ((id == IDM_ADDR_COMBO || id == IDM_KEY_COMBO) && code == CBN_SELCHANGE) {
                Revalidate();
            } else if (id == IDM_MISMATCH_CHECK && code == BN_CLICKED) {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Close();
                return 0;
            }
            if (wParam == VK_RETURN) {
                HandleButton(IDM_BTN_IMPORT);
                return 0;
            }
            break;
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int b = ButtonAt((float)pt.x, (float)pt.y);
            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }
            if (b != hotButton_) {
                hotButton_ = b;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hotButton_) {
                hotButton_ = 0;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            int b = ButtonAt((float)pt.x, (float)pt.y);
            if (b) {
                pressedButton_ = b;
                hotButton_ = b;
                SetCapture(hwnd_);
                SetFocus(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (pressedButton_) {
                int action = pressedButton_;
                pressedButton_ = 0;
                ReleaseCapture();
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                int b = ButtonAt((float)pt.x, (float)pt.y);
                hotButton_ = b;
                if (b == action && action == IDM_BTN_IMPORT) {
                    bool includeMismatch = mismatchCheck_ && SendMessageW(mismatchCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    int importable = report_.validMapping ? report_.ImportableCount(includeMismatch) : 0;
                    if (importable <= 0) {
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        return 0;
                    }
                }
                if (b == action) {
                    HandleButton(action);
                    return 0;
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_CLOSE:
            Close();
            return 0;
        case WM_NCDESTROY: {
            HWND owner = owner_;
            g_activeDialog = nullptr;
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            if (owner && IsWindow(owner)) {
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }
            hwnd_ = nullptr;
            auto cb = onClosed_;
            onClosed_ = nullptr;
            if (cb) cb();
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

}  // namespace ui
