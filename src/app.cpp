#include "common.h"
#include "ui_style.h"
#include "log_view.h"
#include <shellapi.h>
#include <shlobj.h>
#include <thread>
#include <sstream>
#include <functional>
#include <memory>
#include <unordered_map>

static HWND mainWindow{}, nodeCombo{}, defaultActionCombo{}, connectionLogCheck{}, ipv6Check{}, sourceList{};
static HWND btnRefresh{}, btnSources{}, btnSave{}, btnInstall{}, btnRecover{}, btnLogs{}, btnRemove{};
static HWND btnFakeIp{}, btnLan{};
static LanLink lanLink;
static HWND policyList{}, btnPolicyAdd{}, btnPolicyEdit{}, btnPolicyDelete{}, btnPolicyUp{}, btnPolicyDown{};
static HWND logList{}, logSearchEdit{}, logFilterCombo{}, btnLogPause{}, btnLogRefresh{}, btnLogClear{}, btnLogOpen{};
static ui::FontSet fonts{};
static HBRUSH brushCanvas{}, brushCard{}, brushDisabledEdit{};
static HICON appIconBig{}, appIconSmall{}, trayIcon{};
static UINT trayMessage{}, taskbarCreatedMessage{};
static bool trayAdded{}, trayRunning{};
static fs::path profile;
static bool busy{};
static bool previewMode{};
static bool policyDragging{};
static int policyDragIndex{-1};
static std::vector<Settings::Policy> policies;
static std::vector<Settings::Source> sources;
static std::vector<std::string> fakeIpExclusions;
static std::string legacySubscription;
static std::string defaultAction{"direct"};
static std::unordered_map<HWND, std::vector<std::string>> nodeChoices;
static std::vector<HWND> actions;
static int currentDpi = 96;
static int activeTab = 0;   // 0=分流策略, 1=订阅与节点, 2=服务与保护, 3=连接日志
static int hoveredNav = -1; // -1=none, 0..3=nav items, 4=status card
static bool trackingMouse = false;
static std::wstring statusText;
static std::wstring badgeText;
static std::wstring sourceSummaryText;
static int statusTone = 0; // 0=neutral, 1=green, 2=amber, 3=red
static std::vector<logview::Entry> allLogEntries;
static std::vector<size_t> filteredLogIdx;
static logview::FileStamp lastLogStamp{};
static fs::path lastLogPath;
static std::unordered_map<std::wstring, ULONGLONG> logViewOffsets;
static bool logPaused = false;
static bool logFileExists = false;
static const wchar_t* ActionLabel(const std::string& action);
static void RefreshLogs(bool force);
static void ApplyLogFilter();
static HANDLE guiInstance{};
static constexpr wchar_t SettingsClass[] = L"FolderProxySettings";

enum {ID_REFRESH=101, ID_ADD_FOLDER, ID_SAVE, ID_INSTALL, ID_REMOVE, ID_RECOVER, ID_LOGS, ID_SOURCES,
      ID_POLICY_ADD=301, ID_POLICY_EDIT, ID_POLICY_DELETE, ID_POLICY_UP, ID_POLICY_DOWN,
      ID_POLICY_EDITOR_SAVE=401, ID_POLICY_EDITOR_CANCEL, ID_POLICY_EDITOR_PICK,
      ID_IPV6_TOGGLE=501, ID_FAKE_IP, ID_LAN_LINK,
      ID_LOG_SEARCH=601, ID_LOG_FILTER, ID_LOG_PAUSE, ID_LOG_REFRESH, ID_LOG_CLEAR, ID_LOG_OPEN,
      ID_LOG_CLEAR_VIEW=610, ID_LOG_SHOW_ALL, ID_LOG_CLEAR_DISK,
      ID_LOG_DETAIL_COPY=620, ID_LOG_DETAIL_CLOSE,
      ID_TRAY_OPEN=201, ID_TRAY_RESTART, ID_TRAY_RESTORE, ID_TRAY_EXIT,
      WM_TASK_DONE = WM_APP + 1, WM_TRAY = WM_APP + 2, WM_SHOW_SETTINGS = WM_APP + 3};

struct MainLayout {
    RECT sidebar{};
    RECT emblem{};
    RECT navRect[4]{};
    RECT sideStatusCard{};
    RECT content{};
    RECT pageHeader{};
    // Tab 0: Policies
    RECT cardPolicies{};
    RECT policyFrame{};
    RECT fallbackBar{};
    // Tab 1: Sources & Default Node
    RECT cardSources{};
    RECT sourceFrame{};
    RECT cardDefaultNode{};
    // Tab 2: Service & Protection
    RECT cardStatus{};
    RECT cardOptions{};
    RECT optionRow[2]{};
    RECT cardService{};
    RECT serviceRow[4]{};
    // Tab 3: Connection Logs
    RECT cardLogs{};
    RECT logSearchFrame{};
    RECT logFrame{};
};

static MainLayout layout{};

static int S(int v) { return ui::Scale(v, currentDpi); }

static void ApplyFontsToControls() {
    for (HWND h : {nodeCombo, defaultActionCombo, policyList, sourceList, logList, logSearchEdit, logFilterCombo}) {
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)fonts.body, TRUE);
    }
    for (HWND h : {btnRefresh, btnSources, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
                   btnSave, btnInstall, btnRecover, btnLogs, btnRemove, btnFakeIp, btnLan, btnLogPause, btnLogRefresh, btnLogClear, btnLogOpen}) {
        if (h) ui::UpdateButtonStyle(h, fonts.button, currentDpi);
    }
    for (HWND h : {connectionLogCheck, ipv6Check}) {
        if (h) ui::UpdateToggleStyle(h, fonts.subtitle, currentDpi);
    }
    if (nodeCombo) {
        SendMessageW(nodeCombo, CB_SETITEMHEIGHT, (WPARAM)-1, S(28));
        SendMessageW(nodeCombo, CB_SETITEMHEIGHT, 0, S(24));
    }
    for (HWND cb : {defaultActionCombo, logFilterCombo}) {
        if (cb) {
            SendMessageW(cb, CB_SETITEMHEIGHT, (WPARAM)-1, S(26));
            SendMessageW(cb, CB_SETITEMHEIGHT, 0, S(24));
        }
    }
    if (policyList) ui::SetListViewRowHeight(policyList, S(34));
    if (sourceList) ui::SetListViewRowHeight(sourceList, S(32));
    if (logList)    ui::SetListViewRowHeight(logList,    S(32));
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
        badgeText = L"运行中 · TUN 就绪";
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
        InvalidateRect(mainWindow, &layout.sideStatusCard, FALSE);
        if (activeTab == 2) InvalidateRect(mainWindow, &layout.cardStatus, FALSE);
    }
}

static void UpdateTabVisibility() {
    auto show = [](std::initializer_list<HWND> list, bool vis) {
        for (HWND h : list) if (h) ShowWindow(h, vis ? SW_SHOW : SW_HIDE);
    };
    show({policyList, defaultActionCombo, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown}, activeTab == 0);
    show({sourceList, btnSources, btnRefresh, nodeCombo}, activeTab == 1);
    show({btnInstall, btnRecover, btnLogs, btnRemove, btnFakeIp, btnLan, connectionLogCheck, ipv6Check}, activeTab == 2);
    show({logList, logSearchEdit, logFilterCombo, btnLogPause, btnLogRefresh, btnLogClear, btnLogOpen}, activeTab == 3);
}

static void ResizePolicyColumns() {
    if (!policyList) return;
    RECT rc{}; GetClientRect(policyList, &rc);
    int totalW = max(S(420), (int)(rc.right - rc.left) - S(4));
    int wIdx    = S(44);
    int wName   = S(132);
    int wAction = S(72);
    int wNode   = S(156);
    int wCond   = max(S(140), totalW - wIdx - wName - wAction - wNode);
    ListView_SetColumnWidth(policyList, 0, wIdx);
    ListView_SetColumnWidth(policyList, 1, wName);
    ListView_SetColumnWidth(policyList, 2, wAction);
    ListView_SetColumnWidth(policyList, 3, wNode);
    ListView_SetColumnWidth(policyList, 4, wCond);
}

static void ResizeSourceColumns() {
    if (!sourceList) return;
    RECT rc{}; GetClientRect(sourceList, &rc);
    int totalW = max(S(380), (int)(rc.right - rc.left) - S(4));
    int wName = S(148);
    int wKind = S(96);
    int wCnt  = S(72);
    int wLoc  = max(S(140), totalW - wName - wKind - wCnt);
    ListView_SetColumnWidth(sourceList, 0, wName);
    ListView_SetColumnWidth(sourceList, 1, wKind);
    ListView_SetColumnWidth(sourceList, 2, wCnt);
    ListView_SetColumnWidth(sourceList, 3, wLoc);
}

static void ResizeLogColumns() {
    if (!logList) return;
    RECT rc{}; GetClientRect(logList, &rc);
    int totalW = max(S(460), (int)(rc.right - rc.left) - S(4));
    int wTime  = S(74);
    int wProto = S(58);
    int rem    = max(S(300), totalW - wTime - wProto);
    int wTarget = (rem * 38) / 100;
    int wRule   = (rem * 30) / 100;
    int wOut    = max(S(110), rem - wTarget - wRule);
    ListView_SetColumnWidth(logList, 0, wTime);
    ListView_SetColumnWidth(logList, 1, wProto);
    ListView_SetColumnWidth(logList, 2, wTarget);
    ListView_SetColumnWidth(logList, 3, wRule);
    ListView_SetColumnWidth(logList, 4, wOut);
}

static void UpdateLayout(int clientW, int clientH) {
    int sideW = S(196);
    layout.sidebar = {0, 0, sideW, clientH};
    int emblemSz = S(32);
    layout.emblem = {S(18), S(20), S(18) + emblemSz, S(20) + emblemSz};

    int navX = S(12), navW = sideW - S(24), navH = S(40), navY = S(78), navGap = S(6);
    for (int i = 0; i < 4; ++i) {
        layout.navRect[i] = {navX, navY + i * (navH + navGap), navX + navW, navY + i * (navH + navGap) + navH};
    }

    int saveH = S(38);
    int saveY = clientH - S(18) - saveH;
    int statusCardH = S(54);
    layout.sideStatusCard = {navX, saveY - S(10) - statusCardH, navX + navW, saveY - S(10)};

    int M = S(22);
    layout.content = {sideW, 0, clientW, clientH};
    int contentX = sideW + M;
    int contentW = max(S(460), clientW - sideW - M * 2);
    layout.pageHeader = {contentX, S(18), contentX + contentW, S(72)};

    int bodyTop = layout.pageHeader.bottom + S(12);
    int bodyBottom = clientH - S(20);
    int P = S(18);

    // Tab 0: Policies
    layout.cardPolicies = {contentX, bodyTop, contentX + contentW, bodyBottom};
    int tbH = S(32);
    int tbY = layout.cardPolicies.top + S(15);
    layout.fallbackBar = {contentX + P, layout.cardPolicies.bottom - S(54), contentX + contentW - P, layout.cardPolicies.bottom - S(8)};
    layout.policyFrame = {contentX + P, tbY + tbH + S(12), contentX + contentW - P, layout.fallbackBar.top - S(10)};

    // Tab 1: Sources & Default Node
    int cardNodeH = S(116);
    int cardGap = S(12);
    layout.cardDefaultNode = {contentX, bodyBottom - cardNodeH, contentX + contentW, bodyBottom};
    layout.cardSources = {contentX, bodyTop, contentX + contentW, max<int>(bodyTop + S(160), layout.cardDefaultNode.top - cardGap)};
    layout.sourceFrame = {contentX + P, layout.cardSources.top + S(54), contentX + contentW - P, layout.cardSources.bottom - P};

    // Tab 2: Service & Protection (3 cards: Status + Options + Service Actions)
    int cardStatusH = S(106);
    layout.cardStatus = {contentX, bodyTop, contentX + contentW, bodyTop + cardStatusH};

    int cardOptTop = layout.cardStatus.bottom + cardGap;
    int cardOptH = S(132);
    layout.cardOptions = {contentX, cardOptTop, contentX + contentW, cardOptTop + cardOptH};
    int optInnerTop = layout.cardOptions.top + S(42);
    int optRowH = (layout.cardOptions.bottom - S(8) - optInnerTop) / 2;
    for (int i = 0; i < 2; ++i) {
        int ry = optInnerTop + i * optRowH;
        layout.optionRow[i] = {contentX + P, ry, contentX + contentW - P, ry + optRowH};
    }

    int cardSvcTop = layout.cardOptions.bottom + cardGap;
    int cardSvcH = S(254);
    layout.cardService = {contentX, cardSvcTop, contentX + contentW, min<int>(bodyBottom, cardSvcTop + cardSvcH)};
    int innerSvcTop = layout.cardService.top + S(42);
    int innerSvcH = max(S(168), (int)(layout.cardService.bottom - S(8)) - innerSvcTop);
    int actualRowH = innerSvcH / 4;
    for (int i = 0; i < 4; ++i) {
        int ry = innerSvcTop + i * actualRowH;
        layout.serviceRow[i] = {contentX + P, ry, contentX + contentW - P, ry + actualRowH};
    }

    // Tab 3: Connection Logs
    layout.cardLogs = {contentX, bodyTop, contentX + contentW, bodyBottom};
    int logTbY = layout.cardLogs.top + S(15);
    int logTbH = S(32);
    int wOpen = S(74), wClear = S(58), wRef = S(54), wPause = S(56), wFilter = S(130), lGap = S(6);
    int rightToolsW = wFilter + wPause + wRef + wClear + wOpen + lGap * 5;
    layout.logSearchFrame = {contentX + P, logTbY, max<int>(contentX + P + S(110), contentX + contentW - P - rightToolsW), logTbY + logTbH};
    layout.logFrame = {contentX + P, logTbY + logTbH + S(12), contentX + contentW - P, layout.cardLogs.bottom - P};

    if (!btnSave) return;

    HDWP hdwp = BeginDeferWindowPos(26);
    auto move = [&](HWND h, int x, int y, int w, int hgt) {
        if (!h) return;
        if (hdwp) hdwp = DeferWindowPos(hdwp, h, nullptr, x, y, max(1, w), max(1, hgt), SWP_NOZORDER | SWP_NOACTIVATE);
        else MoveWindow(h, x, y, max(1, w), max(1, hgt), TRUE);
    };

    // Sidebar pinned Save button
    move(btnSave, navX, saveY, navW, saveH);

    // Tab 0 controls
    int px = contentX + P;
    int wAdd = S(92), wBtn = S(64), btnGap = S(8);
    move(btnPolicyAdd,    px, tbY, wAdd, tbH); px += wAdd + btnGap;
    move(btnPolicyEdit,   px, tbY, wBtn, tbH); px += wBtn + btnGap;
    move(btnPolicyUp,     px, tbY, wBtn, tbH); px += wBtn + btnGap;
    move(btnPolicyDown,   px, tbY, wBtn, tbH);
    move(btnPolicyDelete, contentX + contentW - P - wBtn, tbY, wBtn, tbH);
    int fbComboW = S(168);
    int fbComboY = layout.fallbackBar.top + ((layout.fallbackBar.bottom - layout.fallbackBar.top) - S(32)) / 2;
    move(defaultActionCombo, layout.fallbackBar.right - fbComboW, fbComboY, fbComboW, S(260));
    move(policyList, layout.policyFrame.left + S(2), layout.policyFrame.top + S(2),
         (layout.policyFrame.right - layout.policyFrame.left) - S(4),
         (layout.policyFrame.bottom - layout.policyFrame.top) - S(4));

    // Tab 1 controls
    int srcBtnW = S(92), srcBtnH = S(30);
    int srcBtnY = layout.cardSources.top + S(13);
    move(btnRefresh, contentX + contentW - P - srcBtnW, srcBtnY, srcBtnW, srcBtnH);
    move(btnSources, contentX + contentW - P - srcBtnW * 2 - S(8), srcBtnY, srcBtnW, srcBtnH);
    move(sourceList, layout.sourceFrame.left + S(2), layout.sourceFrame.top + S(2),
         (layout.sourceFrame.right - layout.sourceFrame.left) - S(4),
         (layout.sourceFrame.bottom - layout.sourceFrame.top) - S(4));
    move(nodeCombo, contentX + P, layout.cardDefaultNode.top + S(66), contentW - P * 2, S(260));

    // Tab 2 controls
    int togW = S(104), togH = S(28);
    auto placeOptToggle = [&](int idx, HWND tog) {
        RECT r = layout.optionRow[idx];
        int ty = r.top + ((r.bottom - r.top) - togH) / 2;
        move(tog, r.right - togW, ty, togW, togH);
    };
    placeOptToggle(0, connectionLogCheck);
    placeOptToggle(1, ipv6Check);
    move(btnLan, layout.cardOptions.right - P - S(268), layout.cardOptions.top + S(8), S(116), S(28));
    move(btnFakeIp, layout.cardOptions.right - P - S(144), layout.cardOptions.top + S(8), S(144), S(28));

    int svcBtnW = S(138), svcBtnH = S(32);
    int dangerBtnW = S(168);
    auto placeRowBtn = [&](int idx, HWND btn, int bw) {
        RECT r = layout.serviceRow[idx];
        int by = r.top + ((r.bottom - r.top) - svcBtnH) / 2;
        move(btn, r.right - bw, by, bw, svcBtnH);
    };
    placeRowBtn(0, btnInstall, svcBtnW);
    placeRowBtn(1, btnRecover, svcBtnW);
    placeRowBtn(2, btnLogs,    svcBtnW);
    placeRowBtn(3, btnRemove,  dangerBtnW);

    // Tab 3 controls
    int singleH = ui::MeasureSingleLineHeight(mainWindow, fonts.body);
    int searchInnerY = layout.logSearchFrame.top + max(S(4), (logTbH - singleH) / 2);
    move(logSearchEdit, layout.logSearchFrame.left + S(10), searchInnerY,
         (layout.logSearchFrame.right - layout.logSearchFrame.left) - S(20), singleH + S(2));
    int lx = layout.logSearchFrame.right + lGap;
    move(logFilterCombo, lx, logTbY, wFilter, S(240)); lx += wFilter + lGap;
    move(btnLogPause,    lx, logTbY, wPause,  logTbH); lx += wPause  + lGap;
    move(btnLogRefresh,  lx, logTbY, wRef,    logTbH); lx += wRef    + lGap;
    move(btnLogClear,    lx, logTbY, wClear,  logTbH); lx += wClear  + lGap;
    move(btnLogOpen,     lx, logTbY, wOpen,   logTbH);
    move(logList, layout.logFrame.left + S(2), layout.logFrame.top + S(2),
         (layout.logFrame.right - layout.logFrame.left) - S(4),
         (layout.logFrame.bottom - layout.logFrame.top) - S(4));

    if (hdwp) EndDeferWindowPos(hdwp);
    ResizePolicyColumns();
    ResizeSourceColumns();
    ResizeLogColumns();
    InvalidateRect(mainWindow, nullptr, FALSE);
}

static void SelectTab(int tab) {
    if (tab < 0 || tab > 3 || tab == activeTab) return;
    activeTab = tab;
    UpdateTabVisibility();
    RECT rc{}; GetClientRect(mainWindow, &rc);
    UpdateLayout(rc.right - rc.left, rc.bottom - rc.top);
    if (activeTab == 3) RefreshLogs(true);
}

static void DrawNavIcon(Gdiplus::Graphics& g, int index, float x, float y, float sz, COLORREF col) {
    Gdiplus::Pen pen(ui::ToGdip(col), max(1.4f, sz * 0.11f));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush brush(ui::ToGdip(col));

    if (index == 0) {
        // Routing / sliders icon
        float ys[3] = {y + sz * 0.22f, y + sz * 0.50f, y + sz * 0.78f};
        float dots[3] = {x + sz * 0.34f, x + sz * 0.68f, x + sz * 0.44f};
        for (int i = 0; i < 3; ++i) {
            g.DrawLine(&pen, x + sz * 0.10f, ys[i], x + sz * 0.90f, ys[i]);
            g.FillEllipse(&brush, dots[i] - sz * 0.11f, ys[i] - sz * 0.11f, sz * 0.22f, sz * 0.22f);
        }
    } else if (index == 1) {
        // Globe / subscription icon
        float pad = sz * 0.10f;
        float d = sz - pad * 2.0f;
        g.DrawEllipse(&pen, x + pad, y + pad, d, d);
        g.DrawEllipse(&pen, x + sz * 0.30f, y + pad, sz * 0.40f, d);
        g.DrawLine(&pen, x + pad, y + sz * 0.50f, x + sz - pad, y + sz * 0.50f);
    } else if (index == 2) {
        // Shield check icon
        float cx = x + sz * 0.50f;
        Gdiplus::GraphicsPath sp;
        sp.StartFigure();
        sp.AddLine(cx, y + sz * 0.10f, x + sz * 0.86f, y + sz * 0.24f);
        sp.AddBezier(Gdiplus::PointF(x + sz * 0.86f, y + sz * 0.24f),
                     Gdiplus::PointF(x + sz * 0.86f, y + sz * 0.64f),
                     Gdiplus::PointF(cx + sz * 0.14f, y + sz * 0.84f),
                     Gdiplus::PointF(cx, y + sz * 0.92f));
        sp.AddBezier(Gdiplus::PointF(cx, y + sz * 0.92f),
                     Gdiplus::PointF(cx - sz * 0.14f, y + sz * 0.84f),
                     Gdiplus::PointF(x + sz * 0.14f, y + sz * 0.64f),
                     Gdiplus::PointF(x + sz * 0.14f, y + sz * 0.24f));
        sp.CloseFigure();
        g.DrawPath(&pen, &sp);
        g.DrawLine(&pen, x + sz * 0.33f, y + sz * 0.51f, x + sz * 0.46f, y + sz * 0.64f);
        g.DrawLine(&pen, x + sz * 0.46f, y + sz * 0.64f, x + sz * 0.68f, y + sz * 0.40f);
    } else {
        // Connection log / document lines icon
        Gdiplus::GraphicsPath doc;
        ui::AddRoundedRect(doc, x + sz * 0.14f, y + sz * 0.10f, sz * 0.72f, sz * 0.80f, sz * 0.14f);
        g.DrawPath(&pen, &doc);
        g.DrawLine(&pen, x + sz * 0.30f, y + sz * 0.34f, x + sz * 0.70f, y + sz * 0.34f);
        g.DrawLine(&pen, x + sz * 0.30f, y + sz * 0.52f, x + sz * 0.70f, y + sz * 0.52f);
        g.DrawLine(&pen, x + sz * 0.30f, y + sz * 0.70f, x + sz * 0.54f, y + sz * 0.70f);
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

        // Sidebar background & right divider
        Gdiplus::SolidBrush sideBg(ui::ToGdip(ui::kSidebar));
        g.FillRectangle(&sideBg, 0, 0, (int)layout.sidebar.right, h);
        Gdiplus::Pen sideLine(ui::ToGdip(ui::kBorder), 1.0f);
        g.DrawLine(&sideLine, (float)layout.sidebar.right - 0.5f, 0.0f, (float)layout.sidebar.right - 0.5f, (float)h);

        // Brand emblem & title
        ui::DrawShieldGlyph(g, (float)layout.emblem.left, (float)layout.emblem.top,
                            (float)(layout.emblem.right - layout.emblem.left), false, false);
        ui::DrawTextAt(mem, fonts.title, ui::kTextPrimary, layout.emblem.right + S(10), S(17), L"FolderProxy", currentDpi);
        ui::DrawTextAt(mem, fonts.badge, ui::kTextMuted, layout.emblem.right + S(10), S(40), L"目录分流代理", currentDpi);

        // Sidebar navigation items
        const wchar_t* navLabels[4] = {L"分流策略", L"订阅与节点", L"服务与保护", L"连接日志"};
        for (int i = 0; i < 4; ++i) {
            RECT r = layout.navRect[i];
            bool active = (activeTab == i);
            bool hover  = (hoveredNav == i);
            if (active || hover) {
                Gdiplus::GraphicsPath p;
                ui::AddRoundedRect(p, (float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top), (float)S(8));
                Gdiplus::SolidBrush fb(ui::ToGdip(active ? ui::kAccentSoft : RGB(238, 242, 247)));
                g.FillPath(&fb, &p);
            }
            if (active) {
                Gdiplus::GraphicsPath bar;
                ui::AddRoundedRect(bar, (float)(r.left + S(2)), (float)(r.top + S(10)), (float)S(3), (float)(r.bottom - r.top - S(20)), (float)S(2));
                Gdiplus::SolidBrush ab(ui::ToGdip(ui::kAccent));
                g.FillPath(&ab, &bar);
            }
            COLORREF iconCol = active ? ui::kAccent : ui::kTextMuted;
            COLORREF textCol = active ? ui::kAccentDark : ui::kTextLabel;
            float iconSz = (float)S(17);
            DrawNavIcon(g, i, (float)(r.left + S(14)), (float)r.top + ((float)(r.bottom - r.top) - iconSz) * 0.5f, iconSz, iconCol);
            RECT tr{r.left + S(40), r.top, r.right - S(8), r.bottom};
            HGDIOBJ oldF = SelectObject(mem, active ? fonts.navActive : fonts.nav);
            SetTextColor(mem, textCol);
            DrawTextW(mem, navLabels[i], (int)wcslen(navLabels[i]), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);
        }

        // Sidebar bottom live status card
        COLORREF bFill{}, bBorder{}, bDot{}, bText{};
        ui::GetStatusColors(statusTone, bFill, bBorder, bDot, bText);
        {
            RECT r = layout.sideStatusCard;
            Gdiplus::GraphicsPath sp;
            ui::AddRoundedRect(sp, (float)r.left, (float)r.top, (float)(r.right - r.left) - 1.0f, (float)(r.bottom - r.top) - 1.0f, (float)S(9));
            Gdiplus::SolidBrush sf(ui::ToGdip(hoveredNav == 4 ? RGB(241, 245, 249) : ui::kCard));
            g.FillPath(&sf, &sp);
            Gdiplus::Pen sb(ui::ToGdip(hoveredNav == 4 ? ui::kInputBorder : ui::kBorder), 1.0f);
            g.DrawPath(&sb, &sp);

            float d = (float)S(8);
            float dx = (float)(r.left + S(12));
            float dy = (float)(r.top + S(14));
            Gdiplus::SolidBrush dHalo(ui::ToGdip(bDot, 55));
            g.FillEllipse(&dHalo, dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f);
            Gdiplus::SolidBrush dFill(ui::ToGdip(bDot));
            g.FillEllipse(&dFill, dx, dy, d, d);

            ui::DrawTextAt(mem, fonts.badge, ui::kTextPrimary, r.left + S(27), r.top + S(10),
                           badgeText, currentDpi, (r.right - r.left) - S(34));
            ui::DrawTextAt(mem, fonts.badge, ui::kTextMuted, r.left + S(27), r.top + S(29),
                           activeTab == 2 ? L"服务保护视图" : L"点击查看状态 →", currentDpi, (r.right - r.left) - S(34));
        }

        // Right Workspace Pages
        int cx = layout.pageHeader.left;
        int cw = layout.pageHeader.right - layout.pageHeader.left;

        if (activeTab == 0) {
            ui::DrawTextAt(mem, fonts.pageTitle, ui::kTextPrimary, cx, layout.pageHeader.top, L"分流策略", currentDpi);
            ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, cx, layout.pageHeader.top + S(31),
                           L"按顺序首条命中 · 拖动列表行可调整优先级 · 双击任意策略编辑详情", currentDpi, cw - S(110));

            std::wstring cntLabel = std::to_wstring(policies.size()) + L" 条策略";
            HGDIOBJ oldF = SelectObject(mem, fonts.badge);
            SIZE sz{}; GetTextExtentPoint32W(mem, cntLabel.c_str(), (int)cntLabel.size(), &sz);
            SelectObject(mem, oldF);
            int pillW = sz.cx + S(22);
            ui::DrawPill(mem, g, fonts.badge, layout.pageHeader.right - pillW, layout.pageHeader.top + S(6), S(26),
                         ui::kAccentSoft, ui::kAccentBorder, ui::kAccent, ui::kAccentDark, cntLabel, currentDpi, false);

            ui::DrawCard(g, layout.cardPolicies, currentDpi);
            ui::DrawTableFrame(g, layout.policyFrame, currentDpi);

            // Default fallback strip inside policy card
            Gdiplus::Pen fbLine(ui::ToGdip(RGB(241, 245, 249)), 1.0f);
            g.DrawLine(&fbLine, (float)layout.fallbackBar.left, (float)layout.fallbackBar.top,
                       (float)layout.fallbackBar.right, (float)layout.fallbackBar.top);
            int fbMidY = layout.fallbackBar.top + (layout.fallbackBar.bottom - layout.fallbackBar.top) / 2;
            int pillH = S(24);
            ui::DrawPill(mem, g, fonts.badge, layout.fallbackBar.left, fbMidY - pillH / 2, pillH,
                         RGB(241, 245, 249), ui::kBorder, ui::kTextMuted, ui::kTextLabel, L"兜底动作", currentDpi, false);
            int descX = layout.fallbackBar.left + S(78);
            int descW = max(S(100), (int)(layout.fallbackBar.right - S(180)) - descX);
            RECT descRc{descX, layout.fallbackBar.top, descX + descW, layout.fallbackBar.bottom};
            HGDIOBJ oldDF = SelectObject(mem, fonts.subtitle);
            SetTextColor(mem, ui::kTextMuted);
            std::wstring fbDesc = L"未命中以上任何策略的流量将按右侧动作处理";
            DrawTextW(mem, fbDesc.c_str(), (int)fbDesc.size(), &descRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldDF);
        } else if (activeTab == 1) {
            ui::DrawTextAt(mem, fonts.pageTitle, ui::kTextPrimary, cx, layout.pageHeader.top, L"订阅与节点", currentDpi);
            ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, cx, layout.pageHeader.top + S(31),
                           L"支持多订阅链接与本地节点文件，本地 DPAPI 加密存储", currentDpi, cw);

            ui::DrawCard(g, layout.cardSources, currentDpi);
            int sx = layout.cardSources.left + S(18);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardSources.top + S(17), L"节点来源", currentDpi);
            if (!sourceSummaryText.empty()) {
                ui::DrawPill(mem, g, fonts.badge, sx + S(92), layout.cardSources.top + S(15), S(24),
                             ui::kAccentSoft, ui::kAccentBorder, ui::kAccent, ui::kAccentDark, sourceSummaryText, currentDpi, false);
            }
            ui::DrawTableFrame(g, layout.sourceFrame, currentDpi);

            ui::DrawCard(g, layout.cardDefaultNode, currentDpi);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardDefaultNode.top + S(16), L"默认出口节点", currentDpi);
            ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, sx, layout.cardDefaultNode.top + S(41),
                           L"用于旧配置兼容与通用 DNS 解析；连接失败不会回退直连，每条代理策略也可另选专属节点",
                           currentDpi, (layout.cardDefaultNode.right - layout.cardDefaultNode.left) - S(36));
        } else if (activeTab == 2) {
            ui::DrawTextAt(mem, fonts.pageTitle, ui::kTextPrimary, cx, layout.pageHeader.top, L"服务与保护", currentDpi);
            ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, cx, layout.pageHeader.top + S(31),
                           L"开机自动启动 Windows 服务与持久 / 启动期 WFP 断网保护", currentDpi, cw);

            // Status Hero Card
            ui::DrawCard(g, layout.cardStatus, currentDpi);
            int sx = layout.cardStatus.left + S(18);
            int sw = (layout.cardStatus.right - layout.cardStatus.left) - S(36);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardStatus.top + S(13), L"运行状态", currentDpi);

            float d = (float)S(9);
            float dx = (float)(sx + S(2));
            float dy = (float)(layout.cardStatus.top + S(42));
            Gdiplus::SolidBrush halo(ui::ToGdip(bDot, 55));
            g.FillEllipse(&halo, dx - 3.0f, dy - 3.0f, d + 6.0f, d + 6.0f);
            Gdiplus::SolidBrush fill(ui::ToGdip(bDot));
            g.FillEllipse(&fill, dx, dy, d, d);
            ui::DrawTextAt(mem, fonts.label, ui::kTextPrimary, sx + S(19), layout.cardStatus.top + S(38),
                           statusText, currentDpi, sw - S(22));

            // Protection notice strip inside card
            RECT nBar{sx, layout.cardStatus.top + S(65), sx + sw, layout.cardStatus.top + S(93)};
            Gdiplus::GraphicsPath np;
            ui::AddRoundedRect(np, (float)nBar.left, (float)nBar.top, (float)(nBar.right - nBar.left) - 1.0f, (float)(nBar.bottom - nBar.top) - 1.0f, (float)S(7));
            Gdiplus::SolidBrush nf(ui::ToGdip(ui::kAccentSoft));
            g.FillPath(&nf, &np);
            Gdiplus::Pen nb(ui::ToGdip(RGB(219, 234, 254)), 1.0f);
            g.DrawPath(&nb, &np);
            RECT ntr{nBar.left + S(12), nBar.top, nBar.right - S(12), nBar.bottom};
            HGDIOBJ oldNF = SelectObject(mem, fonts.subtitle);
            SetTextColor(mem, RGB(30, 64, 175));
            int fallback = defaultActionCombo ? (int)SendMessageW(defaultActionCombo, CB_GETCURSEL, 0, 0) : 0;
            const std::string action = fallback == 1 ? "block" : fallback == 2 ? "proxy" : "direct";
            std::wstring notice = L"未命中规则的流量：" + std::wstring(ActionLabel(action)) +
                L"；内核不可用时整机暂停外网。关闭窗口后服务继续运行。";
            DrawTextW(mem, notice.c_str(), (int)notice.size(), &ntr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldNF);

            // Runtime Options Card (Connection Log & IPv6 toggles)
            ui::DrawCard(g, layout.cardOptions, currentDpi);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardOptions.top + S(13), L"运行选项", currentDpi);
            struct OptRowInfo { const wchar_t* title; const wchar_t* desc; };
            const OptRowInfo optRows[2] = {
                {L"记录连接明细", L"记录连接域名、命中规则与出口节点，便于排查分流问题"},
                {L"启用 IPv6",   L"启用 IPv6 流量接管与路由（需当前物理网络支持 IPv6 默认路由）"},
            };
            Gdiplus::Pen divPen(ui::ToGdip(RGB(241, 245, 249)), 1.0f);
            for (int i = 0; i < 2; ++i) {
                RECT r = layout.optionRow[i];
                if (i > 0) g.DrawLine(&divPen, (float)r.left, (float)r.top, (float)r.right, (float)r.top);
                int textW = max(S(140), (int)(r.right - r.left) - S(120));
                int midY = r.top + (r.bottom - r.top) / 2;
                ui::DrawTextAt(mem, fonts.label, ui::kTextPrimary, r.left, midY - S(16), optRows[i].title, currentDpi, textW);
                ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, r.left, midY + S(2), optRows[i].desc, currentDpi, textW);
            }

            // Service Actions Card
            ui::DrawCard(g, layout.cardService, currentDpi);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardService.top + S(13), L"服务与维护", currentDpi);

            struct SvcRowInfo { const wchar_t* title; const wchar_t* desc; bool danger; };
            const SvcRowInfo rows[4] = {
                {L"安装并启用后台服务", L"登记自动启动服务与持久 / 启动期 WFP 断网保护规则", false},
                {L"重启代理服务",       L"重新加载最新规则与 Mihomo 内核，保护全程不中断", false},
                {L"打开数据目录",       L"查看本地加密配置文件、运行日志与诊断输出目录", false},
                {L"解除保护并卸载服务", L"停止代理服务、清除系统 WFP 规则并恢复普通直连", true},
            };
            for (int i = 0; i < 4; ++i) {
                RECT r = layout.serviceRow[i];
                if (i > 0) g.DrawLine(&divPen, (float)r.left, (float)r.top, (float)r.right, (float)r.top);
                int textW = max(S(140), (int)(r.right - r.left) - S(186));
                int midY = r.top + (r.bottom - r.top) / 2;
                ui::DrawTextAt(mem, fonts.label, rows[i].danger ? RGB(185, 28, 28) : ui::kTextPrimary,
                               r.left, midY - S(16), rows[i].title, currentDpi, textW);
                ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted,
                               r.left, midY + S(2), rows[i].desc, currentDpi, textW);
            }
        } else {
            // Tab 3: Connection Logs
            ui::DrawTextAt(mem, fonts.pageTitle, ui::kTextPrimary, cx, layout.pageHeader.top, L"连接日志", currentDpi);
            bool logOn = connectionLogCheck && SendMessageW(connectionLogCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            int filterSel = logFilterCombo ? (int)SendMessageW(logFilterCombo, CB_GETCURSEL, 0, 0) : 0;
            std::wstring sub = (filterSel == 6)
                ? L"后台服务事件 · 双击看详情 · 左键“清空”清屏，右键可恢复历史或清空文件"
                : (logOn
                    ? L"实时解析连接命中与告警（最新在前）· 双击看详情 · 右键“清空”可删磁盘日志"
                    : L"当前未开启“记录连接明细”，仅显示告警 · 左键“清空”清屏，右键可清空文件");
            COLORREF subCol = (filterSel != 6 && !logOn) ? RGB(180, 83, 9) : ui::kTextMuted;
            ui::DrawTextAt(mem, fonts.subtitle, subCol, cx, layout.pageHeader.top + S(31), sub, currentDpi, cw - S(180));

            bool isViewCleared = false;
            if (auto it = logViewOffsets.find(lastLogPath.wstring()); it != logViewOffsets.end() && it->second > 0) isViewCleared = true;
            std::wstring cntLabel = (filteredLogIdx.size() == allLogEntries.size())
                ? (std::to_wstring(allLogEntries.size()) + L" 条记录")
                : (std::to_wstring(filteredLogIdx.size()) + L" / " + std::to_wstring(allLogEntries.size()) + L" 条");
            if (isViewCleared) cntLabel += L" · 仅新日志";
            if (logPaused) cntLabel += L" · 已暂停";
            HGDIOBJ oldF = SelectObject(mem, fonts.badge);
            SIZE sz{}; GetTextExtentPoint32W(mem, cntLabel.c_str(), (int)cntLabel.size(), &sz);
            SelectObject(mem, oldF);
            int pillW = sz.cx + S(22);
            ui::DrawPill(mem, g, fonts.badge, layout.pageHeader.right - pillW, layout.pageHeader.top + S(6), S(26),
                         logPaused ? RGB(255, 251, 235) : ui::kAccentSoft,
                         logPaused ? RGB(253, 230, 138) : ui::kAccentBorder,
                         logPaused ? RGB(245, 158, 11)  : ui::kAccent,
                         logPaused ? RGB(146, 64, 14)   : ui::kAccentDark,
                         cntLabel, currentDpi, false);

            ui::DrawCard(g, layout.cardLogs, currentDpi);
            ui::DrawInputFrame(g, layout.logSearchFrame, logSearchEdit, currentDpi);
            ui::DrawTableFrame(g, layout.logFrame, currentDpi);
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
static std::string CachedBody(const Settings& settings) {
    return settings.sources.empty() ? ReadSecret(profile / L"subscription.dat") : MergeSources(settings.sources);
}
static void PopulateNodes(HWND combo, const Settings& settings, const std::string& selected) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    auto& choices = nodeChoices[combo]; choices.clear();
    int choose = -1;
    if (!settings.sources.empty() || fs::exists(profile / L"subscription.dat")) {
        for (const auto& name : NodeNames(CachedBody(settings))) {
            auto label = NodeLabel(settings, name);
            int index = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
            choices.push_back(name);
            if (name == selected || (selected.empty() && choose < 0)) choose = index;
        }
    }
    if (choose < 0 && !selected.empty()) {
        auto label = NodeLabel(settings, selected) + L" （已不存在，请重选）";
        choose = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label.c_str()); choices.push_back(selected);
        SendMessageW(combo, CB_SETITEMDATA, choose, 1);
    }
    SendMessageW(combo, CB_SETCURSEL, choose, 0);
}
static std::string ChosenNode(HWND combo) {
    int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    const auto& choices = nodeChoices[combo];
    return index >= 0 && index < (int)choices.size() ? choices[index] : "";
}
static Settings Gather() {
    Settings s; s.subscription = legacySubscription; s.selected = ChosenNode(nodeCombo);
    int fallback = (int)SendMessageW(defaultActionCombo, CB_GETCURSEL, 0, 0);
    s.defaultAction = fallback == 1 ? "block" : fallback == 2 ? "proxy" : "direct";
    s.connectionLogging = connectionLogCheck && SendMessageW(connectionLogCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    s.ipv6Enabled = ipv6Check && SendMessageW(ipv6Check, BM_GETCHECK, 0, 0) == BST_CHECKED;
    s.fakeIpExclusions = fakeIpExclusions;
    s.lan = lanLink;
    s.sources = sources; s.policies = policies; return s;
}
static const wchar_t* ActionLabel(const std::string& action) {
    return action == "direct" ? L"直连" : action == "block" ? L"拦截" : L"代理";
}
static void SetCell(HWND table, int row, int col, const std::wstring& value) {
    ListView_SetItemText(table, row, col, const_cast<wchar_t*>(value.c_str()));
}
static std::wstring Summary(const std::vector<std::string>& values) {
    std::wstring result;
    for (const auto& v : values) { if (!result.empty()) result += L", "; result += Wide(v); }
    return result;
}
static std::wstring FormatPolicyConditions(const Settings::Policy& p) {
    std::wstring out;
    auto add = [&](const wchar_t* tag, const std::vector<std::string>& vals) {
        if (vals.empty()) return;
        if (!out.empty()) out += L"  ·  ";
        out += tag; out += L" "; out += Summary(vals);
    };
    add(L"[目录]", p.folders);
    add(L"[域名]", p.suffixes);
    add(L"[关键词]", p.keywords);
    add(L"[IP]", p.ips);
    return out.empty() ? L"（无匹配条件）" : out;
}
static void RefreshSourceList() {
    sourceSummaryText = std::to_wstring(sources.size()) + L" 个来源";
    if (!sources.empty()) {
        try { sourceSummaryText += L" · " + std::to_wstring(NodeNames(MergeSources(sources)).size()) + L" 个节点"; }
        catch (...) {}
    }
    if (!sourceList) return;
    SendMessageW(sourceList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(sourceList);
    for (int i = 0; i < (int)sources.size(); ++i) {
        const auto& src = sources[i];
        auto name = Wide(src.name);
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = i; item.pszText = name.data();
        ListView_InsertItem(sourceList, &item);
        SetCell(sourceList, i, 1, src.kind == "file" ? L"节点文件" : L"HTTPS 订阅");
        std::wstring cnt = L"0";
        try { cnt = std::to_wstring(NodeNames(src.body).size()); } catch (...) {}
        SetCell(sourceList, i, 2, cnt);
        auto loc = Wide(src.location);
        if (src.kind == "https") {
            auto q = loc.find(L'?'); if (q != std::wstring::npos) loc = loc.substr(0, q) + L"?***";
        }
        SetCell(sourceList, i, 3, loc);
    }
    SendMessageW(sourceList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(sourceList, nullptr, TRUE);
    if (mainWindow && activeTab == 1) InvalidateRect(mainWindow, &layout.cardSources, FALSE);
}
static void RefreshPolicies(int selection = -1) {
    SendMessageW(policyList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(policyList);
    Settings settings; settings.sources = sources;
    for (size_t i = 0; i < policies.size(); ++i) {
        auto number = std::to_wstring(i + 1);
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = (int)i; item.pszText = number.data();
        ListView_InsertItem(policyList, &item);
        const auto& p = policies[i];
        SetCell(policyList, (int)i, 1, Wide(p.name));
        SetCell(policyList, (int)i, 2, ActionLabel(p.action));
        SetCell(policyList, (int)i, 3, p.action != "proxy" ? L"—" : p.node.empty() ? L"默认节点" : NodeLabel(settings, p.node));
        SetCell(policyList, (int)i, 4, FormatPolicyConditions(p));
    }
    if (selection >= 0 && selection < (int)policies.size()) {
        ListView_SetItemState(policyList, selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(policyList, selection, FALSE);
    }
    SendMessageW(policyList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(policyList, nullptr, TRUE);
    if (mainWindow && activeTab == 0) InvalidateRect(mainWindow, &layout.pageHeader, FALSE);
}
static void MovePolicy(int from, int to) {
    if (from < 0 || to < 0 || from >= (int)policies.size() || to >= (int)policies.size() || from == to) return;
    auto item = std::move(policies[from]);
    policies.erase(policies.begin() + from);
    policies.insert(policies.begin() + to, std::move(item));
    RefreshPolicies(to);
}
static bool Installed() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, ServiceName, SERVICE_QUERY_STATUS);
    if (svc) CloseServiceHandle(svc); CloseServiceHandle(scm); return svc != nullptr;
}
static void Fill() {
    auto s = ReadSettings(profile);
    legacySubscription = s.subscription;
    defaultAction = s.defaultAction;
    fakeIpExclusions = s.fakeIpExclusions;
    lanLink = s.lan;
    if (s.sources.empty() && fs::exists(profile / L"subscription.dat")) {
        Settings::Source source; source.id = "legacy"; source.name = Utf8(L"原有订阅"); source.kind = "https";
        source.location = s.subscription; source.body = ReadSecret(profile / L"subscription.dat");
        s.sources.push_back(std::move(source));
    }
    sources = s.sources;
    RefreshSourceList();
    policies = s.policies;
    RefreshPolicies();
    PopulateNodes(nodeCombo, s, s.selected);
    SendMessageW(defaultActionCombo, CB_SETCURSEL,
        defaultAction == "block" ? 1 : defaultAction == "proxy" ? 2 : 0, 0);
    SendMessageW(connectionLogCheck, BM_SETCHECK, s.connectionLogging ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(ipv6Check, BM_SETCHECK, s.ipv6Enabled ? BST_CHECKED : BST_UNCHECKED, 0);
}
static void State() {
    auto s = ServiceState();
    try { s += GuardPresent() ? L" · 持久保护已登记" : L" · 未启用系统保护"; }
    catch (...) { s += L" · 无法查询过滤规则"; }
    SetStatusDisplay(s);
}
static HICON MakeTrayIcon(bool running) {
    return ui::CreateShieldIcon(32, true, running);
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
static void Save(const Settings& s, bool refresh, bool applyService = true) {
    auto chosen = s;
    auto body = ResolveSources(chosen, profile, refresh);
    auto names = NodeNames(body);
    if (chosen.selected.empty()) chosen.selected = names.front();
    if (std::find(names.begin(), names.end(), chosen.selected) == names.end())
        throw std::runtime_error("The selected node is missing from this subscription; keep the old profile and select a new node explicitly");
    auto config = MakeConfig(chosen, body);
    ValidateConfig(profile, config);
    // Upgrade before changing the profile: an older service cannot parse the new schema.
    bool updateService = Installed();
    if (updateService) PrepareServiceUpdate();
    SaveSettings(profile, chosen);
    WriteSecret(profile / L"subscription.dat", body);
    WriteFile(profile / L"config.yaml", config);
    if (applyService && updateService) RestartService();
}
static void AddFolder(HWND owner, HWND target) {
    IFileDialog* dlg{};
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr)) return;
    DWORD flags{}; dlg->GetOptions(&flags);
    dlg->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"选择程序文件夹");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item{}; dlg->GetResult(&item); PWSTR name{};
        if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            auto value = Text(target); if (!value.empty()) value += L"\r\n"; value += name;
            SetWindowTextW(target, value.c_str()); CoTaskMemFree(name);
        }
        if (item) item->Release();
    }
    dlg->Release();
}

// ============================================================================
// Policy Editor Modal (Fluent Light Card Style)
// ============================================================================
struct PolicyEditor {
    Settings::Policy value;
    HWND name{}, action{}, node{}, table{}, type{}, input{}, add{};
    RECT cardBasic{}, nameBox{}, cardCond{}, tableFrame{}, inputBox{};
    struct Condition { int type; std::string value; };
    std::vector<Condition> conditions;
    int editing{-1};
    bool accepted{};
};
enum { ID_CONDITION_ADD=501, ID_CONDITION_DELETE, ID_CONDITION_NEW, ID_EDITOR_ACTION, ID_EDITOR_TABLE };

static void RefreshConditions(PolicyEditor& e) {
    SendMessageW(e.table, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(e.table);
    const wchar_t* types[] = {L"程序文件夹", L"域名及子域名", L"域名关键词", L"IP / 网段 / 端口"};
    for (size_t i = 0; i < e.conditions.size(); ++i) {
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = (int)i;
        item.pszText = const_cast<wchar_t*>(types[e.conditions[i].type]);
        ListView_InsertItem(e.table, &item);
        SetCell(e.table, (int)i, 1, Wide(e.conditions[i].value));
    }
    SendMessageW(e.table, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(e.table, nullptr, TRUE);
}
static void ResetConditionInput(PolicyEditor& e) {
    e.editing = -1; SetWindowTextW(e.input, L""); SetWindowTextW(e.add, L"添加条件");
    InvalidateRect(e.add, nullptr, FALSE);
}
static void StoreConditionInput(PolicyEditor& e) {
    auto lines = Lines(e.input);
    if (lines.empty()) return;
    int type = (int)SendMessageW(e.type, CB_GETCURSEL, 0, 0);
    if (e.editing >= 0) {
        e.conditions.erase(e.conditions.begin() + e.editing);
        int index = e.editing;
        for (const auto& line : lines) e.conditions.insert(e.conditions.begin() + index++, {type, line});
    } else {
        for (const auto& line : lines) e.conditions.push_back({type, line});
    }
    ResetConditionInput(e); RefreshConditions(e);
}
static void PaintPolicyEditor(HWND hwnd, PolicyEditor& e) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client{}; GetClientRect(hwnd, &client);
    int w = client.right - client.left, h = client.bottom - client.top;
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

        // Card 1: Basic Info
        ui::DrawCard(g, e.cardBasic, currentDpi);
        int x1 = e.cardBasic.left + S(18);
        ui::DrawSectionTitle(mem, g, fonts.section, x1, e.cardBasic.top + S(14), L"基础设置", currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, x1, e.cardBasic.top + S(42), L"策略名称", currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, e.cardBasic.left + S(456), e.cardBasic.top + S(42), L"分流动作", currentDpi);
        ui::DrawInputFrame(g, e.nameBox, e.name, currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, x1, e.cardBasic.top + S(106), L"专属代理节点", currentDpi);
        ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, x1 + S(96), e.cardBasic.top + S(106), L"仅动作为“代理”时生效", currentDpi);

        // Card 2: Conditions
        ui::DrawCard(g, e.cardCond, currentDpi);
        ui::DrawSectionTitle(mem, g, fonts.section, x1, e.cardCond.top + S(14), L"匹配条件", currentDpi);
        ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, x1 + S(88), e.cardCond.top + S(15), L"双击列表项可编辑", currentDpi);
        ui::DrawTableFrame(g, e.tableFrame, currentDpi);
        ui::DrawInputFrame(g, e.inputBox, e.input, currentDpi);
        ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, x1, e.inputBox.bottom + S(7),
                       L"支持多行输入；IP 可填单 IP、CIDR 网段、IP:端口或完整链接（路径不参与匹配）",
                       currentDpi, (e.cardCond.right - e.cardCond.left) - S(36));
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}
static LRESULT CALLBACK PolicyEditorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* e = reinterpret_cast<PolicyEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        e = static_cast<PolicyEditor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)e);
    }
    if (!e) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        ui::ApplyFluentChrome(hwnd, ui::kCanvas);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)appIconBig);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)appIconSmall);

        int M = S(18), P = S(18), W = S(716);
        e->cardBasic = {M, S(16), W - M, S(188)};
        e->nameBox   = {M + P, e->cardBasic.top + S(63), e->cardBasic.left + S(442), e->cardBasic.top + S(97)};
        e->cardCond  = {M, e->cardBasic.bottom + S(14), W - M, S(570)};
        e->tableFrame = {M + P, e->cardCond.top + S(46), W - M - P, e->cardCond.top + S(218)};
        e->inputBox  = {M + P, e->cardCond.top + S(264), W - M - P, e->cardCond.top + S(334)};

        auto makeEdit = [&](const wchar_t* text, DWORD style, int x, int y, int w, int h) {
            HWND child = CreateWindowExW(0, L"EDIT", text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd, nullptr, instance, nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)fonts.body, TRUE);
            SetWindowTheme(child, L"Explorer", nullptr);
            return child;
        };
        auto makeCombo = [&](DWORD style, int id, int x, int y, int w, int h) {
            HWND child = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | style, x, y, w, h, hwnd, (HMENU)(INT_PTR)id, instance, nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)fonts.body, TRUE);
            SetWindowTheme(child, L"Explorer", nullptr);
            SendMessageW(child, CB_SETITEMHEIGHT, (WPARAM)-1, S(28));
            SendMessageW(child, CB_SETITEMHEIGHT, 0, S(24));
            return child;
        };

        int singleH = ui::MeasureSingleLineHeight(hwnd, fonts.body);
        int nameY = e->nameBox.top + max(S(4), ((int)(e->nameBox.bottom - e->nameBox.top) - singleH) / 2);
        e->name = makeEdit(Wide(e->value.name).c_str(), ES_AUTOHSCROLL | WS_TABSTOP,
                           e->nameBox.left + S(10), nameY, (e->nameBox.right - e->nameBox.left) - S(20), singleH + S(2));
        SendMessageW(e->name, EM_SETLIMITTEXT, 120, 0);

        e->action = makeCombo(CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_EDITOR_ACTION,
                              e->cardBasic.left + S(456), e->cardBasic.top + S(63), (e->cardBasic.right - e->cardBasic.left) - S(456) - P, S(160));
        for (const auto* label : {L"代理", L"直连", L"拦截"}) SendMessageW(e->action, CB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(e->action, CB_SETCURSEL, e->value.action == "direct" ? 1 : e->value.action == "block" ? 2 : 0, 0);

        e->node = makeCombo(CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 0,
                            M + P, e->cardBasic.top + S(128), (e->cardBasic.right - e->cardBasic.left) - P * 2, S(260));
        auto selected = e->value.node.empty() ? ChosenNode(nodeCombo) : e->value.node;
        PopulateNodes(e->node, Gather(), selected);
        EnableWindow(e->node, SendMessageW(e->action, CB_GETCURSEL, 0, 0) == 0);

        // Card 2 top-right buttons
        HWND bDel = ui::CreateFluentButton(hwnd, instance, L"删除条件", ID_CONDITION_DELETE, ui::BtnKind::Danger, ui::kCard, fonts.button, currentDpi);
        HWND bNew = ui::CreateFluentButton(hwnd, instance, L"清空输入", ID_CONDITION_NEW, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
        MoveWindow(bDel, W - M - P - S(82), e->cardCond.top + S(10), S(82), S(28), TRUE);
        MoveWindow(bNew, W - M - P - S(172), e->cardCond.top + S(10), S(82), S(28), TRUE);

        e->table = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                                   e->tableFrame.left + S(2), e->tableFrame.top + S(2),
                                   (e->tableFrame.right - e->tableFrame.left) - S(4), (e->tableFrame.bottom - e->tableFrame.top) - S(4),
                                   hwnd, (HMENU)(INT_PTR)ID_EDITOR_TABLE, instance, nullptr);
        SendMessageW(e->table, WM_SETFONT, (WPARAM)fonts.body, TRUE);
        SetWindowTheme(e->table, L"Explorer", nullptr);
        ListView_SetExtendedListViewStyle(e->table, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        ui::SetListViewRowHeight(e->table, S(30));
        LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<wchar_t*>(L"条件类型"); col.cx = S(138); ListView_InsertColumn(e->table, 0, &col);
        col.pszText = const_cast<wchar_t*>(L"匹配内容"); col.cx = (e->tableFrame.right - e->tableFrame.left) - S(146); ListView_InsertColumn(e->table, 1, &col);

        int barY = e->tableFrame.bottom + S(10);
        e->type = makeCombo(CBS_DROPDOWNLIST | WS_TABSTOP, 0, M + P, barY, S(162), S(160));
        for (const auto* label : {L"程序文件夹", L"域名及子域名", L"域名关键词", L"IP / 网段 / 端口"}) SendMessageW(e->type, CB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(e->type, CB_SETCURSEL, 0, 0);

        HWND bPick = ui::CreateFluentButton(hwnd, instance, L"选择文件夹…", ID_POLICY_EDITOR_PICK, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
        MoveWindow(bPick, M + P + S(172), barY, S(116), S(32), TRUE);

        e->add = ui::CreateFluentButton(hwnd, instance, L"添加条件", ID_CONDITION_ADD, ui::BtnKind::Tinted, ui::kCard, fonts.button, currentDpi);
        MoveWindow(e->add, W - M - P - S(104), barY, S(104), S(32), TRUE);

        e->input = makeEdit(L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP,
                            e->inputBox.left + S(9), e->inputBox.top + S(7),
                            (e->inputBox.right - e->inputBox.left) - S(18), (e->inputBox.bottom - e->inputBox.top) - S(14));
        SendMessageW(e->input, EM_SETLIMITTEXT, 131072, 0);

        // Footer buttons
        int footY = e->cardCond.bottom + S(14);
        HWND bCancel = ui::CreateFluentButton(hwnd, instance, L"取消", ID_POLICY_EDITOR_CANCEL, ui::BtnKind::Secondary, ui::kCanvas, fonts.button, currentDpi);
        HWND bOk     = ui::CreateFluentButton(hwnd, instance, L"确定", ID_POLICY_EDITOR_SAVE, ui::BtnKind::Primary, ui::kCanvas, fonts.button, currentDpi);
        MoveWindow(bCancel, W - M - S(100), footY, S(100), S(36), TRUE);
        MoveWindow(bOk,     W - M - S(212), footY, S(102), S(36), TRUE);

        for (const auto& value : e->value.folders) e->conditions.push_back({0, value});
        for (const auto& value : e->value.suffixes) e->conditions.push_back({1, value});
        for (const auto& value : e->value.keywords) e->conditions.push_back({2, value});
        for (const auto& value : e->value.ips) e->conditions.push_back({3, value});
        RefreshConditions(*e); return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintPolicyEditor(hwnd, *e);
        return 0;
    case WM_DRAWITEM:
        if (lp && ((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) {
            ui::DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, ui::kTextPrimary);
        SetBkColor((HDC)wp, ui::kCard);
        return (LRESULT)brushCard;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, ui::kTextMuted);
        SetBkColor((HDC)wp, ui::kDisabledBg);
        return (LRESULT)brushDisabledEdit;
    case WM_NOTIFY: {
        auto* nm = (NMHDR*)lp;
        if (nm->hwndFrom == e->table) {
            if (nm->code == NM_DBLCLK) {
                int selected = ListView_GetNextItem(e->table, -1, LVNI_SELECTED);
                if (selected >= 0) {
                    e->editing = selected;
                    SendMessageW(e->type, CB_SETCURSEL, e->conditions[selected].type, 0);
                    SetWindowTextW(e->input, Wide(e->conditions[selected].value).c_str());
                    SetWindowTextW(e->add, L"更新条件");
                    InvalidateRect(e->add, nullptr, FALSE);
                    SetFocus(e->input);
                }
            } else if (nm->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    cd->clrTextBk = (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    if (cd->iSubItem == 0 && row >= 0 && row < (int)e->conditions.size()) {
                        int t = e->conditions[row].type;
                        cd->clrText = t == 0 ? ui::kAccentDark : t == 1 ? RGB(4, 120, 87) : t == 2 ? RGB(147, 51, 234) : RGB(194, 65, 12);
                    } else {
                        cd->clrText = ui::kTextPrimary;
                    }
                    return CDRF_NEWFONT;
                }
            }
        }
        return 0;
    }
    case WM_COMMAND:
        if ((HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) && ((HWND)lp == e->name || (HWND)lp == e->input)) {
            RECT r = ((HWND)lp == e->name) ? e->nameBox : e->inputBox;
            InflateRect(&r, S(4), S(4));
            InvalidateRect(hwnd, &r, FALSE);
            return 0;
        }
        try {
            switch (LOWORD(wp)) {
            case ID_EDITOR_ACTION:
                if (HIWORD(wp) == CBN_SELCHANGE) EnableWindow(e->node, SendMessageW(e->action, CB_GETCURSEL, 0, 0) == 0);
                break;
            case ID_POLICY_EDITOR_PICK:
                ResetConditionInput(*e); SendMessageW(e->type, CB_SETCURSEL, 0, 0);
                AddFolder(hwnd, e->input); if (!Text(e->input).empty()) StoreConditionInput(*e); break;
            case ID_CONDITION_NEW: ResetConditionInput(*e); SetFocus(e->input); break;
            case ID_CONDITION_ADD: StoreConditionInput(*e); break;
            case ID_CONDITION_DELETE: {
                int selected = ListView_GetNextItem(e->table, -1, LVNI_SELECTED);
                if (selected >= 0) { e->conditions.erase(e->conditions.begin() + selected); ResetConditionInput(*e); RefreshConditions(*e); }
                break;
            }
            case ID_POLICY_EDITOR_SAVE: {
                StoreConditionInput(*e);
                Settings::Policy value;
                auto name = Lines(e->name);
                if (name.size() != 1) throw std::runtime_error("Enter a policy name");
                value.name = name.front();
                int action = (int)SendMessageW(e->action, CB_GETCURSEL, 0, 0);
                value.action = action == 1 ? "direct" : action == 2 ? "block" : "proxy";
                if (action == 0) {
                    int node = (int)SendMessageW(e->node, CB_GETCURSEL, 0, 0);
                    if (node < 0 || SendMessageW(e->node, CB_GETITEMDATA, node, 0) == 1)
                        throw std::runtime_error("Select an available dedicated node; refresh the subscription first if needed");
                    value.node = ChosenNode(e->node);
                }
                for (const auto& c : e->conditions)
                    (c.type == 0 ? value.folders : c.type == 1 ? value.suffixes : c.type == 2 ? value.keywords : value.ips).push_back(c.value);
                auto settings = Gather(); settings.policies = {value};
                MakeConfig(settings, CachedBody(settings));
                e->value = std::move(value); e->accepted = true; DestroyWindow(hwnd); break;
            }
            case IDCANCEL:
            case ID_POLICY_EDITOR_CANCEL: DestroyWindow(hwnd); break;
            }
        } catch (const std::exception& ex) { MessageBoxW(hwnd, Wide(ex.what()).c_str(), L"配置未保存", MB_OK | MB_ICONERROR); }
        return 0;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static void EditPolicy(int index) {
    PolicyEditor editor;
    if (index >= 0) editor.value = policies[index];
    else { editor.value.name = Utf8(L"新配置"); editor.value.action = "proxy"; }
    auto instance = (HINSTANCE)GetWindowLongPtrW(mainWindow, GWLP_HINSTANCE);
    WNDCLASSW cls{}; cls.lpfnWndProc = PolicyEditorProc; cls.hInstance = instance;
    cls.lpszClassName = L"FolderProxyPolicyEditor"; cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = brushCanvas; RegisterClassW(&cls);
    RECT bounds{0, 0, S(716), S(636)}, owner{}; GetWindowRect(mainWindow, &owner);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_DLGMODALFRAME, currentDpi);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    RECT wa{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = max<int>(wa.left, min<int>(wa.right - width,  owner.left + (owner.right - owner.left - width) / 2));
    int y = max<int>(wa.top,  min<int>(wa.bottom - height, owner.top + (owner.bottom - owner.top - height) / 2));
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, cls.lpszClassName, index < 0 ? L"新增分流策略" : L"编辑分流策略", style,
        x, y, width, height, mainWindow, nullptr, instance, &editor);
    if (!window) throw std::runtime_error("Cannot create policy editor");
    EnableWindow(mainWindow, FALSE); ShowWindow(window, SW_SHOW); SetFocus(editor.name);
    MSG message{};
    while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    EnableWindow(mainWindow, TRUE); SetForegroundWindow(mainWindow);
    nodeChoices.erase(editor.node);
    if (editor.accepted) {
        if (index < 0) { index = (int)policies.size(); policies.push_back(std::move(editor.value)); }
        else policies[index] = std::move(editor.value);
        RefreshPolicies(index);
    }
}

// ============================================================================
// Editable DNS exclusions, applied through the main Save and Apply action.
// ============================================================================
struct NetworkListEditor {
    bool lan{};
    HWND input{};
};
static LRESULT CALLBACK NetworkListEditorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* editor = reinterpret_cast<NetworkListEditor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        editor = static_cast<NetworkListEditor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)editor);
    }
    if (!editor) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_CREATE: {
        auto instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        ui::ApplyFluentChrome(hwnd, ui::kCanvas);
        auto label = [&](const wchar_t* text, int y, int height) {
            HWND child = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                S(20), S(y), S(560), S(height), hwnd, nullptr, instance, nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)fonts.body, TRUE);
        };
        std::wstring text;
        if (editor->lan) {
            label(L"本机网卡 IPv4 和目标 IPv4 用空格分隔。只支持一对地址，清空可关闭。", 16, 24);
            label(L"所有程序访问该设备的所有端口均跳过分流和拦截。仅限物理网卡直连。", 43, 24);
            if (!lanLink.empty()) text = Wide(lanLink.local + " " + lanLink.remote);
        } else {
            label(L"每行一个域名。支持 *.example.com 和 +.example.com。", 16, 24);
            label(L"排除项返回真实 IP，连接出口仍由分流策略决定。", 43, 24);
            for (const auto& value : fakeIpExclusions) text += Wide(value) + L"\r\n";
        }
        editor->input = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            S(20), S(78), S(560), S(228), hwnd, nullptr, instance, nullptr);
        SendMessageW(editor->input, WM_SETFONT, (WPARAM)fonts.body, TRUE);
        SendMessageW(editor->input, EM_SETLIMITTEXT, 300000, 0);
        label(editor->lan ? L"示例  192.0.2.10 192.0.2.11　确认后点击主界面“保存并应用”。"
                          : L"默认含微信本地登录域名。编辑完成后点击主界面“保存并应用”。", 315, 24);
        HWND cancel = ui::CreateFluentButton(hwnd, instance, L"取消", IDCANCEL, ui::BtnKind::Secondary,
            ui::kCanvas, fonts.button, currentDpi);
        HWND accept = ui::CreateFluentButton(hwnd, instance, L"确定", IDOK, ui::BtnKind::Primary,
            ui::kCanvas, fonts.button, currentDpi);
        MoveWindow(cancel, S(372), S(351), S(96), S(32), TRUE);
        MoveWindow(accept, S(484), S(351), S(96), S(32), TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            try {
                if (editor->lan) {
                    auto lines = Lines(editor->input);
                    if (lines.size() > 1) throw std::runtime_error("专网直连只支持一行地址。");
                    const auto candidate = ParseLanLink(lines.empty() ? "" : lines.front());
                    if (!candidate.empty()) LanInterface(candidate);
                    lanLink = candidate;
                } else fakeIpExclusions = NormalizeFakeIpExclusions(Lines(editor->input));
                DestroyWindow(hwnd);
            } catch (const std::exception& e) {
                MessageBoxW(hwnd, Wide(e.what()).c_str(), editor->lan ? L"专网直连" : L"fake-IP 排除项", MB_OK | MB_ICONWARNING);
            }
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_DRAWITEM:
        if (lp && ((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) {
            ui::DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        SetTextColor((HDC)wp, ui::kTextPrimary);
        return (LRESULT)brushCanvas;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static void EditNetworkList(bool lan) {
    NetworkListEditor editor{lan};
    auto instance = (HINSTANCE)GetWindowLongPtrW(mainWindow, GWLP_HINSTANCE);
    WNDCLASSW cls{}; cls.lpfnWndProc = NetworkListEditorProc; cls.hInstance = instance;
    cls.lpszClassName = L"FolderProxyNetworkListEditor";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW); cls.hbrBackground = brushCanvas;
    RegisterClassW(&cls);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT bounds{0, 0, S(600), S(403)}, owner{};
    GetWindowRect(mainWindow, &owner);
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_DLGMODALFRAME, currentDpi);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, cls.lpszClassName, lan ? L"专网直连" : L"fake-IP 排除列表", style,
        owner.left + (owner.right - owner.left - width) / 2,
        owner.top + (owner.bottom - owner.top - height) / 2,
        width, height, mainWindow, nullptr, instance, &editor);
    if (!window) throw std::runtime_error("Cannot create network list editor");
    EnableWindow(mainWindow, FALSE); ShowWindow(window, SW_SHOW); SetFocus(editor.input);
    MSG message{};
    while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    EnableWindow(mainWindow, TRUE); SetForegroundWindow(mainWindow);
}

// ============================================================================
// Connection Log Viewer & Detail Dialog
// ============================================================================
static fs::path ActiveLogPath(bool& isServiceLog) {
    int filterSel = logFilterCombo ? (int)SendMessageW(logFilterCombo, CB_GETCURSEL, 0, 0) : 0;
    isServiceLog = (filterSel == 6);
    const wchar_t* file = isServiceLog ? L"service.log" : L"core.log";
    fs::path p = profile / file;
    if (!previewMode && !fs::exists(p) && profile != DataDir()) {
        fs::path dp = DataDir() / file;
        if (fs::exists(dp)) return dp;
    }
    return p;
}

static void ApplyLogFilter() {
    if (!logList) return;
    int filterSel = logFilterCombo ? (int)SendMessageW(logFilterCombo, CB_GETCURSEL, 0, 0) : 0;
    std::wstring query = logview::ToLowerW(logSearchEdit ? Text(logSearchEdit) : L"");
    auto trimStart = query.find_first_not_of(L" \t\r\n");
    if (trimStart == std::wstring::npos) query.clear();
    else query = query.substr(trimStart, query.find_last_not_of(L" \t\r\n") - trimStart + 1);

    filteredLogIdx.clear();
    filteredLogIdx.reserve(allLogEntries.size());
    for (size_t i = 0; i < allLogEntries.size(); ++i) {
        const auto& e = allLogEntries[i];
        bool ok = true;
        if (filterSel == 1) ok = e.isConnection;
        else if (filterSel == 2) ok = (e.kind == logview::Kind::Proxy);
        else if (filterSel == 3) ok = (e.kind == logview::Kind::Direct);
        else if (filterSel == 4) ok = (e.kind == logview::Kind::Block);
        else if (filterSel == 5) ok = (e.kind == logview::Kind::Warn || e.kind == logview::Kind::Error);
        if (ok && !query.empty()) {
            ok = (e.searchKey.find(query) != std::wstring::npos);
        }
        if (ok) filteredLogIdx.push_back(i);
    }

    SendMessageW(logList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(logList);
    for (size_t row = 0; row < filteredLogIdx.size(); ++row) {
        const auto& e = allLogEntries[filteredLogIdx[row]];
        std::wstring t = e.time;
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = (int)row; item.pszText = t.data();
        ListView_InsertItem(logList, &item);
        SetCell(logList, (int)row, 1, e.proto);
        SetCell(logList, (int)row, 2, e.target);
        SetCell(logList, (int)row, 3, e.rule);
        SetCell(logList, (int)row, 4, e.outbound);
    }
    SendMessageW(logList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(logList, nullptr, TRUE);
    if (mainWindow && activeTab == 3) InvalidateRect(mainWindow, &layout.pageHeader, FALSE);
}

static void RefreshLogs(bool force) {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    auto stamp = logview::GetStamp(path);
    logFileExists = stamp.exists;
    std::wstring key = path.wstring();
    ULONGLONG& offset = logViewOffsets[key];
    // Reset view offset automatically if file rotated or shrank
    if (!stamp.exists || stamp.size < offset) offset = 0;
    if (!force && path == lastLogPath && stamp == lastLogStamp) return;
    lastLogPath = path;
    lastLogStamp = stamp;
    Settings s;
    s.sources = sources;
    allLogEntries = stamp.exists ? logview::LoadEntries(path, isService, s, 800, offset) : std::vector<logview::Entry>{};
    ApplyLogFilter();
}

static void ClearLogView() {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    auto stamp = logview::GetStamp(path);
    logViewOffsets[path.wstring()] = stamp.exists ? stamp.size : 0;
    RefreshLogs(true);
}

static void RestoreLogHistory() {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    logViewOffsets[path.wstring()] = 0;
    RefreshLogs(true);
}

static void ClearLogDisk(HWND hwnd) {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    std::wstring name = isService ? L"service.log（系统服务日志）" : L"core.log（内核连接日志）";
    std::wstring prompt = L"确定永久清空磁盘上的 " + name + L"？\n\n这会清除文件中的全部历史日志，正在运行的代理服务不会受影响。";
    if (MessageBoxW(hwnd, prompt.c_str(), L"清空日志文件", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    std::wstring err;
    if (!logview::TruncateShared(path, err)) {
        MessageBoxW(hwnd, (L"无法清空日志文件：" + err).c_str(), L"清空失败", MB_OK | MB_ICONERROR);
        return;
    }
    logViewOffsets[path.wstring()] = 0;
    RefreshLogs(true);
}

static void ShowLogClearMenu(HWND hwnd, POINT screenPt) {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    ULONGLONG offset = 0;
    if (auto it = logViewOffsets.find(path.wstring()); it != logViewOffsets.end()) offset = it->second;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, ID_LOG_CLEAR_VIEW, L"清空当前视图（不删磁盘文件）");
    AppendMenuW(menu, MF_STRING | (offset == 0 ? MF_GRAYED : 0), ID_LOG_SHOW_ALL, L"恢复显示全部历史");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (previewMode ? MF_GRAYED : 0), ID_LOG_CLEAR_DISK, L"清空磁盘日志文件…");
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

static void CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* dst = GlobalLock(mem);
        if (dst) { std::memcpy(dst, text.c_str(), bytes); GlobalUnlock(mem); }
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
}

struct LogDetailDialog {
    logview::Entry entry;
    HWND rawEdit{}, copyBtn{};
    RECT cardInfo{}, cardRaw{}, rawBox{};
};

static void PaintLogDetail(HWND hwnd, LogDetailDialog& d) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client{}; GetClientRect(hwnd, &client);
    int w = client.right - client.left, h = client.bottom - client.top;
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

        int x1 = d.cardInfo.left + S(18);
        int valX = d.cardInfo.left + S(112);
        int valW = (d.cardInfo.right - S(18)) - valX;

        ui::DrawCard(g, d.cardInfo, currentDpi);
        ui::DrawSectionTitle(mem, g, fonts.section, x1, d.cardInfo.top + S(14), L"连接解析详情", currentDpi);

        struct Row { const wchar_t* k; const std::wstring* v; bool colored; };
        const Row rows[5] = {
            {L"记录时间", &d.entry.fullTime, false},
            {L"协议 / 级别", &d.entry.proto, false},
            {L"目标地址", &d.entry.target, false},
            {L"命中规则", &d.entry.rule, false},
            {L"出口 / 结果", &d.entry.outbound, true},
        };
        Gdiplus::Pen sep(ui::ToGdip(RGB(241, 245, 249)), 1.0f);
        for (int i = 0; i < 5; ++i) {
            int ry = d.cardInfo.top + S(46) + i * S(32);
            if (i > 0) g.DrawLine(&sep, (float)x1, (float)(ry - S(6)), (float)(d.cardInfo.right - S(18)), (float)(ry - S(6)));
            ui::DrawTextAt(mem, fonts.label, ui::kTextMuted, x1, ry, rows[i].k, currentDpi);
            const std::wstring& val = rows[i].v->empty() ? d.entry.time : *rows[i].v;
            COLORREF col = ui::kTextPrimary;
            if (rows[i].colored) {
                switch (d.entry.kind) {
                case logview::Kind::Proxy:  col = ui::kAccentDark; break;
                case logview::Kind::Direct: col = RGB(4, 120, 87); break;
                case logview::Kind::Block:  col = RGB(220, 38, 38); break;
                case logview::Kind::Warn:   col = RGB(180, 83, 9); break;
                case logview::Kind::Error:  col = RGB(185, 28, 28); break;
                default: col = ui::kTextLabel; break;
                }
            }
            ui::DrawTextAt(mem, fonts.body, col, valX, ry, val, currentDpi, valW);
        }

        ui::DrawCard(g, d.cardRaw, currentDpi);
        ui::DrawSectionTitle(mem, g, fonts.section, x1, d.cardRaw.top + S(14), L"原始日志", currentDpi);
        ui::DrawInputFrame(g, d.rawBox, d.rawEdit, currentDpi);
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK LogDetailProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* d = reinterpret_cast<LogDetailDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        d = static_cast<LogDetailDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);
    }
    if (!d) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        ui::ApplyFluentChrome(hwnd, ui::kCanvas);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)appIconBig);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)appIconSmall);

        int M = S(18), P = S(18), W = S(640);
        d->cardInfo = {M, S(16), W - M, S(226)};
        d->cardRaw  = {M, d->cardInfo.bottom + S(14), W - M, S(388)};
        d->rawBox   = {M + P, d->cardRaw.top + S(44), W - M - P, d->cardRaw.bottom - P};

        d->rawEdit = CreateWindowExW(0, L"EDIT", d->entry.raw.c_str(),
            WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL | WS_TABSTOP,
            d->rawBox.left + S(9), d->rawBox.top + S(7),
            (d->rawBox.right - d->rawBox.left) - S(18), (d->rawBox.bottom - d->rawBox.top) - S(14),
            hwnd, nullptr, instance, nullptr);
        SendMessageW(d->rawEdit, WM_SETFONT, (WPARAM)fonts.body, TRUE);
        SetWindowTheme(d->rawEdit, L"Explorer", nullptr);

        int footY = d->cardRaw.bottom + S(14);
        d->copyBtn = ui::CreateFluentButton(hwnd, instance, L"复制原始日志", ID_LOG_DETAIL_COPY, ui::BtnKind::Tinted, ui::kCanvas, fonts.button, currentDpi);
        HWND bClose = ui::CreateFluentButton(hwnd, instance, L"关闭", ID_LOG_DETAIL_CLOSE, ui::BtnKind::Primary, ui::kCanvas, fonts.button, currentDpi);
        MoveWindow(d->copyBtn, M, footY, S(124), S(34), TRUE);
        MoveWindow(bClose, W - M - S(96), footY, S(96), S(34), TRUE);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintLogDetail(hwnd, *d); return 0;
    case WM_DRAWITEM:
        if (lp && ((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) {
            ui::DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, ui::kTextPrimary);
        SetBkColor((HDC)wp, ui::kCard);
        return (LRESULT)brushCard;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_LOG_DETAIL_COPY) {
            CopyTextToClipboard(hwnd, d->entry.raw);
            SetWindowTextW(d->copyBtn, L"已复制到剪贴板");
            InvalidateRect(d->copyBtn, nullptr, FALSE);
            return 0;
        }
        if (LOWORD(wp) == ID_LOG_DETAIL_CLOSE || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ShowLogDetail(const logview::Entry& entry) {
    LogDetailDialog dlg{entry};
    auto instance = (HINSTANCE)GetWindowLongPtrW(mainWindow, GWLP_HINSTANCE);
    WNDCLASSW cls{}; cls.lpfnWndProc = LogDetailProc; cls.hInstance = instance;
    cls.lpszClassName = L"FolderProxyLogDetail"; cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = brushCanvas; RegisterClassW(&cls);
    RECT bounds{0, 0, S(640), S(452)}, owner{}; GetWindowRect(mainWindow, &owner);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_DLGMODALFRAME, currentDpi);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    RECT wa{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = max<int>(wa.left, min<int>(wa.right - width,  owner.left + (owner.right - owner.left - width) / 2));
    int y = max<int>(wa.top,  min<int>(wa.bottom - height, owner.top + (owner.bottom - owner.top - height) / 2));
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, cls.lpszClassName, L"日志详情", style,
        x, y, width, height, mainWindow, nullptr, instance, &dlg);
    if (!window) return;
    EnableWindow(mainWindow, FALSE); ShowWindow(window, SW_SHOW);
    MSG message{};
    while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    EnableWindow(mainWindow, TRUE); SetForegroundWindow(mainWindow);
}

static int HitTestSidebar(POINT pt) {
    for (int i = 0; i < 4; ++i) {
        if (PtInRect(&layout.navRect[i], pt)) return i;
    }
    if (PtInRect(&layout.sideStatusCard, pt)) return 4;
    return -1;
}

static void ShowSettings(HWND hwnd) {
    // WM_CLOSE hides the window without minimizing it. Preserve maximized state on reopen.
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    else if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOW);
    HWND popup = GetLastActivePopup(hwnd);
    SetForegroundWindow(popup && IsWindowVisible(popup) ? popup : hwnd);
}

static bool ActivateSettings(HWND existing) {
    if (!existing) return false;
    DWORD_PTR shown{};
    if (!SendMessageTimeoutW(existing, WM_SHOW_SETTINGS, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK,
                             1500, &shown) || !shown) return false;
    // The process launched by Explorer may have foreground rights the tray process lacks.
    HWND popup = GetLastActivePopup(existing);
    SetForegroundWindow(popup && IsWindowVisible(popup) ? popup : existing);
    return true;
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
            ui::DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, ui::kTextPrimary);
        SetBkColor((HDC)wp, ui::kCard);
        return (LRESULT)brushCard;
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)wp, ui::kCanvas);
        return (LRESULT)brushCanvas;
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lp;
        RECT rc{0, 0, S(780), S(620)};
        AdjustWindowRectExForDpi(&rc, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE,
                                 (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), (UINT)currentDpi);
        mmi->ptMinTrackSize.x = rc.right - rc.left;
        mmi->ptMinTrackSize.y = rc.bottom - rc.top;
        return 0;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) UpdateLayout(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{}; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
            if (HitTestSidebar(pt) >= 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_CONTEXTMENU:
        if (activeTab == 3 && ((HWND)wp == btnLogClear || (HWND)wp == logList)) {
            POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
            if (pt.x == -1 && pt.y == -1) {
                RECT rc{}; GetWindowRect((HWND)wp, &rc);
                pt = {rc.left, rc.bottom};
            }
            ShowLogClearMenu(hwnd, pt);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
        int hit = HitTestSidebar(pt);
        if (hit >= 0 && hit <= 3) { SelectTab(hit); return 0; }
        if (hit == 4) { SelectTab(2); return 0; }
        break;
    }
    case WM_MOUSELEAVE:
        trackingMouse = false;
        if (hoveredNav != -1) {
            hoveredNav = -1;
            InvalidateRect(hwnd, &layout.sidebar, FALSE);
        }
        return 0;
    case WM_NOTIFY: {
        auto* notification = (NMHDR*)lp;
        if (notification->hwndFrom == policyList) {
            if (notification->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    COLORREF baseBg = (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    cd->clrTextBk = baseBg;
                    if (cd->iSubItem == 0) {
                        cd->clrText = ui::kTextMuted;
                    } else if (cd->iSubItem == 1) {
                        cd->clrText = ui::kTextPrimary;
                    } else if (cd->iSubItem == 2 && row >= 0 && row < (int)policies.size()) {
                        const auto& act = policies[row].action;
                        if (act == "direct")      { cd->clrText = RGB(4, 120, 87);   cd->clrTextBk = RGB(236, 253, 245); }
                        else if (act == "block")  { cd->clrText = RGB(220, 38, 38);  cd->clrTextBk = RGB(254, 242, 242); }
                        else                      { cd->clrText = ui::kAccentDark;   cd->clrTextBk = ui::kAccentSoft; }
                    } else if (cd->iSubItem == 3) {
                        cd->clrText = (row >= 0 && row < (int)policies.size() && policies[row].action != "proxy") ? ui::kTextMuted : ui::kTextLabel;
                    } else {
                        cd->clrText = RGB(71, 85, 105);
                    }
                    return CDRF_NEWFONT;
                }
            }
            if (busy) break;
            if (notification->code == NM_DBLCLK) {
                int index = ListView_GetNextItem(policyList, -1, LVNI_SELECTED);
                if (index >= 0) EditPolicy(index);
            } else if (notification->code == LVN_BEGINDRAG) {
                policyDragIndex = ((NMLISTVIEW*)lp)->iItem;
                policyDragging = policyDragIndex >= 0;
                if (policyDragging) SetCapture(hwnd);
            }
            return 0;
        }
        if (notification->hwndFrom == sourceList) {
            if (notification->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    cd->clrTextBk = (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    if (cd->iSubItem == 1 && row >= 0 && row < (int)sources.size()) {
                        cd->clrText = sources[row].kind == "file" ? RGB(4, 120, 87) : ui::kAccentDark;
                    } else if (cd->iSubItem == 3) {
                        cd->clrText = ui::kTextMuted;
                    } else {
                        cd->clrText = ui::kTextPrimary;
                    }
                    return CDRF_NEWFONT;
                }
            } else if (notification->code == NM_DBLCLK && !busy) {
                PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(ID_SOURCES, BN_CLICKED), (LPARAM)btnSources);
            }
            return 0;
        }
        if (notification->hwndFrom == logList) {
            if (notification->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    COLORREF baseBg = (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    cd->clrTextBk = baseBg;
                    if (row >= 0 && row < (int)filteredLogIdx.size()) {
                        const auto& e = allLogEntries[filteredLogIdx[row]];
                        if (cd->iSubItem == 0) {
                            cd->clrText = ui::kTextMuted;
                        } else if (cd->iSubItem == 1) {
                            if (e.proto == L"TCP")      cd->clrText = ui::kAccent;
                            else if (e.proto == L"UDP") cd->clrText = RGB(124, 58, 237);
                            else if (e.kind == logview::Kind::Error) cd->clrText = RGB(220, 38, 38);
                            else if (e.kind == logview::Kind::Warn)  cd->clrText = RGB(180, 83, 9);
                            else cd->clrText = ui::kTextMuted;
                        } else if (cd->iSubItem == 2) {
                            cd->clrText = (e.target == L"—") ? ui::kTextMuted : ui::kTextPrimary;
                        } else if (cd->iSubItem == 3) {
                            cd->clrText = ui::kTextLabel;
                        } else {
                            switch (e.kind) {
                            case logview::Kind::Proxy:  cd->clrText = ui::kAccentDark;  cd->clrTextBk = ui::kAccentSoft; break;
                            case logview::Kind::Direct: cd->clrText = RGB(4, 120, 87);  cd->clrTextBk = RGB(236, 253, 245); break;
                            case logview::Kind::Block:  cd->clrText = RGB(220, 38, 38); cd->clrTextBk = RGB(254, 242, 242); break;
                            case logview::Kind::Warn:   cd->clrText = RGB(180, 83, 9);  cd->clrTextBk = RGB(255, 251, 235); break;
                            case logview::Kind::Error:  cd->clrText = RGB(185, 28, 28); cd->clrTextBk = RGB(254, 242, 242); break;
                            default:                    cd->clrText = ui::kTextMuted;   break;
                            }
                        }
                    }
                    return CDRF_NEWFONT;
                }
            } else if (notification->code == NM_DBLCLK) {
                int row = ListView_GetNextItem(logList, -1, LVNI_SELECTED);
                if (row >= 0 && row < (int)filteredLogIdx.size()) {
                    ShowLogDetail(allLogEntries[filteredLogIdx[row]]);
                }
            }
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (policyDragging) {
            POINT point{(short)LOWORD(lp), (short)HIWORD(lp)}; MapWindowPoints(hwnd, policyList, &point, 1);
            RECT bounds{}; GetClientRect(policyList, &bounds);
            if (point.y < S(28)) ListView_Scroll(policyList, 0, -S(24));
            else if (point.y > bounds.bottom - S(20)) ListView_Scroll(policyList, 0, S(24));
            LVHITTESTINFO hit{}; hit.pt = point;
            int target = ListView_HitTest(policyList, &hit);
            ListView_SetItemState(policyList, -1, 0, LVIS_DROPHILITED);
            if (target >= 0) ListView_SetItemState(policyList, target, LVIS_DROPHILITED, LVIS_DROPHILITED);
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS)); return 0;
        } else {
            POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
            int hit = HitTestSidebar(pt);
            if (hit != hoveredNav) {
                hoveredNav = hit;
                InvalidateRect(hwnd, &layout.sidebar, FALSE);
            }
            if (!trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                trackingMouse = true;
            }
        }
        break;
    case WM_LBUTTONUP:
        if (policyDragging) {
            POINT point{(short)LOWORD(lp), (short)HIWORD(lp)}; MapWindowPoints(hwnd, policyList, &point, 1);
            LVHITTESTINFO hit{}; hit.pt = point; int target = ListView_HitTest(policyList, &hit);
            RECT bounds{}; GetClientRect(policyList, &bounds);
            if (target < 0 && PtInRect(&bounds, point) && point.y > S(28)) target = (int)policies.size() - 1;
            int from = policyDragIndex; policyDragging = false; ReleaseCapture();
            ListView_SetItemState(policyList, -1, 0, LVIS_DROPHILITED);
            MovePolicy(from, target); return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        policyDragging = false; policyDragIndex = -1;
        ListView_SetItemState(policyList, -1, 0, LVIS_DROPHILITED); return 0;
    case WM_DPICHANGED: {
        currentDpi = HIWORD(wp);
        fonts.Create(currentDpi);
        ApplyFontsToControls();
        auto* suggested = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        RECT rc{}; GetClientRect(hwnd, &rc);
        UpdateLayout(rc.right - rc.left, rc.bottom - rc.top);
        return 0;
    }
    case WM_TIMER: if (!busy) { State(); UpdateTray(); if (activeTab == 3 && !logPaused) RefreshLogs(false); } return 0;
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
    case WM_SHOW_SETTINGS: ShowSettings(hwnd); return IsWindowVisible(hwnd);
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) TrayMenu();
        else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) ShowSettings(hwnd);
        return 0;
    case WM_DESTROY: KillTimer(hwnd, 1); RemoveTray(); PostQuitMessage(0); return 0;
    case WM_TASK_DONE: {
        std::unique_ptr<std::wstring> result((std::wstring*)lp);
        busy = false; for (HWND h : actions) EnableWindow(h, TRUE);
        if (result->rfind(L"操作失败：", 0) != 0) { try { Fill(); } catch (...) {} }
        State();
        InvalidateRect(hwnd, nullptr, FALSE);
        MessageBoxW(hwnd, result->c_str(), L"FolderProxy", MB_OK | MB_ICONINFORMATION); return 0;
    }
    case WM_COMMAND:
        if ((HWND)lp == logSearchEdit) {
            if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) {
                RECT r = layout.logSearchFrame; InflateRect(&r, S(4), S(4));
                InvalidateRect(hwnd, &r, FALSE);
                return 0;
            }
            if (HIWORD(wp) == EN_CHANGE) { ApplyLogFilter(); return 0; }
        }
        if (LOWORD(wp) == ID_LOG_FILTER && HIWORD(wp) == CBN_SELCHANGE) {
            RefreshLogs(true);
            return 0;
        }
        if (LOWORD(wp) == ID_LOG_PAUSE) {
            logPaused = !logPaused;
            SetWindowTextW(btnLogPause, logPaused ? L"继续" : L"暂停");
            if (auto it = ui::ButtonRegistry().find(btnLogPause); it != ui::ButtonRegistry().end()) {
                it->second.kind = logPaused ? ui::BtnKind::Tinted : ui::BtnKind::Secondary;
            }
            InvalidateRect(btnLogPause, nullptr, FALSE);
            InvalidateRect(hwnd, &layout.pageHeader, FALSE);
            if (!logPaused) RefreshLogs(true);
            return 0;
        }
        if (LOWORD(wp) == ID_LOG_REFRESH) { RefreshLogs(true); return 0; }
        if (LOWORD(wp) == ID_LOG_CLEAR) {
            bool isService = false;
            fs::path path = ActiveLogPath(isService);
            ULONGLONG offset = 0;
            if (auto it = logViewOffsets.find(path.wstring()); it != logViewOffsets.end()) offset = it->second;
            if (offset > 0 && allLogEntries.empty()) {
                RECT rc{}; GetWindowRect(btnLogClear, &rc);
                ShowLogClearMenu(hwnd, {rc.left, rc.bottom + S(2)});
            } else {
                ClearLogView();
            }
            return 0;
        }
        if (LOWORD(wp) == ID_LOG_CLEAR_VIEW) { ClearLogView(); return 0; }
        if (LOWORD(wp) == ID_LOG_SHOW_ALL)   { RestoreLogHistory(); return 0; }
        if (LOWORD(wp) == ID_LOG_CLEAR_DISK) { if (!previewMode) ClearLogDisk(hwnd); return 0; }
        if (LOWORD(wp) == ID_LOG_OPEN) {
            bool isSvc = false;
            fs::path lpth = ActiveLogPath(isSvc);
            if (fs::exists(lpth)) ShellExecuteW(hwnd, L"open", lpth.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            else MessageBoxW(hwnd, L"当前日志文件尚未生成。\n请先启动代理服务，或在“服务与保护”页开启“记录连接明细”并保存应用。", L"连接日志", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (busy) return 0;
        try {
            switch (LOWORD(wp)) {
            case ID_FAKE_IP: EditNetworkList(false); break;
            case ID_LAN_LINK: EditNetworkList(true); break;
            case ID_IPV6_TOGGLE:
                if (HIWORD(wp) == BN_CLICKED && SendMessageW(ipv6Check, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    try {
                        if (!PhysicalIpv6Available()) throw std::runtime_error("当前网络没有可用的物理 IPv6 默认路由");
                    } catch (const std::exception& e) {
                        SendMessageW(ipv6Check, BM_SETCHECK, BST_UNCHECKED, 0);
                        auto message = std::wstring(L"IPv6 未启用：") + Wide(e.what()) + L"。设置保持关闭。";
                        MessageBoxW(hwnd, message.c_str(), L"IPv6 不可用", MB_OK | MB_ICONWARNING);
                    }
                }
                break;
            case ID_SOURCES: {
                auto settings = Gather();
                if (ManageSources(hwnd, settings, fonts.body, currentDpi)) {
                    sources = settings.sources;
                    RefreshSourceList();
                    PopulateNodes(nodeCombo, settings, settings.selected);
                    RefreshPolicies();
                }
                break;
            }
            case ID_POLICY_ADD: EditPolicy(-1); break;
            case ID_POLICY_EDIT: {
                int index = ListView_GetNextItem(policyList, -1, LVNI_SELECTED);
                if (index >= 0) EditPolicy(index); break;
            }
            case ID_POLICY_DELETE: {
                int index = ListView_GetNextItem(policyList, -1, LVNI_SELECTED);
                if (index >= 0 && MessageBoxW(hwnd, L"删除选中的配置？保存并应用后生效。", L"删除配置", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                    policies.erase(policies.begin() + index); RefreshPolicies(min(index, (int)policies.size() - 1));
                }
                break;
            }
            case ID_POLICY_UP:
            case ID_POLICY_DOWN: {
                int index = ListView_GetNextItem(policyList, -1, LVNI_SELECTED);
                MovePolicy(index, index + (LOWORD(wp) == ID_POLICY_UP ? -1 : 1)); break;
            }
            case ID_REFRESH: {
                auto s = Gather();
                Task([s] { Save(s, true); return L"所有来源已重新读取，规则已校验并保存。"; }); break;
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
                    Save(s, false, false); InstallService(profile); profile = DataDir();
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
            case ID_TRAY_OPEN: ShowSettings(hwnd); break;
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
        if (ActivateSettings(FindWindowW(SettingsClass, nullptr))) return 0;
        auto file = ExeDir() / L"FolderProxy.exe";
        auto result = (INT_PTR)ShellExecuteW(nullptr, L"runas", file.c_str(), nullptr, ExeDir().c_str(), SW_SHOWNORMAL);
        if (result <= 32) throw std::runtime_error("Administrator launch was cancelled; no network changes were made");
        return 0;
    }
    if (!previewMode) {
        SetLastError(ERROR_SUCCESS);
        guiInstance = CreateMutexW(nullptr, TRUE, L"Local\\FolderProxy.SettingsWindow.Singleton");
        DWORD mutexError = GetLastError();
        if (!guiInstance) Check(mutexError, "Create single-instance mutex");
        if (mutexError == ERROR_ALREADY_EXISTS) {
            // The first process can own the mutex before its window exists.
            HWND existing{};
            for (int i = 0; i < 60 && !(existing = FindWindowW(SettingsClass, nullptr)); ++i)
                Sleep(50);
            if (!existing) throw std::runtime_error("FolderProxy settings are still starting. Please try again.");
            if (!ActivateSettings(existing)) {
                // Compatibility with an older, already running elevated UI.
                ShowWindowAsync(existing, IsIconic(existing) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(existing);
            }
            CloseHandle(guiInstance); guiInstance = nullptr;
            return 0;
        }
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
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&icc);

    ULONG_PTR gdipToken{};
    Gdiplus::GdiplusStartupInput gdipInput;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr);

    brushCanvas       = CreateSolidBrush(ui::kCanvas);
    brushCard         = CreateSolidBrush(ui::kCard);
    brushDisabledEdit = CreateSolidBrush(ui::kDisabledBg);

    currentDpi = (int)GetDpiForSystem();
    fonts.Create(currentDpi);
    appIconBig   = ui::CreateShieldIcon(48, false, false);
    appIconSmall = ui::CreateShieldIcon(20, false, false);

    WNDCLASSEXW cls{sizeof(cls)};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = instance;
    cls.lpszClassName = previewMode ? L"FolderProxySettingsPreview" : SettingsClass;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = brushCanvas;
    cls.hIcon = appIconBig;
    cls.hIconSm = appIconSmall;
    RegisterClassExW(&cls);

    DWORD winStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT rect{0, 0, S(960), S(670)};
    AdjustWindowRectExForDpi(&rect, winStyle, FALSE, 0, (UINT)currentDpi);
    int winW = rect.right - rect.left;
    int winH = rect.bottom - rect.top;

    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int maxW = max<int>(S(680), (int)(workArea.right - workArea.left) - S(32));
    int maxH = max<int>(S(520), (int)(workArea.bottom - workArea.top) - S(32));
    winW = min(winW, maxW);
    winH = min(winH, maxH);
    int posX = workArea.left + max<int>(0, (int)((workArea.right - workArea.left) - winW) / 2);
    int posY = workArea.top  + max<int>(0, (int)((workArea.bottom - workArea.top) - winH) / 2);

    mainWindow = CreateWindowExW(0, cls.lpszClassName, L"FolderProxy · 目录代理", winStyle,
        posX, posY, winW, winH, nullptr, nullptr, instance, nullptr);

    if (!mainWindow) throw std::runtime_error("Cannot create FolderProxy settings window");
    // Let a normal Explorer launch request display only, without another UAC prompt.
    if (!previewMode) ChangeWindowMessageFilterEx(mainWindow, WM_SHOW_SETTINGS, MSGFLT_ALLOW, nullptr);
    currentDpi = (int)GetDpiForWindow(mainWindow);
    fonts.Create(currentDpi);
    ui::ApplyFluentChrome(mainWindow, ui::kCanvas);
    SendMessageW(mainWindow, WM_SETICON, ICON_BIG, (LPARAM)appIconBig);
    SendMessageW(mainWindow, WM_SETICON, ICON_SMALL, (LPARAM)appIconSmall);

    trayMessage = WM_TRAY; taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    // Sidebar Save Button
    btnSave = ui::CreateFluentButton(mainWindow, instance, L"保存并应用", ID_SAVE, ui::BtnKind::Primary, ui::kSidebar, fonts.button, currentDpi);

    // Tab 0: Policy Table & Toolbar
    policyList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SetWindowTheme(policyList, L"Explorer", nullptr);
    ListView_SetExtendedListViewStyle(policyList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    {
        const wchar_t* titles[5] = {L"#", L"策略名称", L"动作", L"专属节点", L"匹配条件"};
        for (int i = 0; i < 5; ++i) {
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt = (i == 0 || i == 2) ? LVCFMT_CENTER : LVCFMT_LEFT;
            col.cx = S(100); col.pszText = const_cast<wchar_t*>(titles[i]);
            ListView_InsertColumn(policyList, i, &col);
        }
    }
    btnPolicyAdd    = ui::CreateFluentButton(mainWindow, instance, L"+ 新增策略", ID_POLICY_ADD, ui::BtnKind::Tinted, ui::kCard, fonts.button, currentDpi);
    btnPolicyEdit   = ui::CreateFluentButton(mainWindow, instance, L"编辑", ID_POLICY_EDIT, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnPolicyUp     = ui::CreateFluentButton(mainWindow, instance, L"上移", ID_POLICY_UP, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnPolicyDown   = ui::CreateFluentButton(mainWindow, instance, L"下移", ID_POLICY_DOWN, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnPolicyDelete = ui::CreateFluentButton(mainWindow, instance, L"删除", ID_POLICY_DELETE, ui::BtnKind::Danger, ui::kCard, fonts.button, currentDpi);
    defaultActionCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                         0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    for (const wchar_t* label : {L"未命中：直连", L"未命中：拦截", L"未命中：代理"})
        SendMessageW(defaultActionCombo, CB_ADDSTRING, 0, (LPARAM)label);
    SetWindowTheme(defaultActionCombo, L"Explorer", nullptr);
    connectionLogCheck = ui::CreateFluentToggle(mainWindow, instance, L"记录连接明细（域名、规则、出口）",
        0, ui::kCard, fonts.subtitle, currentDpi);
    ipv6Check = ui::CreateFluentToggle(mainWindow, instance, L"启用 IPv6（需物理网络支持）",
        ID_IPV6_TOGGLE, ui::kCard, fonts.subtitle, currentDpi);
    btnLan = ui::CreateFluentButton(mainWindow, instance, L"专网直连", ID_LAN_LINK,
        ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnFakeIp = ui::CreateFluentButton(mainWindow, instance, L"fake-IP 排除列表", ID_FAKE_IP,
        ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);

    // Tab 1: Sources & Default Node
    sourceList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_TABSTOP |
        LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SetWindowTheme(sourceList, L"Explorer", nullptr);
    ListView_SetExtendedListViewStyle(sourceList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    {
        const wchar_t* titles[4] = {L"来源名称", L"类型", L"节点数", L"链接 / 文件"};
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt = (i == 2) ? LVCFMT_CENTER : LVCFMT_LEFT;
            col.cx = S(100); col.pszText = const_cast<wchar_t*>(titles[i]);
            ListView_InsertColumn(sourceList, i, &col);
        }
    }
    btnSources = ui::CreateFluentButton(mainWindow, instance, L"管理来源", ID_SOURCES, ui::BtnKind::Tinted, ui::kCard, fonts.button, currentDpi);
    btnRefresh = ui::CreateFluentButton(mainWindow, instance, L"刷新全部", ID_REFRESH, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    nodeCombo  = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SetWindowTheme(nodeCombo, L"Explorer", nullptr);

    // Tab 2: Service & Protection
    btnInstall = ui::CreateFluentButton(mainWindow, instance, L"安装并启用", ID_INSTALL, ui::BtnKind::Success, ui::kCard, fonts.button, currentDpi);
    btnRecover = ui::CreateFluentButton(mainWindow, instance, L"重启服务", ID_RECOVER, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnLogs    = ui::CreateFluentButton(mainWindow, instance, L"打开数据目录", ID_LOGS, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnRemove  = ui::CreateFluentButton(mainWindow, instance, L"解除保护并卸载服务", ID_REMOVE, ui::BtnKind::Danger, ui::kCard, fonts.button, currentDpi);

    // Tab 3: Connection Logs
    logSearchEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP,
        0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)ID_LOG_SEARCH, instance, nullptr);
    SetWindowTheme(logSearchEdit, L"Explorer", nullptr);
    SendMessageW(logSearchEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"搜索域名、IP、命中规则或节点…");
    logFilterCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
        0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)ID_LOG_FILTER, instance, nullptr);
    for (const wchar_t* fLabel : {L"全部连接与事件", L"仅连接明细", L"仅代理", L"仅直连", L"仅拦截", L"仅警告 / 错误", L"系统服务日志"})
        SendMessageW(logFilterCombo, CB_ADDSTRING, 0, (LPARAM)fLabel);
    SendMessageW(logFilterCombo, CB_SETCURSEL, 0, 0);
    SetWindowTheme(logFilterCombo, L"Explorer", nullptr);
    btnLogPause   = ui::CreateFluentButton(mainWindow, instance, L"暂停", ID_LOG_PAUSE, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnLogRefresh = ui::CreateFluentButton(mainWindow, instance, L"刷新", ID_LOG_REFRESH, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnLogClear   = ui::CreateFluentButton(mainWindow, instance, L"清空", ID_LOG_CLEAR, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnLogOpen    = ui::CreateFluentButton(mainWindow, instance, L"打开文件", ID_LOG_OPEN, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    logList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_TABSTOP |
        LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
    SetWindowTheme(logList, L"Explorer", nullptr);
    ListView_SetExtendedListViewStyle(logList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    {
        const wchar_t* titles[5] = {L"时间", L"协议", L"目标地址", L"命中规则", L"出口 / 结果"};
        for (int i = 0; i < 5; ++i) {
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt = (i == 0 || i == 1) ? LVCFMT_CENTER : LVCFMT_LEFT;
            col.cx = S(100); col.pszText = const_cast<wchar_t*>(titles[i]);
            ListView_InsertColumn(logList, i, &col);
        }
    }

    actions = {btnRefresh, btnSources, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
               btnSave, btnInstall, btnRecover, btnLogs, btnRemove, btnFakeIp, btnLan, policyList, sourceList, nodeCombo, defaultActionCombo, connectionLogCheck, ipv6Check};

    ApplyFontsToControls();
    UpdateTabVisibility();

    RECT client{}; GetClientRect(mainWindow, &client);
    UpdateLayout(client.right - client.left, client.bottom - client.top);

    Fill(); State();
    if (previewMode) {
        for (HWND h : actions) EnableWindow(h, FALSE);
        for (HWND h : {btnSources, sourceList, nodeCombo, policyList, defaultActionCombo, connectionLogCheck, ipv6Check, btnFakeIp, btnLan, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
                       logSearchEdit, logFilterCombo, btnLogPause, btnLogRefresh, btnLogClear, btnLogOpen, logList}) EnableWindow(h, TRUE);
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
    ui::ButtonRegistry().clear();
    ui::ToggleRegistry().clear();
    nodeChoices.clear();
    fonts.Destroy();
    if (appIconBig) { DestroyIcon(appIconBig); appIconBig = nullptr; }
    if (appIconSmall) { DestroyIcon(appIconSmall); appIconSmall = nullptr; }
    if (brushCanvas) { DeleteObject(brushCanvas); brushCanvas = nullptr; }
    if (brushCard) { DeleteObject(brushCard); brushCard = nullptr; }
    if (brushDisabledEdit) { DeleteObject(brushDisabledEdit); brushDisabledEdit = nullptr; }
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    if (guiInstance) { CloseHandle(guiInstance); guiInstance = nullptr; }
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
            int result=Gui(instance,fs::path(argv[2])); LocalFree(argv); return result;
        }
        else if (count == 5 && wcscmp(argv[1],L"--check-lan")==0) {
            auto link = ParseLanLink(Utf8(argv[2]) + " " + Utf8(argv[3]));
            auto id = LanInterface(link);
            WriteFile(fs::path(argv[4]), "On-link route: " + link.local + " -> " + link.remote + ", interface LUID=" + std::to_string(id) + "\n");
        }
        else if (count == 3 && wcscmp(argv[1],L"--diagnose")==0) WriteFile(fs::path(argv[2]),GuardReport());
        else if (count == 3 && wcscmp(argv[1],L"--self-test")==0) {
            SelfTest(); WriteFile(fs::path(argv[2]),"PASS: opt-in LAN peer validation, exact local/remote/interface scope and persistence; fake-IP exclusions default migration, validation, normalization, deduplication, explicit empty list, config generation, encrypted persistence and WeChat loopback host; folder boundaries/case/subfolders; policy priority/actions; unmatched direct/block/proxy defaults and legacy migration; IPv6 default-off, user setting and encrypted persistence; optional connection logging level; dedicated nodes/reordering; source merging/isolation; IPv4/IPv6/CIDR/IP+port/URL conditions; IP priority and UDP reject fallback; invalid nodes/paths/domains/IPs/ports.\n");
        }
        else if (count == 3 && wcscmp(argv[1],L"--compile-profile")==0) CompileProfile(fs::path(argv[2]),false);
        else if (count == 5 && wcscmp(argv[1],L"--config-from-files")==0) {
            auto settingsNode = YAML::Load(ReadFile(fs::path(argv[2])));
            auto s = ParseSettings(settingsNode);
            WriteFile(fs::path(argv[4]),MakeConfig(s,ReadFile(fs::path(argv[3]))));
        }
        else if (count > 1) throw std::runtime_error("Unknown command line option");
        else if (count == 1) { int result = Gui(instance); LocalFree(argv); return result; }
        LocalFree(argv); return 0;
    } catch (const std::exception& e) {
        if(count==1 || (count>1 && (wcscmp(argv[1],L"--recover")==0))) MessageBoxW(nullptr,Wide(e.what()).c_str(),L"FolderProxy",MB_OK|MB_ICONERROR);
        else {
            auto log=ExeDir().parent_path()/L".codex"/L"logs"/L"cli-error.log";
            try{WriteFile(log,e.what());}catch(...){}
        }
        if (guiInstance) { CloseHandle(guiInstance); guiInstance = nullptr; }
        LocalFree(argv); return 1;
    }
}
