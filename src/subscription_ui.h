#pragma once
#include "common.h"
#include "ui_style.h"
#include <cmath>

namespace subui {
struct SourceState {
    bool saved{};
    unsigned savedMinutes{};
    sub::Retry retry{};
    bool Pending(const Settings::Source& src) const {
        return !saved || savedMinutes != src.refreshMinutes;
    }
    uint64_t Due(const Settings::Source& src, uint64_t now) const {
        if (src.kind != "https" || Pending(src)) return 0;
        return sub::Next(src.updatedAt, src.refreshMinutes, retry, now);
    }
};
inline constexpr unsigned Presets[]{0, 5, 15, 30, 60, 180, 360, 720, 1440, 4320, 10080};
inline void SelectInterval(HWND combo, unsigned minutes) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    int selected = -1;
    auto append = [&](unsigned value) {
        auto text = value ? L"每 " + sub::Interval(value) : L"关闭";
        int item = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)text.c_str());
        if (item >= 0) {
            SendMessageW(combo, CB_SETITEMDATA, item, value);
            if (value == minutes) selected = item;
        }
    };
    for (auto preset : Presets) append(preset);
    if (selected == -1) append(minutes);
    auto custom = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"自定义间隔…");
    if (custom >= 0) SendMessageW(combo, CB_SETITEMDATA, custom, sub::MaxMinutes + 1);
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
}
struct IntervalInput {
    unsigned minutes;
    const ui::FontSet& fonts;
    int dpi;
};
inline constexpr int MinutesId = 501;
struct alignas(DWORD) IntervalTemplate {
    DLGTEMPLATE dialog{};
    WORD menu{}, windowClass{}, title{};
    IntervalTemplate() { dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME; }
};
inline unsigned ReadMinutes(HWND hwnd) {
    wchar_t digits[16]{};
    auto count = GetDlgItemTextW(hwnd, MinutesId, digits, (int)std::size(digits));
    if (!count || wcsspn(digits, L"0123456789") != (size_t)count) return 0;
    BOOL ok{};
    auto value = GetDlgItemInt(hwnd, MinutesId, &ok, FALSE);
    return ok && sub::ValidInterval(value) ? value : 0;
}
inline INT_PTR CALLBACK IntervalProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto& dialog = *reinterpret_cast<IntervalInput*>(lp);
        auto S = [&](int n) { return ui::Scale(n, dialog.dpi); };
        auto instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
        SetWindowTextW(hwnd, L"自定义更新间隔");
        ui::ApplyFluentChrome(hwnd);
        RECT frame{0, 0, S(358), S(164)}, owner{};
        GetWindowRect(GetParent(hwnd), &owner);
        AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE,
                                 (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), dialog.dpi);
        int w = frame.right - frame.left, h = frame.bottom - frame.top;
        SetWindowPos(hwnd, nullptr, (owner.left + owner.right - w) / 2, (owner.top + owner.bottom - h) / 2,
                     w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        auto label = CreateWindowExW(0, L"STATIC", L"更新间隔（分钟）  ·  5 至 43200 分钟，最长 30 天",
            WS_CHILD | WS_VISIBLE, S(20), S(18), S(320), S(24), hwnd, nullptr, instance, nullptr);
        auto input = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
            S(20), S(50), S(318), S(29), hwnd, (HMENU)(INT_PTR)MinutesId, instance, nullptr);
        SendMessageW(label, WM_SETFONT, (WPARAM)dialog.fonts.body, TRUE);
        SendMessageW(input, WM_SETFONT, (WPARAM)dialog.fonts.section, TRUE);
        SendMessageW(input, EM_SETLIMITTEXT, 12, 0);
        SetDlgItemInt(hwnd, MinutesId, dialog.minutes ? dialog.minutes : 60, FALSE);
        for (int id : {IDCANCEL, IDOK}) {
            auto button = ui::CreateFluentButton(hwnd, instance, id == IDOK ? L"确定" : L"取消", id,
                id == IDOK ? ui::BtnKind::Primary : ui::BtnKind::Secondary, GetSysColor(COLOR_3DFACE),
                dialog.fonts.button, dialog.dpi);
            MoveWindow(button, S(id == IDOK ? 246 : 144), S(110), S(92), S(32), TRUE);
        }
        SendMessageW(hwnd, DM_SETDEFID, IDOK, 0);
        SendMessageW(input, EM_SETSEL, 0, -1);
        SetFocus(input);
        return FALSE;
    }
    if (msg == WM_DRAWITEM && lp && ((const DRAWITEMSTRUCT*)lp)->CtlType == ODT_BUTTON) {
        ui::DrawOwnerButton((const DRAWITEMSTRUCT*)lp);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        if (auto minutes = ReadMinutes(hwnd)) EndDialog(hwnd, minutes);
        else {
            MessageBoxW(hwnd, L"请输入 5 至 43200 之间的整数。", L"更新间隔", MB_OK | MB_ICONWARNING);
            SetFocus(GetDlgItem(hwnd, MinutesId));
        }
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) { EndDialog(hwnd, 0); return TRUE; }
    return FALSE;
}
inline unsigned CustomInterval(HWND owner, const ui::FontSet& fonts, int dpi, unsigned original) {
    IntervalTemplate form;
    IntervalInput input{original, fonts, dpi};
    auto choice = DialogBoxIndirectParamW((HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE),
                                          &form.dialog, owner, IntervalProc, (LPARAM)&input);
    if (choice < 0) WinError(GetLastError(), "Create interval dialog");
    return choice ? (unsigned)choice : original;
}
inline std::wstring Quota(const sub::Usage& info) {
    if (auto left = info.Left()) return sub::Bytes(*left);
    return L"未提供";
}
inline std::wstring Expires(const sub::Usage& info) {
    if (!info.expire) return L"未提供";
    return *info.expire ? sub::Date(*info.expire) : L"无固定期限";
}
inline double Fraction(const sub::Usage& info) {
    auto left = info.Left();
    if (!left || !info.total.value_or(0) || *left > *info.total) return -1;
    return (double)*left / (double)*info.total;
}
inline COLORREF QuotaColor(const sub::Usage& info) {
    auto left = info.Left();
    if (!left) return ui::kTextMuted;
    if (!*left) return ui::kRed;
    auto fraction = Fraction(info);
    return fraction > 0 && fraction < 0.15 ? ui::kAmber : ui::kTeal;
}
inline int ExpiryTone(const sub::Usage& info, uint64_t now) {
    if (!info.expire) return 0;
    if (!*info.expire) return 1;
    if (info.dateOnly && sub::Date(*info.expire) == sub::Date(now)) return 2;
    if (*info.expire <= now) return 3;
    return *info.expire <= now + 7 * 86400 ? 2 : 1;
}
inline std::wstring TimeRemaining(const sub::Usage& info, uint64_t now) {
    if (info.dateOnly && info.expire) {
        if (sub::Date(*info.expire) == sub::Date(now)) return L"今天到期";
        if (*info.expire > now && *info.expire - now < 86400) return L"明天到期";
    }
    return sub::ExpiryLabel(info.expire, now);
}
inline std::wstring ScheduleLabel(const Settings::Source& src, const SourceState& state, bool updating) {
    if (src.kind != "https") return L"—";
    if (updating) return L"更新中…";
    if (state.Pending(src)) return sub::Interval(src.refreshMinutes) + L" *";
    if (state.retry.failures) return src.refreshMinutes ? L"等待重试" : L"更新失败";
    return sub::Interval(src.refreshMinutes);
}

inline void DrawSummary(HDC dc, Gdiplus::Graphics& g, const ui::FontSet& fonts, RECT card, int dpi,
                        const Settings::Source& src, const sub::Usage& info, const SourceState& state, bool hover) {
    auto S = [dpi](int v) { return ui::Scale(v, dpi); };
    Gdiplus::GraphicsPath box;
    ui::AddRoundedRect(box, (float)card.left, (float)card.top, (float)(card.right - card.left),
                       (float)(card.bottom - card.top), (float)S(10));
    Gdiplus::SolidBrush fill(ui::ToGdip(hover ? RGB(43, 64, 97) : RGB(31, 47, 75)));
    g.FillPath(&fill, &box);
    Gdiplus::Pen outline(ui::ToGdip(ui::kNavMuted, hover ? 120 : 55), 1.f);
    g.DrawPath(&outline, &box);
    const int x = card.left + S(13), y = card.top, w = card.right - card.left - S(26);
    const auto now = sub::Now();
    const auto tone = ExpiryTone(info, now);
    const auto quota = QuotaColor(info);
    const COLORREF color = quota == ui::kRed || tone == 3 || state.retry.failures ? RGB(255, 149, 149)
        : quota == ui::kAmber || tone == 2 ? RGB(255, 201, 115) : ui::kNavActive;
    ui::DrawTextAt(dc, fonts.label, ui::kCard, x, y + S(10), DisplayText(src.name), dpi, w - S(20));
    ui::DrawTextAt(dc, fonts.label, ui::kNavMuted, x + w - S(15), y + S(10), L"→", dpi);
    ui::DrawTextAt(dc, fonts.section, color, x, y + S(34), info.Left() ? L"剩余 " + Quota(info) : L"流量未提供", dpi, w);
    const auto fraction = Fraction(info);
    if (fraction >= 0) {
        auto bar = [&](double portion, COLORREF tint) {
            Gdiplus::GraphicsPath path;
            ui::AddRoundedRect(path, (float)x, (float)(y + S(62)), (float)(w * portion), (float)S(4), (float)S(2));
            Gdiplus::SolidBrush brush(ui::ToGdip(tint));
            g.FillPath(&brush, &path);
        };
        bar(1, RGB(60, 79, 107));
        if (fraction > 0) bar(fraction, color);
    }
    auto line = state.retry.failures ? L"上次更新失败" : !info.expire ? L"未提供到期时间" : TimeRemaining(info, now);
    if (!state.retry.failures && tone > 0 && tone < 3 && info.expire.value_or(0))
        line = sub::Date(*info.expire) + L" 到期";
    ui::DrawTextAt(dc, fonts.body, state.retry.failures || tone >= 2 ? color : ui::kNavMuted, x, y + S(75), line, dpi, w);
}

inline void Centered(HDC dc, HFONT font, COLORREF color, RECT box, const std::wstring& text) {
    auto old = SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), (int)text.size(), &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
}
inline void DrawGauge(HDC dc, Gdiplus::Graphics& g, const ui::FontSet& fonts, int x, int y, int dpi,
                      const sub::Usage& info, bool local) {
    auto S = [dpi](int v) { return ui::Scale(v, dpi); };
    const int size = S(84);
    const float stroke = (float)S(7);
    const auto fraction = local ? -1. : Fraction(info);
    const auto color = QuotaColor(info);
    Gdiplus::RectF ring((float)x + stroke / 2, (float)y + stroke / 2, (float)size - stroke, (float)size - stroke);
    Gdiplus::Pen track(ui::ToGdip(RGB(231, 238, 246)), stroke);
    g.DrawEllipse(&track, ring);
    if (fraction < 0) {
        // No denominator: show a document or transfer glyph, never a false 0%.
        Gdiplus::Pen icon(ui::ToGdip(local ? ui::kTextMuted : ui::kAccent), (float)S(2));
        icon.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
        if (local) {
            g.DrawRectangle(&icon, x + S(31), y + S(28), S(22), S(28));
            for (int i : {35, 41, 47}) g.DrawLine(&icon, x + S(37), y + S(i), x + S(47), y + S(i));
        } else {
            for (int sign : {-1, 1}) {
                int cx = x + S(42 + 7 * sign), top = y + S(42 - 13 * sign), end = y + S(42 + 13 * sign);
                g.DrawLine(&icon, cx, top, cx, end);
                g.DrawLine(&icon, cx, end, cx - S(6), end - sign * S(6));
                g.DrawLine(&icon, cx, end, cx + S(6), end - sign * S(6));
            }
        }
        return;
    }
    if (fraction > 0) {
        Gdiplus::LinearGradientBrush brush(Gdiplus::PointF((float)x, (float)y),
            Gdiplus::PointF((float)(x + size), (float)(y + size)),
            ui::ToGdip(fraction < 0.15 ? RGB(248, 174, 51) : RGB(53, 116, 239)),
            ui::ToGdip(fraction < 0.15 ? RGB(228, 94, 32) : RGB(11, 184, 161)));
        Gdiplus::Pen arc(&brush, stroke);
        arc.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
        g.DrawArc(&arc, ring, -90.f, (float)(360 * fraction));
    }
    auto pct = std::lround(fraction * 100);
    auto label = fraction > 0 && !pct ? L"<1%" : fraction < 1 && pct == 100 ? L">99%" : std::to_wstring(pct) + L"%";
    Centered(dc, fonts.title, color, {x, y + S(19), x + size, y + S(46)}, label);
    Centered(dc, fonts.badge, ui::kTextMuted, {x, y + S(45), x + size, y + S(65)}, L"剩余");
}

inline void DrawUsage(HDC dc, Gdiplus::Graphics& g, const ui::FontSet& fonts, RECT card, int dpi,
                      const Settings::Source* src, const sub::Usage* info, const SourceState* state, bool updating) {
    auto S = [dpi](int v) { return ui::Scale(v, dpi); };
    const int x = card.left + S(18), y = card.top, right = card.right - S(18), width = right - x;
    ui::DrawCard(g, card, dpi);
    auto text = [&](HFONT f, COLORREF c, int col, int offset, const std::wstring& line, int w) {
        ui::DrawTextAt(dc, f, c, col, y + S(offset), line, dpi, max(1, w));
    };
    if (!src || !info || !state) {
        DrawGauge(dc, g, fonts, x + S(15), y + S(64), dpi, {}, false);
        text(fonts.title, ui::kTextPrimary, x + S(124), 72, L"查看订阅用量与到期时间", width - S(124));
        text(fonts.body, ui::kTextMuted, x + S(124), 110, L"在上方选择一个订阅，或通过“管理来源”添加订阅。", width - S(124));
        text(fonts.body, ui::kTextMuted, x + S(124), 135, L"每个订阅都可以单独设置自动更新间隔。", width - S(124));
        return;
    }
    const bool local = src->kind == "file";
    const auto now = sub::Now();
    int headerWidth = local ? width : width - S(300);
    text(fonts.section, ui::kTextPrimary, x, 12, DisplayText(src->name), headerWidth);
    text(fonts.body, ui::kTextMuted, x, 34, local ? DisplayText(src->location) : SubscriptionLabel(src->location), headerWidth);
    if (!local) text(fonts.label, ui::kTextLabel, right - S(284), 23, L"自动更新", S(62));
    Gdiplus::Pen border(ui::ToGdip(ui::kBorder), 1.f);
    g.DrawLine(&border, x, y + S(168), right, y + S(168));
    DrawGauge(dc, g, fonts, x, y + S(67), dpi, *info, local);
    const int mid = x + S(102);
    const int divider = right - std::clamp(width * 35 / 100, S(174), S(308));
    const int metricW = divider - mid - S(10);
    if (local) {
        text(fonts.title, ui::kTextPrimary, mid, 81, L"本地节点快照", right - mid);
        text(fonts.body, ui::kTextMuted, mid, 119, L"仅手动刷新，使用“刷新全部”可重新读取原文件。", right - mid);
    } else {
        auto left = info->Left(), used = info->Used();
        auto total = info->total.value_or(0);
        const auto value = left ? left : used ? used : total ? info->total : sub::Value{};
        auto label = left ? (*left ? L"剩余流量" : L"流量已用尽") : used ? L"已用流量" : total ? L"套餐总量" : L"流量信息";
        text(fonts.label, left && !*left ? ui::kRed : ui::kTextMuted, mid, 62, label, metricW);
        text(value ? fonts.metric : fonts.title, value ? ui::kTextPrimary : ui::kTextMuted,
             mid, 80, value ? sub::Bytes(*value) : L"暂未提供", metricW);
        std::wstring detail;
        if (left && used) detail = L"已用 " + sub::Bytes(*used);
        if (total && left) detail += (detail.empty() ? L"总量 " : L"  /  总量 ") + sub::Bytes(total);
        if (detail.empty()) detail = value ? L"订阅未提供完整额度" : L"更新后以服务商返回数据为准";
        text(fonts.body, ui::kTextLabel, mid, 117, detail, metricW);
        if (info->upload || info->download) {
            auto fmt = [](sub::Value v) -> std::wstring { return v ? sub::Bytes(*v) : L"—"; };
            text(fonts.body, ui::kTextMuted, mid, 139, L"↑ " + fmt(info->upload) + L"     ↓ " + fmt(info->download), metricW);
        }
        g.DrawLine(&border, divider, y + S(64), divider, y + S(149));
        const int expiryX = divider + S(20);
        text(fonts.label, ui::kTextMuted, expiryX, 63, L"到期时间", right - expiryX);
        const auto stamp = info->expire.value_or(0);
        text(fonts.section, ui::kTextPrimary, expiryX, 88, stamp ? sub::Date(stamp, !info->dateOnly) : Expires(*info), right - expiryX);
        if (stamp) {
            COLORREF bg{}, edge{}, dot{}, fg{};
            ui::GetStatusColors(ExpiryTone(*info, now), bg, edge, dot, fg);
            ui::DrawPill(dc, g, fonts.badge, expiryX, y + S(119), S(24), bg, edge, dot, fg,
                         TimeRemaining(*info, now), dpi);
        }
    }
    const int second = x + min(width * 46 / 100, S(288));
    std::wstring last = local ? L"上次读取  " : L"上次更新  ";
    last += src->updatedAt ? sub::Date(src->updatedAt, true) : L"尚无记录";
    text(fonts.body, ui::kTextMuted, x, 181, last, second - x - S(8));
    std::wstring status;
    COLORREF tone = ui::kTextMuted;
    auto due = state->Due(*src, now);
    if (updating) { status = L"正在更新此订阅…"; tone = ui::kAccent; }
    else if (state->Pending(*src)) { status = L"更改待保存，请点击“保存并应用”"; tone = ui::kAmber; }
    else if (local) status = L"本地文件不参与自动更新";
    else if (state->retry.failures) {
        status = due ? L"失败，重试于 " + sub::Date(due, true) : L"更新失败，已保留上次快照";
        tone = ui::kRed;
    } else if (due) { status = due <= now ? L"等待更新" : L"下次更新  " + sub::Date(due, true); tone = ui::kAccentDark; }
    else status = L"自动更新已关闭";
    text(fonts.label, tone, second, 181, status, right - second);
}
}
