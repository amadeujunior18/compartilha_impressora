#include "MainWindow.hpp"
#include "PrinterFix.hpp"
#include "RegistryHelper.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace PrinterFixer {

namespace {

constexpr UINT WM_APP_TASK_DONE = WM_APP + 101;
constexpr UINT WM_APP_DIAG_DONE = WM_APP + 102;

constexpr int IDC_EDT_HOST = 1007;
constexpr int IDC_EDT_LOG  = 1009;

// Dialogo modal de restauracao
constexpr int IDC_DLG_LIST   = 2001;
constexpr int IDC_DLG_OK     = 2002;
constexpr int IDC_DLG_CANCEL = 2003;

// Paleta inspirada na referencia Smart Home (Dark Navy + Electric Blue + Vibrant Amber + Mint)
const Gdiplus::Color GP_BG(255, 24, 24, 46);            // #18182E
const Gdiplus::Color GP_CARD(255, 34, 35, 64);          // #222340
const Gdiplus::Color GP_CARD_BORDER(255, 50, 54, 92);   // #32365C
const Gdiplus::Color GP_TILE_IDLE(255, 39, 44, 79);     // #272C4F
const Gdiplus::Color GP_TILE_HOVER(255, 52, 60, 104);   // #343C68
const Gdiplus::Color GP_BLUE(255, 60, 140, 231);        // #3C8CE7
const Gdiplus::Color GP_BLUE_HOVER(255, 78, 155, 242);  // #4E9BF2
const Gdiplus::Color GP_BLUE_DARK(255, 42, 114, 198);   // #2A72C6
const Gdiplus::Color GP_AMBER(255, 255, 193, 7);        // #FFC107
const Gdiplus::Color GP_AMBER_HOVER(255, 255, 206, 56); // #FFCE38
const Gdiplus::Color GP_AMBER_DARK(255, 224, 168, 0);   // #E0A800
const Gdiplus::Color GP_MINT(255, 44, 230, 155);        // #2CE69B
const Gdiplus::Color GP_CORAL(255, 255, 92, 108);       // #FF5C6C
const Gdiplus::Color GP_WHITE(255, 255, 255, 255);
const Gdiplus::Color GP_DARK_TEXT(255, 22, 22, 42);     // #16162A
const Gdiplus::Color GP_MUTED(255, 150, 165, 199);      // #96A5C7
const Gdiplus::Color GP_CONSOLE(255, 17, 18, 35);       // #111223
const Gdiplus::Color GP_GAUGE_TRACK(255, 46, 55, 92);   // #2E375C

constexpr COLORREF CLR_TITLEBAR    = RGB(60, 140, 231);
constexpr COLORREF CLR_INPUT_BG    = RGB(22, 23, 44);
constexpr COLORREF CLR_INPUT_TEXT  = RGB(238, 244, 255);
constexpr COLORREF CLR_CONSOLE_BG  = RGB(17, 18, 35);
constexpr COLORREF CLR_CONSOLE_TXT = RGB(220, 230, 247);

struct TaskCompletionPayload {
    std::wstring logText;
    std::wstring statusText;
    bool refreshDiagnosticsAfter = false;
    bool showRebootModal = false;
};

struct DiagCompletionPayload {
    DiagnosticsReport report;
    bool silentLog = false;
};

struct RestoreDialogState {
    const std::vector<BackupFileInfo>* backups = nullptr;
    int selectedIndex = -1;
    HWND listBox = nullptr;
    HFONT fontUi = nullptr;
    HFONT fontBold = nullptr;
    HBRUSH brushBg = nullptr;
    bool done = false;
};

bool PtInRectSimple(const RECT& rc, int x, int y);
void FillRoundRect(Gdiplus::Graphics& g, const RECT& rc, float radius, const Gdiplus::Color& fill,
                   const Gdiplus::Color* border = nullptr, float borderWidth = 1.0f);
void FillBottomRoundedHeader(Gdiplus::Graphics& g, const RECT& rc, float radius, const Gdiplus::Color& fill);

struct RebootModalState {
    bool hoveredLater = false;
    bool pressedLater = false;
    bool hoveredReboot = false;
    bool pressedReboot = false;
    bool hoveredClose = false;
    bool trackingMouse = false;
    bool done = false;
    bool rebootRequested = false;
    RECT rcLaterBtn{};
    RECT rcRebootBtn{};
    RECT rcCloseBtn{};
    RECT rcHeader{};
};

bool RebootComputerNow(std::wstring& outError) {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        outError = L"Falha ao abrir token do processo: " + RegistryHelper::FormatWin32Error(GetLastError());
        return false;
    }

    TOKEN_PRIVILEGES tkp{};
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tkp.Privileges[0].Luid)) {
        CloseHandle(hToken);
        outError = L"Falha ao localizar privilegio de reinicio: " + RegistryHelper::FormatWin32Error(GetLastError());
        return false;
    }

    tkp.PrivilegeCount = 1;
    tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    AdjustTokenPrivileges(hToken, FALSE, &tkp, 0, nullptr, nullptr);
    DWORD adjErr = GetLastError();
    CloseHandle(hToken);

    if (adjErr != ERROR_SUCCESS) {
        outError = L"Privilegio de reinicio negado: " + RegistryHelper::FormatWin32Error(adjErr);
        return false;
    }

    if (!ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_RECONFIG)) {
        outError = L"Falha ao solicitar reinicio do Windows: " + RegistryHelper::FormatWin32Error(GetLastError());
        return false;
    }
    return true;
}

LRESULT CALLBACK RebootModalProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<RebootModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            st = reinterpret_cast<RebootModalState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));

            // Cantos arredondados nativos no Windows 11
            constexpr DWORD DWMWA_CORNER_PREF = 33;
            constexpr DWORD DWMWCP_ROUND_VAL = 2;
            DWORD pref = DWMWCP_ROUND_VAL;
            DwmSetWindowAttribute(hwnd, DWMWA_CORNER_PREF, &pref, sizeof(pref));
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            st->rcHeader = { 0, 0, w, 64 };
            st->rcCloseBtn = { w - 40, 16, w - 12, 44 };
            {
                const int btnW = 164;
                const int btnGap = 14;
                const int totalBtnsW = (btnW * 2) + btnGap;
                const int startX = (w - totalBtnsW) / 2;
                st->rcLaterBtn  = { startX, h - 58, startX + btnW, h - 18 };
                st->rcRebootBtn = { startX + btnW + btnGap, h - 58, startX + totalBtnsW, h - 18 };
            }

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

            {
                Gdiplus::Graphics g(memDC);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

                // Fundo Dark Navy
                Gdiplus::SolidBrush brBg(GP_BG);
                g.FillRectangle(&brBg, 0, 0, w, h);

                // Cabecalho Azul Vibrante
                FillBottomRoundedHeader(g, st->rcHeader, 16.0f, GP_BLUE);

                // Borda sutil externa
                Gdiplus::Pen borderPen(GP_CARD_BORDER, 1.5f);
                g.DrawRectangle(&borderPen, 0.75f, 0.75f, static_cast<float>(w) - 1.5f, static_cast<float>(h) - 1.5f);

                // Icone circular verde menta com check no cabecalho
                Gdiplus::SolidBrush brMint(GP_MINT);
                g.FillEllipse(&brMint, 20.0f, 17.0f, 30.0f, 30.0f);
                Gdiplus::Pen checkPen(GP_DARK_TEXT, 2.6f);
                checkPen.SetStartCap(Gdiplus::LineCapRound);
                checkPen.SetEndCap(Gdiplus::LineCapRound);
                checkPen.SetLineJoin(Gdiplus::LineJoinRound);
                g.DrawLine(&checkPen, 28.0f, 32.0f, 33.0f, 37.0f);
                g.DrawLine(&checkPen, 33.0f, 37.0f, 42.0f, 26.0f);

                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font fHeader(&ff, 17.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::Font fTitle(&ff, 15.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::Font fBody(&ff, 13.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                Gdiplus::Font fBtn(&ff, 13.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

                Gdiplus::SolidBrush brWhite(GP_WHITE);
                Gdiplus::SolidBrush brDark(GP_DARK_TEXT);
                Gdiplus::SolidBrush brMuted(Gdiplus::Color(255, 212, 222, 242));

                Gdiplus::StringFormat sfLeftMid;
                sfLeftMid.SetAlignment(Gdiplus::StringAlignmentNear);
                sfLeftMid.SetLineAlignment(Gdiplus::StringAlignmentCenter);

                Gdiplus::StringFormat sfCenter;
                sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
                sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

                Gdiplus::RectF rfTitle(60.0f, 14.0f, static_cast<float>(w - 110), 36.0f);
                g.DrawString(L"Reinicio Necessario", -1, &fHeader, rfTitle, &sfLeftMid, &brWhite);

                // Botao X no cabecalho
                if (st->hoveredClose) {
                    FillRoundRect(g, st->rcCloseBtn, 8.0f, GP_BLUE_DARK);
                }
                Gdiplus::Pen xPen(GP_WHITE, 2.0f);
                xPen.SetStartCap(Gdiplus::LineCapRound);
                xPen.SetEndCap(Gdiplus::LineCapRound);
                float cx = (st->rcCloseBtn.left + st->rcCloseBtn.right) * 0.5f;
                float cy = (st->rcCloseBtn.top + st->rcCloseBtn.bottom) * 0.5f;
                g.DrawLine(&xPen, cx - 5.0f, cy - 5.0f, cx + 5.0f, cy + 5.0f);
                g.DrawLine(&xPen, cx + 5.0f, cy - 5.0f, cx - 5.0f, cy + 5.0f);

                // Subtitulo de sucesso
                Gdiplus::RectF rfSub(22.0f, 78.0f, static_cast<float>(w - 44), 24.0f);
                g.DrawString(L"Correcoes aplicadas com sucesso!", -1, &fTitle, rfSub, &sfLeftMid, &brWhite);

                // Card interno de destaque com faixa lateral amarela
                RECT rcInfoCard{ 22, 112, w - 22, h - 74 };
                FillRoundRect(g, rcInfoCard, 12.0f, GP_CARD, &GP_CARD_BORDER, 1.0f);

                RECT rcBar{ rcInfoCard.left + 10, rcInfoCard.top + 12, rcInfoCard.left + 15, rcInfoCard.bottom - 12 };
                FillRoundRect(g, rcBar, 2.5f, GP_AMBER);

                Gdiplus::RectF rfMsg(
                    static_cast<float>(rcInfoCard.left + 26),
                    static_cast<float>(rcInfoCard.top + 12),
                    static_cast<float>(rcInfoCard.right - rcInfoCard.left - 38),
                    static_cast<float>(rcInfoCard.bottom - rcInfoCard.top - 24)
                );
                Gdiplus::StringFormat sfWrap;
                sfWrap.SetAlignment(Gdiplus::StringAlignmentNear);
                sfWrap.SetLineAlignment(Gdiplus::StringAlignmentCenter);

                g.DrawString(
                    L"IMPORTANTE: Reinicie o computador para garantir que todas as politicas RPC e SMB entrem completamente em vigor.",
                    -1, &fBody, rfMsg, &sfWrap, &brMuted
                );

                // Botao Secundario "Reiniciar Depois"
                Gdiplus::Color laterBg = st->pressedLater ? GP_CARD
                    : (st->hoveredLater ? GP_TILE_HOVER : GP_TILE_IDLE);
                FillRoundRect(g, st->rcLaterBtn, 20.0f, laterBg, &GP_CARD_BORDER, 1.0f);
                Gdiplus::RectF rfLater(
                    static_cast<float>(st->rcLaterBtn.left),
                    static_cast<float>(st->rcLaterBtn.top),
                    static_cast<float>(st->rcLaterBtn.right - st->rcLaterBtn.left),
                    static_cast<float>(st->rcLaterBtn.bottom - st->rcLaterBtn.top)
                );
                g.DrawString(L"Reiniciar Depois", -1, &fBtn, rfLater, &sfCenter, &brWhite);

                // Botao Pill Amarelo "Reiniciar Agora"
                Gdiplus::Color rebootBg = st->pressedReboot ? GP_AMBER_DARK
                    : (st->hoveredReboot ? GP_AMBER_HOVER : GP_AMBER);
                FillRoundRect(g, st->rcRebootBtn, 20.0f, rebootBg);
                Gdiplus::RectF rfReboot(
                    static_cast<float>(st->rcRebootBtn.left),
                    static_cast<float>(st->rcRebootBtn.top),
                    static_cast<float>(st->rcRebootBtn.right - st->rcRebootBtn.left),
                    static_cast<float>(st->rcRebootBtn.bottom - st->rcRebootBtn.top)
                );
                g.DrawString(L"Reiniciar Agora", -1, &fBtn, rfReboot, &sfCenter, &brDark);
            }

            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (!st->trackingMouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                st->trackingMouse = true;
            }
            bool hLater = PtInRectSimple(st->rcLaterBtn, x, y);
            bool hReboot = PtInRectSimple(st->rcRebootBtn, x, y);
            bool hClose = PtInRectSimple(st->rcCloseBtn, x, y);
            if (hLater != st->hoveredLater || hReboot != st->hoveredReboot || hClose != st->hoveredClose) {
                st->hoveredLater = hLater;
                st->hoveredReboot = hReboot;
                st->hoveredClose = hClose;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && st && (st->hoveredLater || st->hoveredReboot || st->hoveredClose)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_MOUSELEAVE:
            if (st) {
                st->trackingMouse = false;
                st->hoveredLater = false;
                st->hoveredReboot = false;
                st->hoveredClose = false;
                st->pressedLater = false;
                st->pressedReboot = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            if (PtInRectSimple(st->rcLaterBtn, x, y)) {
                st->pressedLater = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PtInRectSimple(st->rcRebootBtn, x, y)) {
                st->pressedReboot = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (PtInRectSimple(st->rcCloseBtn, x, y)) {
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (PtInRectSimple(st->rcHeader, x, y)) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            bool wasLater = st->pressedLater;
            bool wasReboot = st->pressedReboot;
            st->pressedLater = false;
            st->pressedReboot = false;
            InvalidateRect(hwnd, nullptr, FALSE);

            if (wasLater && PtInRectSimple(st->rcLaterBtn, x, y)) {
                st->rebootRequested = false;
                st->done = true;
                DestroyWindow(hwnd);
            } else if (wasReboot && PtInRectSimple(st->rcRebootBtn, x, y)) {
                st->rebootRequested = true;
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                st->rebootRequested = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_CLOSE:
            if (st) st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool PtInRectSimple(const RECT& rc, int x, int y) {
    return x >= rc.left && x <= rc.right && y >= rc.top && y <= rc.bottom;
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius) {
    float d = radius * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Gdiplus::Graphics& g, const RECT& rc, float radius, const Gdiplus::Color& fill,
                   const Gdiplus::Color* border, float borderWidth) {
    Gdiplus::RectF rf(static_cast<float>(rc.left), static_cast<float>(rc.top),
                      static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
    Gdiplus::GraphicsPath path;
    AddRoundedRectPath(path, rf, radius);
    Gdiplus::SolidBrush br(fill);
    g.FillPath(&br, &path);
    if (border) {
        Gdiplus::Pen pen(*border, borderWidth);
        g.DrawPath(&pen, &path);
    }
}

void FillBottomRoundedHeader(Gdiplus::Graphics& g, const RECT& rc, float radius, const Gdiplus::Color& fill) {
    Gdiplus::RectF r(static_cast<float>(rc.left), static_cast<float>(rc.top),
                     static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
    float d = radius * 2.0f;
    Gdiplus::GraphicsPath path;
    path.AddLine(r.X, r.Y, r.X + r.Width, r.Y);
    path.AddLine(r.X + r.Width, r.Y, r.X + r.Width, r.Y + r.Height - radius);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();

    Gdiplus::SolidBrush br(fill);
    g.FillPath(&br, &path);
}

void DrawTileIcon(Gdiplus::Graphics& g, int iconType, float cx, float cy, const Gdiplus::Color& color) {
    Gdiplus::Pen pen(color, 2.0f);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);

    switch (iconType) {
        case 0: // Tudo (Escudo / Check)
        {
            Gdiplus::PointF pts[5] = {
                { cx, cy - 11.0f },
                { cx + 10.0f, cy - 7.0f },
                { cx + 8.0f, cy + 4.0f },
                { cx, cy + 11.0f },
                { cx - 8.0f, cy + 4.0f }
            };
            Gdiplus::GraphicsPath p;
            p.AddLine(pts[0], pts[1]);
            p.AddLine(pts[1], pts[2]);
            p.AddLine(pts[2], pts[3]);
            p.AddLine(pts[3], pts[4]);
            p.AddLine(pts[4], { cx - 10.0f, cy - 7.0f });
            p.CloseFigure();
            g.DrawPath(&pen, &p);
            g.DrawLine(&pen, cx - 4.0f, cy, cx - 1.0f, cy + 3.0f);
            g.DrawLine(&pen, cx - 1.0f, cy + 3.0f, cx + 5.0f, cy - 3.0f);
            break;
        }
        case 1: // Servidor (Impressora)
        {
            g.DrawRectangle(&pen, cx - 6.0f, cy - 10.0f, 12.0f, 6.0f);
            g.DrawRectangle(&pen, cx - 10.0f, cy - 4.0f, 20.0f, 10.0f);
            g.DrawRectangle(&pen, cx - 6.0f, cy + 2.0f, 12.0f, 8.0f);
            break;
        }
        case 2: // Cliente (Monitor)
        {
            g.DrawRectangle(&pen, cx - 10.0f, cy - 9.0f, 20.0f, 13.0f);
            g.DrawLine(&pen, cx - 4.0f, cy + 8.0f, cx + 4.0f, cy + 8.0f);
            g.DrawLine(&pen, cx, cy + 4.0f, cx, cy + 8.0f);
            break;
        }
        case 3: // Backup (Seta circular / Historico)
        {
            g.DrawArc(&pen, cx - 9.0f, cy - 9.0f, 18.0f, 18.0f, 35.0f, 290.0f);
            g.DrawLine(&pen, cx - 9.0f, cy - 3.0f, cx - 9.0f, cy - 9.0f);
            g.DrawLine(&pen, cx - 9.0f, cy - 3.0f, cx - 3.0f, cy - 3.0f);
            break;
        }
    }
}

LRESULT CALLBACK RestoreDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<RestoreDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            state = reinterpret_cast<RestoreDialogState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));

            HWND lbl = CreateWindowExW(0, L"STATIC",
                L"Selecione o snapshot de backup do Registro para restaurar:",
                WS_CHILD | WS_VISIBLE, 16, 14, 444, 22, hwnd, nullptr, cs->hInstance, nullptr);
            SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(state->fontBold), TRUE);

            state->listBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                16, 42, 444, 194, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_LIST)),
                cs->hInstance, nullptr);
            SendMessageW(state->listBox, WM_SETFONT, reinterpret_cast<WPARAM>(state->fontUi), TRUE);

            for (const auto& b : *state->backups) {
                std::wstring row = L"  " + b.fileName + L"   (" + b.formattedTime + L")";
                SendMessageW(state->listBox, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
            }
            if (!state->backups->empty()) {
                SendMessageW(state->listBox, LB_SETCURSEL, 0, 0);
            }

            HWND btnOk = CreateWindowExW(0, L"BUTTON", L"Restaurar Selecionado",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                196, 248, 162, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_OK)),
                cs->hInstance, nullptr);
            SendMessageW(btnOk, WM_SETFONT, reinterpret_cast<WPARAM>(state->fontUi), TRUE);

            HWND btnCancel = CreateWindowExW(0, L"BUTTON", L"Cancelar",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                366, 248, 94, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DLG_CANCEL)),
                cs->hInstance, nullptr);
            SendMessageW(btnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(state->fontUi), TRUE);
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(235, 240, 255));
            return reinterpret_cast<LRESULT>(state ? state->brushBg : GetSysColorBrush(COLOR_BTNFACE));
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == IDC_DLG_OK || (id == IDC_DLG_LIST && code == LBN_DBLCLK)) {
                int sel = static_cast<int>(SendMessageW(state->listBox, LB_GETCURSEL, 0, 0));
                if (sel != LB_ERR) {
                    state->selectedIndex = sel;
                    state->done = true;
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            if (id == IDC_DLG_CANCEL) {
                state->selectedIndex = -1;
                state->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            if (state) {
                state->selectedIndex = -1;
                state->done = true;
            }
            DestroyWindow(hwnd);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::wstring FormatFixSummary(const FixSummary& summary, const std::wstring& label) {
    std::wostringstream oss;
    oss << L"==================================================================\r\n";
    oss << L"  CORRECAO APLICADA: " << label << L"\r\n";
    oss << L"==================================================================\r\n\r\n";

    oss << L"[BACKUP AUTOMATICO]\r\n";
    oss << L"  OK    " << summary.backupFile.wstring() << L"\r\n\r\n";

    oss << L"[REGISTRO DO WINDOWS - PERFIL: " << ProfileToString(summary.profile) << L"]\r\n";
    for (const auto& item : summary.registryResults) {
        oss << (item.success ? L"  OK    " : L"  ERRO  ")
            << item.target << L" " << item.message << L"\r\n";
        if (!item.extra.empty()) {
            oss << L"        -> " << item.extra << L"\r\n";
        }
    }

    oss << L"\r\n[FIREWALL DO WINDOWS (PRIVADO / DOMINIO)]\r\n";
    for (const auto& fw : summary.firewallResults) {
        oss << (fw.success ? L"  OK    " : L"  AVISO ")
            << fw.target << L": " << fw.message << L"\r\n";
    }

    oss << L"\r\n[SERVICOS DO WINDOWS]\r\n";
    for (const auto& svc : summary.serviceResults) {
        oss << (svc.success ? L"  OK    " : L"  ERRO  ")
            << svc.target << L": " << svc.message << L"\r\n";
    }

    oss << L"\r\n>> IMPORTANTE: Reinicie o computador para garantir que todas as\r\n";
    oss << L"   politicas RPC e SMB entrem completamente em vigor.\r\n";
    return oss.str();
}

std::wstring FormatDiagnostics(const DiagnosticsReport& diag) {
    std::wostringstream oss;
    oss << L"==================================================================\r\n";
    oss << L"  DIAGNOSTICO DO SISTEMA\r\n";
    oss << L"==================================================================\r\n\r\n";

    oss << L"[SISTEMA OPERACIONAL]\r\n";
    oss << L"  Computador : " << diag.computerName << L"\r\n";
    oss << L"  Usuario    : " << diag.userName << L"\r\n";
    oss << L"  Windows    : " << diag.osCaption << L"\r\n";
    oss << L"  Versao     : " << diag.osVersion << L"\r\n\r\n";

    oss << L"[PERFIS DE REDE ATIVOS]\r\n";
    if (diag.networkProfiles.empty()) {
        oss << L"  AVISO  Nenhum perfil de rede ativo encontrado.\r\n";
    } else {
        for (const auto& net : diag.networkProfiles) {
            if (net.isPublicWarning) {
                oss << L"  ALERTA " << net.name << L" -> " << net.category
                    << L" (Rede Publica bloqueia compartilhamento!)\r\n";
            } else {
                oss << L"  OK     " << net.name << L" -> " << net.category << L"\r\n";
            }
        }
    }

    oss << L"\r\n[FIREWALL - COMPARTILHAMENTO DE ARQUIVOS E IMPRESSORAS]\r\n";
    oss << L"  Regras habilitadas: " << diag.enabledFpsRules << L" de " << diag.totalFpsRules << L"\r\n\r\n";

    oss << L"[SERVICOS ESSENCIAIS]\r\n";
    for (const auto& svc : diag.serviceChecks) {
        oss << L"  [" << std::left << std::setw(12) << svc.status << L"] "
            << std::setw(18) << svc.name << L" | Inicializacao: " << svc.startupType << L"\r\n";
    }

    oss << L"\r\n[CHAVES DE REGISTRO MONITORADAS]\r\n";
    for (const auto& reg : diag.registryChecks) {
        oss << L"  [" << std::left << std::setw(10) << reg.status << L"] "
            << reg.name << L" (Escopo: " << reg.scope << L" | Erros: " << reg.errorCodes << L")\r\n";
    }
    return oss.str();
}

std::wstring FormatConnectivity(const ConnectivityResult& r) {
    std::wostringstream oss;
    oss << L"==================================================================\r\n";
    oss << L"  TESTE DE CONECTIVIDADE COM SERVIDOR DE IMPRESSORA\r\n";
    oss << L"==================================================================\r\n\r\n";

    if (!r.errorMessage.empty()) {
        oss << L"  ERRO  " << r.errorMessage << L"\r\n";
        return oss.str();
    }

    oss << L"  Host testado  : " << r.serverHost << L" (IP: " << r.resolvedIp << L")\r\n";
    oss << L"  Ping (ICMP)   : "
        << (r.pingSuccess ? (L"OK (" + std::to_wstring(r.pingMs) + L" ms)")
                          : L"FALHOU (pode estar bloqueado no firewall)")
        << L"\r\n";
    oss << L"  Porta 445 SMB : " << (r.port445Open ? L"ABERTA (OK)" : L"FECHADA / BLOQUEADA") << L"\r\n";
    oss << L"  Porta 135 RPC : " << (r.port135Open ? L"ABERTA (OK)" : L"FECHADA / BLOQUEADA") << L"\r\n";
    return oss.str();
}

} // namespace

MainWindow::MainWindow(HINSTANCE hInstance) : hInstance_(hInstance) {
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&gdiplusToken_, &input, nullptr);
}

MainWindow::~MainWindow() {
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    if (fontInput_) DeleteObject(fontInput_);
    if (fontMono_) DeleteObject(fontMono_);
    if (brushInput_) DeleteObject(brushInput_);
    if (brushConsole_) DeleteObject(brushConsole_);
    if (gdiplusToken_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
    }
}

std::filesystem::path MainWindow::GetBackupDirectory() const {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    return std::filesystem::path(exePath).parent_path() / L"backups";
}

std::wstring MainWindow::GetSelectedProfileTitle() const {
    switch (selectedProfile_) {
        case FixProfile::All:    return L"Aplicar TUDO Agora";
        case FixProfile::Server: return L"Corrigir PC Servidor";
        case FixProfile::Client: return L"Corrigir PC Cliente";
    }
    return L"Aplicar Correcao";
}

std::wstring MainWindow::GetSelectedProfileSubtitle() const {
    switch (selectedProfile_) {
        case FixProfile::All:
            return L"Aplica todas as correcoes (Servidor + Cliente) para os erros 0x00000040, 0x0000011b, 0x00000709 e 0x00000bcb.";
        case FixProfile::Server:
            return L"Ideal para o computador onde a impressora esta fisicamente conectada e compartilhada na rede.";
        case FixProfile::Client:
            return L"Ideal para os computadores da rede que apresentam erro ao conectar na impressora compartilhada.";
    }
    return L"";
}

void MainWindow::ApplyDarkTitleBar() {
    constexpr DWORD DWMWA_CAPTION_COLOR_VAL = 35;
    constexpr DWORD DWMWA_TEXT_COLOR_VAL = 36;
    COLORREF captionColor = CLR_TITLEBAR;
    COLORREF textColor = RGB(255, 255, 255);
    DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR_VAL, &captionColor, sizeof(captionColor));
    DwmSetWindowAttribute(hwnd_, DWMWA_TEXT_COLOR_VAL, &textColor, sizeof(textColor));
}

bool MainWindow::Create() {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    brushInput_ = CreateSolidBrush(CLR_INPUT_BG);
    brushConsole_ = CreateSolidBrush(CLR_CONSOLE_BG);

    const wchar_t* className = L"PrinterFixerSmartDarkClass";

    constexpr WORD IDI_APP_ICON = 101;
    HICON hIconBig = static_cast<HICON>(LoadImageW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON),
                                                   IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                                   GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON hIconSmall = static_cast<HICON>(LoadImageW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON),
                                                     IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                     GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MainWindow::WndProcStatic;
    wc.hInstance = hInstance_;
    wc.lpszClassName = className;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.hIcon = hIconBig ? hIconBig : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = hIconSmall ? hIconSmall : LoadIconW(nullptr, IDI_APPLICATION);

    if (!RegisterClassExW(&wc)) {
        return false;
    }

    const int winW = 940;
    const int winH = 680;
    const int posX = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    const int posY = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    hwnd_ = CreateWindowExW(
        0,
        className,
        L"Printer Fixer - Compartilhamento de Impressora",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        posX > 0 ? posX : CW_USEDEFAULT,
        posY > 0 ? posY : CW_USEDEFAULT,
        winW, winH,
        nullptr, nullptr, hInstance_, this
    );

    if (!hwnd_) {
        return false;
    }

    ApplyDarkTitleBar();
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    // Roda diagnostico inicial silencioso para preencher o gauge de saude automaticamente
    StartDiagnosticsTask(true);
    return true;
}

int MainWindow::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK MainWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void MainWindow::CreateControls() {
    fontInput_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    fontMono_ = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    wchar_t compName[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD compSize = MAX_COMPUTERNAME_LENGTH + 1;
    computerName_ = GetComputerNameW(compName, &compSize) ? compName : L"DESCONHECIDO";
    isAdmin_ = PrinterFix::IsAdministrator();

    edtHost_ = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 200, 26, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDT_HOST)), hInstance_, nullptr);
    SendMessageW(edtHost_, WM_SETFONT, reinterpret_cast<WPARAM>(fontInput_), TRUE);
    SendMessageW(edtHost_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"IP ou nome do PC (ex: 192.168.0.10)"));
    SendMessageW(edtHost_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));

    edtLog_ = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
        0, 0, 100, 100, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDT_LOG)), hInstance_, nullptr);
    SendMessageW(edtLog_, WM_SETFONT, reinterpret_cast<WPARAM>(fontMono_), TRUE);
    SendMessageW(edtLog_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(10, 10));

    SetLogText(
        L"  PRINTER FIXER  |  DIAGNOSTICO & CORRECAO DE REDE\r\n"
        L"  --------------------------------------------------------------\r\n\r\n"
        L"  1. Escolha o perfil nos cards do topo (Tudo, Servidor ou Cliente).\r\n"
        L"  2. Clique no botao amarelo para aplicar as correcoes com backup.\r\n"
        L"  3. Use o painel acima para testar Ping, SMB (445) e RPC (135).\r\n\r\n"
        L"  * Um backup automatico do Registro e sempre salvo em 'backups/'.\r\n"
        L"  * Regras de Firewall sao habilitadas apenas em Privado/Dominio.\r\n"
    );
}

void MainWindow::ComputeLayout(int width, int height) {
    const int pad = 18;
    const int headerH = 88;
    rcHeader_ = { 0, 0, width, headerH };
    rcHeaderDiagBtn_ = { width - pad - 168, 22, width - pad, 62 };

    // Faixa de 4 Tiles de navegacao/perfil
    const int tileTop = headerH + 16;
    const int tileH = 74;
    const int tileGap = 12;
    const int totalW = width - pad * 2;
    const int tileW = (totalW - tileGap * 3) / 4;

    rcTileAll_     = { pad, tileTop, pad + tileW, tileTop + tileH };
    rcTileServer_  = { rcTileAll_.right + tileGap, tileTop, rcTileAll_.right + tileGap + tileW, tileTop + tileH };
    rcTileClient_  = { rcTileServer_.right + tileGap, tileTop, rcTileServer_.right + tileGap + tileW, tileTop + tileH };
    rcTileRestore_ = { rcTileClient_.right + tileGap, tileTop, width - pad, tileTop + tileH };

    // Area Principal (2 colunas)
    const int bodyTop = tileTop + tileH + 16;
    const int footerH = 30;
    const int bodyBottom = height - footerH - 8;

    const int leftW = std::clamp(static_cast<int>(totalW * 0.40f), 320, 380);
    rcLeftCard_ = { pad, bodyTop, pad + leftW, bodyBottom };

    // Elementos internos do Card Esquerdo (Gauge + Descricao + Toggle + CTA + Mini Stats)
    const int lx = rcLeftCard_.left + 18;
    const int lw = (rcLeftCard_.right - rcLeftCard_.left) - 36;
    rcGaugeArea_ = { lx, rcLeftCard_.top + 14, lx + lw, rcLeftCard_.top + 168 };

    rcToggleRow_ = { lx, rcLeftCard_.bottom - 166, lx + lw, rcLeftCard_.bottom - 134 };
    rcToggleSwitch_ = { rcToggleRow_.right - 46, rcToggleRow_.top + 5, rcToggleRow_.right, rcToggleRow_.top + 27 };

    rcPrimaryCta_ = { lx, rcLeftCard_.bottom - 122, lx + lw, rcLeftCard_.bottom - 76 };
    rcMiniStats_ = { lx, rcLeftCard_.bottom - 64, lx + lw, rcLeftCard_.bottom - 16 };

    // Coluna Direita: Card de Conectividade + Card do Console
    const int rightLeft = rcLeftCard_.right + 16;
    const int rightRight = width - pad;

    const int netCardH = 82;
    rcNetCard_ = { rightLeft, bodyTop, rightRight, bodyTop + netCardH };

    const int testBtnW = 116;
    rcTestNetBtn_ = { rcNetCard_.right - 16 - testBtnW, rcNetCard_.top + 38, rcNetCard_.right - 16, rcNetCard_.top + 70 };
    MoveWindow(edtHost_, rcNetCard_.left + 18, rcNetCard_.top + 41,
               (rcTestNetBtn_.left - 12) - (rcNetCard_.left + 18), 26, TRUE);

    rcLogCard_ = { rightLeft, rcNetCard_.bottom + 14, rightRight, bodyBottom };
    rcClearLogBtn_ = { rcLogCard_.right - 16 - 72, rcLogCard_.top + 12, rcLogCard_.right - 16, rcLogCard_.top + 36 };
    rcCopyLogBtn_  = { rcClearLogBtn_.left - 8 - 84, rcLogCard_.top + 12, rcClearLogBtn_.left - 8, rcLogCard_.top + 36 };

    int consoleTop = rcLogCard_.top + 46;
    int consoleH = (rcLogCard_.bottom - 14) - consoleTop;
    MoveWindow(edtLog_, rcLogCard_.left + 16, consoleTop,
               (rcLogCard_.right - rcLogCard_.left) - 32, consoleH > 60 ? consoleH : 60, TRUE);
}

MainWindow::UiElement MainWindow::HitTest(int x, int y) const {
    if (PtInRectSimple(rcHeaderDiagBtn_, x, y)) return UiElement::HeaderDiagBtn;
    if (PtInRectSimple(rcTileAll_, x, y))       return UiElement::TileAll;
    if (PtInRectSimple(rcTileServer_, x, y))    return UiElement::TileServer;
    if (PtInRectSimple(rcTileClient_, x, y))    return UiElement::TileClient;
    if (PtInRectSimple(rcTileRestore_, x, y))   return UiElement::TileRestore;
    if (PtInRectSimple(rcToggleRow_, x, y))     return UiElement::ToggleClearQueue;
    if (PtInRectSimple(rcPrimaryCta_, x, y))    return UiElement::PrimaryCtaBtn;
    if (PtInRectSimple(rcTestNetBtn_, x, y))    return UiElement::TestNetBtn;
    if (PtInRectSimple(rcCopyLogBtn_, x, y))    return UiElement::CopyLogBtn;
    if (PtInRectSimple(rcClearLogBtn_, x, y))   return UiElement::ClearLogBtn;
    return UiElement::None;
}

void MainWindow::PaintCanvas(HDC hdc, int width, int height) {
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        // 1. Fundo Deep Navy
        Gdiplus::SolidBrush bgBrush(GP_BG);
        g.FillRectangle(&bgBrush, 0, 0, width, height);

        // 2. Hero Header Azul Vibrante (estilo painel 2 da referencia)
        FillBottomRoundedHeader(g, rcHeader_, 20.0f, GP_BLUE);

        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font fHeroTitle(&ff, 21.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fHeroSub(&ff, 12.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fTileTitle(&ff, 13.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fSection(&ff, 13.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fBody(&ff, 12.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fSmall(&ff, 11.5f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font fCta(&ff, 14.5f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font fGaugeNum(&ff, 28.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush brWhite(GP_WHITE);
        Gdiplus::SolidBrush brDark(GP_DARK_TEXT);
        Gdiplus::SolidBrush brMuted(GP_MUTED);
        Gdiplus::SolidBrush brHeroSub(Gdiplus::Color(235, 224, 240, 255));

        g.DrawString(L"Printer Fixer", -1, &fHeroTitle, Gdiplus::PointF(22.0f, 14.0f), &brWhite);

        // Ponto verde/coral de status + info do computador
        Gdiplus::SolidBrush brStatusDot(isAdmin_ ? GP_MINT : GP_CORAL);
        g.FillEllipse(&brStatusDot, 23.0f, 52.0f, 9.0f, 9.0f);
        std::wstring heroSub = (isAdmin_ ? L"Ativo (Administrador)" : L"Sem privilegios de Admin");
        heroSub += L"   |   PC: " + computerName_ + L"   |   Erros: 0x40  0x11b  0x709  0xbcb";
        g.DrawString(heroSub.c_str(), -1, &fHeroSub, Gdiplus::PointF(38.0f, 48.0f), &brHeroSub);

        // Botao amarelo de acao rapida no Header ("Diagnostico")
        Gdiplus::Color diagBg = isBusy_.load() ? GP_TILE_IDLE
            : (pressedElem_ == UiElement::HeaderDiagBtn ? GP_AMBER_DARK
               : (hoveredElem_ == UiElement::HeaderDiagBtn ? GP_AMBER_HOVER : GP_AMBER));
        FillRoundRect(g, rcHeaderDiagBtn_, 12.0f, diagBg);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::RectF rfDiag(static_cast<float>(rcHeaderDiagBtn_.left), static_cast<float>(rcHeaderDiagBtn_.top),
                              static_cast<float>(rcHeaderDiagBtn_.right - rcHeaderDiagBtn_.left),
                              static_cast<float>(rcHeaderDiagBtn_.bottom - rcHeaderDiagBtn_.top));
        g.DrawString(L"Diagnostico", -1, &fTileTitle, rfDiag, &sfCenter, isBusy_.load() ? &brMuted : &brDark);

        // 3. Os 4 Tiles do Topo (estilo painel 3 da referencia)
        auto drawTile = [&](const RECT& rc, UiElement elem, int iconType, const wchar_t* label, bool active) {
            Gdiplus::Color fill = active ? GP_AMBER
                : (hoveredElem_ == elem ? GP_TILE_HOVER : GP_TILE_IDLE);
            Gdiplus::Color fg = active ? GP_DARK_TEXT : GP_WHITE;
            FillRoundRect(g, rc, 14.0f, fill);

            float cx = (rc.left + rc.right) * 0.5f;
            float iconY = rc.top + 27.0f;
            DrawTileIcon(g, iconType, cx, iconY, fg);

            Gdiplus::RectF textRc(static_cast<float>(rc.left + 6), static_cast<float>(rc.top + 44),
                                  static_cast<float>(rc.right - rc.left - 12), 24.0f);
            Gdiplus::SolidBrush brFg(fg);
            g.DrawString(label, -1, &fTileTitle, textRc, &sfCenter, &brFg);
        };

        drawTile(rcTileAll_,     UiElement::TileAll,     0, L"Aplicar Tudo",    selectedProfile_ == FixProfile::All);
        drawTile(rcTileServer_,  UiElement::TileServer,  1, L"PC Servidor",     selectedProfile_ == FixProfile::Server);
        drawTile(rcTileClient_,  UiElement::TileClient,  2, L"PC Cliente",      selectedProfile_ == FixProfile::Client);
        drawTile(rcTileRestore_, UiElement::TileRestore, 3, L"Restaurar Backup", false);

        // 4. Card Esquerdo: Gauge de Saude + Toggle + CTA Amarelo + Mini Stats
        FillRoundRect(g, rcLeftCard_, 16.0f, GP_CARD, &GP_CARD_BORDER, 1.0f);

        // Gauge semicircular (estilo termometro do painel 3)
        float gaugeCx = (rcGaugeArea_.left + rcGaugeArea_.right) * 0.5f;
        float gaugeCy = rcGaugeArea_.top + 112.0f;
        float gaugeR = 78.0f;
        Gdiplus::RectF arcRect(gaugeCx - gaugeR, gaugeCy - gaugeR, gaugeR * 2.0f, gaugeR * 2.0f);

        Gdiplus::Pen trackPen(GP_GAUGE_TRACK, 16.0f);
        trackPen.SetStartCap(Gdiplus::LineCapRound);
        trackPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&trackPen, arcRect, 180.0f, 180.0f);

        int pct = health_.hasData ? std::clamp(health_.scorePercent, 0, 100) : 0;
        if (pct > 0) {
            Gdiplus::Color arcColor = (pct >= 80) ? GP_MINT : (pct >= 45 ? GP_BLUE : GP_AMBER);
            Gdiplus::Pen valPen(arcColor, 16.0f);
            valPen.SetStartCap(Gdiplus::LineCapRound);
            valPen.SetEndCap(Gdiplus::LineCapRound);
            g.DrawArc(&valPen, arcRect, 180.0f, 180.0f * (pct / 100.0f));
        }

        // Ponteiro central do Gauge
        double angleRad = (180.0 + 180.0 * (pct / 100.0)) * 3.14159265 / 180.0;
        float px = gaugeCx + static_cast<float>(std::cos(angleRad)) * (gaugeR - 22.0f);
        float py = gaugeCy + static_cast<float>(std::sin(angleRad)) * (gaugeR - 22.0f);
        Gdiplus::Pen needlePen(GP_BLUE_HOVER, 3.0f);
        needlePen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&needlePen, gaugeCx, gaugeCy, px, py);

        Gdiplus::SolidBrush brCenterOuter(GP_BLUE);
        g.FillEllipse(&brCenterOuter, gaugeCx - 9.0f, gaugeCy - 9.0f, 18.0f, 18.0f);
        g.FillEllipse(&brWhite, gaugeCx - 4.5f, gaugeCy - 4.5f, 9.0f, 9.0f);

        // Labels 0 e 100 do Gauge
        g.DrawString(L"0%", -1, &fSmall, Gdiplus::PointF(gaugeCx - gaugeR - 8.0f, gaugeCy + 10.0f), &brMuted);
        g.DrawString(L"100%", -1, &fSmall, Gdiplus::PointF(gaugeCx + gaugeR - 18.0f, gaugeCy + 10.0f), &brMuted);

        // Percentual central
        std::wstring pctText = health_.hasData ? (std::to_wstring(pct) + L"%") : L"--%";
        Gdiplus::RectF pctRc(static_cast<float>(rcLeftCard_.left + 16), gaugeCy + 16.0f,
                             static_cast<float>(rcLeftCard_.right - rcLeftCard_.left - 32), 34.0f);
        g.DrawString(pctText.c_str(), -1, &fGaugeNum, pctRc, &sfCenter, &brWhite);

        // Subtitulo do perfil selecionado
        Gdiplus::RectF descRc(static_cast<float>(rcLeftCard_.left + 22), gaugeCy + 54.0f,
                              static_cast<float>(rcLeftCard_.right - rcLeftCard_.left - 44), 56.0f);
        Gdiplus::StringFormat sfWrap;
        sfWrap.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfWrap.SetLineAlignment(Gdiplus::StringAlignmentNear);
        g.DrawString(GetSelectedProfileSubtitle().c_str(), -1, &fSmall, descRc, &sfWrap, &brMuted);

        // Toggle Switch moderno (estilo painel 2 da referencia)
        Gdiplus::RectF toggleLabelRc(static_cast<float>(rcToggleRow_.left), static_cast<float>(rcToggleRow_.top),
                                     static_cast<float>(rcToggleSwitch_.left - rcToggleRow_.left - 8),
                                     static_cast<float>(rcToggleRow_.bottom - rcToggleRow_.top));
        Gdiplus::StringFormat sfLeftMid;
        sfLeftMid.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeftMid.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"Limpar fila de impressao travada", -1, &fBody, toggleLabelRc, &sfLeftMid, &brWhite);

        Gdiplus::Color swTrack = clearSpoolerQueue_ ? GP_MINT : GP_GAUGE_TRACK;
        FillRoundRect(g, rcToggleSwitch_, 11.0f, swTrack);
        float knobX = clearSpoolerQueue_
            ? static_cast<float>(rcToggleSwitch_.right - 19)
            : static_cast<float>(rcToggleSwitch_.left + 3);
        float knobY = static_cast<float>(rcToggleSwitch_.top + 3);
        Gdiplus::SolidBrush brKnob(clearSpoolerQueue_ ? GP_DARK_TEXT : GP_WHITE);
        g.FillEllipse(&brKnob, knobX, knobY, 16.0f, 16.0f);

        // Botao CTA Pill Amarelo (estilo "Get Started" da tela 1)
        Gdiplus::Color ctaBg = isBusy_.load() ? GP_TILE_IDLE
            : (pressedElem_ == UiElement::PrimaryCtaBtn ? GP_AMBER_DARK
               : (hoveredElem_ == UiElement::PrimaryCtaBtn ? GP_AMBER_HOVER : GP_AMBER));
        FillRoundRect(g, rcPrimaryCta_, 22.0f, ctaBg);
        Gdiplus::RectF rfCta(static_cast<float>(rcPrimaryCta_.left), static_cast<float>(rcPrimaryCta_.top),
                             static_cast<float>(rcPrimaryCta_.right - rcPrimaryCta_.left),
                             static_cast<float>(rcPrimaryCta_.bottom - rcPrimaryCta_.top));
        std::wstring ctaLabel = isBusy_.load() ? L"Processando..." : GetSelectedProfileTitle();
        g.DrawString(ctaLabel.c_str(), -1, &fCta, rfCta, &sfCenter, isBusy_.load() ? &brMuted : &brDark);

        // Barra de Mini-Stats (Registro | Spooler | Firewall)
        FillRoundRect(g, rcMiniStats_, 12.0f, GP_TILE_IDLE);
        int statW = (rcMiniStats_.right - rcMiniStats_.left) / 3;
        auto drawMiniStat = [&](int idx, const wchar_t* title, const std::wstring& val, bool ok) {
            float sx = static_cast<float>(rcMiniStats_.left + idx * statW);
            float sy = static_cast<float>(rcMiniStats_.top);
            if (idx > 0) {
                Gdiplus::Pen sep(GP_CARD_BORDER, 1.0f);
                g.DrawLine(&sep, sx, sy + 9.0f, sx, static_cast<float>(rcMiniStats_.bottom - 9));
            }
            Gdiplus::RectF rTop(sx, sy + 6.0f, static_cast<float>(statW), 16.0f);
            Gdiplus::RectF rBot(sx, sy + 22.0f, static_cast<float>(statW), 20.0f);
            g.DrawString(title, -1, &fSmall, rTop, &sfCenter, &brMuted);
            Gdiplus::SolidBrush brVal(health_.hasData ? (ok ? GP_MINT : GP_CORAL) : GP_MUTED);
            g.DrawString(val.c_str(), -1, &fTileTitle, rBot, &sfCenter, &brVal);
        };

        std::wstring regVal = health_.hasData
            ? (std::to_wstring(health_.regOk) + L"/" + std::to_wstring(health_.regTotal))
            : L"--";
        drawMiniStat(0, L"Registro", regVal, health_.regOk >= health_.regTotal);
        drawMiniStat(1, L"Spooler", health_.hasData ? (health_.spoolerRunning ? L"Ativo" : L"Parado") : L"--", health_.spoolerRunning);
        drawMiniStat(2, L"Firewall", health_.hasData ? (health_.firewallOk ? L"Liberado" : L"Bloq.") : L"--", health_.firewallOk);

        // 5. Card Direito Superior: Teste de Conectividade
        FillRoundRect(g, rcNetCard_, 16.0f, GP_CARD, &GP_CARD_BORDER, 1.0f);
        g.DrawString(L"Teste de Conectividade (Ping + SMB 445 + RPC 135)", -1, &fSection,
                     Gdiplus::PointF(static_cast<float>(rcNetCard_.left + 16), static_cast<float>(rcNetCard_.top + 11)), &brWhite);

        // Moldura arredondada para o input de host
        RECT rcHostFrame{ rcNetCard_.left + 14, rcNetCard_.top + 38, rcTestNetBtn_.left - 10, rcNetCard_.top + 70 };
        FillRoundRect(g, rcHostFrame, 8.0f, GP_CONSOLE, &GP_CARD_BORDER, 1.0f);

        // Botao azul Testar Conexao
        Gdiplus::Color netBtnBg = isBusy_.load() ? GP_TILE_IDLE
            : (pressedElem_ == UiElement::TestNetBtn ? GP_BLUE_DARK
               : (hoveredElem_ == UiElement::TestNetBtn ? GP_BLUE_HOVER : GP_BLUE));
        FillRoundRect(g, rcTestNetBtn_, 10.0f, netBtnBg);
        Gdiplus::RectF rfNetBtn(static_cast<float>(rcTestNetBtn_.left), static_cast<float>(rcTestNetBtn_.top),
                                static_cast<float>(rcTestNetBtn_.right - rcTestNetBtn_.left),
                                static_cast<float>(rcTestNetBtn_.bottom - rcTestNetBtn_.top));
        g.DrawString(L"Testar Rede", -1, &fTileTitle, rfNetBtn, &sfCenter, isBusy_.load() ? &brMuted : &brWhite);

        // 6. Card Direito Inferior: Console de Saida
        FillRoundRect(g, rcLogCard_, 16.0f, GP_CARD, &GP_CARD_BORDER, 1.0f);
        g.DrawString(L"Saida e Diagnostico Detalhado", -1, &fSection,
                     Gdiplus::PointF(static_cast<float>(rcLogCard_.left + 16), static_cast<float>(rcLogCard_.top + 14)), &brWhite);

        auto drawSubtleBtn = [&](const RECT& rc, UiElement elem, const wchar_t* text) {
            Gdiplus::Color bg = (hoveredElem_ == elem) ? GP_TILE_HOVER : GP_TILE_IDLE;
            FillRoundRect(g, rc, 8.0f, bg);
            Gdiplus::RectF rf(static_cast<float>(rc.left), static_cast<float>(rc.top),
                              static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
            g.DrawString(text, -1, &fSmall, rf, &sfCenter, &brWhite);
        };
        drawSubtleBtn(rcCopyLogBtn_, UiElement::CopyLogBtn, L"Copiar Log");
        drawSubtleBtn(rcClearLogBtn_, UiElement::ClearLogBtn, L"Limpar");

        // Moldura escura do console
        RECT rcConsoleFrame{ rcLogCard_.left + 14, rcLogCard_.top + 44, rcLogCard_.right - 14, rcLogCard_.bottom - 12 };
        FillRoundRect(g, rcConsoleFrame, 10.0f, GP_CONSOLE, &GP_CARD_BORDER, 1.0f);

        // 7. Rodape de status
        Gdiplus::RectF rfStatus(18.0f, static_cast<float>(height - 26), static_cast<float>(width - 36), 20.0f);
        g.DrawString(statusText_.c_str(), -1, &fSmall, rfStatus, &sfLeftMid, &brMuted);
    }

    BitBlt(hdc, 0, 0, width, height, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
}

void MainWindow::HandleCanvasClick(UiElement elem) {
    switch (elem) {
        case UiElement::HeaderDiagBtn:
            StartDiagnosticsTask(false);
            break;
        case UiElement::TileAll:
            selectedProfile_ = FixProfile::All;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case UiElement::TileServer:
            selectedProfile_ = FixProfile::Server;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case UiElement::TileClient:
            selectedProfile_ = FixProfile::Client;
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case UiElement::TileRestore:
            OpenRestoreDialog();
            break;
        case UiElement::ToggleClearQueue:
            if (!isBusy_.load()) {
                clearSpoolerQueue_ = !clearSpoolerQueue_;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            break;
        case UiElement::PrimaryCtaBtn:
            if (selectedProfile_ == FixProfile::All) {
                StartFixTask(FixProfile::All, L"COMPLETO (SERVIDOR + CLIENTE)");
            } else if (selectedProfile_ == FixProfile::Server) {
                StartFixTask(FixProfile::Server, L"PC SERVIDOR DA IMPRESSORA");
            } else {
                StartFixTask(FixProfile::Client, L"PC CLIENTE DA IMPRESSORA");
            }
            break;
        case UiElement::TestNetBtn:
            StartConnectivityTask();
            break;
        case UiElement::CopyLogBtn:
            CopyLogToClipboard();
            break;
        case UiElement::ClearLogBtn:
            SetLogText(L"");
            statusText_ = L"Log limpo.";
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case UiElement::None:
            break;
    }
}

void MainWindow::SetBusyState(bool busy, const std::wstring& statusText) {
    isBusy_.store(busy);
    statusText_ = statusText;
    EnableWindow(edtHost_, busy ? FALSE : TRUE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::SetLogText(const std::wstring& text) {
    SetWindowTextW(edtLog_, text.c_str());
}

void MainWindow::CopyLogToClipboard() {
    int len = GetWindowTextLengthW(edtLog_);
    if (len <= 0) return;

    std::wstring text(len + 1, L'\0');
    GetWindowTextW(edtLog_, text.data(), len + 1);

    if (OpenClipboard(hwnd_)) {
        EmptyClipboard();
        size_t bytes = (len + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem) {
            void* ptr = GlobalLock(hMem);
            if (ptr) {
                memcpy(ptr, text.data(), bytes);
                GlobalUnlock(hMem);
                SetClipboardData(CF_UNICODETEXT, hMem);
            }
        }
        CloseClipboard();
        statusText_ = L"Log copiado para a area de transferencia.";
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::StartFixTask(FixProfile profile, const std::wstring& label) {
    if (isBusy_.load()) return;

    if (!PrinterFix::IsAdministrator()) {
        MessageBoxW(hwnd_,
            L"Este aplicativo precisa ser executado como Administrador para modificar o Registro, Firewall e Servicos.",
            L"Permissao necessaria", MB_ICONWARNING | MB_OK);
        return;
    }

    bool clearQueue = clearSpoolerQueue_;
    std::filesystem::path backupDir = GetBackupDirectory();

    SetBusyState(true, L"Aplicando correcoes (" + label + L"), aguarde...");
    SetLogText(L"  Aplicando correcoes (" + label + L")...\r\n  Criando backup do Registro e ajustando servicos/firewall...\r\n");

    if (workerThread_.joinable()) workerThread_.join();
    workerThread_ = std::thread([this, profile, label, clearQueue, backupDir]() {
        auto* payload = new TaskCompletionPayload();
        std::wstring fatalErr;
        FixSummary summary = PrinterFix::ApplyFix(profile, backupDir, clearQueue, fatalErr);

        if (!fatalErr.empty()) {
            payload->logText = L"  [ERRO CRITICO] " + fatalErr + L"\r\n";
            payload->statusText = L"Erro ao aplicar correcoes.";
        } else {
            payload->logText = FormatFixSummary(summary, label);
            payload->statusText = L"Correcoes aplicadas! Recomenda-se reiniciar o computador.";
            payload->refreshDiagnosticsAfter = true;
            payload->showRebootModal = true;
        }

        PostMessageW(hwnd_, WM_APP_TASK_DONE, 0, reinterpret_cast<LPARAM>(payload));
    });
}

void MainWindow::StartDiagnosticsTask(bool silentLog) {
    if (isBusy_.load()) return;

    SetBusyState(true, silentLog ? L"Verificando saude da impressao em rede..." : L"Executando diagnostico completo...");
    if (!silentLog) {
        SetLogText(L"  Coletando informacoes do Windows, rede, firewall, servicos e registro...\r\n");
    }

    if (workerThread_.joinable()) workerThread_.join();
    workerThread_ = std::thread([this, silentLog]() {
        auto* payload = new DiagCompletionPayload();
        payload->report = PrinterFix::RunDiagnostics();
        payload->silentLog = silentLog;
        PostMessageW(hwnd_, WM_APP_DIAG_DONE, 0, reinterpret_cast<LPARAM>(payload));
    });
}

void MainWindow::StartConnectivityTask() {
    if (isBusy_.load()) return;

    wchar_t hostBuf[256] = {};
    GetWindowTextW(edtHost_, hostBuf, 256);
    std::wstring host(hostBuf);

    SetBusyState(true, L"Testando conectividade com " + host + L"...");
    SetLogText(L"  Testando DNS, Ping (ICMP), SMB (445) e RPC (135) em '" + host + L"'...\r\n");

    if (workerThread_.joinable()) workerThread_.join();
    workerThread_ = std::thread([this, host]() {
        auto* payload = new TaskCompletionPayload();
        ConnectivityResult res = PrinterFix::TestServerConnectivity(host);
        payload->logText = FormatConnectivity(res);
        payload->statusText = res.errorMessage.empty()
            ? L"Teste de conectividade concluido."
            : L"Falha no teste de conectividade.";
        PostMessageW(hwnd_, WM_APP_TASK_DONE, 0, reinterpret_cast<LPARAM>(payload));
    });
}

void MainWindow::ShowRebootModal() {
    static bool registered = false;
    const wchar_t* modalClass = L"PrinterFixerRebootModalClass";
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = RebootModalProc;
        wc.hInstance = hInstance_;
        wc.lpszClassName = modalClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        RegisterClassExW(&wc);
        registered = true;
    }

    RebootModalState state{};

    RECT parentRect{};
    GetWindowRect(hwnd_, &parentRect);
    const int modalW = 470;
    const int modalH = 266;
    int x = parentRect.left + ((parentRect.right - parentRect.left) - modalW) / 2;
    int y = parentRect.top + ((parentRect.bottom - parentRect.top) - modalH) / 2;

    EnableWindow(hwnd_, FALSE);
    HWND dlg = CreateWindowExW(
        WS_EX_TOPMOST,
        modalClass,
        L"Reinicio Necessario",
        WS_POPUP | WS_VISIBLE,
        x, y, modalW, modalH,
        hwnd_, nullptr, hInstance_, &state
    );

    SetFocus(dlg);
    MessageBeep(MB_ICONASTERISK);

    MSG msg{};
    while (!state.done && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);

    if (state.rebootRequested) {
        std::wstring rebootErr;
        if (!RebootComputerNow(rebootErr)) {
            statusText_ = L"Erro ao reiniciar: " + rebootErr;
            InvalidateRect(hwnd_, nullptr, FALSE);
            MessageBoxW(hwnd_, rebootErr.c_str(), L"Erro ao Reiniciar", MB_ICONERROR | MB_OK);
        } else {
            statusText_ = L"Reiniciando o Windows...";
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

void MainWindow::OpenRestoreDialog() {
    if (isBusy_.load()) return;

    auto backupDir = GetBackupDirectory();
    auto backups = RegistryHelper::GetAvailableBackups(backupDir);
    if (backups.empty()) {
        MessageBoxW(hwnd_,
            (L"Nenhum backup encontrado em:\n" + backupDir.wstring()).c_str(),
            L"Restaurar Backup", MB_ICONINFORMATION | MB_OK);
        return;
    }

    static bool registered = false;
    static HBRUSH dlgBrush = CreateSolidBrush(RGB(24, 24, 46));
    const wchar_t* dlgClass = L"PrinterFixerSmartRestoreDlgClass";
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = RestoreDlgProc;
        wc.hInstance = hInstance_;
        wc.lpszClassName = dlgClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = dlgBrush;
        RegisterClassExW(&wc);
        registered = true;
    }

    RestoreDialogState state;
    state.backups = &backups;
    state.fontUi = fontInput_;
    state.fontBold = fontInput_;
    state.brushBg = dlgBrush;

    RECT parentRect{};
    GetWindowRect(hwnd_, &parentRect);
    int dlgW = 492;
    int dlgH = 330;
    int x = parentRect.left + ((parentRect.right - parentRect.left) - dlgW) / 2;
    int y = parentRect.top + ((parentRect.bottom - parentRect.top) - dlgH) / 2;

    EnableWindow(hwnd_, FALSE);
    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, dlgClass, L"Restaurar Backup do Registro",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, dlgW, dlgH, hwnd_, nullptr, hInstance_, &state
    );

    MSG msg{};
    while (!state.done && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    EnableWindow(hwnd_, TRUE);
    SetForegroundWindow(hwnd_);

    if (state.selectedIndex >= 0 && state.selectedIndex < static_cast<int>(backups.size())) {
        const auto& chosen = backups[state.selectedIndex];
        std::wstring confirmMsg = L"Confirma a restauracao do Registro usando:\n\n" + chosen.fileName +
                                  L"\n\nO servico Spooler sera reiniciado apos a restauracao.";
        if (MessageBoxW(hwnd_, confirmMsg.c_str(), L"Confirmar Restauracao", MB_ICONQUESTION | MB_YESNO) == IDYES) {
            StartRestoreTask(chosen.fullPath);
        }
    }
}

void MainWindow::StartRestoreTask(const std::filesystem::path& backupFile) {
    if (isBusy_.load()) return;

    SetBusyState(true, L"Restaurando backup do Registro...");
    SetLogText(L"  Restaurando backup: " + backupFile.wstring() + L"...\r\n");

    if (workerThread_.joinable()) workerThread_.join();
    workerThread_ = std::thread([this, backupFile]() {
        auto* payload = new TaskCompletionPayload();
        std::wstring fatalErr;
        auto results = RegistryHelper::RestoreBackup(backupFile, fatalErr);

        if (!fatalErr.empty()) {
            payload->logText = L"  [ERRO] " + fatalErr + L"\r\n";
            payload->statusText = L"Falha ao restaurar backup.";
        } else {
            std::wostringstream oss;
            oss << L"==================================================================\r\n";
            oss << L"  RESULTADO DA RESTAURACAO\r\n";
            oss << L"==================================================================\r\n\r\n";
            oss << L"  Arquivo: " << backupFile.filename().wstring() << L"\r\n\r\n";

            for (const auto& item : results) {
                oss << (item.success ? L"  OK    " : L"  ERRO  ")
                    << item.target << L" -> " << item.message << L"\r\n";
            }

            oss << L"\r\n[REINICIANDO SPOOLER]\r\n";
            auto svcRes = PrinterFix::RepairServices({ L"Spooler" }, false);
            for (const auto& s : svcRes) {
                oss << (s.success ? L"  OK    " : L"  ERRO  ")
                    << s.target << L": " << s.message << L"\r\n";
            }
            oss << L"\r\n>> Reinicie o computador para aplicar completamente a restauracao.\r\n";

            payload->logText = oss.str();
            payload->statusText = L"Backup restaurado com sucesso.";
            payload->refreshDiagnosticsAfter = true;
        }

        PostMessageW(hwnd_, WM_APP_TASK_DONE, 0, reinterpret_cast<LPARAM>(payload));
    });
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateControls();
            return 0;

        case WM_SIZE: {
            int w = LOWORD(lParam);
            int h = HIWORD(lParam);
            ComputeLayout(w, h);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd_, &ps);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            PaintCanvas(hdc, rc.right - rc.left, rc.bottom - rc.top);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));

            if (!trackingMouse_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
                trackingMouse_ = true;
            }

            UiElement hit = HitTest(x, y);
            if (hit != hoveredElem_) {
                hoveredElem_ = hit;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT && hoveredElem_ != UiElement::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        }

        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hoveredElem_ != UiElement::None || pressedElem_ != UiElement::None) {
                hoveredElem_ = UiElement::None;
                pressedElem_ = UiElement::None;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            UiElement hit = HitTest(x, y);
            if (hit != UiElement::None) {
                pressedElem_ = hit;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (GetCapture() == hwnd_) {
                ReleaseCapture();
            }
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            UiElement hit = HitTest(x, y);
            UiElement wasPressed = pressedElem_;
            pressedElem_ = UiElement::None;
            InvalidateRect(hwnd_, nullptr, FALSE);

            if (wasPressed != UiElement::None && wasPressed == hit) {
                HandleCanvasClick(hit);
            }
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            if (ctrl == edtHost_) {
                SetTextColor(hdc, CLR_INPUT_TEXT);
                SetBkColor(hdc, CLR_INPUT_BG);
                return reinterpret_cast<LRESULT>(brushInput_);
            }
            break;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            if (ctrl == edtLog_) {
                SetTextColor(hdc, CLR_CONSOLE_TXT);
                SetBkColor(hdc, CLR_CONSOLE_BG);
                return reinterpret_cast<LRESULT>(brushConsole_);
            }
            break;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 860;
            mmi->ptMinTrackSize.y = 620;
            return 0;
        }

        case WM_APP_DIAG_DONE: {
            auto* payload = reinterpret_cast<DiagCompletionPayload*>(lParam);
            if (payload) {
                const auto& r = payload->report;
                int regOk = 0;
                for (const auto& c : r.registryChecks) {
                    if (c.status == L"OK") regOk++;
                }
                bool spoolerOk = false;
                for (const auto& s : r.serviceChecks) {
                    if (_wcsicmp(s.name.c_str(), L"Spooler") == 0 && s.isRunning) {
                        spoolerOk = true;
                    }
                }
                bool pubWarn = false;
                for (const auto& n : r.networkProfiles) {
                    if (n.isPublicWarning) pubWarn = true;
                }

                health_.hasData = true;
                health_.regOk = regOk;
                health_.regTotal = static_cast<int>(r.registryChecks.size());
                health_.spoolerRunning = spoolerOk;
                health_.firewallOk = (r.enabledFpsRules > 0);
                health_.publicNetworkWarn = pubWarn;

                // Calcula pontuacao de 0 a 100
                int totalPts = health_.regTotal + 3; // chaves + spooler + firewall + rede privada
                int earned = regOk + (spoolerOk ? 1 : 0) + (health_.firewallOk ? 1 : 0) + (pubWarn ? 0 : 1);
                health_.scorePercent = totalPts > 0 ? (earned * 100) / totalPts : 0;

                if (!payload->silentLog) {
                    SetLogText(FormatDiagnostics(r));
                }

                std::wstring st = L"Diagnostico atualizado: saude em " + std::to_wstring(health_.scorePercent) + L"%.";
                if (pubWarn) {
                    st += L" [ALERTA: Rede Publica detectada]";
                }
                SetBusyState(false, st);
                delete payload;
            } else {
                SetBusyState(false, L"Diagnostico concluido.");
            }
            return 0;
        }

        case WM_APP_TASK_DONE: {
            auto* payload = reinterpret_cast<TaskCompletionPayload*>(lParam);
            bool refresh = false;
            bool showReboot = false;
            if (payload) {
                SetLogText(payload->logText);
                SetBusyState(false, payload->statusText);
                refresh = payload->refreshDiagnosticsAfter;
                showReboot = payload->showRebootModal;
                delete payload;
            } else {
                SetBusyState(false, L"Concluido.");
            }
            if (showReboot) {
                ShowRebootModal();
            }
            if (refresh) {
                StartDiagnosticsTask(true);
            }
            return 0;
        }

        case WM_CLOSE:
            if (isBusy_.load()) {
                MessageBoxW(hwnd_, L"Aguarde a conclusao da operacao atual antes de fechar.",
                            L"Operacao em andamento", MB_ICONINFORMATION | MB_OK);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace PrinterFixer
