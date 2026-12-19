#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include <gdiplus.h>

#include "config.h"
#include "ui_dialogs.h"
#include "ui_main.h"
#include "util.h"

#include <filesystem>
#include <string>
#include <vector>

namespace {

std::wstring DefaultDataDir() {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path)) && path) {
        out = util::JoinPath(path, L"BtcWalletWatcher");
    }
    if (path) CoTaskMemFree(path);
    if (out.empty()) {
        std::wstring appdata = util::GetEnvWide(L"APPDATA");
        if (!appdata.empty()) out = util::JoinPath(appdata, L"BtcWalletWatcher");
    }
    if (out.empty()) out = util::JoinPath(util::ExecutableDirectory(), L"data");
    return out;
}

std::wstring NormalizeDataDir(const std::wstring& dir) {
    std::error_code ec;
    std::filesystem::path p = std::filesystem::absolute(std::filesystem::path(dir), ec);
    if (ec) p = std::filesystem::path(dir);
    return p.lexically_normal().wstring();
}

std::wstring MutexNameFor(const std::wstring& dataDir) {
    std::wstring lower = dataDir;
    for (auto& c : lower) c = (wchar_t)towlower(c);
    uint64_t h = 1469598103934665603ULL;
    for (wchar_t c : lower) {
        h ^= (uint64_t)(c & 0xFF);
        h *= 1099511628211ULL;
        h ^= (uint64_t)((c >> 8) & 0xFF);
        h *= 1099511628211ULL;
    }
    wchar_t buf[64];
    swprintf_s(buf, L"Local\\BtcWalletWatcher_%016llX", (unsigned long long)h);
    return buf;
}

std::vector<std::wstring> ParseArgs() {
    std::vector<std::wstring> args;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return args;
    for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
    LocalFree(argv);
    return args;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    std::vector<std::wstring> args = ParseArgs();
    std::wstring dataDirArg, envFileArg;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == L"--data-dir" && i + 1 < args.size()) {
            dataDirArg = args[++i];
        } else if (args[i] == L"--env-file" && i + 1 < args.size()) {
            envFileArg = args[++i];
        }
    }
    std::wstring dataDir = !dataDirArg.empty() ? NormalizeDataDir(dataDirArg) : util::GetEnvWide(L"BTCWW_DATA_DIR");
    if (dataDir.empty()) dataDir = DefaultDataDir();
    else dataDir = NormalizeDataDir(dataDir);

    // Single instance per data directory. Launching again opens the existing window.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, MutexNameFor(dataDir).c_str());
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"BtcWalletWatcherMainWnd", nullptr);
        if (existing) {
            PostMessageW(existing, ui::WM_APP_RESTORE, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    Gdiplus::GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);

    ConfigStore store(dataDir, envFileArg);
    AppData data;
    std::vector<std::string> warnings;
    bool loadedExisting = false;
    std::string loadErr;
    if (!util::EnsureDirectory(dataDir, loadErr)) {
        warnings.push_back("Data directory is not writable: " + loadErr);
    }
    store.Load(data, warnings, loadedExisting);

    int exitCode = 0;
    {
        ui::MainWindow window(hInstance, &store, data, warnings);
        if (!window.Create(nCmdShow)) {
            MessageBoxW(nullptr, L"Could not create the main window.", L"Bitcoin Wallet Watcher", MB_OK | MB_ICONERROR);
            exitCode = 1;
        } else {
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (ui::DispatchActiveDialogMessage(msg)) continue;
                if (!ui::ActiveDialogWindow() && window.TranslateAcceleratorMsg(msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            exitCode = (int)msg.wParam;
        }
    }
    Gdiplus::GdiplusShutdown(gdiToken);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return exitCode;
}
