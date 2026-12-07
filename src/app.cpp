#include "common.h"
#include <algorithm>
using std::min;
using std::max;
#include <shellapi.h>
#include <shlobj.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>
#include <thread>
#include <sstream>
#include <functional>
#include <memory>
#include <unordered_map>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

static HWND mainWindow{}, urlEdit{}, nodeCombo{}, foldersEdit{}, suffixEdit{}, keywordEdit{};
static HWND btnRefresh{}, btnAddFolder{}, btnSave{}, btnInstall{}, btnRecover{}, btnLogs{}, btnRemove{};
static HFONT uiFont{}, fontTitle{}, fontSubtitle{}, fontSection{}, fontLabel{}, fontButton{}, fontBadge{};
static HBRUSH brushCanvas{}, brushCard{}, brushDisabledEdit{};
static HICON appIconBig{}, appIconSmall{}, trayIcon{};
static UINT trayMessage{}, taskbarCreatedMessage{};
static bool trayAdded{}, trayRunning{};
static fs::path profile;
static bool busy{};
static bool previewMode{};
static std::vector<HWND> actions;
static int currentDpi = 96;
static std::wstring statusText;
static std::wstring badgeText;
static int statusTone = 0; // 0=neutral, 1=green, 2=amber, 3=red

enum {ID_REFRESH=101, ID_ADD_FOLDER, ID_SAVE, ID_INSTALL, ID_REMOVE, ID_RECOVER, ID_LOGS,
      ID_TRAY_OPEN=201, ID_TRAY_RESTART, ID_TRAY_RESTORE, ID_TRAY_EXIT,
      WM_TASK_DONE = WM_APP + 1, WM_TRAY = WM_APP + 2};

enum class BtnKind { Primary, Success, Secondary, Tinted, Danger };

struct BtnMeta {
    BtnKind kind = BtnKind::Secondary;
    COLORREF parentBg = RGB(243, 246, 250);
    bool hovered = false;
};

static std::unordered_map<HWND, BtnMeta> buttonMeta;

struct UiLayout {
    RECT header{};
    RECT emblem{};
    RECT cardConn{};
    RECT urlBox{};
    RECT cardRules{};
    RECT foldersBox{};
    RECT suffixBox{};
    RECT keywordBox{};
    RECT noticeBar{};
    RECT statusBar{};
    int titleX{}, titleY{}, subY{};
    int connHeaderY{}, urlLabelY{}, nodeLabelY{};
    int rulesHeaderY{}, foldersLabelY{}, domainLabelY{};
    int suffixLabelX{}, keywordLabelX{};
};

static UiLayout layout{};

// Palette (Fluent Light)
static constexpr COLORREF kColCanvas      = RGB(243, 246, 250);
static constexpr COLORREF kColCard        = RGB(255, 255, 255);
static constexpr COLORREF kColCardBorder  = RGB(226, 232, 240);
static constexpr COLORREF kColDisabledBg  = RGB(248, 250, 252);
static constexpr COLORREF kColTextPrimary = RGB(15, 23, 42);
static constexpr COLORREF kColTextLabel   = RGB(51, 65, 85);
static constexpr COLORREF kColTextMuted   = RGB(100, 116, 139);
static constexpr COLORREF kColAccent      = RGB(37, 99, 235);

static int S(int v) { return MulDiv(v, currentDpi, 96); }

static Gdiplus::Color ToGdip(COLORREF c, BYTE a = 255) {
    return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

static void AddRoundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    if (d <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

static void DrawShieldGlyph(Gdiplus::Graphics& g, float x, float y, float size, bool withStatusDot, bool running) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    // Shield path
    Gdiplus::GraphicsPath shield;
    float cx = x + size * 0.5f;
    float top = y + size * 0.06f;
    float shoulderY = y + size * 0.21f;
    float midY = y + size * 0.55f;
    float bottom = y + size * 0.94f;
    float left = x + size * 0.13f;
    float right = x + size * 0.87f;

    Gdiplus::PointF pts[] = {
        {cx, top},
        {right, shoulderY},
        {right, midY},
        {cx, bottom},
        {left, midY},
        {left, shoulderY}
    };
    // Build smooth shield curve
    shield.StartFigure();
    shield.AddLine(pts[0], pts[1]);
    shield.AddBezier(pts[1], Gdiplus::PointF(right, y + size * 0.66f), Gdiplus::PointF(cx + size * 0.16f, y + size * 0.86f), pts[3]);
    shield.AddBezier(pts[3], Gdiplus::PointF(cx - size * 0.16f, y + size * 0.86f), Gdiplus::PointF(left, y + size * 0.66f), pts[5]);
    shield.AddLine(pts[5], pts[0]);
    shield.CloseFigure();

    Gdiplus::LinearGradientBrush grad(
        Gdiplus::PointF(x, top), Gdiplus::PointF(x, bottom),
        Gdiplus::Color(255, 59, 130, 246), Gdiplus::Color(255, 29, 78, 216));
    g.FillPath(&grad, &shield);

    Gdiplus::Pen rim(Gdiplus::Color(70, 255, 255, 255), max(1.0f, size * 0.035f));
    g.DrawPath(&rim, &shield);

    // Stylized folder icon inside shield
    float fw = size * 0.44f;
    float fh = size * 0.30f;
    float fx = cx - fw * 0.5f;
    float fy = y + size * 0.37f;
    float tabW = fw * 0.42f;
    float tabH = fh * 0.24f;
    Gdiplus::GraphicsPath folder;
    float r = max(1.0f, size * 0.045f);
    folder.StartFigure();
    folder.AddLine(fx + r, fy, fx + tabW - r, fy);
    folder.AddLine(fx + tabW, fy, fx + tabW + tabH * 0.6f, fy + tabH);
    folder.AddLine(fx + tabW + tabH * 0.6f, fy + tabH, fx + fw - r, fy + tabH);
    folder.AddArc(fx + fw - r * 2, fy + tabH, r * 2, r * 2, 270.0f, 90.0f);
    folder.AddArc(fx + fw - r * 2, fy + fh - r * 2, r * 2, r * 2, 0.0f, 90.0f);
    folder.AddArc(fx, fy + fh - r * 2, r * 2, r * 2, 90.0f, 90.0f);
    folder.AddArc(fx, fy, r * 2, r * 2, 180.0f, 90.0f);
    folder.CloseFigure();

    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(245, 255, 255, 255));
    g.FillPath(&whiteBrush, &folder);

    if (withStatusDot) {
        float dotD = size * 0.36f;
        float dx = x + size - dotD - size * 0.02f;
        float dy = y + size - dotD - size * 0.02f;
        Gdiplus::SolidBrush halo(Gdiplus::Color(255, 255, 255, 255));
        g.FillEllipse(&halo, dx - size * 0.05f, dy - size * 0.05f, dotD + size * 0.10f, dotD + size * 0.10f);
        Gdiplus::SolidBrush dotBrush(running ? Gdiplus::Color(255, 16, 185, 129) : Gdiplus::Color(255, 239, 68, 68));
        g.FillEllipse(&dotBrush, dx, dy, dotD, dotD);
    }
}

static HICON CreateShieldIcon(int size, bool withStatusDot, bool running) {
    Gdiplus::Bitmap bmp(size, size, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));
        DrawShieldGlyph(g, 0.0f, 0.0f, (float)size, withStatusDot, running);
    }
    HICON icon{};
    bmp.GetHICON(&icon);
    return icon;
}

static void DestroyFonts() {
    for (HFONT* f : {&uiFont, &fontTitle, &fontSubtitle, &fontSection, &fontLabel, &fontButton, &fontBadge}) {
        if (*f) { DeleteObject(*f); *f = nullptr; }
    }
}

static void CreateFonts(int dpi) {
    DestroyFonts();
    auto mk = [dpi](int pt, int weight) {
        return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    };
    uiFont       = mk(10, FW_NORMAL);
    fontTitle    = mk(16, FW_SEMIBOLD);
    fontSubtitle = mk(9,  FW_NORMAL);
    fontSection  = mk(10, FW_SEMIBOLD);
    fontLabel    = mk(9,  FW_SEMIBOLD);
    fontButton   = mk(9,  FW_SEMIBOLD);
    fontBadge    = mk(9,  FW_SEMIBOLD);
}

static void ApplyFontsToControls() {
    for (HWND h : {urlEdit, nodeCombo, foldersEdit, suffixEdit, keywordEdit}) {
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)uiFont, TRUE);
    }
    for (HWND h : {btnRefresh, btnAddFolder, btnSave, btnInstall, btnRecover, btnLogs, btnRemove}) {
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)fontButton, TRUE);
    }
    if (nodeCombo) {
        SendMessageW(nodeCombo, CB_SETITEMHEIGHT, (WPARAM)-1, S(28));
        SendMessageW(nodeCombo, CB_SETITEMHEIGHT, 0, S(24));
    }
}

static int MeasureSingleLineHeight(HWND hwnd, HFONT font) {
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return tm.tmHeight;
}

static void RefreshStatusBadge() {
    if (previewMode) {
        statusTone = 0;
        badgeText = L"界面预览";
        return;
    }
    if (busy) {
        statusTone = 2;
        badgeText = L"处理中…";
        return;
    }
    if (statusText.find(L"服务运行中") == 0 && statusText.find(L"TUN 已建立") != std::wstring::npos) {
        statusTone = 1;
        badgeText = L"运行中 · TUN 已就绪";
    } else if (statusText.find(L"等待 TUN") != std::wstring::npos || statusText.find(L"正在启动") != std::wstring::npos) {
        statusTone = 2;
        badgeText = L"启动中 · 等待 TUN";
    } else if (statusText.find(L"服务已停止") == 0) {
        statusTone = 3;
        badgeText = L"已停止 · 保护保留";
    } else {
        statusTone = 0;
        badgeText = L"未安装服务";
    }
}

static void SetStatusDisplay(const std::wstring& text) {
    statusText = text;
    RefreshStatusBadge();
    if (mainWindow) {
        InvalidateRect(mainWindow, &layout.header, FALSE);
        InvalidateRect(mainWindow, &layout.statusBar, FALSE);
    }
}

static void UpdateLayout(int clientW, int clientH) {
    int M = S(20);
    int P = S(18);
    int cardW = max(S(400), clientW - M * 2);

    // Header
    int headerH = S(56);
    layout.header = {M, S(12), M + cardW, S(12) + headerH};
    int emblemSize = S(38);
    layout.emblem = {M, S(21), M + emblemSize, S(21) + emblemSize};
    layout.titleX = layout.emblem.right + S(12);
    layout.titleY = S(15);
    layout.subY   = S(43);

    // Card 1: Subscription & Node
    int card1Top = layout.header.bottom + S(10);
    int card1H = S(178);
    layout.cardConn = {M, card1Top, M + cardW, card1Top + card1H};
    layout.connHeaderY = card1Top + S(14);
    layout.urlLabelY   = card1Top + S(44);

    int innerX = layout.cardConn.left + P;
    int innerW = cardW - P * 2;
    int refreshBtnW = S(108);
    int gap = S(10);
    int inputH = S(34);
    int urlBoxY = card1Top + S(67);
    layout.urlBox = {innerX, urlBoxY, innerX + innerW - refreshBtnW - gap, urlBoxY + inputH};

    layout.nodeLabelY = card1Top + S(111);
    int nodeY = card1Top + S(134);

    // Footer from bottom
    int bottomM = S(16);
    int statusH = S(38);
    layout.statusBar = {M, clientH - bottomM - statusH, M + cardW, clientH - bottomM};

    int actionH = S(38);
    int actionY = layout.statusBar.top - S(12) - actionH;

    int noticeH = S(36);
    layout.noticeBar = {M, actionY - S(12) - noticeH, M + cardW, actionY - S(12)};

    // Card 2: Routing Rules
    int card2Top = layout.cardConn.bottom + S(14);
    int card2Bottom = max<int>(card2Top + S(210), (int)layout.noticeBar.top - S(12));
    layout.cardRules = {M, card2Top, M + cardW, card2Bottom};
    layout.rulesHeaderY = card2Top + S(14);
    layout.foldersLabelY = card2Top + S(47);

    int foldersBoxTop = card2Top + S(76);
    int rulesBottomInner = card2Bottom - P;
    int midBlockH = S(30); // gap + label row between folders and domain row
    int totalEditH = max(S(110), rulesBottomInner - foldersBoxTop - midBlockH);
    int foldersH = max(S(64), (totalEditH * 54) / 100);
    int domainsH = max(S(56), totalEditH - foldersH);

    layout.foldersBox = {innerX, foldersBoxTop, innerX + innerW, foldersBoxTop + foldersH};
    layout.domainLabelY = layout.foldersBox.bottom + S(10);
    int domainBoxTop = layout.foldersBox.bottom + midBlockH;

    int colGap = S(14);
    int colW = (innerW - colGap) / 2;
    layout.suffixLabelX  = innerX;
    layout.keywordLabelX = innerX + colW + colGap;
    layout.suffixBox  = {innerX, domainBoxTop, innerX + colW, domainBoxTop + domainsH};
    layout.keywordBox = {innerX + colW + colGap, domainBoxTop, innerX + innerW, domainBoxTop + domainsH};

    if (!urlEdit) return;

    int singleTextH = MeasureSingleLineHeight(urlEdit, uiFont);
    int urlPadX = S(10);
    int urlInnerY = layout.urlBox.top + max(S(4), (inputH - singleTextH) / 2);
    int urlInnerH = min(inputH - S(6), singleTextH + S(2));

    int multiPadX = S(9);
    int multiPadY = S(7);

    int addBtnW = S(126);
    int addBtnH = S(28);
    int addBtnX = innerX + innerW - addBtnW;
    int addBtnY = card2Top + S(41);

    int wSave = S(118), wInstall = S(118), wRecover = S(102), wLogs = S(124), wRemove = S(176);
    int btnGap = S(10);
    // Shrink gently if window is very narrow
    int neededW = wSave + wInstall + wRecover + wLogs + wRemove + btnGap * 5;
    if (neededW > cardW) {
        double ratio = (double)(cardW - btnGap * 5) / (double)(wSave + wInstall + wRecover + wLogs + wRemove);
        wSave    = (int)(wSave * ratio);
        wInstall = (int)(wInstall * ratio);
        wRecover = (int)(wRecover * ratio);
        wLogs    = (int)(wLogs * ratio);
        wRemove  = (int)(wRemove * ratio);
    }

    HDWP hdwp = BeginDeferWindowPos(12);
    auto move = [&](HWND h, int x, int y, int w, int hgt) {
        if (!h) return;
        if (hdwp) hdwp = DeferWindowPos(hdwp, h, nullptr, x, y, max(1, w), max(1, hgt), SWP_NOZORDER | SWP_NOACTIVATE);
        else MoveWindow(h, x, y, max(1, w), max(1, hgt), TRUE);
    };

    move(urlEdit, layout.urlBox.left + urlPadX, urlInnerY,
         (layout.urlBox.right - layout.urlBox.left) - urlPadX * 2, urlInnerH);
    move(btnRefresh, layout.urlBox.right + gap, urlBoxY, refreshBtnW, inputH);
    move(nodeCombo, innerX, nodeY, innerW, S(260));
    move(btnAddFolder, addBtnX, addBtnY, addBtnW, addBtnH);

    move(foldersEdit, layout.foldersBox.left + multiPadX, layout.foldersBox.top + multiPadY,
         (layout.foldersBox.right - layout.foldersBox.left) - multiPadX * 2,
         (layout.foldersBox.bottom - layout.foldersBox.top) - multiPadY * 2);
    move(suffixEdit, layout.suffixBox.left + multiPadX, layout.suffixBox.top + multiPadY,
         (layout.suffixBox.right - layout.suffixBox.left) - multiPadX * 2,
         (layout.suffixBox.bottom - layout.suffixBox.top) - multiPadY * 2);
    move(keywordEdit, layout.keywordBox.left + multiPadX, layout.keywordBox.top + multiPadY,
         (layout.keywordBox.right - layout.keywordBox.left) - multiPadX * 2,
         (layout.keywordBox.bottom - layout.keywordBox.top) - multiPadY * 2);

    int bx = M;
    move(btnSave,    bx, actionY, wSave,    actionH); bx += wSave + btnGap;
    move(btnInstall, bx, actionY, wInstall, actionH); bx += wInstall + btnGap;
    move(btnRecover, bx, actionY, wRecover, actionH); bx += wRecover + btnGap;
    move(btnLogs,    bx, actionY, wLogs,    actionH);
    move(btnRemove,  M + cardW - wRemove, actionY, wRemove, actionH);

    if (hdwp) EndDeferWindowPos(hdwp);
    InvalidateRect(mainWindow, nullptr, FALSE);
}

static LRESULT CALLBACK ButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    auto it = buttonMeta.find(hwnd);
    switch (msg) {
    case WM_MOUSEMOVE:
        if (it != buttonMeta.end() && !it->second.hovered) {
            it->second.hovered = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (it != buttonMeta.end() && it->second.hovered) {
            it->second.hovered = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SETCURSOR:
        if (IsWindowEnabled(hwnd)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, ButtonSubclassProc, 1);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void DrawOwnerButton(const DRAWITEMSTRUCT* dis) {
    HWND hwnd = dis->hwndItem;
    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    BtnMeta meta{};
    if (auto it = buttonMeta.find(hwnd); it != buttonMeta.end()) meta = it->second;

    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool focused  = (dis->itemState & ODS_FOCUS) != 0 && (dis->itemState & ODS_NOFOCUSRECT) == 0;
    bool hovered  = meta.hovered && !disabled;

    COLORREF fill{}, border{}, text{};
    switch (meta.kind) {
    case BtnKind::Primary:
        if (disabled)     { fill = RGB(219, 234, 254); border = RGB(191, 219, 254); text = RGB(59, 130, 246); }
        else if (pressed) { fill = RGB(30, 64, 175);   border = RGB(30, 64, 175);   text = RGB(255, 255, 255); }
        else if (hovered) { fill = RGB(29, 78, 216);   border = RGB(29, 78, 216);   text = RGB(255, 255, 255); }
        else              { fill = RGB(37, 99, 235);   border = RGB(37, 99, 235);   text = RGB(255, 255, 255); }
        break;
    case BtnKind::Success:
        if (disabled)     { fill = RGB(209, 250, 229); border = RGB(167, 243, 208); text = RGB(16, 155, 110); }
        else if (pressed) { fill = RGB(6, 95, 70);     border = RGB(6, 95, 70);     text = RGB(255, 255, 255); }
        else if (hovered) { fill = RGB(4, 120, 87);    border = RGB(4, 120, 87);    text = RGB(255, 255, 255); }
        else              { fill = RGB(5, 150, 105);   border = RGB(5, 150, 105);   text = RGB(255, 255, 255); }
        break;
    case BtnKind::Tinted:
        if (disabled)     { fill = RGB(241, 245, 249); border = RGB(226, 232, 240); text = RGB(148, 163, 184); }
        else if (pressed) { fill = RGB(191, 219, 254); border = RGB(147, 197, 253); text = RGB(30, 64, 175); }
        else if (hovered) { fill = RGB(219, 234, 254); border = RGB(147, 197, 253); text = RGB(29, 78, 216); }
        else              { fill = RGB(239, 246, 255); border = RGB(191, 219, 254); text = RGB(29, 78, 216); }
        break;
    case BtnKind::Danger:
        if (disabled)     { fill = RGB(254, 242, 242); border = RGB(254, 202, 202); text = RGB(248, 113, 113); }
        else if (pressed) { fill = RGB(185, 28, 28);   border = RGB(185, 28, 28);   text = RGB(255, 255, 255); }
        else if (hovered) { fill = RGB(220, 38, 38);   border = RGB(220, 38, 38);   text = RGB(255, 255, 255); }
        else              { fill = RGB(254, 242, 242); border = RGB(252, 165, 165); text = RGB(220, 38, 38); }
        break;
    case BtnKind::Secondary:
    default:
        if (disabled)     { fill = RGB(248, 250, 252); border = RGB(226, 232, 240); text = RGB(148, 163, 184); }
        else if (pressed) { fill = RGB(241, 245, 249); border = RGB(148, 163, 184); text = RGB(15, 23, 42); }
        else if (hovered) { fill = RGB(248, 250, 252); border = RGB(148, 163, 184); text = RGB(15, 23, 42); }
        else              { fill = RGB(255, 255, 255); border = RGB(203, 213, 225); text = RGB(30, 41, 59); }
        break;
    }

    HDC mem = CreateCompatibleDC(dis->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    HBRUSH bgBrush = CreateSolidBrush(meta.parentBg);
    RECT local{0, 0, w, h};
    FillRect(mem, &local, bgBrush);
    DeleteObject(bgBrush);

    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        float radius = (float)S(7);
        Gdiplus::GraphicsPath path;
        AddRoundedRect(path, 0.5f, 0.5f, (float)w - 1.5f, (float)h - 1.5f, radius);

        Gdiplus::SolidBrush fillBrush(ToGdip(fill));
        g.FillPath(&fillBrush, &path);

        Gdiplus::Pen borderPen(ToGdip(border), 1.0f);
        g.DrawPath(&borderPen, &path);

        if (focused && !disabled) {
            Gdiplus::GraphicsPath focusPath;
            AddRoundedRect(focusPath, 2.0f, 2.0f, (float)w - 4.5f, (float)h - 4.5f, max(2.0f, radius - 1.5f));
            Gdiplus::Pen focusPen(Gdiplus::Color(150, 37, 99, 235), 1.5f);
            g.DrawPath(&focusPen, &focusPath);
        }
    }

    int len = GetWindowTextLengthW(hwnd);
    std::wstring caption(len + 1, L'\0');
    GetWindowTextW(hwnd, caption.data(), len + 1);
    caption.resize(len);

    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, text);
    HGDIOBJ oldFont = SelectObject(mem, fontButton);
    if (pressed) OffsetRect(&local, 0, 1);
    DrawTextW(mem, caption.c_str(), (int)caption.size(), &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(mem, oldFont);

    BitBlt(dis->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

static void DrawCard(Gdiplus::Graphics& g, const RECT& r) {
    float x = (float)r.left;
    float y = (float)r.top;
    float w = (float)(r.right - r.left);
    float h = (float)(r.bottom - r.top);
    float rad = (float)S(11);

    // Subtle soft drop shadow
    Gdiplus::GraphicsPath shadow;
    AddRoundedRect(shadow, x, y + (float)S(2), w, h, rad);
    Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(14, 15, 23, 42));
    g.FillPath(&shadowBrush, &shadow);

    // Card surface + border
    Gdiplus::GraphicsPath card;
    AddRoundedRect(card, x, y, w - 1.0f, h - 1.0f, rad);
    Gdiplus::SolidBrush fill(ToGdip(kColCard));
    g.FillPath(&fill, &card);
    Gdiplus::Pen pen(ToGdip(kColCardBorder), 1.0f);
    g.DrawPath(&pen, &card);
}

static void DrawInputFrame(Gdiplus::Graphics& g, const RECT& r, HWND editHwnd) {
    bool focused = (editHwnd && GetFocus() == editHwnd);
    bool enabled = (editHwnd && IsWindowEnabled(editHwnd));
    float x = (float)r.left;
    float y = (float)r.top;
    float w = (float)(r.right - r.left);
    float h = (float)(r.bottom - r.top);
    float rad = (float)S(7);

    if (focused && enabled) {
        Gdiplus::GraphicsPath halo;
        AddRoundedRect(halo, x - 2.0f, y - 2.0f, w + 3.0f, h + 3.0f, rad + 1.5f);
        Gdiplus::Pen haloPen(Gdiplus::Color(42, 37, 99, 235), 2.5f);
        g.DrawPath(&haloPen, &halo);
    }

    Gdiplus::GraphicsPath box;
    AddRoundedRect(box, x, y, w - 1.0f, h - 1.0f, rad);
    Gdiplus::SolidBrush bg(ToGdip(enabled ? kColCard : kColDisabledBg));
    g.FillPath(&bg, &box);

    Gdiplus::Pen border(
        focused && enabled ? ToGdip(kColAccent) : ToGdip(enabled ? RGB(203, 213, 225) : RGB(226, 232, 240)),
        focused && enabled ? 1.5f : 1.0f);
    g.DrawPath(&border, &box);
}

static void DrawTextAt(HDC dc, HFONT font, COLORREF color, int x, int y, const std::wstring& text, int maxW = 0) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    if (maxW > 0) {
        RECT r{x, y, x + maxW, y + S(32)};
        DrawTextW(dc, text.c_str(), (int)text.size(), &r, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else {
        TextOutW(dc, x, y, text.c_str(), (int)text.size());
    }
    SelectObject(dc, old);
}

static void DrawLabelWithHint(HDC dc, int x, int y, const std::wstring& label, const std::wstring& hint, int maxW) {
    HGDIOBJ old = SelectObject(dc, fontLabel);
    SIZE sz{};
    GetTextExtentPoint32W(dc, label.c_str(), (int)label.size(), &sz);
    SetTextColor(dc, kColTextLabel);
    TextOutW(dc, x, y, label.c_str(), (int)label.size());

    int hintX = x + sz.cx + S(8);
    int remW = maxW - (hintX - x);
    if (!hint.empty() && remW > S(30)) {
        SelectObject(dc, fontSubtitle);
        SetTextColor(dc, kColTextMuted);
        RECT r{hintX, y + S(1), hintX + remW, y + S(24)};
        DrawTextW(dc, hint.c_str(), (int)hint.size(), &r, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(dc, old);
}

static void DrawSectionTitle(HDC dc, Gdiplus::Graphics& g, int x, int y, const std::wstring& title) {
    Gdiplus::GraphicsPath pill;
    AddRoundedRect(pill, (float)x, (float)(y + S(2)), (float)S(4), (float)S(15), (float)S(2));
    Gdiplus::SolidBrush accent(ToGdip(kColAccent));
    g.FillPath(&accent, &pill);
    DrawTextAt(dc, fontSection, kColTextPrimary, x + S(11), y, title);
}

static void GetStatusColors(int tone, COLORREF& fill, COLORREF& border, COLORREF& dot, COLORREF& text) {
    switch (tone) {
    case 1: // green
        fill = RGB(236, 253, 245); border = RGB(167, 243, 208); dot = RGB(16, 185, 129); text = RGB(6, 95, 70); break;
    case 2: // amber
        fill = RGB(255, 251, 235); border = RGB(253, 230, 138); dot = RGB(245, 158, 11); text = RGB(146, 64, 14); break;
    case 3: // red
        fill = RGB(254, 242, 242); border = RGB(254, 202, 202); dot = RGB(239, 68, 68);  text = RGB(153, 27, 27); break;
    default: // neutral
        fill = RGB(241, 245, 249); border = RGB(203, 213, 225); dot = RGB(100, 116, 139); text = RGB(71, 85, 105); break;
    }
}

static void PaintMainWindow(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client{};
    GetClientRect(hwnd, &client);
    int w = client.right - client.left;
    int h = client.bottom - client.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    FillRect(mem, &client, brushCanvas);
    SetBkMode(mem, TRANSPARENT);

    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        // Header vector emblem
        DrawShieldGlyph(g, (float)layout.emblem.left, (float)layout.emblem.top,
                        (float)(layout.emblem.right - layout.emblem.left), false, false);

        // Header title & subtitle
        DrawTextAt(mem, fontTitle, kColTextPrimary, layout.titleX, layout.titleY, L"FolderProxy");
        DrawTextAt(mem, fontSubtitle, kColTextMuted, layout.titleX, layout.subY,
                   L"目录递归分流 · 域名规则 · 后台自启 · 严格断网保护",
                   max<int>(S(160), (int)(layout.header.right - layout.titleX) - S(190)));

        // Top-right status pill badge
        COLORREF bFill{}, bBorder{}, bDot{}, bText{};
        GetStatusColors(statusTone, bFill, bBorder, bDot, bText);
        HGDIOBJ oldF = SelectObject(mem, fontBadge);
        SIZE bsz{};
        GetTextExtentPoint32W(mem, badgeText.c_str(), (int)badgeText.size(), &bsz);
        SelectObject(mem, oldF);

        int pillH = S(30);
        int pillW = bsz.cx + S(38);
        int pillX = layout.header.right - pillW;
        int pillY = layout.header.top + (layout.header.bottom - layout.header.top - pillH) / 2;

        Gdiplus::GraphicsPath pill;
        AddRoundedRect(pill, (float)pillX, (float)pillY, (float)pillW - 1.0f, (float)pillH - 1.0f, (float)pillH * 0.5f);
        Gdiplus::SolidBrush pillFill(ToGdip(bFill));
        g.FillPath(&pillFill, &pill);
        Gdiplus::Pen pillBorder(ToGdip(bBorder), 1.0f);
        g.DrawPath(&pillBorder, &pill);

        float dotD = (float)S(8);
        float dotX = (float)(pillX + S(13));
        float dotY = (float)pillY + ((float)pillH - dotD) * 0.5f;
        Gdiplus::SolidBrush dotHalo(ToGdip(bDot, 55));
        g.FillEllipse(&dotHalo, dotX - 2.0f, dotY - 2.0f, dotD + 4.0f, dotD + 4.0f);
        Gdiplus::SolidBrush dotBrush(ToGdip(bDot));
        g.FillEllipse(&dotBrush, dotX, dotY, dotD, dotD);

        RECT pillTextRc{pillX + S(27), pillY, pillX + pillW - S(10), pillY + pillH};
        HGDIOBJ oldBF = SelectObject(mem, fontBadge);
        SetTextColor(mem, bText);
        DrawTextW(mem, badgeText.c_str(), (int)badgeText.size(), &pillTextRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, oldBF);

        // Card 1: Subscription & Node
        DrawCard(g, layout.cardConn);
        int c1X = layout.cardConn.left + S(18);
        int c1W = (layout.cardConn.right - layout.cardConn.left) - S(36);
        DrawSectionTitle(mem, g, c1X, layout.connHeaderY, L"订阅与代理节点");
        DrawLabelWithHint(mem, c1X, layout.urlLabelY, L"Clash / Mihomo 订阅", L"本地 DPAPI 加密保存", c1W);
        DrawInputFrame(g, layout.urlBox, urlEdit);
        DrawLabelWithHint(mem, c1X, layout.nodeLabelY, L"固定代理节点", L"连接失败不会自动切换为直连", c1W);

        // Card 2: Routing Rules
        DrawCard(g, layout.cardRules);
        int c2X = layout.cardRules.left + S(18);
        int c2W = (layout.cardRules.right - layout.cardRules.left) - S(36);
        DrawSectionTitle(mem, g, c2X, layout.rulesHeaderY, L"分流代理规则");
        DrawLabelWithHint(mem, c2X, layout.foldersLabelY, L"强制代理的文件夹", L"每行一个完整路径，包含所有子目录", c2W - S(140));
        DrawInputFrame(g, layout.foldersBox, foldersEdit);

        int colW = layout.suffixBox.right - layout.suffixBox.left;
        DrawLabelWithHint(mem, layout.suffixLabelX, layout.domainLabelY, L"域名后缀", L"每行一个，如 anthropic.com", colW);
        DrawLabelWithHint(mem, layout.keywordLabelX, layout.domainLabelY, L"域名关键词", L"每行一个，如 claude", colW);
        DrawInputFrame(g, layout.suffixBox, suffixEdit);
        DrawInputFrame(g, layout.keywordBox, keywordEdit);

        // Notice info strip
        {
            float nx = (float)layout.noticeBar.left;
            float ny = (float)layout.noticeBar.top;
            float nw = (float)(layout.noticeBar.right - layout.noticeBar.left);
            float nh = (float)(layout.noticeBar.bottom - layout.noticeBar.top);
            Gdiplus::GraphicsPath np;
            AddRoundedRect(np, nx, ny, nw - 1.0f, nh - 1.0f, (float)S(8));
            Gdiplus::SolidBrush nf(Gdiplus::Color(255, 239, 246, 255));
            g.FillPath(&nf, &np);
            Gdiplus::Pen nb(Gdiplus::Color(255, 219, 234, 254), 1.0f);
            g.DrawPath(&nb, &np);

            // Crisp info circle icon
            float id = (float)S(16);
            float ix = nx + (float)S(13);
            float iy = ny + (nh - id) * 0.5f;
            Gdiplus::SolidBrush ib(ToGdip(kColAccent));
            g.FillEllipse(&ib, ix, iy, id, id);
            Gdiplus::SolidBrush iw(Gdiplus::Color(255, 255, 255, 255));
            float cx = ix + id * 0.5f;
            g.FillEllipse(&iw, cx - id * 0.09f, iy + id * 0.22f, id * 0.18f, id * 0.18f);
            g.FillRectangle(&iw, cx - id * 0.08f, iy + id * 0.46f, id * 0.16f, id * 0.34f);

            RECT nText{layout.noticeBar.left + S(38), layout.noticeBar.top, layout.noticeBar.right - S(12), layout.noticeBar.bottom};
            HGDIOBJ oldNF = SelectObject(mem, fontSubtitle);
            SetTextColor(mem, RGB(30, 64, 175));
            std::wstring notice = L"未命中规则的流量由内核直连；内核不可用时整机暂停外网。关闭窗口后服务继续运行。";
            DrawTextW(mem, notice.c_str(), (int)notice.size(), &nText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldNF);
        }

        // Bottom Status Bar
        {
            float sx = (float)layout.statusBar.left;
            float sy = (float)layout.statusBar.top;
            float sw = (float)(layout.statusBar.right - layout.statusBar.left);
            float sh = (float)(layout.statusBar.bottom - layout.statusBar.top);
            Gdiplus::GraphicsPath sp;
            AddRoundedRect(sp, sx, sy, sw - 1.0f, sh - 1.0f, (float)S(9));
            Gdiplus::SolidBrush sf(ToGdip(kColCard));
            g.FillPath(&sf, &sp);
            Gdiplus::Pen sb(ToGdip(kColCardBorder), 1.0f);
            g.DrawPath(&sb, &sp);

            float d = (float)S(8);
            float dx = sx + (float)S(15);
            float dy = sy + (sh - d) * 0.5f;
            Gdiplus::SolidBrush dHalo(ToGdip(bDot, 55));
            g.FillEllipse(&dHalo, dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f);
            Gdiplus::SolidBrush dFill(ToGdip(bDot));
            g.FillEllipse(&dFill, dx, dy, d, d);

            RECT stText{layout.statusBar.left + S(33), layout.statusBar.top, layout.statusBar.right - S(14), layout.statusBar.bottom};
            HGDIOBJ oldSF = SelectObject(mem, fontSubtitle);
            SetTextColor(mem, kColTextLabel);
            DrawTextW(mem, statusText.c_str(), (int)statusText.size(), &stText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldSF);
        }
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static std::wstring Text(HWND control) {
    int n = GetWindowTextLengthW(control); std::wstring s(n + 1, L'\0');
    GetWindowTextW(control, s.data(), n + 1); s.resize(n); return s;
}
static std::vector<std::string> Lines(HWND control) {
    std::wistringstream in(Text(control)); std::wstring line; std::vector<std::string> out;
    while (std::getline(in, line)) {
        auto a = line.find_first_not_of(L" \t\r\n"); if (a == std::wstring::npos) continue;
        auto b = line.find_last_not_of(L" \t\r\n"); out.push_back(Utf8(line.substr(a, b - a + 1)));
    }
    return out;
}
static std::wstring Join(const std::vector<std::string>& lines) {
    std::wstring out; for (const auto& line : lines) { if (!out.empty()) out += L"\r\n"; out += Wide(line); } return out;
}
static HWND MakeEdit(HINSTANCE instance, DWORD style) {
    HWND hwnd = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | style,
        0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)uiFont, TRUE);
    SetWindowTheme(hwnd, L"Explorer", nullptr);
    return hwnd;
}
static HWND MakeButton(HINSTANCE instance, const wchar_t* caption, int id, BtnKind kind, COLORREF parentBg) {
    HWND hwnd = CreateWindowExW(0, L"BUTTON", caption, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)id, instance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)fontButton, TRUE);
    buttonMeta[hwnd] = BtnMeta{kind, parentBg, false};
    SetWindowSubclass(hwnd, ButtonSubclassProc, 1, 0);
    return hwnd;
}
static void LoadNodes(const std::string& selected) {
    SendMessageW(nodeCombo, CB_RESETCONTENT, 0, 0);
    if (!fs::exists(profile / L"subscription.dat")) return;
    int choose = 0, i = 0;
    for (const auto& name : NodeNames(ReadSecret(profile / L"subscription.dat"))) {
        auto w = Wide(name); SendMessageW(nodeCombo, CB_ADDSTRING, 0, (LPARAM)w.c_str());
        if (name == selected) choose = i; ++i;
    }
    SendMessageW(nodeCombo, CB_SETCURSEL, choose, 0);
}
static Settings Gather() {
    Settings s; s.subscription = Utf8(Text(urlEdit)); s.selected = Utf8(Text(nodeCombo));
    s.folders = Lines(foldersEdit); s.suffixes = Lines(suffixEdit); s.keywords = Lines(keywordEdit); return s;
}
static bool Installed() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, ServiceName, SERVICE_QUERY_STATUS);
    if (svc) CloseServiceHandle(svc); CloseServiceHandle(scm); return svc != nullptr;
}
static void Fill() {
    auto s = ReadSettings(profile);
    SetWindowTextW(urlEdit, Wide(s.subscription).c_str());
    SetWindowTextW(foldersEdit, Join(s.folders).c_str());
    SetWindowTextW(suffixEdit, Join(s.suffixes).c_str());
    SetWindowTextW(keywordEdit, Join(s.keywords).c_str());
    LoadNodes(s.selected);
}
static void State() {
    auto s = ServiceState();
    try { s += GuardPresent() ? L" · 持久保护已登记" : L" · 未启用系统保护"; }
    catch (...) { s += L" · 无法查询过滤规则"; }
    SetStatusDisplay(s);
}
static HICON MakeTrayIcon(bool running) {
    return CreateShieldIcon(32, true, running);
}
static void UpdateTray() {
    auto state = ServiceState();
    bool running = state.find(L"服务运行中") == 0 && TunLuid() != 0;
    if (trayIcon && trayRunning != running) { DestroyIcon(trayIcon); trayIcon = nullptr; }
    trayRunning = running;
    if (!trayIcon) trayIcon = MakeTrayIcon(running);
    NOTIFYICONDATAW data{sizeof(data)}; data.hWnd = mainWindow; data.uID = 1;
    data.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE; data.uCallbackMessage = WM_TRAY; data.hIcon = trayIcon;
    auto tip = std::wstring(L"FolderProxy · ") + state;
    wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
    if (trayAdded) Shell_NotifyIconW(NIM_MODIFY, &data);
    else if (Shell_NotifyIconW(NIM_ADD, &data)) { trayAdded = true; data.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &data); }
}
static void RemoveTray() {
    if (trayAdded) { NOTIFYICONDATAW data{sizeof(data)}; data.hWnd = mainWindow; data.uID = 1; Shell_NotifyIconW(NIM_DELETE, &data); trayAdded = false; }
    if (trayIcon) { DestroyIcon(trayIcon); trayIcon = nullptr; }
}
static void TrayMenu() {
    HMENU menu = CreatePopupMenu(); if (!menu) return;
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"打开设置");
    AppendMenuW(menu, MF_STRING | (busy ? MF_GRAYED : 0), ID_TRAY_RESTART, L"重启代理服务");
    AppendMenuW(menu, MF_STRING | (busy ? MF_GRAYED : 0), ID_TRAY_RESTORE, L"恢复联网并卸载服务…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出界面（服务继续运行）");
    POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(mainWindow);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, mainWindow, nullptr);
    DestroyMenu(menu);
}
static void Task(std::function<std::wstring()> work) {
    if (busy) return; busy = true;
    for (HWND h : actions) EnableWindow(h, FALSE);
    SetStatusDisplay(L"处理中，请稍候……");
    InvalidateRect(mainWindow, nullptr, FALSE);
    std::thread([work] {
        auto message = std::make_unique<std::wstring>();
        try { *message = work(); }
        catch (const std::exception& e) { *message = L"操作失败：" + Wide(e.what()); }
        PostMessageW(mainWindow, WM_TASK_DONE, 0, (LPARAM)message.release());
    }).detach();
}
static void Save(const Settings& s, bool refresh) {
    auto body = refresh ? Download(Wide(s.subscription)) : ReadSecret(profile / L"subscription.dat");
    auto chosen = s;
    auto names = NodeNames(body);
    if (chosen.selected.empty()) chosen.selected = names.front();
    if (std::find(names.begin(), names.end(), chosen.selected) == names.end())
        throw std::runtime_error("The selected node is missing from this subscription; keep the old profile and select a new node explicitly");
    auto config = MakeConfig(chosen, body);
    ValidateConfig(profile, config);
    SaveSettings(profile, chosen);
    WriteSecret(profile / L"subscription.dat", body);
    WriteFile(profile / L"config.yaml", config);
    if (Installed()) RestartService();
}
static void AddFolder() {
    IFileDialog* dlg{};
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr)) return;
    DWORD flags{}; dlg->GetOptions(&flags);
    dlg->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"选择要递归强制代理的文件夹");
    if (SUCCEEDED(dlg->Show(mainWindow))) {
        IShellItem* item{}; dlg->GetResult(&item); PWSTR name{};
        if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            auto value = Text(foldersEdit); if (!value.empty()) value += L"\r\n"; value += name;
            SetWindowTextW(foldersEdit, value.c_str()); CoTaskMemFree(name);
        }
        if (item) item->Release();
    }
    dlg->Release();
}
static bool IsEditControl(HWND h) {
    return h && (h == urlEdit || h == foldersEdit || h == suffixEdit || h == keywordEdit);
}
static void InvalidateInputBox(HWND edit) {
    RECT r{};
    if (edit == urlEdit) r = layout.urlBox;
    else if (edit == foldersEdit) r = layout.foldersBox;
    else if (edit == suffixEdit) r = layout.suffixBox;
    else if (edit == keywordEdit) r = layout.keywordBox;
    else return;
    InflateRect(&r, S(4), S(4));
    InvalidateRect(mainWindow, &r, FALSE);
}
static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbarCreatedMessage && msg == taskbarCreatedMessage) {
        trayAdded = false;
        if (!previewMode) UpdateTray();
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintMainWindow(hwnd);
        return 0;
    case WM_DRAWITEM:
        if (lp && ((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) {
            DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, kColTextPrimary);
        SetBkColor((HDC)wp, kColCard);
        return (LRESULT)brushCard;
    case WM_CTLCOLORSTATIC:
        if (IsEditControl((HWND)lp)) {
            SetTextColor((HDC)wp, kColTextMuted);
            SetBkColor((HDC)wp, kColDisabledBg);
            return (LRESULT)brushDisabledEdit;
        }
        SetBkColor((HDC)wp, kColCanvas);
        return (LRESULT)brushCanvas;
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lp;
        RECT rc{0, 0, S(760), S(620)};
        AdjustWindowRectExForDpi(&rc, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE,
                                 (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), (UINT)currentDpi);
        mmi->ptMinTrackSize.x = rc.right - rc.left;
        mmi->ptMinTrackSize.y = rc.bottom - rc.top;
        return 0;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) UpdateLayout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_DPICHANGED: {
        currentDpi = HIWORD(wp);
        CreateFonts(currentDpi);
        ApplyFontsToControls();
        auto* suggested = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        RECT rc{}; GetClientRect(hwnd, &rc);
        UpdateLayout(rc.right - rc.left, rc.bottom - rc.top);
        return 0;
    }
    case WM_TIMER: if (!busy) { State(); UpdateTray(); } return 0;
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) TrayMenu();
        else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) { ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); }
        return 0;
    case WM_DESTROY: KillTimer(hwnd, 1); RemoveTray(); PostQuitMessage(0); return 0;
    case WM_TASK_DONE: {
        std::unique_ptr<std::wstring> result((std::wstring*)lp);
        busy = false; for (HWND h : actions) EnableWindow(h, TRUE);
        try { Fill(); } catch (...) {}
        State();
        InvalidateRect(hwnd, nullptr, FALSE);
        MessageBoxW(hwnd, result->c_str(), L"FolderProxy", MB_OK | MB_ICONINFORMATION); return 0;
    }
    case WM_COMMAND:
        if ((HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) && IsEditControl((HWND)lp)) {
            InvalidateInputBox((HWND)lp);
            return 0;
        }
        if (busy) return 0;
        try {
            switch (LOWORD(wp)) {
            case ID_ADD_FOLDER: AddFolder(); break;
            case ID_REFRESH: {
                auto s = Gather();
                Task([s] { Save(s, true); return L"订阅已更新，规则已校验并保存。"; }); break;
            }
            case ID_SAVE: {
                auto s = Gather();
                Task([s] { Save(s, false); return L"配置已保存。已安装时，后台服务会自动重启应用配置。"; }); break;
            }
            case ID_INSTALL: {
                if (MessageBoxW(hwnd, L"即将安装开机自动启动服务并启用严格外网保护。\n\n代理内核停止、崩溃或未就绪时，整机外网都会暂停；关闭此窗口不影响服务。\n\n需要恢复普通联网时，使用“解除保护并卸载服务”。现在启用？",
                    L"安装并启用", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
                auto s = Gather();
                Task([s] {
                    Save(s, false); InstallService(profile); profile = DataDir();
                    return L"服务与持久/启动期过滤规则已安装。\n请按 README 完成节点失效、内核退出及重启验收后，再依赖该保护。";
                }); break;
            }
            case ID_REMOVE: {
                if (MessageBoxW(hwnd, L"这会停止后台代理、删除本程序的系统过滤规则并恢复普通直连。确定继续？",
                    L"解除保护并卸载服务", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
                Task([] { RemoveService(); return L"本程序的服务及过滤规则已移除，普通直连已恢复。配置和程序文件已保留。"; }); break;
            }
            case ID_RECOVER: Task([] { RestartService(); return L"已请求重启服务，持久保护全程保留。"; }); break;
            case ID_LOGS: ShellExecuteW(hwnd, L"open", profile.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
            case ID_TRAY_OPEN: ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); break;
            case ID_TRAY_RESTART: Task([] { RestartService(); return L"已请求重启服务，持久保护全程保留。"; }); break;
            case ID_TRAY_RESTORE:
                if (MessageBoxW(hwnd, L"这会停止后台代理、删除本程序的系统过滤规则并恢复普通直连。确定继续？",
                    L"恢复联网并卸载服务", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
                    Task([] { RemoveService(); return L"本程序的服务及过滤规则已移除，普通直连已恢复。"; });
                break;
            case ID_TRAY_EXIT: DestroyWindow(hwnd); break;
            }
        } catch (const std::exception& e) { MessageBoxW(hwnd, Wide(e.what()).c_str(), L"FolderProxy", MB_OK | MB_ICONERROR); }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
int Gui(HINSTANCE instance, const fs::path& preview) {
    previewMode = !preview.empty();
    if (!previewMode && !IsAdmin()) {
        auto file = ExeDir() / L"FolderProxy.exe";
        auto result = (INT_PTR)ShellExecuteW(nullptr, L"runas", file.c_str(), nullptr, ExeDir().c_str(), SW_SHOWNORMAL);
        if (result <= 32) throw std::runtime_error("Administrator launch was cancelled; no network changes were made");
        return 0;
    }
    if (previewMode) profile = preview;
    else if (Installed() || fs::exists(DataDir() / L"settings.dat")) profile = DataDir();
    else {
        PWSTR local{}; Check(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local), "LocalAppData");
        profile = fs::path(local) / L"FolderProxy" / L"staging"; CoTaskMemFree(local);
    }
    if (previewMode) fs::create_directories(profile);
    else SecureDirectory(profile);
    if (!fs::exists(profile / L"settings.dat") && fs::exists(ExeDir() / L"bootstrap.dat")) {
        auto seed = YAML::Load(ReadSecret(ExeDir() / L"bootstrap.dat"));
        auto body = seed["body"].as<std::string>(); Settings s;
        s.subscription = seed["url"].as<std::string>(); s.selected = NodeNames(body).front();
        SaveSettings(profile, s); WriteSecret(profile / L"subscription.dat", body);
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    }
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    ULONG_PTR gdipToken{};
    Gdiplus::GdiplusStartupInput gdipInput;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    brushCanvas       = CreateSolidBrush(kColCanvas);
    brushCard         = CreateSolidBrush(kColCard);
    brushDisabledEdit = CreateSolidBrush(kColDisabledBg);

    currentDpi = (int)GetDpiForSystem();
    CreateFonts(currentDpi);
    appIconBig   = CreateShieldIcon(48, false, false);
    appIconSmall = CreateShieldIcon(20, false, false);

    WNDCLASSEXW cls{sizeof(cls)};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = instance;
    cls.lpszClassName = L"FolderProxySettings";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = brushCanvas;
    cls.hIcon = appIconBig;
    cls.hIconSm = appIconSmall;
    RegisterClassExW(&cls);

    DWORD winStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rect{0, 0, S(880), S(740)};
    AdjustWindowRectExForDpi(&rect, winStyle, FALSE, 0, (UINT)currentDpi);
    int winW = rect.right - rect.left;
    int winH = rect.bottom - rect.top;

    // Clamp & center on primary work area
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int maxW = max<int>(S(640), (int)(workArea.right - workArea.left) - S(32));
    int maxH = max<int>(S(540), (int)(workArea.bottom - workArea.top) - S(32));
    winW = min(winW, maxW);
    winH = min(winH, maxH);
    int posX = workArea.left + max<int>(0, (int)((workArea.right - workArea.left) - winW) / 2);
    int posY = workArea.top  + max<int>(0, (int)((workArea.bottom - workArea.top) - winH) / 2);

    mainWindow = CreateWindowExW(0, cls.lpszClassName, L"FolderProxy · 目录代理", winStyle,
        posX, posY, winW, winH, nullptr, nullptr, instance, nullptr);

    // Match actual monitor DPI after creation
    currentDpi = (int)GetDpiForWindow(mainWindow);
    CreateFonts(currentDpi);

    // Windows 11 DWM visual styling (light titlebar matching canvas + rounded corners)
    BOOL darkMode = FALSE;
    DwmSetWindowAttribute(mainWindow, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    COLORREF captionColor = kColCanvas;
    DwmSetWindowAttribute(mainWindow, DWMWA_CAPTION_COLOR, &captionColor, sizeof(captionColor));
    COLORREF titleTextColor = kColTextPrimary;
    DwmSetWindowAttribute(mainWindow, DWMWA_TEXT_COLOR, &titleTextColor, sizeof(titleTextColor));
    DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(mainWindow, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    SendMessageW(mainWindow, WM_SETICON, ICON_BIG, (LPARAM)appIconBig);
    SendMessageW(mainWindow, WM_SETICON, ICON_SMALL, (LPARAM)appIconSmall);

    trayMessage = WM_TRAY; taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    urlEdit      = MakeEdit(instance, ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP);
    btnRefresh   = MakeButton(instance, L"更新订阅", ID_REFRESH, BtnKind::Tinted, kColCard);
    nodeCombo    = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                   0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SetWindowTheme(nodeCombo, L"Explorer", nullptr);
    btnAddFolder = MakeButton(instance, L"+ 选择文件夹…", ID_ADD_FOLDER, BtnKind::Tinted, kColCard);
    foldersEdit  = MakeEdit(instance, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP);
    suffixEdit   = MakeEdit(instance, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP);
    keywordEdit  = MakeEdit(instance, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP);

    btnSave    = MakeButton(instance, L"保存并应用", ID_SAVE, BtnKind::Primary, kColCanvas);
    btnInstall = MakeButton(instance, L"安装并启用", ID_INSTALL, BtnKind::Success, kColCanvas);
    btnRecover = MakeButton(instance, L"重启服务", ID_RECOVER, BtnKind::Secondary, kColCanvas);
    btnLogs    = MakeButton(instance, L"打开数据目录", ID_LOGS, BtnKind::Secondary, kColCanvas);
    btnRemove  = MakeButton(instance, L"解除保护并卸载服务", ID_REMOVE, BtnKind::Danger, kColCanvas);

    actions = {btnRefresh, btnAddFolder, btnSave, btnInstall, btnRecover, btnLogs, btnRemove,
               urlEdit, foldersEdit, suffixEdit, keywordEdit, nodeCombo};

    ApplyFontsToControls();
    SendMessageW(urlEdit, EM_SETLIMITTEXT, 16384, 0);
    for (HWND edit : {foldersEdit, suffixEdit, keywordEdit}) SendMessageW(edit, EM_SETLIMITTEXT, 131072, 0);

    RECT client{}; GetClientRect(mainWindow, &client);
    UpdateLayout(client.right - client.left, client.bottom - client.top);

    Fill(); State();
    if (previewMode) {
        for (HWND h : actions) EnableWindow(h, FALSE);
        SetWindowTextW(mainWindow, L"FolderProxy · 界面预览（不会修改系统）");
        SetStatusDisplay(L"界面预览 · 服务与网络规则均未安装");
    } else {
        SetTimer(mainWindow, 1, 2000, nullptr);
        UpdateTray();
    }
    ShowWindow(mainWindow, SW_SHOW); UpdateWindow(mainWindow);
    MSG message{}; while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(mainWindow, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    buttonMeta.clear();
    DestroyFonts();
    if (appIconBig) { DestroyIcon(appIconBig); appIconBig = nullptr; }
    if (appIconSmall) { DestroyIcon(appIconSmall); appIconSmall = nullptr; }
    if (brushCanvas) { DeleteObject(brushCanvas); brushCanvas = nullptr; }
    if (brushCard) { DeleteObject(brushCard); brushCard = nullptr; }
    if (brushDisabledEdit) { DeleteObject(brushDisabledEdit); brushDisabledEdit = nullptr; }
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    return 0;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int count{}; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
    try {
        if (count > 1 && wcscmp(argv[1], L"--service") == 0) RunService();
        else if (count > 1 && wcscmp(argv[1], L"--recover") == 0) {
            if (!IsAdmin()) {
                auto result = (INT_PTR)ShellExecuteW(nullptr,L"runas",(ExeDir()/L"FolderProxy.exe").c_str(),L"--recover",nullptr,SW_SHOWNORMAL);
                if (result<=32) throw std::runtime_error("Recovery elevation cancelled");
            } else {
                if (MessageBoxW(nullptr,L"解除 FolderProxy 的外网保护并卸载服务，恢复普通直连？",L"恢复联网",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES) {
                    RemoveService(); MessageBoxW(nullptr,L"服务及过滤规则已移除。",L"恢复联网",MB_OK);
                }
            }
        }
        else if (count == 3 && wcscmp(argv[1],L"--preview")==0) {
            int result=Gui(instance,fs::path(argv[2]));LocalFree(argv);return result;
        }
        else if (count == 3 && wcscmp(argv[1],L"--diagnose")==0) WriteFile(fs::path(argv[2]),GuardReport());
        else if (count == 3 && wcscmp(argv[1],L"--self-test")==0) {
            SelfTest(); WriteFile(fs::path(argv[2]),"PASS: folder boundaries/case/subfolders; rule order; UDP reject fallback; invalid nodes/paths/domains; subscription isolation.\n");
        }
        else if (count == 3 && wcscmp(argv[1],L"--compile-profile")==0) CompileProfile(fs::path(argv[2]),false);
        else if (count == 5 && wcscmp(argv[1],L"--config-from-files")==0) {
            auto settingsNode = YAML::Load(ReadFile(fs::path(argv[2])));
            Settings s; s.selected=settingsNode["selected"].as<std::string>();
            if(settingsNode["folders"])s.folders=settingsNode["folders"].as<std::vector<std::string>>();
            if(settingsNode["suffixes"])s.suffixes=settingsNode["suffixes"].as<std::vector<std::string>>();
            if(settingsNode["keywords"])s.keywords=settingsNode["keywords"].as<std::vector<std::string>>();
            WriteFile(fs::path(argv[4]),MakeConfig(s,ReadFile(fs::path(argv[3]))));
        }
        else if (count > 1) throw std::runtime_error("Unknown command line option");
        else { int result = Gui(instance); LocalFree(argv); return result; }
        LocalFree(argv); return 0;
    } catch (const std::exception& e) {
        if(count==1 || (count>1 && (wcscmp(argv[1],L"--recover")==0))) MessageBoxW(nullptr,Wide(e.what()).c_str(),L"FolderProxy",MB_OK|MB_ICONERROR);
        else {
            auto log=ExeDir().parent_path()/L".codex"/L"logs"/L"cli-error.log";
            try{WriteFile(log,e.what());}catch(...){}
        }
        LocalFree(argv); return 1;
    }
}
