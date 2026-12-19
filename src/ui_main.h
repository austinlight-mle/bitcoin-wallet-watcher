#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "config.h"
#include "ui_dialogs.h"
#include "ui_theme.h"
#include "watcher.h"

#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {

constexpr UINT WM_APP_ENGINE_EVENT = WM_APP + 1;
constexpr UINT WM_APP_TRAY = WM_APP + 2;
constexpr UINT WM_APP_RESTORE = WM_APP + 3;

class MainWindow {
public:
    MainWindow(HINSTANCE hInst, ConfigStore* store, const AppData& initial, std::vector<std::string> startupWarnings);
    ~MainWindow();

    bool Create(int nCmdShow);
    HWND Hwnd() const { return hwnd_; }
    bool TranslateAcceleratorMsg(MSG& msg);

    static LRESULT CALLBACK Thunk(HWND, UINT, WPARAM, LPARAM);

private:
    struct Row {
        Wallet wallet;
        watcher::RunStatus status = watcher::RunStatus::Idle;
        int64_t balanceSats = 0;
        bool hasBalance = false;
        int64_t lastChecked = 0;
        std::string lastSweepTxid;
        std::string error;
    };
    struct LogEntry {
        int64_t timestamp = 0;
        watcher::LogLevel level = watcher::LogLevel::Info;
        std::string text;
    };
    struct Layout;
    enum class RunState { Stopped, Running, Stopping };

    // Window plumbing
    bool RegisterWindowClass();
    static ATOM g_classAtom;
    LRESULT Proc(UINT msg, WPARAM wParam, LPARAM lParam);
    void OnCreate();
    void OnDestroy();
    void OnDpiChanged(int newDpi, const RECT* suggested);
    void BuildMenu();
    HACCEL BuildAccelerators();
    void UpdateMenu();
    void CreateTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void ShowTrayBalloon();
    void HideToTray();
    void ShowFromTray();
    void ExitApp();
    void UpdateWindowTitle();
    void SyncTitle();

    // Layout & painting
    Layout ComputeLayout() const;
    void Paint();
    void PaintHeader(Gdiplus::Graphics& g, const Layout& L);
    void PaintCards(Gdiplus::Graphics& g, const Layout& L);
    void PaintTable(Gdiplus::Graphics& g, const Layout& L);
    void PaintLog(Gdiplus::Graphics& g, const Layout& L);
    void PaintFooter(Gdiplus::Graphics& g, const Layout& L);
    void PaintTooltip(Gdiplus::Graphics& g, const Layout& L);
    Gdiplus::RectF TableThumbRect(const Layout& L) const;
    Gdiplus::RectF LogThumbRect(const Layout& L) const;
    void ClampScroll(const Layout& L);

    // Input
    int ButtonAt(const Layout& L, float x, float y) const;
    int RowAt(const Layout& L, float x, float y) const;
    void UpdateHover(const Layout& L, float x, float y);
    void HandleButton(int id);
    void HandleTrayEvent(WPARAM wParam, LPARAM lParam);
    void HandleTrayCommand(int cmd);
    void CopyToClipboard(const std::string& text);
    void CopySelectedAddress();
    void CopySelectedTxid();
    void ShowRowContextMenu(float screenX, float screenY, int row);

    // Actions
    void OnImport();
    void OnImportConfirmed(const importer::Report& report, bool includeMismatches);
    void OnSettings();
    void OnSettingsSaved(const AppConfig& cfg);
    void OnStartClicked();
    void OnStopClicked();
    void OnToggleClicked();
    bool StartEngine();
    void OnEngineEvent(watcher::EngineEvent* ev);
    void OnEngineStopped();
    void RemoveSelected();
    void ClearAllWallets();
    void RebuildIndex();
    size_t RowCountForSummary(int64_t& totalSats, int& funded, int& verified, int& watchOnly) const;
    void SaveData();
    bool DataHasVerified(const Wallet& w) const;

    // Logs
    void AppendLog(watcher::LogLevel level, const std::string& text, int64_t ts = 0);
    void AppendLogFile(const LogEntry& e);
    std::string ApiDisplayText() const;

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    ConfigStore* store_ = nullptr;
    AppConfig cfg_;
    std::vector<Row> rows_;
    std::unordered_map<std::string, size_t> rowIndex_;
    std::deque<LogEntry> logs_;
    std::vector<std::string> startupWarnings_;

    watcher::Engine engine_;
    RunState runState_ = RunState::Stopped;
    bool pendingRestart_ = false;
    bool exiting_ = false;

    int64_t sweptTotalSats_ = 0;
    int sweptCount_ = 0;
    bool cycleInfoValid_ = false;
    int64_t lastCycleAt_ = 0;
    int64_t nextCheckEpoch_ = 0;

    Fonts fonts_;
    int dpi_ = 96;
    HICON iconLarge_ = nullptr;
    HICON iconSmall_ = nullptr;
    HACCEL accel_ = nullptr;
    HMENU menu_ = nullptr;
    UINT_PTR timerId_ = 0;

    bool trayAdded_ = false;
    bool trayBalloonShown_ = false;

    int selectedRow_ = -1;
    int tableTopRow_ = 0;
    int logScrollFromBottom_ = 0;
    int hotButton_ = 0;
    int hotRow_ = -1;
    int hotScroll_ = 0;  // 0 none, 1 table, 2 log
    int pressedButton_ = 0;
    bool trackingMouse_ = false;
    bool draggingTableScroll_ = false;
    float dragStartY_ = 0;
    int dragStartTop_ = 0;
    float mouseX_ = 0, mouseY_ = 0;
    float tooltipX_ = 0, tooltipY_ = 0;

    std::unique_ptr<SettingsDialog> settingsDlg_;
    std::unique_ptr<MappingDialog> mappingDlg_;

    std::wstring logsDir_;
    std::wstring logFilePath_;
    bool logsDirReady_ = false;
};

}  // namespace ui
