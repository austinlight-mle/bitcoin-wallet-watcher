#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "config.h"
#include "import.h"
#include "spreadsheet.h"
#include "ui_theme.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui {

// The main message loop forwards messages here so Tab/arrow/Esc/Enter work in
// the active owned dialog.
HWND ActiveDialogWindow();
bool DispatchActiveDialogMessage(MSG& msg);
void RegisterDialogWindowClasses(HINSTANCE hInst);

class SettingsDialog {
public:
    SettingsDialog(HINSTANCE hInst, HWND owner, const AppConfig& initial, std::function<void(const AppConfig&)> onSave,
                   std::function<void()> onClosed, std::function<void(bool, const std::string&)> onTestResult = nullptr);
    ~SettingsDialog();
    bool Create();
    static LRESULT CALLBACK Thunk(HWND, UINT, WPARAM, LPARAM);

private:
    struct Layout;
    LRESULT Proc(UINT msg, WPARAM wParam, LPARAM lParam);
    void CreateChildren();
    void LayoutChildren();
    void Paint();
    void Close();
    bool ReadFields(AppConfig& out, int& errField, std::string& err) const;
    void Save();
    void StartTestMessage();
    void HandleButton(int id);
    int ButtonAt(float x, float y) const;
    Layout ComputeLayout(float W, float H) const;
    void SetError(int fieldId, const std::string& text);

    HINSTANCE hInst_ = nullptr;
    HWND owner_ = nullptr;
    HWND hwnd_ = nullptr;
    AppConfig cfg_;
    std::function<void(const AppConfig&)> onSave_;
    std::function<void()> onClosed_;
    std::function<void(bool, const std::string&)> onTestResult_;
    Fonts fonts_;
    HFONT editFont_ = nullptr;
    HFONT checkFont_ = nullptr;
    HWND networkCombo_ = nullptr;
    HWND apiEdit_ = nullptr;
    HWND destEdit_ = nullptr;
    HWND intervalEdit_ = nullptr;
    HWND thresholdEdit_ = nullptr;
    HWND feeEdit_ = nullptr;
    HWND tokenEdit_ = nullptr;
    HWND showCheck_ = nullptr;
    HWND chatEdit_ = nullptr;
    int focusedId_ = 0;
    int errorFieldId_ = 0;
    std::string errorText_;
    std::string testStatus_;
    bool testOk_ = false;
    bool testInProgress_ = false;
    uint64_t testGeneration_ = 0;
    int hotButton_ = 0;
    int pressedButton_ = 0;
    bool trackingMouse_ = false;
    bool closed_ = false;
    float clientW_ = 0, clientH_ = 0;
};

class MappingDialog {
public:
    MappingDialog(HINSTANCE hInst, HWND owner, spreadsheet::Table table, std::string fileName,
                  bitcoin::Network network,
                  std::function<void(const importer::Report&, bool includeMismatches)> onImport,
                  std::function<void()> onClosed);
    ~MappingDialog();
    bool Create();
    static LRESULT CALLBACK Thunk(HWND, UINT, WPARAM, LPARAM);

private:
    struct Layout;
    LRESULT Proc(UINT msg, WPARAM wParam, LPARAM lParam);
    void CreateChildren();
    void LayoutChildren();
    void Paint();
    void Close();
    void Revalidate();
    void HandleButton(int id);
    int ButtonAt(float x, float y) const;
    Layout ComputeLayout(float W, float H) const;
    int SelectedColumn(HWND combo) const;

    HINSTANCE hInst_ = nullptr;
    HWND owner_ = nullptr;
    HWND hwnd_ = nullptr;
    spreadsheet::Table table_;
    std::string fileName_;
    bitcoin::Network network_ = bitcoin::Network::Mainnet;
    importer::Report report_;
    std::function<void(const importer::Report&, bool)> onImport_;
    std::function<void()> onClosed_;
    Fonts fonts_;
    HFONT editFont_ = nullptr;
    HWND addressCombo_ = nullptr;
    HWND keyCombo_ = nullptr;
    HWND mismatchCheck_ = nullptr;
    int hotButton_ = 0;
    int pressedButton_ = 0;
    bool trackingMouse_ = false;
    bool closed_ = false;
    bool imported_ = false;
    float clientW_ = 0, clientH_ = 0;
};

}  // namespace ui
