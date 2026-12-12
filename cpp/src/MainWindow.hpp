#pragma once

#include "Types.hpp"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace PrinterFixer {

class MainWindow {
public:
    explicit MainWindow(HINSTANCE hInstance);
    ~MainWindow();

    bool Create();
    int RunMessageLoop();

private:
    enum class UiElement {
        None,
        HeaderDiagBtn,
        TileAll,
        TileServer,
        TileClient,
        TileRestore,
        ToggleClearQueue,
        PrimaryCtaBtn,
        TestNetBtn,
        CopyLogBtn,
        ClearLogBtn
    };

    struct HealthMetrics {
        bool hasData = false;
        int scorePercent = 0;
        int regOk = 0;
        int regTotal = 11;
        bool spoolerRunning = false;
        bool firewallOk = false;
        bool publicNetworkWarn = false;
    };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void ApplyDarkTitleBar();
    void CreateControls();
    void ComputeLayout(int width, int height);
    void PaintCanvas(HDC hdc, int width, int height);

    UiElement HitTest(int x, int y) const;
    void HandleCanvasClick(UiElement elem);

    void SetBusyState(bool busy, const std::wstring& statusText);
    void SetLogText(const std::wstring& text);
    void CopyLogToClipboard();

    void StartFixTask(FixProfile profile, const std::wstring& label);
    void StartDiagnosticsTask(bool silentLog);
    void StartConnectivityTask();
    void OpenRestoreDialog();
    void ShowRebootModal();
    void StartRestoreTask(const std::filesystem::path& backupFile);

    std::filesystem::path GetBackupDirectory() const;
    std::wstring GetSelectedProfileTitle() const;
    std::wstring GetSelectedProfileSubtitle() const;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    ULONG_PTR gdiplusToken_ = 0;

    // Controles nativos (apenas inputs de texto e console)
    HWND edtHost_ = nullptr;
    HWND edtLog_ = nullptr;

    HFONT fontInput_ = nullptr;
    HFONT fontMono_ = nullptr;
    HBRUSH brushInput_ = nullptr;
    HBRUSH brushConsole_ = nullptr;

    // Estado da UI
    FixProfile selectedProfile_ = FixProfile::All;
    bool clearSpoolerQueue_ = false;
    UiElement hoveredElem_ = UiElement::None;
    UiElement pressedElem_ = UiElement::None;
    bool trackingMouse_ = false;

    std::wstring computerName_;
    bool isAdmin_ = false;
    std::wstring statusText_ = L"Pronto. Analisando status do sistema...";
    HealthMetrics health_;

    // Geometria dos elementos desenhados via GDI+
    RECT rcHeader_{};
    RECT rcHeaderDiagBtn_{};

    RECT rcTileAll_{};
    RECT rcTileServer_{};
    RECT rcTileClient_{};
    RECT rcTileRestore_{};

    RECT rcLeftCard_{};
    RECT rcGaugeArea_{};
    RECT rcToggleRow_{};
    RECT rcToggleSwitch_{};
    RECT rcPrimaryCta_{};
    RECT rcMiniStats_{};

    RECT rcNetCard_{};
    RECT rcTestNetBtn_{};

    RECT rcLogCard_{};
    RECT rcCopyLogBtn_{};
    RECT rcClearLogBtn_{};

    std::atomic<bool> isBusy_{ false };
    std::thread workerThread_;
};

} // namespace PrinterFixer
