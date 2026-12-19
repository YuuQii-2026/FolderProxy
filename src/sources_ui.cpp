#include "common.h"
#include "ui_style.h"
#include <shobjidl.h>
#include <memory>
#include <future>

namespace {
enum { Add = 601, Replace, Remove, Browse, Fresh, Accept, Cancel, Table, NewItem };
struct SourceResult {
    std::vector<Settings::Source> sources;
    std::vector<size_t> counts;
    sub::Usage usage;
    int index;
};
struct Editor {
    HWND owner{}, table{}, name{}, type{}, location{};
    ui::FontSet fonts{};
    HBRUSH brushCanvas{}, brushCard{}, brushDisabled{};
    HICON iconBig{}, iconSmall{};
    int dpi{96}, editing{-1};
    bool accepted{}, busy{}, preview{};
    std::future<SourceResult> pending;
    std::wstring statusText{L"文件以加密快照保存；确定后请在主窗口点击“保存并应用”生效。"};
    int statusTone{0}; // 0=neutral, 1=green, 2=amber, 3=red
    RECT cardList{}, tableFrame{}, cardEdit{}, nameBox{}, locBox{}, footer{};
    std::vector<Settings::Source> sources;
    std::vector<size_t> counts;
    std::vector<HWND> controls;
    int S(int value) const { return ui::Scale(value, dpi); }
};
std::wstring Text(HWND control) {
    int size = GetWindowTextLengthW(control); std::wstring result(size + 1, L'\0');
    GetWindowTextW(control, result.data(), size + 1); result.resize(size); return result;
}
void SetCell(HWND table, int row, int column, const std::wstring& text) {
    ListView_SetItemText(table, row, column, const_cast<wchar_t*>(text.c_str()));
}
void SetStatus(HWND hwnd, Editor& e, const std::wstring& msg, int tone = 0) {
    e.statusText = msg;
    e.statusTone = tone;
    InvalidateRect(hwnd, &e.footer, FALSE);
}
void Refresh(Editor& e, int selection = -1) {
    SendMessageW(e.table, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(e.table);
    for (int i = 0; i < (int)e.sources.size(); ++i) {
        auto& source = e.sources[i]; auto name = Wide(source.name);
        LVITEMW item{}; item.mask = LVIF_TEXT; item.iItem = i; item.pszText = name.data();
        ListView_InsertItem(e.table, &item);
        SetCell(e.table, i, 1, source.kind == "file" ? L"节点文件" : L"HTTPS 订阅");
        SetCell(e.table, i, 2, std::to_wstring(e.counts[i]));
        SetCell(e.table, i, 3, source.kind == "https" ? SubscriptionLabel(source.location) : Wide(source.location));
    }
    if (selection >= 0) ListView_SetItemState(e.table, selection, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(e.table, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(e.table, nullptr, TRUE);
}
void Reset(Editor& e) {
    e.editing = -1; SetWindowTextW(e.name, L""); SetWindowTextW(e.location, L"");
    SendMessageW(e.type, CB_SETCURSEL, 0, 0);
}
std::string NewId() {
    GUID guid{}; Check(CoCreateGuid(&guid), "Create source id");
    wchar_t value[40]{};
    if (!StringFromGUID2(guid, value, 40)) throw std::runtime_error("Cannot format source id");
    auto result = Utf8(std::wstring(value + 1, 36));
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return (char)tolower(c); });
    return result;
}
void Load(Editor& e, int index) {
    if (index < 0 || index >= (int)e.sources.size()) return;
    e.editing = index; const auto& source = e.sources[index];
    SetWindowTextW(e.name, Wide(source.name).c_str()); SetWindowTextW(e.location, Wide(source.location).c_str());
    SendMessageW(e.type, CB_SETCURSEL, source.kind == "file" ? 1 : 0, 0);
}
void BeginFetch(HWND hwnd, Editor& e, bool replace) {
    auto name = Text(e.name), location = Text(e.location);
    auto trim = [](std::wstring& value) {
        auto start = value.find_first_not_of(L" \t\r\n");
        if (start == std::wstring::npos) value.clear();
        else value = value.substr(start, value.find_last_not_of(L" \t\r\n") - start + 1);
    };
    trim(name); trim(location);
    if (name.empty() || location.empty()) throw std::runtime_error("请填写来源名称和订阅链接或文件路径");
    if (replace && (e.editing < 0 || e.editing >= (int)e.sources.size())) throw std::runtime_error("请先选择要更新的来源");
    if (!replace && e.sources.size() >= 64) throw std::runtime_error("最多可添加 64 个来源");
    Settings::Source source;
    source.id = replace ? e.sources[e.editing].id : NewId();
    source.name = Utf8(name); source.location = Utf8(location);
    source.kind = SendMessageW(e.type, CB_GETCURSEL, 0, 0) == 1 ? "file" : "https";
    if (replace && source.kind == "https") source.refreshMinutes = e.sources[e.editing].refreshMinutes;
    if (source.kind == "https" && e.preview) throw std::runtime_error("预览模式不请求在线订阅，可选择本地节点文件");
    int index = replace ? e.editing : (int)e.sources.size();
    if (!SetTimer(hwnd, 1, 100, nullptr)) throw std::runtime_error("Cannot start source progress timer");
    try {
        e.pending = std::async(std::launch::async, [candidate = e.sources, source = std::move(source), index]() mutable {
            FetchSource(source);
            if (index == (int)candidate.size()) candidate.push_back(std::move(source));
            else candidate[index] = std::move(source);
            auto catalog = IndexSources(candidate);
            auto usage = catalog.UsageAt(candidate, index);
            return SourceResult{std::move(candidate), std::move(catalog.counts), usage, index};
        });
    } catch (...) { KillTimer(hwnd, 1); throw; }
    e.busy = true;
    for (HWND control : e.controls) EnableWindow(control, FALSE);
    SetStatus(hwnd, e, L"正在读取并校验节点，请稍候…", 2);
    InvalidateRect(hwnd, nullptr, FALSE);
}
void BrowseFile(HWND hwnd, Editor& e) {
    IFileOpenDialog* dialog{};
    Check(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)), "Open node file chooser");
    COMDLG_FILTERSPEC filters[]{{L"Clash / Mihomo 节点文件", L"*.yaml;*.yml;*.json;*.txt"}, {L"所有文件", L"*.*"}};
    dialog->SetFileTypes(2, filters); dialog->SetTitle(L"导入 Clash / Mihomo 节点文件");
    if (SUCCEEDED(dialog->Show(hwnd))) {
        IShellItem* item{}; PWSTR path{};
        if (SUCCEEDED(dialog->GetResult(&item))) {
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                SendMessageW(e.type, CB_SETCURSEL, 1, 0); SetWindowTextW(e.location, path);
                if (Text(e.name).empty()) SetWindowTextW(e.name, fs::path(path).stem().c_str());
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
}
void PaintEditor(HWND hwnd, Editor& e) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client{}; GetClientRect(hwnd, &client);
    int w = client.right - client.left, h = client.bottom - client.top;
    if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return; }

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    FillRect(mem, &client, e.brushCanvas);
    SetBkMode(mem, TRANSPARENT);

    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        int x1 = e.cardList.left + e.S(18);
        // Card 1: Sources table
        ui::DrawCard(g, e.cardList, e.dpi);
        ui::DrawSectionTitle(mem, g, e.fonts.section, x1, e.cardList.top + e.S(15), L"已添加的来源", e.dpi);
        ui::DrawTextAt(mem, e.fonts.subtitle, ui::kTextMuted, x1 + e.S(112), e.cardList.top + e.S(16),
                       L"同名节点按来源区分 · 点击列表项可编辑", e.dpi, e.S(340));
        ui::DrawTableFrame(g, e.tableFrame, e.dpi);

        // Card 2: Source edit form
        ui::DrawCard(g, e.cardEdit, e.dpi);
        ui::DrawSectionTitle(mem, g, e.fonts.section, x1, e.cardEdit.top + e.S(14), L"编辑与读取来源", e.dpi);
        ui::DrawTextAt(mem, e.fonts.label, ui::kTextLabel, x1, e.cardEdit.top + e.S(42), L"来源名称", e.dpi);
        ui::DrawTextAt(mem, e.fonts.label, ui::kTextLabel, e.cardEdit.left + e.S(418), e.cardEdit.top + e.S(42), L"来源类型", e.dpi);
        ui::DrawInputFrame(g, e.nameBox, e.name, e.dpi);
        ui::DrawTextAt(mem, e.fonts.label, ui::kTextLabel, x1, e.cardEdit.top + e.S(106), L"订阅链接 / 文件路径", e.dpi);
        ui::DrawInputFrame(g, e.locBox, e.location, e.dpi);

        // Footer status dot & text
        COLORREF bf{}, bb{}, bDot{}, bt{};
        ui::GetStatusColors(e.statusTone, bf, bb, bDot, bt);
        float d = (float)e.S(8);
        float dx = (float)(e.footer.left + e.S(4));
        float dy = (float)e.footer.top + ((float)(e.footer.bottom - e.footer.top) - d) * 0.5f;
        Gdiplus::SolidBrush halo(ui::ToGdip(bDot, 55));
        g.FillEllipse(&halo, dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f);
        Gdiplus::SolidBrush dot(ui::ToGdip(bDot));
        g.FillEllipse(&dot, dx, dy, d, d);

        RECT str{e.footer.left + e.S(20), e.footer.top, e.footer.right - e.S(224), e.footer.bottom};
        HGDIOBJ oldF = SelectObject(mem, e.fonts.subtitle);
        SetTextColor(mem, e.statusTone == 3 ? RGB(185, 28, 28) : ui::kTextMuted);
        DrawTextW(mem, e.statusText.c_str(), (int)e.statusText.size(), &str, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(mem, oldF);
    }

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}
LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* e = reinterpret_cast<Editor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        e = static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)e);
    }
    if (!e) return DefWindowProcW(hwnd, message, wp, lp);
    switch (message) {
    case WM_CREATE: {
        auto instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        ui::ApplyFluentChrome(hwnd, ui::kCanvas);
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)e->iconBig);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)e->iconSmall);

        int M = e->S(18), P = e->S(18), W = e->S(760);
        e->cardList   = {M, e->S(16), W - M, e->S(288)};
        e->tableFrame = {M + P, e->cardList.top + e->S(48), W - M - P, e->cardList.bottom - P};
        e->cardEdit   = {M, e->cardList.bottom + e->S(14), W - M, e->S(548)};
        e->nameBox    = {M + P, e->cardEdit.top + e->S(63), e->cardEdit.left + e->S(404), e->cardEdit.top + e->S(97)};
        e->locBox     = {M + P, e->cardEdit.top + e->S(127), W - M - P, e->cardEdit.top + e->S(161)};
        e->footer     = {M, e->cardEdit.bottom + e->S(14), W - M, e->cardEdit.bottom + e->S(50)};

        auto makeEdit = [&](int x, int y, int w, int h) {
            HWND child = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                                         x, y, w, h, hwnd, nullptr, instance, nullptr);
            SendMessageW(child, WM_SETFONT, (WPARAM)e->fonts.body, TRUE);
            SetWindowTheme(child, L"Explorer", nullptr);
            e->controls.push_back(child);
            return child;
        };
        auto makeBtn = [&](const wchar_t* caption, int id, ui::BtnKind kind, COLORREF bg, int x, int y, int w, int h) {
            HWND child = ui::CreateFluentButton(hwnd, instance, caption, id, kind, bg, e->fonts.button, e->dpi);
            MoveWindow(child, x, y, w, h, TRUE);
            e->controls.push_back(child);
            return child;
        };

        // Card 1 top-right actions
        makeBtn(L"删除来源", Remove, ui::BtnKind::Danger, ui::kCard, W - M - P - e->S(86), e->cardList.top + e->S(11), e->S(86), e->S(28));
        makeBtn(L"+ 新建来源", NewItem, ui::BtnKind::Tinted, ui::kCard, W - M - P - e->S(186), e->cardList.top + e->S(11), e->S(92), e->S(28));

        e->table = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                                   e->tableFrame.left + e->S(2), e->tableFrame.top + e->S(2),
                                   (e->tableFrame.right - e->tableFrame.left) - e->S(4), (e->tableFrame.bottom - e->tableFrame.top) - e->S(4),
                                   hwnd, (HMENU)(INT_PTR)Table, instance, nullptr);
        SendMessageW(e->table, WM_SETFONT, (WPARAM)e->fonts.body, TRUE);
        SetWindowTheme(e->table, L"Explorer", nullptr);
        ListView_SetExtendedListViewStyle(e->table, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        ui::SetListViewRowHeight(e->table, e->S(32));
        e->controls.push_back(e->table);

        const wchar_t* titles[]{L"来源名称", L"类型", L"节点数", L"链接 / 文件"};
        int tableW = (e->tableFrame.right - e->tableFrame.left) - e->S(8);
        int widths[]{e->S(150), e->S(98), e->S(68), max(e->S(140), tableW - e->S(316))};
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            col.fmt = (i == 2) ? LVCFMT_CENTER : LVCFMT_LEFT;
            col.pszText = const_cast<wchar_t*>(titles[i]); col.cx = widths[i];
            ListView_InsertColumn(e->table, i, &col);
        }

        // Card 2 form fields
        int singleH = ui::MeasureSingleLineHeight(hwnd, e->fonts.body);
        int nameY = e->nameBox.top + max(e->S(4), ((int)(e->nameBox.bottom - e->nameBox.top) - singleH) / 2);
        e->name = makeEdit(e->nameBox.left + e->S(10), nameY, (e->nameBox.right - e->nameBox.left) - e->S(20), singleH + e->S(2));
        SendMessageW(e->name, EM_SETLIMITTEXT, 100, 0);

        e->type = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_TABSTOP,
                                  e->cardEdit.left + e->S(418), e->cardEdit.top + e->S(63), e->S(154), e->S(180),
                                  hwnd, nullptr, instance, nullptr);
        SendMessageW(e->type, WM_SETFONT, (WPARAM)e->fonts.body, TRUE);
        SetWindowTheme(e->type, L"Explorer", nullptr);
        ui::StyleCombo(e->type, e->dpi);
        for (const auto* value : {L"HTTPS 订阅", L"节点文件"}) SendMessageW(e->type, CB_ADDSTRING, 0, (LPARAM)value);
        SendMessageW(e->type, CB_SETCURSEL, 0, 0);
        e->controls.push_back(e->type);

        makeBtn(L"选择文件…", Browse, ui::BtnKind::Secondary, ui::kCard,
                e->cardEdit.left + e->S(582), e->cardEdit.top + e->S(63), (e->cardEdit.right - e->cardEdit.left) - e->S(582) - P, e->S(34));

        int locY = e->locBox.top + max(e->S(4), ((int)(e->locBox.bottom - e->locBox.top) - singleH) / 2);
        e->location = makeEdit(e->locBox.left + e->S(10), locY, (e->locBox.right - e->locBox.left) - e->S(20), singleH + e->S(2));
        SendMessageW(e->location, EM_SETLIMITTEXT, 16384, 0);

        int fetchY = e->locBox.bottom + e->S(16);
        makeBtn(L"读取并新增", Add, ui::BtnKind::Tinted, ui::kCard, M + P, fetchY, e->S(124), e->S(34));
        makeBtn(L"读取并更新选中来源", Replace, ui::BtnKind::Secondary, ui::kCard, M + P + e->S(134), fetchY, e->S(172), e->S(34));

        // Footer buttons
        makeBtn(L"取消", Cancel, ui::BtnKind::Secondary, ui::kCanvas, W - M - e->S(100), e->footer.top, e->S(100), e->S(36));
        makeBtn(L"确定", Accept, ui::BtnKind::Primary, ui::kCanvas, W - M - e->S(212), e->footer.top, e->S(102), e->S(36));

        Refresh(*e, e->editing);
        if (e->editing >= 0) ListView_EnsureVisible(e->table, e->editing, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintEditor(hwnd, *e);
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
        return (LRESULT)e->brushCard;
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, ui::kTextMuted);
        SetBkColor((HDC)wp, ui::kDisabledBg);
        return (LRESULT)e->brushDisabled;
    case WM_NOTIFY: {
        auto* nm = (NMHDR*)lp;
        if (nm->hwndFrom == e->table) {
            if (nm->code == NM_CUSTOMDRAW) {
                auto* cd = (NMLVCUSTOMDRAW*)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
                    int row = (int)cd->nmcd.dwItemSpec;
                    cd->clrTextBk = (row % 2 == 1) ? ui::kRowAlt : ui::kCard;
                    if (cd->iSubItem == 1 && row >= 0 && row < (int)e->sources.size()) {
                        cd->clrText = e->sources[row].kind == "file" ? RGB(4, 120, 87) : ui::kAccentDark;
                    } else if (cd->iSubItem == 3) {
                        cd->clrText = ui::kTextMuted;
                    } else {
                        cd->clrText = ui::kTextPrimary;
                    }
                    return CDRF_NEWFONT;
                }
            }
            if (!e->busy && nm->code == LVN_ITEMCHANGED) {
                auto* changed = (NMLISTVIEW*)lp;
                if ((changed->uNewState & LVIS_SELECTED) && !(changed->uOldState & LVIS_SELECTED)) Load(*e, changed->iItem);
            }
        }
        return 0;
    }
    case WM_TIMER: {
        if (wp != 1 || !e->pending.valid() ||
            e->pending.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return 0;
        KillTimer(hwnd, 1);
        e->busy = false; for (HWND control : e->controls) EnableWindow(control, TRUE);
        InvalidateRect(hwnd, nullptr, FALSE);
        try {
            auto result = e->pending.get();
            e->sources = std::move(result.sources);
            e->counts = std::move(result.counts);
            Refresh(*e, result.index); Load(*e, result.index);
            auto status = std::to_wstring(e->counts[result.index]) + L" 个节点";
            if (e->sources[result.index].kind == "https") {
                if (auto left = result.usage.Left()) status += L" · 剩余 " + sub::Bytes(*left);
                if (result.usage.expire.value_or(0)) status += L" · 到期 " + sub::Date(*result.usage.expire);
            }
            SetStatus(hwnd, *e, status + L"。确定后请“保存并应用”。", 1);
        } catch (const std::exception& error) {
            SetStatus(hwnd, *e, L"读取失败，原来源保持不变。", 3);
            MessageBoxW(hwnd, DisplayText(error.what()).c_str(), L"来源读取失败", MB_OK | MB_ICONERROR);
        }
        return 0;
    }
    case WM_COMMAND:
        if ((HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) && ((HWND)lp == e->name || (HWND)lp == e->location)) {
            RECT r = ((HWND)lp == e->name) ? e->nameBox : e->locBox;
            InflateRect(&r, e->S(4), e->S(4));
            InvalidateRect(hwnd, &r, FALSE);
            return 0;
        }
        if (e->busy) return 0;
        try {
            switch (LOWORD(wp)) {
            case NewItem: Reset(*e); ListView_SetItemState(e->table, -1, 0, LVIS_SELECTED); SetFocus(e->name); break;
            case Browse: BrowseFile(hwnd, *e); break;
            case Add: BeginFetch(hwnd, *e, false); break;
            case Replace: BeginFetch(hwnd, *e, true); break;
            case Remove: {
                int index = ListView_GetNextItem(e->table, -1, LVNI_SELECTED);
                if (index >= 0 && MessageBoxW(hwnd, L"移除此来源？使用它的配置需要重新选择节点，原文件不会删除。", L"移除来源", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                    e->sources.erase(e->sources.begin() + index);
                    e->counts.erase(e->counts.begin() + index);
                    Reset(*e); Refresh(*e);
                }
                break;
            }
            case Accept:
                if (e->sources.empty()) throw std::runtime_error("请至少保留一个可用来源");
                e->accepted = true; DestroyWindow(hwnd); break;
            case IDCANCEL:
            case Cancel: DestroyWindow(hwnd); break;
            }
        } catch (const std::exception& error) { MessageBoxW(hwnd, DisplayText(error.what()).c_str(), L"节点来源", MB_OK | MB_ICONERROR); }
        return 0;
    case WM_CLOSE: if (!e->busy) DestroyWindow(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}
}
bool ManageSources(HWND owner, Settings& settings, const NodeCatalog& catalog, int dpi, bool preview, int selected) {
    Editor editor;
    editor.owner = owner;
    editor.dpi = dpi;
    editor.preview = preview;
    editor.sources = std::move(settings.sources);
    if (selected >= 0 && selected < (int)editor.sources.size()) editor.editing = selected;
    editor.counts = catalog.counts;
    editor.fonts.Create(dpi);
    editor.brushCanvas = CreateSolidBrush(ui::kCanvas);
    editor.brushCard = CreateSolidBrush(ui::kCard);
    editor.brushDisabled = CreateSolidBrush(ui::kDisabledBg);
    editor.iconBig = ui::CreateShieldIcon(48, false, false);
    editor.iconSmall = ui::CreateShieldIcon(20, false, false);

    auto instance = (HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE);
    WNDCLASSW cls{}; cls.lpfnWndProc = Proc; cls.hInstance = instance; cls.lpszClassName = L"FolderProxySources";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW); RegisterClassW(&cls);

    RECT bounds{0, 0, editor.S(760), editor.S(616)}, parent{}; GetWindowRect(owner, &parent);
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_DLGMODALFRAME, dpi);
    int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    RECT wa{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = max<int>(wa.left, min<int>(wa.right - width,  parent.left + (parent.right - parent.left - width) / 2));
    int y = max<int>(wa.top,  min<int>(wa.bottom - height, parent.top + (parent.bottom - parent.top - height) / 2));

    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, cls.lpszClassName, L"订阅与节点文件", style,
        x, y, width, height, owner, nullptr, instance, &editor);
    if (!window) {
        editor.fonts.Destroy();
        DeleteObject(editor.brushCanvas); DeleteObject(editor.brushCard); DeleteObject(editor.brushDisabled);
        if (editor.iconBig) DestroyIcon(editor.iconBig); if (editor.iconSmall) DestroyIcon(editor.iconSmall);
        throw std::runtime_error("Cannot create source manager");
    }
    EnableWindow(owner, FALSE); ShowWindow(window, SW_SHOW); SetFocus(editor.name);
    MSG message{};
    while (IsWindow(window) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    EnableWindow(owner, TRUE); SetForegroundWindow(owner);
    editor.fonts.Destroy();
    DeleteObject(editor.brushCanvas); DeleteObject(editor.brushCard); DeleteObject(editor.brushDisabled);
    if (editor.iconBig) DestroyIcon(editor.iconBig);
    if (editor.iconSmall) DestroyIcon(editor.iconSmall);
    if (editor.accepted) settings.sources = std::move(editor.sources);
    return editor.accepted;
}
