#include "common.h"
#include "ui_style.h"
#include "subscription_ui.h"
#include "log_view.h"
#include <shellapi.h>
#include <shlobj.h>
#include <future>
#include <iterator>
#include <sstream>
#include <functional>
#include <memory>
#include <unordered_map>

static HWND mainWindow{}, nodeCombo{}, chainCombo{}, routeSearch{}, defaultActionCombo{}, connectionLogCheck{}, ipv6Check{}, sourceList{};
static HWND btnRefresh{}, btnSources{}, btnSave{}, btnInstall{}, btnRecover{}, btnLogs{}, btnRemove{};
static HWND btnUpdateOne{}, intervalCombo{};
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
static std::future<std::wstring> pendingTask;
static bool reloadOnSuccess{}, installedOnSuccess{};
static bool previewMode{};
static bool policyDragging{};
static int policyDragIndex{-1};
static std::vector<Settings::Policy> policies;
static std::vector<Settings::Source> sources;
static NodeCatalog nodeCatalog;
static std::vector<subui::SourceState> sourceStates;
static int selectedSource{-1}, updatingSource{-1};
static bool syncingSources{}, automaticUpdate{};
static std::future<SourceRefresh> pendingSource;
static std::vector<std::string> fakeIpExclusions;
static std::string legacySubscription;
static std::string defaultAction{"direct"};
static std::unordered_map<HWND, std::vector<std::string>> nodeChoices;
static std::unordered_map<HWND, std::vector<std::string>> chainChoices;
static Links nodeChains, effectiveLinks;
static std::vector<HWND> actions;
static int currentDpi = 96;
static int activeTab = 0;   // 0=分流策略, 1=订阅与节点, 2=服务与保护, 3=连接日志
static int hoveredNav = -1; // -1=none, 0..3=nav items, 4=status, 5=subscription
static bool trackingMouse = false;
static std::wstring statusText;
static std::wstring badgeText;
static std::wstring sourceSummaryText;
static int statusTone = 0; // 0=neutral, 1=green, 2=amber, 3=red
static std::vector<logview::Entry> allLogEntries;
static std::vector<size_t> filteredLogIdx;
static logview::FileStamp lastLogStamp{};
static fs::path lastLogPath;
static std::unordered_map<std::wstring, logview::FileStamp> logViewOffsets;
static bool logPaused = false;
static bool logFileExists = false;
static const wchar_t* ActionLabel(const std::string& action);
static void RefreshLogs(bool force);
static void ApplyLogFilter();
static HANDLE guiInstance{};
static constexpr wchar_t SettingsClass[] = L"FolderProxySettings";

enum {ID_REFRESH=101, ID_ADD_FOLDER, ID_SAVE, ID_INSTALL, ID_REMOVE, ID_RECOVER, ID_LOGS, ID_SOURCES,
      ID_UPDATE_ONE, ID_INTERVAL,
      ID_DEFAULT_NODE=161, ID_CHAIN_FRONT, ID_ROUTE_SEARCH,
      ID_POLICY_ADD=301, ID_POLICY_EDIT, ID_POLICY_DELETE, ID_POLICY_UP, ID_POLICY_DOWN,
      ID_POLICY_EDITOR_SAVE=401, ID_POLICY_EDITOR_CANCEL, ID_POLICY_EDITOR_PICK, ID_EDITOR_NODE, ID_EDITOR_CHAIN,
      ID_IPV6_TOGGLE=501, ID_FAKE_IP, ID_LAN_LINK,
      ID_LOG_SEARCH=601, ID_LOG_FILTER, ID_LOG_PAUSE, ID_LOG_REFRESH, ID_LOG_CLEAR, ID_LOG_OPEN,
      ID_LOG_CLEAR_VIEW=610, ID_LOG_SHOW_ALL, ID_LOG_CLEAR_DISK,
      ID_LOG_DETAIL_COPY=620, ID_LOG_DETAIL_CLOSE,
      ID_TRAY_OPEN=201, ID_TRAY_RESTART, ID_TRAY_RESTORE, ID_TRAY_EXIT,
      WM_TRAY = WM_APP + 2, WM_SHOW_SETTINGS = WM_APP + 3};

struct MainLayout {
    RECT sidebar{};
    RECT emblem{};
    RECT navRect[4]{};
    RECT sideStatusCard{};
    RECT sideUsage{};
    RECT content{};
    RECT pageHeader{};
    // Tab 0: Policies
    RECT cardPolicies{};
    RECT policyFrame{};
    RECT fallbackBar{};
    // Tab 1: Sources & Default Node
    RECT cardSources{};
    RECT sourceFrame{};
    RECT cardUsage{};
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
static bool ShowUsageSummary() {
    return activeTab != 1 && selectedSource >= 0 && selectedSource < (int)sources.size()
        && layout.sideUsage.top > layout.navRect[3].bottom + S(10) && sources[selectedSource].kind == "https";
}

static void ApplyFontsToControls() {
    for (HWND h : {nodeCombo, chainCombo, routeSearch, intervalCombo, defaultActionCombo, policyList, sourceList, logList, logSearchEdit, logFilterCombo}) {
        if (h) SendMessageW(h, WM_SETFONT, (WPARAM)fonts.body, TRUE);
    }
    for (HWND h : {btnRefresh, btnSources, btnUpdateOne, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
                   btnSave, btnInstall, btnRecover, btnLogs, btnRemove, btnFakeIp, btnLan, btnLogPause, btnLogRefresh, btnLogClear, btnLogOpen}) {
        if (h) ui::UpdateButtonStyle(h, fonts.button, currentDpi);
    }
    for (HWND h : {connectionLogCheck, ipv6Check}) {
        if (h) ui::UpdateToggleStyle(h, fonts.subtitle, currentDpi);
    }
    for (HWND cb : {nodeCombo, chainCombo, defaultActionCombo, logFilterCombo, intervalCombo})
        if (cb) ui::StyleCombo(cb, currentDpi);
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
    bool registered = statusText.find(L"持久保护已登记") != std::wstring::npos;
    if (statusText.find(L"无法查询") != std::wstring::npos) {
        statusTone = 3;
        badgeText = L"保护状态未知";
    } else if (statusText.find(L"尚未安装") == 0) {
        statusTone = registered ? 3 : 0;
        badgeText = registered ? L"服务缺失 · 有过滤规则" : L"未安装服务";
    } else if (!registered) {
        statusTone = 3;
        badgeText = L"未启用系统保护";
    } else if (statusText.find(L"服务运行中") == 0 && statusText.find(L"TUN 已建立") != std::wstring::npos) {
        statusTone = 1;
        badgeText = L"运行中 · TUN 就绪";
    } else if (statusText.find(L"等待 TUN") != std::wstring::npos || statusText.find(L"正在启动") != std::wstring::npos) {
        statusTone = 2;
        badgeText = L"启动中 · 等待 TUN";
    } else if (statusText.find(L"服务已停止") == 0) {
        statusTone = 3;
        badgeText = L"已停止 · 保护保留";
    } else {
        statusTone = 2;
        badgeText = L"服务状态变化中";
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
    show({sourceList, btnSources, btnRefresh, nodeCombo, chainCombo, routeSearch}, activeTab == 1);
    show({btnUpdateOne, intervalCombo}, activeTab == 1 && selectedSource >= 0 && sources[selectedSource].kind == "https");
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
    int wNode   = std::clamp(totalW * 31 / 100, S(170), S(330));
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
    int total = max(S(468), (int)(rc.right - rc.left) - S(3));
    int widths[]{0, std::clamp(total * 13 / 100, S(62), S(104)),
                    std::clamp(total / 10, S(48), S(76)), std::clamp(total * 18 / 100, S(93), S(156)),
                    std::clamp(total * 18 / 100, S(94), S(144)), std::clamp(total * 16 / 100, S(82), S(142))};
    widths[0] = total;
    for (int i = 1; i < 6; ++i) widths[0] -= widths[i];
    for (int i = 0; i < 6; ++i) ListView_SetColumnWidth(sourceList, i, widths[i]);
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

    int navX = S(12), navW = sideW - S(24), navH = S(44), navY = S(86), navGap = S(7);
    for (int i = 0; i < 4; ++i) {
        layout.navRect[i] = {navX, navY + i * (navH + navGap), navX + navW, navY + i * (navH + navGap) + navH};
    }

    int saveH = S(38);
    int saveY = clientH - S(18) - saveH;
    int statusCardH = S(54);
    layout.sideStatusCard = {navX, saveY - S(10) - statusCardH, navX + navW, saveY - S(10)};
    layout.sideUsage = {navX, layout.sideStatusCard.top - S(112), navX + navW, layout.sideStatusCard.top - S(10)};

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
    int cardNodeH = S(120);
    int cardGap = S(12);
    layout.cardDefaultNode = {contentX, bodyBottom - cardNodeH, contentX + contentW, bodyBottom};
    int usageBottom = layout.cardDefaultNode.top - cardGap;
    layout.cardUsage = {contentX, usageBottom - S(212), contentX + contentW, usageBottom};
    layout.cardSources = {contentX, bodyTop, contentX + contentW, layout.cardUsage.top - cardGap};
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
    int cardSvcH = S(340);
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

    HDWP hdwp = BeginDeferWindowPos(32);
    auto comboY = [](HWND h, int center) {
        RECT r{}; GetWindowRect(h, &r);
        return center - (r.bottom - r.top) / 2;
    };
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
    int fbComboY = comboY(defaultActionCombo, (layout.fallbackBar.top + layout.fallbackBar.bottom) / 2);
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
    int ctrlRight = layout.cardUsage.right - P;
    move(btnUpdateOne, ctrlRight - S(88), layout.cardUsage.top + S(15), S(88), S(32));
    move(intervalCombo, ctrlRight - S(220), comboY(intervalCombo, layout.cardUsage.top + S(31)), S(122), S(340));
    const int left = contentX + P, split = (left + ctrlRight) / 2;
    const int midY = layout.cardDefaultNode.top + S(62);
    move(routeSearch,ctrlRight-S(126),layout.cardDefaultNode.top+S(14),S(120),S(19));
    move(chainCombo, left, comboY(chainCombo, midY), split - S(18) - left, S(320));
    move(nodeCombo, split + S(18), comboY(nodeCombo, midY), ctrlRight - split - S(18), S(320));
    for (auto box : {chainCombo,nodeCombo}) SendMessageW(box, CB_SETDROPPEDWIDTH, S(430), 0);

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
    move(logFilterCombo, lx, comboY(logFilterCombo, logTbY + logTbH / 2), wFilter, S(240)); lx += wFilter + lGap;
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
    if (activeTab == 3 && (!logPaused || lastLogPath.empty())) RefreshLogs(true);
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

static void DrawPath(HDC dc, int x, int y, int width, HWND out, HWND front);

static void PaintMainWindow(HWND hwnd, HDC printTarget = nullptr) {
    PAINTSTRUCT ps{};
    HDC hdc = printTarget ? printTarget : BeginPaint(hwnd, &ps);
    RECT client{};
    GetClientRect(hwnd, &client);
    int w = client.right - client.left;
    int h = client.bottom - client.top;
    if (w <= 0 || h <= 0) { if (!printTarget) EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    FillRect(mem, &client, brushCanvas);
    SetBkMode(mem, TRANSPARENT);

    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        // The lower end matches the owner-drawn Save button's background.
        Gdiplus::LinearGradientBrush sideBg(Gdiplus::PointF(0.f, 0.f), Gdiplus::PointF(0.f, (float)h),
                                           ui::ToGdip(RGB(30, 49, 80)), ui::ToGdip(ui::kSidebar));
        g.FillRectangle(&sideBg, 0, 0, (int)layout.sidebar.right, h);
        Gdiplus::Pen sideLine(ui::ToGdip(ui::kNavMuted, 52), 1.0f);
        g.DrawLine(&sideLine, S(19), S(69), (int)layout.sidebar.right - S(19), S(69));

        // Brand emblem & title
        ui::DrawShieldGlyph(g, (float)layout.emblem.left, (float)layout.emblem.top,
                            (float)(layout.emblem.right - layout.emblem.left), false, false);
        ui::DrawTextAt(mem, fonts.title, ui::kCard, layout.emblem.right + S(10), S(15), L"FolderProxy", currentDpi);
        ui::DrawTextAt(mem, fonts.badge, ui::kNavMuted, layout.emblem.right + S(10), S(40), L"目录分流代理", currentDpi);

        // Sidebar navigation items
        const wchar_t* navLabels[4] = {L"分流策略", L"订阅与节点", L"服务与保护", L"连接日志"};
        for (int i = 0; i < 4; ++i) {
            RECT r = layout.navRect[i];
            bool active = (activeTab == i);
            bool hover  = (hoveredNav == i);
            if (active || hover) {
                Gdiplus::GraphicsPath p;
                ui::AddRoundedRect(p, (float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top), (float)S(8));
                Gdiplus::SolidBrush fb(ui::ToGdip(active ? RGB(45, 75, 112) : RGB(41, 62, 94)));
                g.FillPath(&fb, &p);
            }
            if (active) {
                Gdiplus::GraphicsPath bar;
                ui::AddRoundedRect(bar, (float)(r.left + S(2)), (float)(r.top + S(10)), (float)S(3), (float)(r.bottom - r.top - S(20)), (float)S(2));
                Gdiplus::SolidBrush ab(ui::ToGdip(ui::kNavActive));
                g.FillPath(&ab, &bar);
            }
            COLORREF iconCol = active ? ui::kNavActive : ui::kNavMuted;
            COLORREF textCol = active || hover ? ui::kCard : RGB(204, 218, 237);
            float iconSz = (float)S(18);
            DrawNavIcon(g, i, (float)(r.left + S(14)), (float)r.top + ((float)(r.bottom - r.top) - iconSz) * 0.5f, iconSz, iconCol);
            RECT tr{r.left + S(40), r.top, r.right - S(8), r.bottom};
            HGDIOBJ oldF = SelectObject(mem, active ? fonts.navActive : fonts.nav);
            SetTextColor(mem, textCol);
            DrawTextW(mem, navLabels[i], (int)wcslen(navLabels[i]), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            SelectObject(mem, oldF);
        }

        if (ShowUsageSummary())
            subui::DrawSummary(mem, g, fonts, layout.sideUsage, currentDpi, sources[selectedSource],
                nodeCatalog.UsageAt(sources, selectedSource), sourceStates[selectedSource], hoveredNav == 5);
        // Sidebar bottom live status card
        COLORREF bFill{}, bBorder{}, bDot{}, bText{};
        ui::GetStatusColors(statusTone, bFill, bBorder, bDot, bText);
        {
            RECT r = layout.sideStatusCard;
            Gdiplus::GraphicsPath sp;
            ui::AddRoundedRect(sp, (float)r.left, (float)r.top, (float)(r.right - r.left) - 1.0f, (float)(r.bottom - r.top) - 1.0f, (float)S(9));
            Gdiplus::SolidBrush sf(ui::ToGdip(hoveredNav == 4 ? RGB(43, 64, 97) : RGB(31, 47, 75)));
            g.FillPath(&sf, &sp);
            Gdiplus::Pen sb(ui::ToGdip(ui::kNavMuted, hoveredNav == 4 ? 120 : 55), 1.0f);
            g.DrawPath(&sb, &sp);

            float d = (float)S(8);
            float dx = (float)(r.left + S(12));
            float dy = (float)(r.top + S(14));
            Gdiplus::SolidBrush dHalo(ui::ToGdip(bDot, 55));
            g.FillEllipse(&dHalo, dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f);
            Gdiplus::SolidBrush dFill(ui::ToGdip(bDot));
            g.FillEllipse(&dFill, dx, dy, d, d);

            ui::DrawTextAt(mem, fonts.label, ui::kCard, r.left + S(27), r.top + S(9),
                           badgeText, currentDpi, (r.right - r.left) - S(34));
            ui::DrawTextAt(mem, fonts.badge, ui::kNavMuted, r.left + S(27), r.top + S(29),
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
                           L"选择来源查看用量与有效期 · 自动更新仅在设置窗口或托盘运行时生效", currentDpi, cw);

            ui::DrawCard(g, layout.cardSources, currentDpi);
            int sx = layout.cardSources.left + S(18);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardSources.top + S(17), L"节点来源", currentDpi);
            if (!sourceSummaryText.empty()) {
                ui::DrawPill(mem, g, fonts.badge, sx + S(92), layout.cardSources.top + S(15), S(24),
                             ui::kAccentSoft, ui::kAccentBorder, ui::kAccent, ui::kAccentDark, sourceSummaryText, currentDpi, false);
            }
            ui::DrawTableFrame(g, layout.sourceFrame, currentDpi);
            const bool selected = selectedSource >= 0 && selectedSource < (int)sources.size();
            auto info = selected ? nodeCatalog.UsageAt(sources, selectedSource) : sub::Usage{};
            subui::DrawUsage(mem, g, fonts, layout.cardUsage, currentDpi,
                selected ? &sources[selectedSource] : nullptr, &info,
                selected ? &sourceStates[selectedSource] : nullptr, selected && selectedSource == updatingSource);

            ui::DrawCard(g, layout.cardDefaultNode, currentDpi);
            int y = layout.cardDefaultNode.top;
            ui::DrawInputFrame(g,{layout.cardDefaultNode.right-S(152),y+S(9),
                layout.cardDefaultNode.right-S(18),y+S(37)},routeSearch,currentDpi);
            int split = (layout.cardDefaultNode.left + layout.cardDefaultNode.right) / 2;
            ui::DrawSectionTitle(mem,g,fonts.section,sx,y+S(14),L"前置节点",currentDpi);
            ui::DrawTextAt(mem,fonts.subtitle,ui::kTextMuted,sx+S(87),y+S(16),L"可选",currentDpi);
            ui::DrawSectionTitle(mem,g,fonts.section,split+S(18),y+S(14),L"默认出口",currentDpi);
            ui::DrawTextAt(mem,fonts.section,ui::kAccent,split-S(9),y+S(52),L"→",currentDpi);
            DrawPath(mem,sx,y+S(88),layout.cardDefaultNode.right-S(18)-sx,nodeCombo,chainCombo);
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
            std::wstring notice = L"未命中：" + std::wstring(ActionLabel(action)) +
                (action == "direct" ? L"（经 TUN，不走代理节点）" : L"") +
                L"。内核不可用时暂停外网，关闭窗口不停止服务。";
            DrawTextW(mem, notice.c_str(), (int)notice.size(), &ntr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(mem, oldNF);

            // Runtime Options Card (Connection Log & IPv6 toggles)
            ui::DrawCard(g, layout.cardOptions, currentDpi);
            ui::DrawSectionTitle(mem, g, fonts.section, sx, layout.cardOptions.top + S(13), L"运行选项", currentDpi);
            struct OptRowInfo { const wchar_t* title; const wchar_t* desc; };
            const OptRowInfo optRows[2] = {
                {L"记录连接明细", L"排查时开启，记录进程、域名和分流结果；关闭可减少开销"},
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
            if (auto it = logViewOffsets.find(lastLogPath.wstring()); it != logViewOffsets.end() && it->second.size) isViewCleared = true;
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
    if (!printTarget) EndPaint(hwnd, &ps);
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
static HWND RouteSearch(HWND parent,HINSTANCE instance) {
    HWND search=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_TABSTOP|ES_AUTOHSCROLL,
        0,0,1,1,parent,(HMENU)(INT_PTR)ID_ROUTE_SEARCH,instance,nullptr);
    SendMessageW(search,WM_SETFONT,(WPARAM)fonts.body,TRUE);
    SendMessageW(search,EM_SETCUEBANNER,TRUE,(LPARAM)L"筛选来源或节点…");
    SendMessageW(search,EM_SETLIMITTEXT,100,0);
    return search;
}
static bool MatchNode(const std::wstring& label,const std::wstring& query) {
    return query.empty() || FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,
        label.c_str(),-1,query.c_str(),-1,nullptr,nullptr,nullptr,0)>=0;
}
static void PopulateNodes(HWND combo, const std::string& selected, bool allowDefault = false) {
    auto filter = Text(GetDlgItem(GetParent(combo),ID_ROUTE_SEARCH));
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    auto& choices = nodeChoices[combo]; choices.clear();
    int choose = -1;
    if (allowDefault && !nodeCatalog.keys.empty()) {
        if (SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"跟随默认节点") >= 0) {
            choices.emplace_back();
            if (selected.empty()) choose = 0;
        }
    }
    for (const auto& name : nodeCatalog.keys) {
        const auto& label = nodeCatalog.labels.at(name);
        if (name!=selected && !MatchNode(label,filter)) continue;
        int index = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
        if (index < 0) continue;
        choices.push_back(name);
        if (name == selected || (selected.empty() && choose < 0)) choose = index;
    }
    if (choose < 0 && !selected.empty()) {
        auto label = nodeCatalog.Label(selected) + L" （已不存在，请重选）";
        choose = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
        if (choose >= 0) { choices.push_back(selected); SendMessageW(combo, CB_SETITEMDATA, choose, 1); }
    }
    SendMessageW(combo, CB_SETCURSEL, choose, 0);
}
static std::string ChosenNode(HWND combo) {
    int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    const auto& choices = nodeChoices[combo];
    return index >= 0 && index < (int)choices.size() ? choices[index] : "";
}
static void PopulateChainNodes(HWND combo, const std::string& target, const std::string& selected) {
    const bool visible = (GetWindowLongPtrW(combo,GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible) SendMessageW(combo, WM_SETREDRAW, FALSE, 0);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    auto& choices = chainChoices[combo];
    choices.clear();
    int choose = -1;
    auto add = [&](const std::string& key,const std::wstring& label) {
        const int idx = (int)SendMessageW(combo,CB_ADDSTRING,0,(LPARAM)label.c_str());
        if (idx < 0) return;
        choices.push_back(key);
        if (key == selected) choose = idx;
    };
    const bool policy = combo != chainCombo;
    if (policy) add("inherit",L"跟随默认前置");
    add("",policy ? L"使用出口自身设置" : nodeCatalog.links.count(target) ? L"使用来源链路" : L"节点原配置 · 无前置");
    add("off",L"关闭前置 · 仅用出口");
    auto filter=Text(GetDlgItem(GetParent(combo),ID_ROUTE_SEARCH));
    for (const auto& key : nodeCatalog.keys) {
        const auto& label=nodeCatalog.labels.at(key);
        if (key != target && (selected=="via:"+key || MatchNode(label,filter))) add("via:"+key,label);
    }
    if (choose < 0 && !selected.empty()) {
        const auto key = selected.rfind("via:",0)==0 ? selected.substr(4) : selected;
        add(selected, nodeCatalog.Label(key)+(key == target ? L"（与出口相同）" : L"（已失效）"));
        if (choose >= 0) SendMessageW(combo, CB_SETITEMDATA, choose, 1);
    }
    SendMessageW(combo, CB_SETCURSEL, choose, 0);
    if (visible) SendMessageW(combo, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(combo,nullptr,TRUE);
}
static std::string ChosenChain(HWND combo) {
    int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    const auto& choices = chainChoices[combo];
    return index >= 0 && index < (int)choices.size() ? choices[index] : "";
}
static void UpdateLinks() {
    effectiveLinks = nodeCatalog.links;
    for (const auto& entry : nodeChains) effectiveLinks[entry.first] = entry.second;
    InvalidateRect(mainWindow,&layout.cardDefaultNode,FALSE);
}
static void SyncChainCombo(const std::string& node) {
    if (!chainCombo) return;
    auto it = nodeChains.find(node);
    PopulateChainNodes(chainCombo,node,it == nodeChains.end() ? "" : it->second == "DIRECT" ? "off" : "via:"+it->second);
    UpdateLinks();
}
static void StoreChainChoice() {
    const auto node = ChosenNode(nodeCombo);
    if (node.empty()) return;
    const auto choice = ChosenChain(chainCombo);
    if (choice.empty()) nodeChains.erase(node);
    else nodeChains[node] = choice == "off" ? "DIRECT" : choice.substr(4);
    UpdateLinks();
}
static std::wstring PathText(std::string target, const std::string& choice, bool compact = false) {
    auto base = ChosenNode(nodeCombo);
    if (target.empty()) target = base;
    auto path = ProxyPath(target,choice,base,effectiveLinks);
    std::wstring text;
    for (const auto& key : path) {
        if (!nodeCatalog.labels.count(key)) throw std::runtime_error("节点已失效：" + key);
        if (!text.empty()) text += L"  →  ";
        text += compact ? Wide(nodeCatalog.refs.at(key).local) : nodeCatalog.Label(key);
    }
    return compact ? text : std::to_wstring(path.size()) + L" 跳   ·   " + text;
}
static void DrawPath(HDC dc, int x, int y, int width, HWND out, HWND front) {
    std::wstring text;
    auto color = ui::kAccentDark;
    try {
        if (nodeCatalog.keys.empty()) { color=ui::kTextMuted; text=L"导入节点后，可在这里组合默认链路"; }
        else if (!IsWindowEnabled(out) && out != nodeCombo) { color=ui::kTextMuted; text=L"直连与拦截不经过代理节点"; }
        else text=PathText(ChosenNode(out),out==nodeCombo ? "" : ChosenChain(front));
    } catch (const std::exception& e) { color=RGB(180,57,31); text=DisplayText(e.what()); }
    ui::DrawTextAt(dc,fonts.label,color,x,y,text,currentDpi,width);
}
static Settings Gather() {
    Settings s; s.subscription = legacySubscription; s.selected = ChosenNode(nodeCombo);
    int fallback = (int)SendMessageW(defaultActionCombo, CB_GETCURSEL, 0, 0);
    if (fallback < 0 || fallback > 2) throw std::runtime_error("请选择未命中规则的处理动作");
    s.defaultAction = fallback == 1 ? "block" : fallback == 2 ? "proxy" : "direct";
    s.connectionLogging = connectionLogCheck && SendMessageW(connectionLogCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    s.ipv6Enabled = ipv6Check && SendMessageW(ipv6Check, BM_GETCHECK, 0, 0) == BST_CHECKED;
    s.fakeIpExclusions = fakeIpExclusions;
    s.lan = lanLink;
    for (const auto& [node, front] : nodeChains)
        if (nodeCatalog.labels.count(node) && !front.empty()) s.chains[node] = front;
    s.sources = sources; s.policies = policies;
    if (!sources.empty()) {
        s.subscription.clear();
        for (const auto& source : sources)
            if (source.id == "legacy" && source.kind == "https") s.subscription = source.location;
    }
    return s;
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
static void SyncSourceControls(bool resetCombo = true) {
    if (!intervalCombo || !btnUpdateOne) return;
    const bool online = selectedSource >= 0 && selectedSource < (int)sources.size() && sources[selectedSource].kind == "https";
    const bool editable = online && !busy && updatingSource < 0;
    ShowWindow(intervalCombo, activeTab == 1 && online ? SW_SHOW : SW_HIDE);
    ShowWindow(btnUpdateOne, activeTab == 1 && online ? SW_SHOW : SW_HIDE);
    EnableWindow(intervalCombo, editable);
    EnableWindow(btnUpdateOne, editable && !previewMode && !sourceStates[selectedSource].Pending(sources[selectedSource]));
    if (online && resetCombo) subui::SelectInterval(intervalCombo, sources[selectedSource].refreshMinutes);
    if (activeTab == 1) InvalidateRect(mainWindow, &layout.cardUsage, FALSE);
    else InvalidateRect(mainWindow, &layout.sideUsage, FALSE);
}
static void UpdateScheduleLabel(int row) {
    auto label = subui::ScheduleLabel(sources[row], sourceStates[row], row == updatingSource);
    SetCell(sourceList, row, 5, label);
}
static void ChangeInterval() {
    if (selectedSource < 0 || updatingSource >= 0 || sources[selectedSource].kind != "https") return;
    int index = (int)SendMessageW(intervalCombo, CB_GETCURSEL, 0, 0);
    if (index < 0) return;
    unsigned minutes = (unsigned)SendMessageW(intervalCombo, CB_GETITEMDATA, index, 0);
    auto& source = sources[selectedSource];
    const bool custom = minutes == sub::MaxMinutes + 1;
    if (custom) minutes = subui::CustomInterval(mainWindow, fonts, currentDpi, source.refreshMinutes);
    if (sub::ValidInterval(minutes)) source.refreshMinutes = minutes;
    UpdateScheduleLabel(selectedSource);
    SyncSourceControls(custom);
}
static void RefreshSourceSummary() {
    sourceSummaryText = std::to_wstring(sources.size()) + L" 个来源";
    if (!sources.empty()) sourceSummaryText += L" · " + std::to_wstring(nodeCatalog.keys.size()) + L" 个节点";
    if (mainWindow && activeTab == 1) InvalidateRect(mainWindow, &layout.cardSources, FALSE);
}
static void RefreshQuotaRow(int i) {
    const auto info = nodeCatalog.UsageAt(sources, i);
    const bool online = sources[i].kind == "https";
    SetCell(sourceList, i, 2, std::to_wstring(nodeCatalog.counts[i]));
    SetCell(sourceList, i, 3, online ? subui::Quota(info) : L"—");
    SetCell(sourceList, i, 4, online ? subui::Expires(info) : L"—");
}
static void RefreshSourceList(int selection) {
    RefreshSourceSummary();
    if (!sourceList) return;
    syncingSources = true;
    if (activeTab == 1) SendMessageW(sourceList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(sourceList);
    for (int i = 0; i < (int)sources.size(); ++i) {
        const auto& src = sources[i];
        auto name = Wide(src.name);
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = i; item.pszText = name.data();
        ListView_InsertItem(sourceList, &item);
        SetCell(sourceList, i, 1, src.kind == "file" ? L"文件" : L"HTTPS");
        RefreshQuotaRow(i);
        UpdateScheduleLabel(i);
    }
    selectedSource = sources.empty() ? -1 : std::clamp(selection, 0, (int)sources.size() - 1);
    if (selectedSource >= 0) {
        ListView_SetItemState(sourceList, selectedSource, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(sourceList, selectedSource, FALSE);
    }
    if (activeTab == 1) SendMessageW(sourceList, WM_SETREDRAW, TRUE, 0);
    syncingSources = false;
    ResizeSourceColumns();
    SyncSourceControls();
    InvalidateRect(sourceList, nullptr, TRUE);
}
static void RefreshPolicies(int selection = -1) {
    if (activeTab == 0) SendMessageW(policyList, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(policyList);
    for (size_t i = 0; i < policies.size(); ++i) {
        auto number = std::to_wstring(i + 1);
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = (int)i; item.pszText = number.data();
        ListView_InsertItem(policyList, &item);
        const auto& p = policies[i];
        SetCell(policyList, (int)i, 1, Wide(p.name));
        SetCell(policyList, (int)i, 2, ActionLabel(p.action));
        std::wstring path=L"—";
        if (p.action=="proxy") {
            try { path=PathText(p.node,p.front,true); }
            catch (const std::exception& ex) { path=L"待修复 · "+DisplayText(ex.what()); }
        }
        SetCell(policyList,(int)i,3,path);
        SetCell(policyList, (int)i, 4, FormatPolicyConditions(p));
    }
    if (selection >= 0 && selection < (int)policies.size()) {
        ListView_SetItemState(policyList, selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(policyList, selection, FALSE);
    }
    if (activeTab == 0) SendMessageW(policyList, WM_SETREDRAW, TRUE, 0);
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
    if (!scm) WinError(GetLastError(), "Query service manager");
    SC_HANDLE svc = OpenServiceW(scm, ServiceName, SERVICE_QUERY_STATUS);
    auto error = svc ? ERROR_SUCCESS : GetLastError();
    if (svc) CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (error != ERROR_SERVICE_DOES_NOT_EXIST) Check(error, "Query installed service");
    return svc != nullptr;
}
static void SetSources(Settings& settings, bool fromDisk = false) {
    auto catalog = IndexSources(settings.sources);
    std::vector<subui::SourceState> next;
    int selection = -1, changed = -1, firstOnline = -1;
    for (int i = 0; i < (int)settings.sources.size(); ++i) {
        const auto& src = settings.sources[i];
        if (firstOnline < 0 && src.kind == "https") firstOnline = i;
        auto& state = next.emplace_back();
        if (fromDisk) { state.saved = true; state.savedMinutes = src.refreshMinutes; }
        for (int j = 0; j < (int)sources.size(); ++j) {
            const auto& old = sources[j];
            if (old.id != src.id) continue;
            if (j == selectedSource) selection = i;
            if (!fromDisk && old.location == src.location && old.kind == src.kind && old.name == src.name
                && old.updatedAt == src.updatedAt && old.body == src.body && old.usage == src.usage) state = sourceStates[j];
            break;
        }
        if (!state.saved) changed = i;
    }
    if (changed >= 0) selection = changed;
    if (selection < 0 && !settings.selected.empty()) {
        auto chosen = std::find(catalog.keys.begin(), catalog.keys.end(), settings.selected);
        if (chosen != catalog.keys.end()) {
            auto offset = (size_t)(chosen - catalog.keys.begin());
            for (int i = 0; i < (int)settings.sources.size(); ++i) {
                if (offset < catalog.counts[i]) {
                    if (settings.sources[i].kind == "https") selection = i;
                    break;
                }
                offset -= catalog.counts[i];
            }
        }
    }
    if (selection < 0) selection = firstOnline;
    nodeCatalog = std::move(catalog);
    sourceStates = std::move(next);
    sources = std::move(settings.sources);
    lastLogPath.clear();
    RefreshSourceList(selection);
    PopulateNodes(nodeCombo, settings.selected);
    SyncChainCombo(ChosenNode(nodeCombo));
    RefreshPolicies();
}
static void Fill() {
    auto s = ReadSettings(profile);
    nodeChains = s.chains;
    legacySubscription = s.subscription;
    defaultAction = s.defaultAction;
    fakeIpExclusions = s.fakeIpExclusions;
    lanLink = s.lan;
    if (s.sources.empty() && fs::exists(profile / L"subscription.dat")) {
        Settings::Source source; source.id = "legacy"; source.name = Utf8(L"原有订阅"); source.kind = "https";
        source.location = s.subscription; source.body = ReadSecret(profile / L"subscription.dat");
        s.sources.push_back(std::move(source));
    }
    policies = std::move(s.policies);
    SetSources(s, true);
    SendMessageW(defaultActionCombo, CB_SETCURSEL,
        defaultAction == "block" ? 1 : defaultAction == "proxy" ? 2 : 0, 0);
    SendMessageW(connectionLogCheck, BM_SETCHECK, s.connectionLogging ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(ipv6Check, BM_SETCHECK, s.ipv6Enabled ? BST_CHECKED : BST_UNCHECKED, 0);
}
static void State() {
    if (previewMode) return;
    auto s = ServiceState();
    try { s += GuardPresent() ? L" · 持久保护已登记" : L" · 未启用系统保护"; }
    catch (...) { s += L" · 无法查询过滤规则"; }
    if (s != statusText) SetStatusDisplay(s);
}
static HICON MakeTrayIcon(bool running) {
    return ui::CreateShieldIcon(32, true, running);
}
static void UpdateTray() {
    static std::wstring lastTip;
    bool running = statusTone == 1;
    auto tip = std::wstring(L"FolderProxy · ") + statusText;
    if (selectedSource >= 0 && sources[selectedSource].kind == "https") {
        auto info = nodeCatalog.UsageAt(sources, selectedSource);
        if (info.Left() || info.expire) {
            tip += L"\n所选订阅";
            if (info.Left()) tip += L" · 剩余 " + subui::Quota(info);
            if (info.expire) tip += *info.expire ? L" · " + sub::Date(*info.expire) + L" 到期" : L" · 无固定期限";
        }
    }
    if (std::any_of(sourceStates.begin(), sourceStates.end(), [](const auto& s) { return s.retry.failures > 0; }))
        tip += L"\n有订阅更新失败，请查看“订阅与节点”";
    if (trayAdded && trayRunning == running && tip == lastTip) return;
    if (trayIcon && trayRunning != running) { DestroyIcon(trayIcon); trayIcon = nullptr; }
    trayRunning = running;
    if (!trayIcon) trayIcon = MakeTrayIcon(running);
    NOTIFYICONDATAW data{sizeof(data)}; data.hWnd = mainWindow; data.uID = 1;
    data.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP | NIF_MESSAGE; data.uCallbackMessage = WM_TRAY; data.hIcon = trayIcon;
    wcsncpy_s(data.szTip, tip.c_str(), _TRUNCATE);
    if (trayAdded && !Shell_NotifyIconW(NIM_MODIFY, &data)) trayAdded = false;
    if (!trayAdded && Shell_NotifyIconW(NIM_ADD, &data)) { trayAdded = true; data.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &data); }
    lastTip = std::move(tip);
}
static void RemoveTray() {
    if (trayAdded) { NOTIFYICONDATAW data{sizeof(data)}; data.hWnd = mainWindow; data.uID = 1; Shell_NotifyIconW(NIM_DELETE, &data); trayAdded = false; }
    if (trayIcon) { DestroyIcon(trayIcon); trayIcon = nullptr; }
}
static void TrayMenu() {
    HMENU menu = CreatePopupMenu(); if (!menu) return;
    const UINT unavailable = (busy || updatingSource >= 0) ? MF_GRAYED : 0;
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"打开设置");
    AppendMenuW(menu, MF_STRING | unavailable, ID_TRAY_RESTART, L"重启代理服务");
    AppendMenuW(menu, MF_STRING | unavailable, ID_TRAY_RESTORE, L"恢复联网并卸载服务…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | unavailable, ID_TRAY_EXIT, L"退出界面（服务继续运行）");
    POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(mainWindow);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, mainWindow, nullptr);
    DestroyMenu(menu);
}
static void Task(std::function<std::wstring()> work, bool reload = false, bool install = false) {
    if (busy || previewMode || updatingSource >= 0) return;
    pendingTask = std::async(std::launch::async, std::move(work));
    reloadOnSuccess = reload;
    installedOnSuccess = install;
    busy = true;
    for (HWND h : actions) EnableWindow(h, FALSE);
    SetStatusDisplay(L"处理中，请稍候……");
    InvalidateRect(mainWindow, nullptr, FALSE);
    SetTimer(mainWindow, 2, 100, nullptr);
}
static void FinishTask(HWND hwnd) {
    if (!pendingTask.valid() || pendingTask.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    KillTimer(hwnd, 2);
    std::wstring message;
    bool ok = false;
    try {
        message = pendingTask.get();
        ok = true;
        if (installedOnSuccess) profile = DataDir();
        if (reloadOnSuccess) Fill();
    } catch (const std::exception& e) {
        message = (ok ? L"操作已完成，但重新读取配置失败：" : L"操作失败：") + DisplayText(e.what());
        ok = false;
    }
    busy = false;
    for (HWND h : actions) EnableWindow(h, TRUE);
    SyncSourceControls();
    State(); UpdateTray();
    InvalidateRect(hwnd, nullptr, FALSE);
    MessageBoxW(hwnd, message.c_str(), L"FolderProxy", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONERROR));
}
static void Save(bool refresh, bool install = false) {
    Task([settings = Gather(), dir = profile, refresh, install]() mutable -> std::wstring {
        ApplyProfile(dir, std::move(settings), refresh, install);
        if (install) return L"已安装服务与持久/启动期过滤规则。\n请等待 TUN 就绪，并按 README 验收后再依赖该保护。";
        if (refresh) return L"所有来源已重新读取，规则已校验并保存。";
        return L"配置已保存。已安装服务时，请等待 TUN 重新就绪。";
    }, true, install);
}
static int FindDueSource(uint64_t now) {
    int chosen = -1;
    uint64_t earliest = UINT64_MAX;
    for (int i = 0; i < (int)sources.size(); ++i) {
        auto due = sourceStates[i].Due(sources[i], now);
        if (due && due <= now && due < earliest) { chosen = i; earliest = due; }
    }
    return chosen;
}
static void SetUpdating(int index) {
    int old = updatingSource;
    updatingSource = index;
    // Keep browsing, filtering and editing drafts available during the download.
    for (HWND control : {btnRefresh, btnSources, btnSave, btnInstall, btnRemove, btnRecover})
        EnableWindow(control, index < 0 && (!previewMode || control == btnSources));
    if (index >= 0) UpdateScheduleLabel(index);
    else if (old >= 0) UpdateScheduleLabel(old);
    SyncSourceControls(false);
}
static void BeginSourceUpdate(int index, bool automatic) {
    if (previewMode || busy || updatingSource >= 0 || index < 0 || index >= (int)sources.size()) return;
    const auto& src = sources[index];
    if (src.kind != "https" || sourceStates[index].Pending(src)) return;
    try {
        pendingSource = std::async(std::launch::async, [dir = profile, saved = src, index, candidate = nodeCatalog]() mutable {
            return RefreshSavedSource(dir, saved, std::move(candidate), index);
        });
        automaticUpdate = automatic;
        SetUpdating(index);
        SetTimer(mainWindow, 2, 100, nullptr); // The status timer also polls if this fails.
    } catch (const std::exception&) {
        sourceStates[index].retry.Failed(src.refreshMinutes, sub::Now());
        UpdateScheduleLabel(index);
        SyncSourceControls(false);
        if (!automatic) throw;
    }
}
static void FinishSourceUpdate() {
    if (updatingSource < 0 || !pendingSource.valid() || !IsWindowEnabled(mainWindow) || policyDragging
        || SendMessageW(nodeCombo, CB_GETDROPPEDSTATE, 0, 0)
        || SendMessageW(chainCombo, CB_GETDROPPEDSTATE, 0, 0)
        || pendingSource.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
    KillTimer(mainWindow, 2);
    const int index = updatingSource;
    std::wstring failure;
    try {
        auto result = pendingSource.get();
        const bool nodesChanged = result.catalog.keys != nodeCatalog.keys || result.catalog.links != nodeCatalog.links;
        sources[index] = std::move(result.source);
        nodeCatalog = std::move(result.catalog);
        if (nodesChanged) {
            // Do not reload settings: the default node, policy editor and interval
            // drafts may have changed since the timer fired.
            auto chosen = ChosenNode(nodeCombo);
            PopulateNodes(nodeCombo, chosen);
            SyncChainCombo(chosen);
            RefreshPolicies(ListView_GetNextItem(policyList, -1, LVNI_SELECTED));
            RefreshSourceSummary();
            lastLogPath.clear();
        }
        sourceStates[index].retry = {};
        // A refresh must not jump back to the selected row while the user scrolls.
        RefreshQuotaRow(index);
    } catch (const std::exception& e) {
        sourceStates[index].retry.Failed(sources[index].refreshMinutes, sub::Now());
        failure = DisplayText(e.what());
    }
    SetUpdating(-1);
    if (!automaticUpdate && !failure.empty()) MessageBoxW(mainWindow, failure.c_str(), L"订阅更新失败", MB_OK | MB_ICONWARNING);
}
static void TickSubscriptions(HWND hwnd) {
    if (previewMode || busy || updatingSource >= 0 || !IsWindowEnabled(hwnd) || policyDragging
        || SendMessageW(intervalCombo, CB_GETDROPPEDSTATE, 0, 0)) return;
    auto now = sub::Now();
    static uint64_t lastMinute{};
    if (IsWindowVisible(hwnd) && !IsIconic(hwnd) && lastMinute != now / 60) {
        lastMinute = now / 60;
        if (activeTab == 1) {
            InvalidateRect(hwnd, &layout.cardUsage, FALSE);
            InvalidateRect(sourceList, nullptr, FALSE);
        } else if (ShowUsageSummary()) InvalidateRect(hwnd, &layout.sideUsage, FALSE);
    }
    int due = FindDueSource(now);
    if (due >= 0) BeginSourceUpdate(due, true);
}
static std::wstring PickFolder(HWND owner) {
    IFileDialog* dlg{};
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr)) WinError(hr, "Open folder chooser");
    std::wstring result;
    DWORD flags{}; dlg->GetOptions(&flags);
    dlg->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"选择程序文件夹");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item{}; dlg->GetResult(&item); PWSTR name{};
        if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            result = name;
            CoTaskMemFree(name);
        }
        if (item) item->Release();
    }
    dlg->Release();
    return result;
}

// ============================================================================
// Policy Editor Modal (Fluent Light Card Style)
// ============================================================================
struct PolicyEditor {
    Settings::Policy value;
    HWND name{}, action{}, node{}, chain{}, table{}, type{}, input{}, add{};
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
    if (type < 0 || type > 3) throw std::runtime_error("请选择条件类型");
    std::vector<PolicyEditor::Condition> added;
    added.reserve(lines.size());
    for (auto& line : lines) added.push_back({type, std::move(line)});
    auto position = e.editing < 0 ? e.conditions.end() : e.conditions.erase(e.conditions.begin() + e.editing);
    e.conditions.insert(position, std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    ResetConditionInput(e); RefreshConditions(e);
}
static void PaintPolicyEditor(HWND hwnd, PolicyEditor& e, HDC printTarget=nullptr) {
    PAINTSTRUCT ps{};
    HDC hdc = printTarget ? printTarget : BeginPaint(hwnd, &ps);
    RECT client{}; GetClientRect(hwnd, &client);
    int w = client.right - client.left, h = client.bottom - client.top;
    if (w <= 0 || h <= 0) { if (!printTarget) EndPaint(hwnd, &ps); return; }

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
        ui::DrawInputFrame(g,{e.cardBasic.right-S(203),e.cardBasic.top+S(9),e.cardBasic.right-S(18),
            e.cardBasic.top+S(37)},GetDlgItem(hwnd,ID_ROUTE_SEARCH),currentDpi);
        int x1 = e.cardBasic.left + S(18);
        ui::DrawSectionTitle(mem, g, fonts.section, x1, e.cardBasic.top + S(14), L"基础设置", currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, x1, e.cardBasic.top + S(42), L"策略名称", currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, e.cardBasic.left + S(456), e.cardBasic.top + S(42), L"分流动作", currentDpi);
        ui::DrawInputFrame(g, e.nameBox, e.name, currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, x1, e.cardBasic.top + S(107), L"前置节点", currentDpi);
        ui::DrawTextAt(mem, fonts.subtitle, ui::kTextMuted, x1 + S(76), e.cardBasic.top + S(108), L"仅对此策略生效", currentDpi);
        ui::DrawTextAt(mem, fonts.label, ui::kTextLabel, x1 + S(340), e.cardBasic.top + S(107), L"最终出口", currentDpi);
        ui::DrawTextAt(mem, fonts.section, ui::kAccent, x1 + S(313), e.cardBasic.top + S(136), L"→", currentDpi);
        DrawPath(mem,x1,e.cardBasic.top+S(172),S(644),e.node,e.chain);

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
    if (!printTarget) EndPaint(hwnd, &ps);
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
        e->cardBasic = {M, S(16), W - M, S(220)};
        e->nameBox   = {M + P, e->cardBasic.top + S(63), e->cardBasic.left + S(442), e->cardBasic.top + S(97)};
        e->cardCond  = {M, e->cardBasic.bottom + S(14), W - M, e->cardBasic.bottom + S(14) + S(368)};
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
            ui::StyleCombo(child, currentDpi);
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

        auto search=RouteSearch(hwnd,instance);
        MoveWindow(search,W-M-P-S(177),e->cardBasic.top+S(14),S(169),S(19),FALSE);
        ShowWindow(search,SW_SHOWNA);
        EnableWindow(search,SendMessageW(e->action, CB_GETCURSEL, 0, 0)==0);
        e->node = makeCombo(CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_EDITOR_NODE,
                            M + P + S(340), e->cardBasic.top + S(132), S(304), S(280));
        PopulateNodes(e->node, e->value.node, true);
        EnableWindow(e->node, SendMessageW(e->action, CB_GETCURSEL, 0, 0) == 0);
        e->chain = makeCombo(CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_EDITOR_CHAIN,
                             M + P, e->cardBasic.top + S(132), S(304), S(280));
        for (auto combo : {e->node,e->chain}) SendMessageW(combo,CB_SETDROPPEDWIDTH,S(420),0);
        const auto initialNode = ChosenNode(e->node);
        const auto initialTarget = initialNode.empty() ? ChosenNode(nodeCombo) : initialNode;
        PopulateChainNodes(e->chain, initialTarget, e->value.front);
        EnableWindow(e->chain, SendMessageW(e->action, CB_GETCURSEL, 0, 0) == 0);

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
                if (HIWORD(wp) == CBN_SELCHANGE) {
                    const bool proxy = SendMessageW(e->action, CB_GETCURSEL, 0, 0) == 0;
                    EnableWindow(e->node, proxy);
                    EnableWindow(e->chain, proxy);
                    EnableWindow(GetDlgItem(hwnd,ID_ROUTE_SEARCH),proxy);
                    InvalidateRect(hwnd,&e->cardBasic,FALSE);
                }
                break;
            case ID_ROUTE_SEARCH:
                if (HIWORD(wp)==EN_CHANGE && e->node && e->chain) {
                    auto key=ChosenNode(e->node);
                    PopulateNodes(e->node,key,true);
                    PopulateChainNodes(e->chain,key.empty()?ChosenNode(nodeCombo):key,ChosenChain(e->chain));
                }
                break;
            case ID_EDITOR_NODE:
                if (HIWORD(wp) == CBN_SELCHANGE) {
                    const auto node = ChosenNode(e->node);
                    const auto target = node.empty() ? ChosenNode(nodeCombo) : node;
                    PopulateChainNodes(e->chain, target, ChosenChain(e->chain));
                    InvalidateRect(hwnd,&e->cardBasic,FALSE);
                }
                break;
            case ID_EDITOR_CHAIN:
                if (HIWORD(wp)==CBN_SELCHANGE) InvalidateRect(hwnd,&e->cardBasic,FALSE);
                break;
            case ID_POLICY_EDITOR_PICK: {
                auto folder = PickFolder(hwnd);
                if (folder.empty()) break; // Cancel preserves any draft and the current edit selection.
                if (e->editing < 0 || SendMessageW(e->type, CB_GETCURSEL, 0, 0) != 0) {
                    StoreConditionInput(*e);
                    ResetConditionInput(*e);
                }
                SendMessageW(e->type, CB_SETCURSEL, 0, 0);
                SetWindowTextW(e->input, folder.c_str());
                StoreConditionInput(*e);
                break;
            }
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
                        throw std::runtime_error("请先选择有效出口节点");
                    value.node = ChosenNode(e->node);
                    if (SendMessageW(e->chain,CB_GETCURSEL,0,0)==CB_ERR) throw std::runtime_error("请选择有效前置选项");
                    value.front = ChosenChain(e->chain);
                    PathText(value.node,value.front);
                }
                for (const auto& c : e->conditions)
                    (c.type == 0 ? value.folders : c.type == 1 ? value.suffixes : c.type == 2 ? value.keywords : value.ips).push_back(c.value);
                ValidatePolicy(value);
                e->value = std::move(value); e->accepted = true; DestroyWindow(hwnd); break;
            }
            case IDCANCEL:
            case ID_POLICY_EDITOR_CANCEL: DestroyWindow(hwnd); break;
            }
        } catch (const std::exception& ex) { MessageBoxW(hwnd, DisplayText(ex.what()).c_str(), L"配置未保存", MB_OK | MB_ICONERROR); }
        return 0;
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static void RenderPreview(const fs::path& output,const wchar_t* name,HWND window=mainWindow,PolicyEditor* editor=nullptr);
static void EditPolicy(int index, const fs::path* testOutput=nullptr) {
    PolicyEditor editor;
    if (index >= 0) editor.value = policies[index];
    else { editor.value.name = Utf8(L"新配置"); editor.value.action = "proxy"; editor.value.front = "inherit"; }
    auto instance = (HINSTANCE)GetWindowLongPtrW(mainWindow, GWLP_HINSTANCE);
    WNDCLASSW cls{}; cls.lpfnWndProc = PolicyEditorProc; cls.hInstance = instance;
    cls.lpszClassName = L"FolderProxyPolicyEditor"; cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = brushCanvas; RegisterClassW(&cls);
    RECT bounds{0, 0, S(716), S(668)}, owner{}; GetWindowRect(mainWindow, &owner);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_DLGMODALFRAME, currentDpi);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    RECT wa{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = max<int>(wa.left, min<int>(wa.right - width,  owner.left + (owner.right - owner.left - width) / 2));
    int y = max<int>(wa.top,  min<int>(wa.bottom - height, owner.top + (owner.bottom - owner.top - height) / 2));
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, cls.lpszClassName, index < 0 ? L"新增分流策略" : L"编辑分流策略", style,
        x, y, width, height, mainWindow, nullptr, instance, &editor);
    if (!window) throw std::runtime_error("Cannot create policy editor");
    if (testOutput) {
        RenderPreview(*testOutput,L"policy-editor.png",window,&editor);
        SetWindowTextW(GetDlgItem(window,ID_ROUTE_SEARCH),L"线路 5");
        if (ChosenNode(editor.node)!=editor.value.node || ChosenChain(editor.chain)!="inherit")
            throw std::runtime_error("Filtering changed the policy draft");
        auto& choices=chainChoices.at(editor.chain);
        auto it=std::find(choices.begin(),choices.end(),"via:线路 5");
        if (it==choices.end()) throw std::runtime_error("Policy front search failed");
        SendMessageW(editor.chain,CB_SETCURSEL,it-choices.begin(),0);
        SendMessageW(window,WM_COMMAND,MAKEWPARAM(ID_EDITOR_CHAIN,CBN_SELCHANGE),(LPARAM)editor.chain);
        RenderPreview(*testOutput,L"policy-filter.png",window,&editor);
        SendMessageW(window,WM_COMMAND,ID_POLICY_EDITOR_SAVE,0);
        nodeChoices.erase(editor.node);
        chainChoices.erase(editor.chain);
        if (!editor.accepted || editor.value.front!="via:线路 5" || Gather().chains.at("线路 1")!="[two] 线路 3")
            throw std::runtime_error("Policy save did not isolate its front");
        return;
    }
    EnableWindow(mainWindow, FALSE); ShowWindow(window, SW_SHOW); SetFocus(editor.name);
    MSG message{};
    while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    EnableWindow(mainWindow, TRUE); SetForegroundWindow(mainWindow);
    nodeChoices.erase(editor.node);
    chainChoices.erase(editor.chain);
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
                MessageBoxW(hwnd, DisplayText(e.what()).c_str(), editor->lan ? L"专网直连" : L"fake-IP 排除项", MB_OK | MB_ICONWARNING);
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
    std::error_code ec;
    if (!previewMode && !fs::exists(p, ec) && profile != DataDir()) {
        fs::path dp = DataDir() / file;
        if (fs::exists(dp, ec)) return dp;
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

    // LVS_OWNERDATA asks for visible cells only, including while typing a filter.
    ListView_SetItemState(logList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(logList, (int)filteredLogIdx.size(), LVSICF_NOSCROLL);
    InvalidateRect(logList, nullptr, TRUE);
    if (mainWindow && activeTab == 3) InvalidateRect(mainWindow, &layout.pageHeader, FALSE);
}

static void RefreshLogs(bool force) {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    auto stamp = logview::GetStamp(path);
    logFileExists = stamp.exists;
    std::wstring key = path.wstring();
    const auto offset = logview::ViewStart(logViewOffsets[key], stamp);
    if (!force && path == lastLogPath && stamp == lastLogStamp) return;
    lastLogPath = path;
    lastLogStamp = stamp;
    allLogEntries = stamp.exists ? logview::LoadEntries(path, isService, nodeCatalog, 800, offset) : std::vector<logview::Entry>{};
    ApplyLogFilter();
}

static void ClearLogView() {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    auto stamp = logview::GetStamp(path);
    logViewOffsets[path.wstring()] = stamp;
    RefreshLogs(true);
}

static void RestoreLogHistory() {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    logViewOffsets.erase(path.wstring());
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
    logViewOffsets.erase(path.wstring());
    RefreshLogs(true);
}

static void ShowLogClearMenu(HWND hwnd, POINT screenPt) {
    bool isService = false;
    fs::path path = ActiveLogPath(isService);
    ULONGLONG offset = 0;
    if (auto it = logViewOffsets.find(path.wstring()); it != logViewOffsets.end()) offset = it->second.size;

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

static bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* dst = GlobalLock(mem);
    if (!dst) { GlobalFree(mem); return false; }
    std::memcpy(dst, text.c_str(), bytes);
    GlobalUnlock(mem);
    if (!OpenClipboard(owner)) { GlobalFree(mem); return false; }
    bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    if (!ok) GlobalFree(mem);
    return ok;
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
            auto copied = CopyTextToClipboard(hwnd, d->entry.raw);
            SetWindowTextW(d->copyBtn, copied ? L"已复制到剪贴板" : L"复制失败，请重试");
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
    if (ShowUsageSummary() && PtInRect(&layout.sideUsage, pt)) return 5;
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
        if (hit == 5) { SelectTab(1); return 0; }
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
        if (notification->code == LVN_GETEMPTYMARKUP && (notification->hwndFrom == sourceList
            || notification->hwndFrom == policyList || notification->hwndFrom == logList)) {
            auto& markup = *reinterpret_cast<NMLVEMPTYMARKUP*>(lp);
            markup.dwFlags = EMF_CENTERED;
            wcscpy_s(markup.szMarkup, notification->hwndFrom == sourceList ? L"还没有来源。点击“管理来源”添加订阅或节点文件。"
                : notification->hwndFrom == policyList ? L"暂无分流策略。点击“新增策略”创建第一条策略。"
                : L"没有符合当前条件的日志");
            return TRUE;
        }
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
            if (notification->code == LVN_ITEMCHANGED && !syncingSources) {
                auto* change = reinterpret_cast<NMLISTVIEW*>(lp);
                if ((change->uOldState ^ change->uNewState) & LVIS_SELECTED) {
                    selectedSource = ListView_GetNextItem(sourceList, -1, LVNI_SELECTED);
                    SyncSourceControls();
                }
            } else if (notification->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    if ((int)cd->nmcd.dwItemSpec == selectedSource) cd->nmcd.uItemState &= ~CDIS_SELECTED;
                    return CDRF_NOTIFYSUBITEMDRAW;
                }
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    cd->clrTextBk = row == selectedSource ? RGB(229, 240, 255) : (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    cd->clrText = ui::kTextPrimary;
                    if (row >= 0 && row < (int)sources.size()) {
                        bool online = sources[row].kind == "https";
                        const auto info = nodeCatalog.UsageAt(sources, row);
                        if (cd->iSubItem == 1) cd->clrText = online ? ui::kAccentDark : ui::kTextMuted;
                        else if (cd->iSubItem == 3) cd->clrText = online ? subui::QuotaColor(info) : ui::kTextMuted;
                        else if (cd->iSubItem == 4) {
                            auto tone = subui::ExpiryTone(info, sub::Now());
                            cd->clrText = !online || !tone ? ui::kTextMuted : tone == 3 ? ui::kRed : tone == 2 ? ui::kAmber : ui::kTextLabel;
                        } else if (cd->iSubItem == 5) {
                            const auto& state = sourceStates[row];
                            cd->clrText = row == updatingSource ? ui::kAccent : state.Pending(sources[row]) ? ui::kAmber
                                : state.retry.failures ? ui::kRed : sources[row].refreshMinutes ? ui::kAccentDark : ui::kTextMuted;
                        }
                    }
                    return CDRF_NEWFONT;
                }
            } else if (notification->code == NM_DBLCLK && !busy && updatingSource < 0) {
                PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(ID_SOURCES, BN_DBLCLK), (LPARAM)btnSources);
            }
            return 0;
        }
        if (notification->hwndFrom == logList) {
            if (notification->code == LVN_GETDISPINFOW) {
                auto& item = reinterpret_cast<NMLVDISPINFOW*>(lp)->item;
                if ((item.mask & LVIF_TEXT) && item.pszText && item.cchTextMax > 0
                    && item.iItem >= 0 && item.iItem < (int)filteredLogIdx.size()) {
                    const auto& e = allLogEntries[filteredLogIdx[item.iItem]];
                    const std::wstring* columns[]{&e.time, &e.proto, &e.target, &e.rule, &e.outbound};
                    if (item.iSubItem >= 0 && item.iSubItem < (int)std::size(columns))
                        wcsncpy_s(item.pszText, item.cchTextMax, columns[item.iSubItem]->c_str(), _TRUNCATE);
                }
                return 0;
            }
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
    case WM_TIMER:
        if (busy) FinishTask(hwnd);
        else if (!previewMode) {
            FinishSourceUpdate();
            if (wp == 1) {
                State(); UpdateTray();
                TickSubscriptions(hwnd);
                if (activeTab == 3 && !logPaused && IsWindowVisible(hwnd) && !IsIconic(hwnd)) RefreshLogs(false);
            }
        }
        return 0;
    case WM_CLOSE:
        if (previewMode || (!trayAdded && !busy && updatingSource < 0)) DestroyWindow(hwnd);
        else if (trayAdded) ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_SHOW_SETTINGS: ShowSettings(hwnd); return IsWindowVisible(hwnd);
    case WM_TRAY:
        if (previewMode || !IsWindowEnabled(hwnd)) return 0;
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) TrayMenu();
        else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK || LOWORD(lp) == NIN_KEYSELECT) ShowSettings(hwnd);
        return 0;
    case WM_DESTROY: KillTimer(hwnd, 1); KillTimer(hwnd, 2); RemoveTray(); PostQuitMessage(0); return 0;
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
            bool serviceLog = false;
            if (ActiveLogPath(serviceLog) != lastLogPath) RefreshLogs(true);
            else ApplyLogFilter();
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
            if (auto it = logViewOffsets.find(path.wstring()); it != logViewOffsets.end()) offset = it->second.size;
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
            if (logview::GetStamp(lpth).exists) ShellExecuteW(hwnd, L"open", lpth.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            else MessageBoxW(hwnd, L"当前日志文件尚未生成。\n请先启动代理服务，或在“服务与保护”页开启“记录连接明细”并保存应用。", L"连接日志", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (busy || !IsWindowEnabled(hwnd)) return 0;
        if (updatingSource >= 0 && (LOWORD(wp) == ID_SOURCES || LOWORD(wp) == ID_SAVE || LOWORD(wp) == ID_REFRESH
            || LOWORD(wp) == ID_INSTALL || LOWORD(wp) == ID_REMOVE || LOWORD(wp) == ID_RECOVER || LOWORD(wp) == ID_TRAY_EXIT
            || LOWORD(wp) == ID_TRAY_RESTART || LOWORD(wp) == ID_TRAY_RESTORE)) return 0;
        if (previewMode && (LOWORD(wp) == ID_SAVE || LOWORD(wp) == ID_REFRESH || LOWORD(wp) == ID_INSTALL
            || LOWORD(wp) == ID_RECOVER || LOWORD(wp) == ID_REMOVE || LOWORD(wp) == ID_LOGS || LOWORD(wp) == ID_UPDATE_ONE
            || LOWORD(wp) == ID_TRAY_RESTART || LOWORD(wp) == ID_TRAY_RESTORE)) return 0;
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
                        auto message = std::wstring(L"IPv6 未启用：") + DisplayText(e.what()) + L"。设置保持关闭。";
                        MessageBoxW(hwnd, message.c_str(), L"IPv6 不可用", MB_OK | MB_ICONWARNING);
                    }
                }
                break;
            case ID_SOURCES: {
                auto settings = Gather();
                if (ManageSources(hwnd, settings, nodeCatalog, currentDpi, previewMode,
                                  HIWORD(wp) == BN_DBLCLK ? selectedSource : -1)) SetSources(settings);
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
            case ID_INTERVAL:
                if (HIWORD(wp) == CBN_SELENDOK) ChangeInterval();
                break;
            case ID_ROUTE_SEARCH:
                if (HIWORD(wp)==EN_CHANGE && nodeCombo && chainCombo) {
                    auto key=ChosenNode(nodeCombo);
                    PopulateNodes(nodeCombo,key);
                    SyncChainCombo(key);
                }
                break;
            case ID_DEFAULT_NODE:
                if (HIWORD(wp) == CBN_SELCHANGE) { SyncChainCombo(ChosenNode(nodeCombo)); RefreshPolicies(); }
                break;
            case ID_CHAIN_FRONT:
                if (HIWORD(wp) == CBN_SELCHANGE) { StoreChainChoice(); RefreshPolicies(); }
                break;
            case ID_UPDATE_ONE: BeginSourceUpdate(selectedSource, false); break;
            case ID_REFRESH: Save(true); break;
            case ID_SAVE: Save(false); break;
            case ID_INSTALL: {
                if (MessageBoxW(hwnd, L"即将安装开机自动启动服务并启用严格外网保护。\n\n代理内核停止、崩溃或未就绪时，整机外网都会暂停；关闭此窗口不影响服务。\n\n需要恢复普通联网时，使用“解除保护并卸载服务”。现在启用？",
                    L"安装并启用", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
                Save(false, true); break;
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
        } catch (const std::exception& e) { MessageBoxW(hwnd, DisplayText(e.what()).c_str(), L"FolderProxy", MB_OK | MB_ICONERROR); }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
// Draw our own hidden preview into an offscreen bitmap; never read the desktop.
// PNGs are opt-in, while the normal UI test still exercises the drawing paths.
static void RenderPreview(const fs::path& output, const wchar_t* name, HWND window, PolicyEditor* editor) {
    RECT client{};
    GetClientRect(window, &client);
    HDC dc = GetDC(window);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP frame = CreateCompatibleBitmap(dc, client.right, client.bottom);
    ReleaseDC(window, dc);
    if (!mem || !frame) {
        if (mem) DeleteDC(mem);
        if (frame) DeleteObject(frame);
        throw std::runtime_error("Cannot allocate preview surface");
    }
    auto old = SelectObject(mem, frame);
    if (editor) PaintPolicyEditor(window,*editor,mem);
    else PaintMainWindow(window, mem);
    for (HWND h = GetWindow(window, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (!(GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT r{}; GetWindowRect(h, &r);
        MapWindowPoints(nullptr, window, (POINT*)&r, 2);
        int saved = SaveDC(mem);
        IntersectClipRect(mem, r.left, r.top, r.right, r.bottom);
        SetViewportOrgEx(mem, r.left, r.top, nullptr);
        SendMessageW(h, WM_PRINT, (WPARAM)mem, PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        RestoreDC(mem, saved);
    }
    bool ok = GetPixel(mem, 1, 1) != CLR_INVALID && (editor || GetPixel(mem, 1, 1) != GetPixel(mem, client.right - 2, 1));
    SelectObject(mem, old);
    DeleteDC(mem);
    if (!output.empty()) {
        const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap image(frame, nullptr);
        ok = ok && image.Save((output / name).c_str(), &png) == Gdiplus::Ok;
    }
    DeleteObject(frame);
    if (!ok) throw std::runtime_error("Offscreen UI rendering failed");
}
// Run against controls created by the real preview path, without showing a
// window, sending user input, querying SCM/WFP or touching installed profiles.
static void TestPreviewControls(const fs::path& output) {
    if (!previewMode || trayAdded || !fs::is_empty(profile) || IsWindowEnabled(btnSave)
        || IsWindowEnabled(btnInstall) || IsWindowEnabled(btnRecover) || IsWindowEnabled(btnRemove))
        throw std::runtime_error("Preview must start empty with system actions disabled");
    if (!output.empty()) fs::create_directories(output);
    if (activeTab != 1 || selectedSource != -1 || IsWindowEnabled(intervalCombo))
        throw std::runtime_error("First-launch subscription page is not empty");
    RenderPreview(output, L"empty.png");
    auto now = sub::Now();
    constexpr uint64_t GiB = 1ULL << 30;
    auto nodes = [](int count) {
        std::string body = "proxies:\n";
        for (int i = 0; i < count; ++i)
            body += "  - {name: 线路 " + std::to_string(i + 1) + ", type: socks5, server: 127.0.0.1, port: 9}\n";
        return body;
    };
    Settings sample;
    sample.sources = {{"legacy", "日常订阅", "https", "https://plan.example/private", nodes(24), 60, now - 600,
                       {4*GiB, 47*GiB, 200*GiB, now + 27*86400 + 3600, {}}},
                      {"two", "备用订阅", "https", "https://backup.example/secret", nodes(12), 360, now - 3600,
                       {2*GiB, 89*GiB, 100*GiB, now + 4*86400 + 60, {}}},
                      {"file", "本地线路", "file", "C:\\sample.yaml", nodes(3), 0, now - 900},
                      {"other", "测试订阅", "https", "https://test.example/key", nodes(4)}};
    sample.selected = "线路 1";
    policies = {{"本地开发", "direct", "", {"C:\\Projects"}, {}, {}, {}},
                {"工作应用", "proxy", "[file] 线路 1", {}, {"example.org"}, {"docs"}, {}},
                {"测试拦截", "block", "", {}, {}, {"blocked"}, {}}};
    SetSources(sample, true);
    if (ChosenNode(nodeCombo) != sample.selected || ListView_GetItemCount(policyList) != 3
        || ListView_GetItemCount(sourceList) != 4) throw std::runtime_error("Preview source and policy controls failed");
    auto visible = [](HWND h) { return (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0; };
    {
        wchar_t first[64]{};
        SendMessageW(chainCombo, CB_GETLBTEXT, 0, (LPARAM)first);
        if ((int)SendMessageW(chainCombo, CB_GETCOUNT, 0, 0) != (int)nodeCatalog.keys.size()+1
            || wcscmp(first, L"节点原配置 · 无前置") != 0)
            throw std::runtime_error("Chain front selector population failed");
        SendMessageW(chainCombo, CB_SETCURSEL, 2, 0);
        SendMessageW(mainWindow, WM_COMMAND, MAKEWPARAM(ID_CHAIN_FRONT, CBN_SELCHANGE), (LPARAM)chainCombo);
        if (Gather().chains.at(sample.selected) != "线路 2")
            throw std::runtime_error("Chain front selection was not stored for the default node");
        SendMessageW(chainCombo, CB_SETCURSEL, 0, 0);
        SendMessageW(mainWindow, WM_COMMAND, MAKEWPARAM(ID_CHAIN_FRONT, CBN_SELCHANGE), (LPARAM)chainCombo);
        if (Gather().chains.count(sample.selected))
            throw std::runtime_error("Clearing the chain front did not remove the setting");
        nodeChains["线路 1"] = "已删除的前置";
        SyncChainCombo("线路 1");
        const int missing = (int)SendMessageW(chainCombo, CB_GETCURSEL, 0, 0);
        if (missing < 0 || SendMessageW(chainCombo, CB_GETITEMDATA, missing, 0) != 1)
            throw std::runtime_error("Missing chain front was silently dropped");
        nodeChains.erase("线路 1");
        SyncChainCombo("线路 1");
        nodeChains["线路 1"]="[two] 线路 3";
        SyncChainCombo("线路 1");
        policies[1].front="inherit";
        RefreshPolicies();
        if (PathText(policies[1].node,policies[1].front,true)!=L"线路 3  →  线路 1" ||
            PathText(policies[1].node,"off",true)!=L"线路 1" ||
            PathText(policies[1].node,"via:线路 5",true)!=L"线路 5  →  线路 1")
            throw std::runtime_error("Policy chain preview isolation failed");
        SetWindowTextW(routeSearch,L"本地线路");
        if (ChosenNode(nodeCombo)!=sample.selected || ChosenChain(chainCombo)!="via:[two] 线路 3"
            || SendMessageW(nodeCombo,CB_GETCOUNT,0,0)!=4)
            throw std::runtime_error("Filtering changed the default proxy");
        SetWindowTextW(routeSearch,L"");
        EditPolicy(1,&output);
    }
    const std::string logs =
        "time=\"08:00:20\" msg=\"[TCP] client --> example.net:443 match Match using DIRECT\"\n"
        "time=\"08:00:23\" msg=\"[TCP] client --> example.org:443 match Match using FolderProxy-Only[[file] 线路 1]\"\n"
        "time=\"08:01:12\" msg=\"[UDP] client --> example.com:443 match Match using REJECT\"\n"
        "time=\"08:01:45\" level=warning msg=\"订阅更新失败，稍后重试\"\n";
    WriteFile(profile / L"core.log", logs);
    WriteFile(profile / L"service.log", "2026-1-2 3:4:5 Service started\n");
    for (int page = 0; page < 4; ++page) {
        SelectTab(page);
        if (visible(policyList) != (page == 0) || visible(sourceList) != (page == 1)
            || visible(intervalCombo) != (page == 1) || visible(btnUpdateOne) != (page == 1)
            || visible(chainCombo) != (page == 1) || visible(routeSearch) != (page == 1)
            || visible(btnInstall) != (page == 2) || visible(logList) != (page == 3))
            throw std::runtime_error("Preview tab controls overlap");
        if (ShowUsageSummary() != (page != 1)) throw std::runtime_error("Sidebar usage visibility mismatch");
        const wchar_t* names[]{L"policies.png", L"subscriptions.png", L"service.png", L"logs.png"};
        RenderPreview(output, names[page]);
    }
    constexpr int counts[]{4, 3, 1, 1, 1, 1, 1};
    for (int i = 6; i >= 0; --i) {
        SendMessageW(logFilterCombo, CB_SETCURSEL, i, 0);
        RefreshLogs(true);
        if (ListView_GetItemCount(logList) != counts[i]) throw std::runtime_error("Log filter count mismatch");
    }
    SetWindowTextW(logSearchEdit, L" EXAMPLE.ORG ");
    if (ListView_GetItemCount(logList) != 1 || allLogEntries.at(filteredLogIdx.at(0)).outbound != L"代理 · 本地线路 / 线路 1")
        throw std::runtime_error("Search or log source label mismatch");
    SetWindowTextW(logSearchEdit, L"");
    ClearLogView();
    if (ListView_GetItemCount(logList) != 0) throw std::runtime_error("Clear log view failed");
    RestoreLogHistory();
    if (ListView_GetItemCount(logList) != 4 || ReadFile(profile / L"core.log") != logs)
        throw std::runtime_error("Log restore changed the underlying file");
    SelectTab(1);
    if (FindDueSource(now + 2999) != -1 || FindDueSource(now + 3000) != 0 || IsWindowEnabled(btnUpdateOne))
        throw std::runtime_error("Preview interval or internet action mismatch");
    auto choose = [](int row) {
        ListView_SetItemState(sourceList, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        if (selectedSource != row) throw std::runtime_error("Source selection did not follow the list");
    };
    auto interval = [](unsigned minutes) {
        subui::SelectInterval(intervalCombo, minutes);
        SendMessageW(mainWindow, WM_COMMAND, MAKEWPARAM(ID_INTERVAL, CBN_SELENDOK), (LPARAM)intervalCombo);
    };
    {
        subui::IntervalTemplate form;
        subui::IntervalInput input{42, fonts, currentDpi};
        HWND dlg = CreateDialogIndirectParamW((HINSTANCE)GetWindowLongPtrW(mainWindow, GWLP_HINSTANCE),
            &form.dialog, mainWindow, subui::IntervalProc, (LPARAM)&input);
        if (!dlg) throw std::runtime_error("Cannot create hidden custom interval editor");
        bool valid = subui::ReadMinutes(dlg) == 42 && !IsWindowVisible(dlg);
        for (auto invalid : {L"4", L"43201", L"20x", L"5.5", L"", L"-6", L"4294967301"}) {
            SetDlgItemTextW(dlg, subui::MinutesId, invalid);
            valid = valid && subui::ReadMinutes(dlg) == 0;
        }
        DestroyWindow(dlg);
        if (!valid) throw std::runtime_error("Custom interval editor did not validate whole minutes");
    }
    choose(1);
    if (Text(intervalCombo) != L"每 6 小时") throw std::runtime_error("Source interval not restored");
    RenderPreview(output, L"quota-low.png");
    interval(42);
    choose(2);
    if (visible(intervalCombo) || IsWindowEnabled(intervalCombo) || visible(btnUpdateOne))
        throw std::runtime_error("Local source should not have an interval control");
    RenderPreview(output, L"local-file.png");
    choose(3);
    RenderPreview(output, L"quota-unknown.png");
    sources[3].usage = {GiB, 10*GiB, 10*GiB, now - 1, {}};
    RefreshSourceList(3);
    if (subui::QuotaColor(sources[3].usage) != ui::kRed || subui::ExpiryTone(sources[3].usage, now) != 3)
        throw std::runtime_error("Exhausted and expired subscription not marked");
    RenderPreview(output, L"expired.png");
    sources[3].usage = {};
    RefreshSourceList(3);
    choose(1);
    if (Text(intervalCombo) != L"每 42 分钟" || sources[0].refreshMinutes != 60 || sources[1].refreshMinutes != 42
        || sources[2].refreshMinutes || !sourceStates[1].Pending(sources[1]) || sourceStates[1].Due(sources[1], now))
        throw std::runtime_error("A draft interval was applied early or changed the wrong source");
    TickSubscriptions(mainWindow);
    SendMessageW(mainWindow, WM_COMMAND, ID_UPDATE_ONE, 0);
    if (pendingSource.valid() || updatingSource >= 0) throw std::runtime_error("Preview started a network request");
    // A completed background fetch must not replace an unrelated unsaved interval or policy.
    auto result = sources[0];
    result.updatedAt = now; result.usage.download = 48*GiB;
    policies[0].name = "draft";
    std::promise<SourceRefresh> completed;
    pendingSource = completed.get_future();
    completed.set_value({result, nodeCatalog});
    automaticUpdate = true;
    SetUpdating(0); FinishSourceUpdate();
    if (selectedSource != 1 || Gather().sources.at(1).refreshMinutes != 42 || nodeCatalog.UsageAt(sources, 0).Left() != 148*GiB
        || policies[0].name != "draft" || IsWindowEnabled(btnSave)) throw std::runtime_error("Background refresh overwrote UI drafts");
    // An unsaved node choice can disappear even though the saved default remains
    // valid. Keep it visible as missing instead of silently choosing another.
    SendMessageW(nodeCombo, CB_SETCURSEL, 23, 0);
    result.body = nodes(20);
    auto revised = nodeCatalog;
    revised.ReplaceSource(0, result);
    std::promise<SourceRefresh> replacement;
    pendingSource = replacement.get_future();
    replacement.set_value({result, std::move(revised)});
    SetUpdating(0); FinishSourceUpdate();
    wchar_t count[16]{};
    ListView_GetItemText(sourceList, 0, 2, count, (int)std::size(count));
    auto choice = SendMessageW(nodeCombo, CB_GETCURSEL, 0, 0);
    if (ChosenNode(nodeCombo) != "线路 24" || SendMessageW(nodeCombo, CB_GETITEMDATA, choice, 0) != 1
        || wcscmp(count, L"20") != 0 || selectedSource != 1 || Text(intervalCombo) != L"每 42 分钟")
        throw std::runtime_error("Node refresh lost the missing draft node or selected source");
    SendMessageW(nodeCombo, CB_SETCURSEL, 0, 0);
    SendMessageW(mainWindow,WM_COMMAND,MAKEWPARAM(ID_DEFAULT_NODE,CBN_SELCHANGE),(LPARAM)nodeCombo);
    interval(360);
    choose(0);
    interval(0);
    if (FindDueSource(now + 18000) != 1 || sources[0].refreshMinutes) throw std::runtime_error("Disabled source still scheduled");
    std::promise<SourceRefresh> failed;
    pendingSource = failed.get_future();
    failed.set_exception(std::make_exception_ptr(std::runtime_error("test timeout")));
    SetUpdating(1); FinishSourceUpdate();
    if (sourceStates[1].retry.failures != 1 || sources[1].updatedAt != now - 3600 || FindDueSource(now + 240) != -1)
        throw std::runtime_error("Failed auto refresh did not retain the snapshot or defer retry");
    interval(60);
    RECT compact{0, 0, S(780), S(660)};
    AdjustWindowRectExForDpi(&compact, (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE), FALSE, 0, currentDpi);
    SetWindowPos(mainWindow, nullptr, 0, 0, compact.right - compact.left, compact.bottom - compact.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (layout.sourceFrame.bottom - layout.sourceFrame.top < S(120) || layout.cardUsage.bottom >= layout.cardDefaultNode.top)
        throw std::runtime_error("Compact subscription layout overlaps");
    RenderPreview(output, L"compact.png");
    sourceStates[1].retry = {};
    UpdateScheduleLabel(1);
    for (int dpi : {144, 192}) {
        RECT suggested{0, 0, ui::Scale(900, dpi), ui::Scale(654, dpi)};
        AdjustWindowRectExForDpi(&suggested, (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE), FALSE, 0, dpi);
        SendMessageW(mainWindow, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), (LPARAM)&suggested);
        RECT combo{}, button{}, table{};
        GetWindowRect(intervalCombo, &combo); GetWindowRect(btnUpdateOne, &button); GetWindowRect(sourceList, &table);
        if (combo.right >= button.left || table.bottom >= combo.top || Text(intervalCombo) != L"每 1 小时"
            || currentDpi != dpi || layout.cardUsage.bottom >= layout.cardDefaultNode.top)
            throw std::runtime_error("Scaled subscription controls overlap or lost selection");
        RenderPreview(output, dpi == 144 ? L"scale-150.png" : L"scale-200.png");
    }
}
static int Gui(HINSTANCE instance, const fs::path& preview = {}, bool test = false, const fs::path& images = {}) {
    previewMode = !preview.empty();
    if (test && !previewMode) throw std::logic_error("UI test needs isolated preview data");
    if (!previewMode && !IsAdmin()) {
        if (ActivateSettings(FindWindowW(SettingsClass, nullptr))) return 0;
        auto file = ExePath();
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
    if (!previewMode && !fs::exists(profile / L"settings.dat") && fs::exists(ExeDir() / L"bootstrap.dat")) {
        auto seed = YAML::Load(ReadSecret(ExeDir() / L"bootstrap.dat"));
        auto body = seed["body"].as<std::string>(); Settings s;
        s.subscription = seed["url"].as<std::string>(); s.selected = NodeNames(body).front();
        FileUpdate initial(profile);
        SaveSettings(initial.directory(), s); WriteSecret(initial.directory() / L"subscription.dat", body);
        initial.Add(L"subscription.dat"); initial.Add(L"settings.dat");
        initial.Apply(); initial.Commit();
    }
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init)) WinError(init, "Initialize COM");
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    }
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&icc)) throw std::runtime_error("Cannot initialize Windows controls");

    ULONG_PTR gdipToken{};
    Gdiplus::GdiplusStartupInput gdipInput;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gdipInput, nullptr) != Gdiplus::Ok)
        throw std::runtime_error("Cannot initialize GDI+");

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
    RECT rect{0, 0, S(1000), S(690)};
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
        const wchar_t* titles[5] = {L"#", L"策略名称", L"动作", L"代理链路  ·  前置 → 出口", L"匹配条件"};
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
        const wchar_t* titles[]{L"来源名称", L"类型", L"节点", L"剩余流量", L"到期日期", L"自动更新"};
        for (int i = 0; i < (int)std::size(titles); ++i) {
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt = (i == 2) ? LVCFMT_CENTER : LVCFMT_LEFT;
            col.cx = S(100); col.pszText = const_cast<wchar_t*>(titles[i]);
            ListView_InsertColumn(sourceList, i, &col);
        }
    }
    btnSources = ui::CreateFluentButton(mainWindow, instance, L"管理来源", ID_SOURCES, ui::BtnKind::Tinted, ui::kCard, fonts.button, currentDpi);
    btnRefresh = ui::CreateFluentButton(mainWindow, instance, L"刷新全部", ID_REFRESH, ui::BtnKind::Secondary, ui::kCard, fonts.button, currentDpi);
    btnUpdateOne = ui::CreateFluentButton(mainWindow, instance, L"更新此项", ID_UPDATE_ONE, ui::BtnKind::Tinted, ui::kCard, fonts.button, currentDpi);
    intervalCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                   0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)ID_INTERVAL, instance, nullptr);
    SetWindowTheme(intervalCombo, L"Explorer", nullptr);
    SendMessageW(intervalCombo, CB_SETMINVISIBLE, 12, 0);
    nodeCombo  = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)ID_DEFAULT_NODE, instance, nullptr);
    SetWindowTheme(nodeCombo, L"Explorer", nullptr);
    chainCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 0, 0, 10, 10, mainWindow, (HMENU)(INT_PTR)ID_CHAIN_FRONT, instance, nullptr);
    SetWindowTheme(chainCombo, L"Explorer", nullptr);
    routeSearch=RouteSearch(mainWindow,instance);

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
        LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, 0, 10, 10, mainWindow, nullptr, instance, nullptr);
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

    actions = {btnRefresh, btnSources, btnUpdateOne, intervalCombo, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
               btnSave, btnInstall, btnRecover, btnLogs, btnRemove, btnFakeIp, btnLan, policyList, sourceList, nodeCombo, chainCombo, routeSearch, defaultActionCombo, connectionLogCheck, ipv6Check};

    ApplyFontsToControls();
    UpdateTabVisibility();

    RECT client{}; GetClientRect(mainWindow, &client);
    UpdateLayout(client.right - client.left, client.bottom - client.top);

    Fill(); State();
    if (sources.empty()) SelectTab(1);
    if (previewMode) {
        for (HWND h : actions) EnableWindow(h, FALSE);
        for (HWND h : {btnSources, sourceList, nodeCombo, chainCombo, routeSearch, policyList, defaultActionCombo, connectionLogCheck, ipv6Check, btnFakeIp, btnLan, btnPolicyAdd, btnPolicyEdit, btnPolicyDelete, btnPolicyUp, btnPolicyDown,
                       logSearchEdit, logFilterCombo, btnLogPause, btnLogRefresh, btnLogClear, btnLogOpen, logList}) EnableWindow(h, TRUE);
        SetWindowTextW(mainWindow, L"FolderProxy · 界面预览（不会修改系统）");
        SyncSourceControls();
        SetStatusDisplay(L"界面预览 · 不读取或更改系统服务与过滤规则");
    } else {
        if (!SetTimer(mainWindow, 1, 2000, nullptr)) throw std::runtime_error("Cannot initialize status timer");
        UpdateTray();
    }
    std::exception_ptr failure;
    if (test) {
        try { TestPreviewControls(images); } catch (...) { failure = std::current_exception(); }
        SendMessageW(mainWindow, WM_CLOSE, 0, 0);
        if (IsWindow(mainWindow)) {
            DestroyWindow(mainWindow);
            if (!failure) failure = std::make_exception_ptr(std::runtime_error("Closing preview left a hidden window"));
        }
    } else {
        ShowWindow(mainWindow, SW_SHOW); UpdateWindow(mainWindow);
        MSG message{}; while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (message.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && IsWindowEnabled(mainWindow)) {
                if (message.wParam >= '1' && message.wParam <= '4') { SelectTab((int)message.wParam - '1'); continue; }
                if (message.wParam == 'S' && IsWindowEnabled(btnSave) && !(message.lParam & (1LL << 30))) {
                    SendMessageW(mainWindow, WM_COMMAND, MAKEWPARAM(ID_SAVE, BN_CLICKED), (LPARAM)btnSave);
                    continue;
                }
            }
            if (!IsDialogMessageW(mainWindow, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
        }
    }
    ui::ButtonRegistry().clear();
    ui::ToggleRegistry().clear();
    nodeChoices.clear();
    chainChoices.clear();
    fonts.Destroy();
    if (appIconBig) { DestroyIcon(appIconBig); appIconBig = nullptr; }
    if (appIconSmall) { DestroyIcon(appIconSmall); appIconSmall = nullptr; }
    if (brushCanvas) { DeleteObject(brushCanvas); brushCanvas = nullptr; }
    if (brushCard) { DeleteObject(brushCard); brushCard = nullptr; }
    if (brushDisabledEdit) { DeleteObject(brushDisabledEdit); brushDisabledEdit = nullptr; }
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    if (guiInstance) { CloseHandle(guiInstance); guiInstance = nullptr; }
    if (failure) std::rethrow_exception(failure);
    return 0;
}

static void TestLogViewer(const fs::path& scratch) {
    NodeCatalog catalog;
    catalog.labels.emplace("[id] Node", L"来源 / Node");
    catalog.labels.emplace("[a] entry",L"入口 / entry");
    logview::Kind kind{};
    if (logview::FormatOutbound("FolderProxy-Policy-1[FolderProxy-Route-2 [a] entry → [id] Node]",catalog,kind)
            !=L"代理 · 入口 / entry → 来源 / Node" || kind!=logview::Kind::Proxy)
        throw std::runtime_error("Route log lost the front or exit source");
    const auto proxy = logview::ParseCoreLine(
        R"(time="2026-12-19T10:02:03Z" level=info msg="[TCP] 127.0.0.1:1234 --> example.org:443 match DomainSuffix/example.org using FolderProxy-Only[[id] Node]")", catalog);
    if (proxy.time != L"10:02:03" || !proxy.isConnection || proxy.kind != logview::Kind::Proxy
        || proxy.target != L"example.org:443" || proxy.outbound != L"代理 · 来源 / Node"
        || proxy.rule != L"域名后缀: example.org" || proxy.searchKey.find(L"node") == std::wstring::npos)
        throw std::runtime_error("Connection log parsing failed");
    if (logview::FriendlyRule(R"(ProcessPathRegex/(?i)^C:[\\/]Apps[\\/]Agent\+Tool[\\/].*)") != L"程序目录: C:\\Apps\\Agent+Tool")
        throw std::runtime_error("Directory log rendering failed");
    auto failed = logview::ParseCoreLine("level=warning msg=\"[UDP] dial test (match Match) x --> example.org:53 error: "
        + std::string(68, 'a') + "中文错误提示\"", catalog);
    if (failed.kind != logview::Kind::Warn || failed.outbound.find(L"中文错误…") == std::wstring::npos)
        throw std::runtime_error("Unicode error log was split");
    if (logview::ParseServiceLine("2026-1-2 3:4:5 Service stopped").time != L"03:04:05")
        throw std::runtime_error("Service time parsing failed");
    const auto file = scratch / L"sample.log";
    WriteFile(file, "old\none\ntwo\n");
    if (logview::ReadTailShared(file, 8) != "one\ntwo\n" || logview::ReadTailShared(file, 7) != "two\n"
        || logview::ReadTailShared(file, 20, 8) != "two\n")
        throw std::runtime_error("Log tail boundary or clear offset failed");
    auto before = logview::GetStamp(file);
    if (!before.exists || logview::ViewStart(before, before) != 12) throw std::runtime_error("Log view clear failed");
    WriteFile(file, "first\r\nsecond\n\nlast \xe4\xb8");
    if (logview::ViewStart(before, logview::GetStamp(file)) != 0) throw std::runtime_error("Log rotation was missed");
    auto entries = logview::LoadEntries(file, false, catalog, 2);
    if (entries.size() != 2 || entries[0].raw.find(L'\ufffd') == std::wstring::npos || entries[1].raw != L"second")
        throw std::runtime_error("Truncated UTF-8 or reverse log reading failed");
}
static void RunSelfTests(const fs::path& report, bool core) {
    TempDirectory scratch(report.parent_path());
    try {
        sub::Test();
        TestSubscriptionUpdate(scratch.path());
        SelfTest(scratch.path(), core);
        TestLogViewer(scratch.path());
    } catch (const std::exception& e) {
        std::string failure = std::string("FAIL: ") + e.what() + "\n";
        if (fs::exists(scratch.path() / L"validation.log")) failure += ReadFile(scratch.path() / L"validation.log");
        WriteFile(report, failure);
        throw;
    }
    std::string results =
        "PASS: policy order, legacy migration, default actions and proxy reject fallback; folders, domains, IP/CIDR/ports and URLs.\n"
        "PASS: on-demand process lookup and sniffing, strict TUN routing, active node selection and full catalog validation.\n"
        "PASS: DNS selection and changes, IPv6, fake-IP, LAN scope, source identity, subscription isolation and URL masking.\n"
        "PASS: quota headers/notices, expiry, independent intervals, retry, metadata-only and node updates, failure and stale writes.\n"
        "PASS: encrypted settings round trip, size limits, failed refresh, locked-file rollback and successful multi-file commit.\n"
        "PASS: 5 simulated service update paths including failed restart, registration rollback and retained recovery files.\n"
        "PASS: log parsing, Unicode, incomplete records, tail boundaries, rotation, newest-first limit and view offsets.\n";
    results += "PASS: independent fronts, explicit off, inheritance, alias deduplication, cycle rejection and cross-source refresh rollback.\n";
    if (core) results += "PASS: Mihomo -t accepted runtime and full chain catalogs and rejected an invalid case (no TUN or service startup).\n";
    WriteFile(report, results);
}
int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    int count{}; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) return 1;
    try {
        if (count == 2 && wcscmp(argv[1], L"--service") == 0) RunService();
        else if (count == 2 && wcscmp(argv[1], L"--recover") == 0) {
            if (!IsAdmin()) {
                auto result = (INT_PTR)ShellExecuteW(nullptr,L"runas",ExePath().c_str(),L"--recover",nullptr,SW_SHOWNORMAL);
                if (result<=32) throw std::runtime_error("Recovery elevation cancelled");
            } else {
                if (MessageBoxW(nullptr,L"解除 FolderProxy 的外网保护并卸载服务，恢复普通直连？",L"恢复联网",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES) {
                    RemoveService(); MessageBoxW(nullptr,L"服务及过滤规则已移除。",L"恢复联网",MB_OK);
                }
            }
        }
        else if (count == 3 && wcscmp(argv[1],L"--preview")==0 && argv[2][0]) {
            int result=Gui(instance,fs::path(argv[2])); LocalFree(argv); return result;
        }
        else if (count == 5 && wcscmp(argv[1],L"--check-lan")==0) {
            auto link = ParseLanLink(Utf8(argv[2]) + " " + Utf8(argv[3]));
            auto id = LanInterface(link);
            WriteFile(fs::path(argv[4]), "On-link route: " + link.local + " -> " + link.remote + ", interface LUID=" + std::to_string(id) + "\n");
        }
        else if (count == 3 && wcscmp(argv[1],L"--diagnose")==0) WriteFile(fs::path(argv[2]),GuardReport());
        else if (count == 3 && wcscmp(argv[1],L"--self-test")==0) RunSelfTests(argv[2], false);
        else if (count == 3 && wcscmp(argv[1],L"--self-test-core")==0) RunSelfTests(argv[2], true);
        else if ((count == 3 || count == 4) && wcscmp(argv[1],L"--self-test-ui")==0) {
            fs::path report(argv[2]);
            TempDirectory scratch(report.parent_path());
            try { Gui(instance, scratch.path(), true, count == 4 ? fs::path(argv[3]) : fs::path{}); }
            catch (const std::exception& e) { WriteFile(report, std::string("FAIL: ") + e.what() + "\n"); throw; }
            WriteFile(report, "PASS: default and per-policy paths, node search, isolated policy editor and save.\n"
                "PASS: isolated hidden preview, source selection, 4 pages, 7 log filters, search, clear/restore and close.\n"
                "PASS: quota rendering, compact/150%/200% layouts, preset/custom intervals, local opt-out, draft isolation and retry.\n");
        }
        else if (count == 3 && wcscmp(argv[1],L"--compile-profile")==0) CompileProfile(fs::path(argv[2]),PhysicalEgress());
        else if (count == 5 && wcscmp(argv[1],L"--config-from-files")==0) {
            auto settingsNode = YAML::Load(ReadFile(fs::path(argv[2])));
            auto s = ParseSettings(settingsNode);
            WriteFile(fs::path(argv[4]),MakeConfig(s,ReadFile(fs::path(argv[3]), SourceLimit)));
        }
        else if (count > 1) throw std::runtime_error("Unknown command line option");
        else if (count == 1) { int result = Gui(instance); LocalFree(argv); return result; }
        LocalFree(argv); return 0;
    } catch (const std::exception& e) {
        if(count==1 || (count>1 && (wcscmp(argv[1],L"--recover")==0))) MessageBoxW(nullptr,DisplayText(e.what()).c_str(),L"FolderProxy",MB_OK|MB_ICONERROR);
        else {
            auto log=ExeDir().parent_path()/L".codex"/L"logs"/L"cli-error.log";
            try{WriteFile(log,e.what());}catch(...){}
        }
        if (guiInstance) { CloseHandle(guiInstance); guiInstance = nullptr; }
        LocalFree(argv); return 1;
    }
}
