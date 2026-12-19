#pragma once
#include <algorithm>
using std::min;
using std::max;
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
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

namespace ui {

// Ink navigation rail, cool neutral workspace, blue actions and teal metrics.
inline constexpr COLORREF kCanvas        = RGB(242, 245, 250);
inline constexpr COLORREF kSidebar       = RGB(20, 31, 53);
inline constexpr COLORREF kNavMuted      = RGB(162, 184, 211);
inline constexpr COLORREF kNavActive     = RGB(104, 227, 209);
inline constexpr COLORREF kTeal          = RGB(9, 125, 113);
inline constexpr COLORREF kAmber         = RGB(175, 91, 10);
inline constexpr COLORREF kRed           = RGB(192, 49, 68);
inline constexpr COLORREF kCard          = RGB(255, 255, 255);
inline constexpr COLORREF kBorder        = RGB(226, 232, 240);
inline constexpr COLORREF kInputBorder   = RGB(203, 213, 225);
inline constexpr COLORREF kDisabledBg    = RGB(248, 250, 252);
inline constexpr COLORREF kRowAlt        = RGB(249, 250, 252);
inline constexpr COLORREF kTextPrimary   = RGB(15, 23, 42);
inline constexpr COLORREF kTextLabel     = RGB(51, 65, 85);
inline constexpr COLORREF kTextMuted     = RGB(100, 116, 139);
inline constexpr COLORREF kAccent        = RGB(37, 99, 235);
inline constexpr COLORREF kAccentSoft    = RGB(239, 246, 255);
inline constexpr COLORREF kAccentBorder  = RGB(191, 219, 254);
inline constexpr COLORREF kAccentDark    = RGB(29, 78, 216);

enum class BtnKind { Primary, Success, Secondary, Tinted, Danger };

struct BtnMeta {
    BtnKind kind = BtnKind::Secondary;
    COLORREF parentBg = kCanvas;
    HFONT font{};
    int dpi = 96;
    bool hovered = false;
};

struct FontSet {
    HFONT body{};
    HFONT title{};
    HFONT pageTitle{};
    HFONT subtitle{};
    HFONT section{};
    HFONT label{};
    HFONT button{};
    HFONT badge{};
    HFONT nav{};
    HFONT navActive{};
    HFONT metric{};

    void Destroy() {
        for (HFONT* f : {&body, &title, &pageTitle, &subtitle, &section, &label, &button, &badge, &nav, &navActive, &metric}) {
            if (*f) { DeleteObject(*f); *f = nullptr; }
        }
    }
    void Create(int dpi) {
        Destroy();
        auto mk = [dpi](int pt, int weight) {
            return CreateFontW(-MulDiv(pt, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        };
        body      = mk(9,  FW_NORMAL);
        title     = mk(13, FW_SEMIBOLD);
        pageTitle = mk(15, FW_SEMIBOLD);
        subtitle  = mk(9,  FW_NORMAL);
        section   = mk(10, FW_SEMIBOLD);
        label     = mk(9,  FW_SEMIBOLD);
        button    = mk(9,  FW_SEMIBOLD);
        badge     = mk(8,  FW_SEMIBOLD);
        nav       = mk(10, FW_NORMAL);
        navActive = mk(10, FW_SEMIBOLD);
        metric    = CreateFontW(-MulDiv(19, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }
};

inline int Scale(int v, int dpi) { return MulDiv(v, dpi, 96); }

inline Gdiplus::Color ToGdip(COLORREF c, BYTE a = 255) {
    return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

inline void ApplyFluentChrome(HWND hwnd, COLORREF caption = kCanvas) {
    BOOL darkMode = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    COLORREF textCol = kTextPrimary;
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &textCol, sizeof(textCol));
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

inline void AddRoundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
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

inline void DrawShieldGlyph(Gdiplus::Graphics& g, float x, float y, float size, bool withStatusDot, bool running) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    Gdiplus::GraphicsPath shield;
    float cx = x + size * 0.5f;
    float top = y + size * 0.06f;
    float shoulderY = y + size * 0.21f;
    float bottom = y + size * 0.94f;
    float left = x + size * 0.13f;
    float right = x + size * 0.87f;

    shield.StartFigure();
    shield.AddLine(Gdiplus::PointF(cx, top), Gdiplus::PointF(right, shoulderY));
    shield.AddBezier(Gdiplus::PointF(right, shoulderY),
                     Gdiplus::PointF(right, y + size * 0.66f),
                     Gdiplus::PointF(cx + size * 0.16f, y + size * 0.86f),
                     Gdiplus::PointF(cx, bottom));
    shield.AddBezier(Gdiplus::PointF(cx, bottom),
                     Gdiplus::PointF(cx - size * 0.16f, y + size * 0.86f),
                     Gdiplus::PointF(left, y + size * 0.66f),
                     Gdiplus::PointF(left, shoulderY));
    shield.AddLine(Gdiplus::PointF(left, shoulderY), Gdiplus::PointF(cx, top));
    shield.CloseFigure();

    Gdiplus::LinearGradientBrush grad(
        Gdiplus::PointF(x, top), Gdiplus::PointF(x, bottom),
        Gdiplus::Color(255, 59, 130, 246), Gdiplus::Color(255, 29, 78, 216));
    g.FillPath(&grad, &shield);

    Gdiplus::Pen rim(Gdiplus::Color(70, 255, 255, 255), max(1.0f, size * 0.035f));
    g.DrawPath(&rim, &shield);

    float fw = size * 0.44f;
    float fh = size * 0.30f;
    float fx = cx - fw * 0.5f;
    float fy = y + size * 0.37f;
    float tabW = fw * 0.42f;
    float tabH = fh * 0.24f;
    float r = max(1.0f, size * 0.045f);
    Gdiplus::GraphicsPath folder;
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

inline HICON CreateShieldIcon(int size, bool withStatusDot, bool running) {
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

inline void DrawCard(Gdiplus::Graphics& g, const RECT& r, int dpi) {
    float x = (float)r.left;
    float y = (float)r.top;
    float w = (float)(r.right - r.left);
    float h = (float)(r.bottom - r.top);
    float rad = (float)Scale(13, dpi);

    Gdiplus::GraphicsPath shadow;
    AddRoundedRect(shadow, x, y + (float)Scale(2, dpi), w, h, rad);
    Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(12, 15, 23, 42));
    g.FillPath(&shadowBrush, &shadow);

    Gdiplus::GraphicsPath card;
    AddRoundedRect(card, x, y, w - 1.0f, h - 1.0f, rad);
    Gdiplus::SolidBrush fill(ToGdip(kCard));
    g.FillPath(&fill, &card);
    Gdiplus::Pen pen(ToGdip(kBorder), 1.0f);
    g.DrawPath(&pen, &card);
}

inline void DrawInputFrame(Gdiplus::Graphics& g, const RECT& r, HWND editHwnd, int dpi) {
    bool focused = (editHwnd && GetFocus() == editHwnd);
    bool enabled = (editHwnd && IsWindowEnabled(editHwnd));
    float x = (float)r.left;
    float y = (float)r.top;
    float w = (float)(r.right - r.left);
    float h = (float)(r.bottom - r.top);
    float rad = (float)Scale(7, dpi);

    if (focused && enabled) {
        Gdiplus::GraphicsPath halo;
        AddRoundedRect(halo, x - 2.0f, y - 2.0f, w + 3.0f, h + 3.0f, rad + 1.5f);
        Gdiplus::Pen haloPen(Gdiplus::Color(40, 37, 99, 235), 2.5f);
        g.DrawPath(&haloPen, &halo);
    }

    Gdiplus::GraphicsPath box;
    AddRoundedRect(box, x, y, w - 1.0f, h - 1.0f, rad);
    Gdiplus::SolidBrush bg(ToGdip(enabled ? kCard : kDisabledBg));
    g.FillPath(&bg, &box);

    Gdiplus::Pen border(
        focused && enabled ? ToGdip(kAccent) : ToGdip(enabled ? kInputBorder : kBorder),
        focused && enabled ? 1.5f : 1.0f);
    g.DrawPath(&border, &box);
}

inline void DrawTableFrame(Gdiplus::Graphics& g, const RECT& r, int dpi) {
    float x = (float)r.left;
    float y = (float)r.top;
    float w = (float)(r.right - r.left);
    float h = (float)(r.bottom - r.top);
    Gdiplus::GraphicsPath box;
    AddRoundedRect(box, x, y, w - 1.0f, h - 1.0f, (float)Scale(8, dpi));
    Gdiplus::SolidBrush bg(ToGdip(kCard));
    g.FillPath(&bg, &box);
    Gdiplus::Pen border(ToGdip(kBorder), 1.0f);
    g.DrawPath(&border, &box);
}

inline void DrawTextAt(HDC dc, HFONT font, COLORREF color, int x, int y, const std::wstring& text, int dpi, int maxW = 0) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    if (maxW > 0) {
        RECT r{x, y, x + maxW, y + Scale(32, dpi)};
        DrawTextW(dc, text.c_str(), (int)text.size(), &r, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        TextOutW(dc, x, y, text.c_str(), (int)text.size());
    }
    SelectObject(dc, old);
}

inline void DrawSectionTitle(HDC dc, Gdiplus::Graphics& g, HFONT font, int x, int y, const std::wstring& title, int dpi) {
    Gdiplus::GraphicsPath pill;
    AddRoundedRect(pill, (float)x, (float)(y + Scale(2, dpi)), (float)Scale(3, dpi), (float)Scale(15, dpi), (float)Scale(2, dpi));
    Gdiplus::SolidBrush accent(ToGdip(kAccent));
    g.FillPath(&accent, &pill);
    DrawTextAt(dc, font, kTextPrimary, x + Scale(10, dpi), y, title, dpi);
}

inline void DrawPill(HDC dc, Gdiplus::Graphics& g, HFONT font, int x, int y, int h,
                     COLORREF fill, COLORREF border, COLORREF dot, COLORREF textCol,
                     const std::wstring& label, int dpi, bool withDot = true) {
    HGDIOBJ oldF = SelectObject(dc, font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, label.c_str(), (int)label.size(), &sz);
    SelectObject(dc, oldF);

    int padL = withDot ? Scale(24, dpi) : Scale(11, dpi);
    int padR = Scale(11, dpi);
    int w = sz.cx + padL + padR;

    Gdiplus::GraphicsPath pill;
    AddRoundedRect(pill, (float)x, (float)y, (float)w - 1.0f, (float)h - 1.0f, (float)h * 0.5f);
    Gdiplus::SolidBrush fb(ToGdip(fill));
    g.FillPath(&fb, &pill);
    Gdiplus::Pen bp(ToGdip(border), 1.0f);
    g.DrawPath(&bp, &pill);

    if (withDot) {
        float d = (float)Scale(7, dpi);
        float dx = (float)(x + Scale(11, dpi));
        float dy = (float)y + ((float)h - d) * 0.5f;
        Gdiplus::SolidBrush halo(ToGdip(dot, 55));
        g.FillEllipse(&halo, dx - 2.0f, dy - 2.0f, d + 4.0f, d + 4.0f);
        Gdiplus::SolidBrush db(ToGdip(dot));
        g.FillEllipse(&db, dx, dy, d, d);
    }

    RECT tr{x + padL, y, x + w - padR + Scale(2, dpi), y + h};
    oldF = SelectObject(dc, font);
    SetTextColor(dc, textCol);
    DrawTextW(dc, label.c_str(), (int)label.size(), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldF);
}

inline int MeasureSingleLineHeight(HWND hwnd, HFONT font) {
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return tm.tmHeight;
}

inline LRESULT CALLBACK ListHeaderStyle(HWND lv, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(lv, ListHeaderStyle, id);
    if (msg == WM_NOTIFY && lp) {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->code == NM_CUSTOMDRAW && nm->hwndFrom == ListView_GetHeader(lv)) {
            auto& cd = *reinterpret_cast<NMCUSTOMDRAW*>(lp);
            if (cd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd.dwDrawStage == CDDS_ITEMPREPAINT) {
                wchar_t caption[128]{};
                HDITEMW item{}; item.mask = HDI_TEXT | HDI_FORMAT;
                item.pszText = caption; item.cchTextMax = (int)std::size(caption);
                if (!Header_GetItem(nm->hwndFrom, cd.dwItemSpec, &item)) return CDRF_DODEFAULT;
                auto rc = cd.rc;
                auto fill = (cd.uItemState & CDIS_HOT) ? kAccentSoft : RGB(243, 247, 252);
                auto oldColor = SetDCBrushColor(cd.hdc, fill);
                FillRect(cd.hdc, &rc, (HBRUSH)GetStockObject(DC_BRUSH));
                auto pad = Scale(7, (int)GetDpiForWindow(lv));
                InflateRect(&rc, -pad, 0);
                auto old = SelectObject(cd.hdc, (HFONT)SendMessageW(lv, WM_GETFONT, 0, 0));
                auto fg = SetTextColor(cd.hdc, kTextLabel);
                int mode = SetBkMode(cd.hdc, TRANSPARENT);
                DrawTextW(cd.hdc, caption, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS
                          | (item.fmt & HDF_CENTER ? DT_CENTER : item.fmt & HDF_RIGHT ? DT_RIGHT : DT_LEFT));
                SetBkMode(cd.hdc, mode);
                SetTextColor(cd.hdc, fg);
                SelectObject(cd.hdc, old);
                SetDCBrushColor(cd.hdc, oldColor);
                return CDRF_SKIPDEFAULT;
            }
        }
    }
    return DefSubclassProc(lv, msg, wp, lp);
}
inline void SetListViewRowHeight(HWND lv, int rowHeightPx) {
    SetWindowSubclass(lv, ListHeaderStyle, 4, 0);
    HIMAGELIST img = ImageList_Create(1, max(18, rowHeightPx), ILC_COLOR32, 1, 1);
    if (img) {
        HIMAGELIST old = ListView_SetImageList(lv, img, LVSIL_SMALL);
        if (old) ImageList_Destroy(old);
    }
}

// Leave the native popup, keyboard navigation and accessibility provider in
// place. Only paint the closed face of a drop-down list on the white cards.
inline void PaintCombo(HWND hwnd, HDC target, int dpi) {
    RECT r{}; GetClientRect(hwnd, &r);
    if (r.right < 1 || r.bottom < 1) return;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, r.right, r.bottom);
    if (!mem || !bmp) {
        if (mem) DeleteDC(mem);
        if (bmp) DeleteObject(bmp);
        return;
    }
    auto old = SelectObject(mem, bmp);
    FillRect(mem, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
    bool enabled = IsWindowEnabled(hwnd) != FALSE;
    bool focused = GetFocus() == hwnd;
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        DrawInputFrame(g, r, hwnd, dpi);
        float x = (float)(r.right - Scale(16, dpi)), y = (float)r.bottom / 2.f;
        float d = (float)Scale(4, dpi);
        Gdiplus::Pen chevron(ToGdip(focused ? kAccent : enabled ? kTextLabel : kTextMuted), 1.6f * (float)dpi / 96.f);
        chevron.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
        g.DrawLine(&chevron, x - d, y - d / 2, x, y + d / 2);
        g.DrawLine(&chevron, x, y + d / 2, x + d, y - d / 2);
    }
    auto length = GetWindowTextLengthW(hwnd);
    std::wstring text(length + 1, L'\0');
    text.resize(GetWindowTextW(hwnd, text.data(), length + 1));
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, enabled && !text.empty() ? kTextPrimary : kTextMuted);
    if (text.empty()) text = L"请选择";
    auto font = SelectObject(mem, (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0));
    RECT label{Scale(11, dpi), 0, r.right - Scale(30, dpi), r.bottom};
    DrawTextW(mem, text.c_str(), (int)text.size(), &label, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(mem, font);
    BitBlt(target, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}
inline LRESULT CALLBACK ComboProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR dpi) {
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        PaintCombo(hwnd, dc, (int)dpi);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_PRINT:
    case WM_PRINTCLIENT:
        PaintCombo(hwnd, (HDC)wp, (int)dpi);
        return 0;
    case WM_ENABLE: case WM_SETFOCUS: case WM_KILLFOCUS: case WM_KEYDOWN: case WM_CHAR:
    case WM_MOUSEWHEEL: case WM_LBUTTONUP: case WM_COMMAND: case CB_SETCURSEL: case CB_RESETCONTENT: {
        auto result = DefSubclassProc(hwnd, msg, wp, lp);
        if (IsWindow(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    case WM_NCDESTROY: RemoveWindowSubclass(hwnd, ComboProc, id); break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
inline void StyleCombo(HWND combo, int dpi) {
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, Scale(25, dpi));
    SendMessageW(combo, CB_SETITEMHEIGHT, (WPARAM)-1, Scale(26, dpi));
    SetWindowSubclass(combo, ComboProc, 3, dpi);
    InvalidateRect(combo, nullptr, FALSE);
}

inline std::unordered_map<HWND, BtnMeta>& ButtonRegistry() {
    static std::unordered_map<HWND, BtnMeta> reg;
    return reg;
}

inline LRESULT CALLBACK ButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    auto& reg = ButtonRegistry();
    auto it = reg.find(hwnd);
    switch (msg) {
    case WM_MOUSEMOVE:
        if (it != reg.end() && !it->second.hovered) {
            it->second.hovered = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (it != reg.end() && it->second.hovered) {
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
        reg.erase(hwnd);
        RemoveWindowSubclass(hwnd, ButtonSubclassProc, 1);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

inline HWND CreateFluentButton(HWND parent, HINSTANCE instance, const wchar_t* caption, int id,
                               BtnKind kind, COLORREF parentBg, HFONT font, int dpi) {
    HWND hwnd = CreateWindowExW(0, L"BUTTON", caption, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, instance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    ButtonRegistry()[hwnd] = BtnMeta{kind, parentBg, font, dpi, false};
    SetWindowSubclass(hwnd, ButtonSubclassProc, 1, 0);
    return hwnd;
}

inline void UpdateButtonStyle(HWND hwnd, HFONT font, int dpi) {
    auto& reg = ButtonRegistry();
    if (auto it = reg.find(hwnd); it != reg.end()) {
        it->second.font = font;
        it->second.dpi = dpi;
    }
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
}

inline void DrawOwnerButton(const DRAWITEMSTRUCT* dis) {
    HWND hwnd = dis->hwndItem;
    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    BtnMeta meta{};
    auto& reg = ButtonRegistry();
    if (auto it = reg.find(hwnd); it != reg.end()) meta = it->second;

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

        float radius = (float)Scale(7, meta.dpi);
        Gdiplus::GraphicsPath path;
        AddRoundedRect(path, 0.5f, 0.5f, (float)w - 1.5f, (float)h - 1.5f, radius);

        Gdiplus::SolidBrush fillBrush(ToGdip(fill));
        g.FillPath(&fillBrush, &path);

        Gdiplus::Pen borderPen(ToGdip(border), 1.0f);
        g.DrawPath(&borderPen, &path);

        if (focused && !disabled) {
            Gdiplus::GraphicsPath focusPath;
            AddRoundedRect(focusPath, 2.0f, 2.0f, (float)w - 4.5f, (float)h - 4.5f, max(2.0f, radius - 1.5f));
            Gdiplus::Pen focusPen(Gdiplus::Color(145, 37, 99, 235), 1.5f);
            g.DrawPath(&focusPen, &focusPath);
        }
    }

    int len = GetWindowTextLengthW(hwnd);
    std::wstring caption(len + 1, L'\0');
    GetWindowTextW(hwnd, caption.data(), len + 1);
    caption.resize(len);

    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, text);
    HGDIOBJ oldFont = meta.font ? SelectObject(mem, meta.font) : nullptr;
    if (pressed) OffsetRect(&local, 0, 1);
    DrawTextW(mem, caption.c_str(), (int)caption.size(), &local, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (oldFont) SelectObject(mem, oldFont);

    BitBlt(dis->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

inline void GetStatusColors(int tone, COLORREF& fill, COLORREF& border, COLORREF& dot, COLORREF& text) {
    switch (tone) {
    case 1: fill = RGB(236, 253, 245); border = RGB(167, 243, 208); dot = RGB(16, 185, 129);  text = RGB(6, 95, 70);   break;
    case 2: fill = RGB(255, 251, 235); border = RGB(253, 230, 138); dot = RGB(245, 158, 11);  text = RGB(146, 64, 14); break;
    case 3: fill = RGB(254, 242, 242); border = RGB(254, 202, 202); dot = RGB(239, 68, 68);   text = RGB(153, 27, 27); break;
    default: fill = RGB(241, 245, 249); border = RGB(203, 213, 225); dot = RGB(100, 116, 139); text = RGB(71, 85, 105); break;
    }
}

struct ToggleMeta {
    COLORREF parentBg = kCard;
    HFONT font{};
    int dpi = 96;
    bool hovered = false;
};

inline std::unordered_map<HWND, ToggleMeta>& ToggleRegistry() {
    static std::unordered_map<HWND, ToggleMeta> reg;
    return reg;
}

inline void PaintFluentToggle(HWND hwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    ToggleMeta meta{};
    if (auto it = ToggleRegistry().find(hwnd); it != ToggleRegistry().end()) meta = it->second;

    bool checked  = (SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
    bool disabled = !IsWindowEnabled(hwnd);
    bool hovered  = meta.hovered && !disabled;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    HBRUSH bgBrush = CreateSolidBrush(meta.parentBg);
    FillRect(mem, &rc, bgBrush);
    DeleteObject(bgBrush);

    int trackW = Scale(42, meta.dpi);
    int trackH = Scale(22, meta.dpi);
    int trackX = w - trackW - Scale(2, meta.dpi);
    int trackY = (h - trackH) / 2;

    COLORREF trackFill{}, trackBorder{}, knobCol = RGB(255, 255, 255);
    if (disabled) {
        trackFill   = checked ? RGB(191, 219, 254) : RGB(241, 245, 249);
        trackBorder = checked ? RGB(191, 219, 254) : RGB(226, 232, 240);
    } else if (checked) {
        trackFill   = hovered ? RGB(29, 78, 216) : kAccent;
        trackBorder = trackFill;
    } else {
        trackFill   = hovered ? RGB(226, 232, 240) : RGB(241, 245, 249);
        trackBorder = hovered ? RGB(148, 163, 184) : RGB(203, 213, 225);
    }

    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

        Gdiplus::GraphicsPath track;
        AddRoundedRect(track, (float)trackX + 0.5f, (float)trackY + 0.5f,
                       (float)trackW - 1.0f, (float)trackH - 1.0f, (float)trackH * 0.5f);
        Gdiplus::SolidBrush tb(ToGdip(trackFill));
        g.FillPath(&tb, &track);
        Gdiplus::Pen tp(ToGdip(trackBorder), 1.0f);
        g.DrawPath(&tp, &track);

        float pad = (float)Scale(3, meta.dpi);
        float knobD = (float)trackH - pad * 2.0f;
        float knobX = checked ? ((float)(trackX + trackW) - pad - knobD) : ((float)trackX + pad);
        float knobY = (float)trackY + pad;

        if (!checked && !disabled) {
            Gdiplus::SolidBrush ks(Gdiplus::Color(28, 15, 23, 42));
            g.FillEllipse(&ks, knobX, knobY + 1.0f, knobD, knobD);
        }
        Gdiplus::SolidBrush kb(ToGdip(checked || disabled ? knobCol : RGB(255, 255, 255)));
        g.FillEllipse(&kb, knobX, knobY, knobD, knobD);
        if (!checked) {
            Gdiplus::Pen kp(Gdiplus::Color(40, 15, 23, 42), 1.0f);
            g.DrawEllipse(&kp, knobX, knobY, knobD, knobD);
        }
    }

    // Concise ON/OFF status text on left of the switch
    const wchar_t* stateLabel = checked ? L"已开启" : L"已关闭";
    RECT tr{0, 0, trackX - Scale(8, meta.dpi), h};
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, disabled ? RGB(148, 163, 184) : (checked ? kAccentDark : kTextMuted));
    HGDIOBJ oldF = meta.font ? SelectObject(mem, meta.font) : nullptr;
    DrawTextW(mem, stateLabel, (int)wcslen(stateLabel), &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    if (oldF) SelectObject(mem, oldF);

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

inline LRESULT CALLBACK ToggleSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    auto& reg = ToggleRegistry();
    auto it = reg.find(hwnd);
    switch (msg) {
    case WM_PRINTCLIENT:
        PaintFluentToggle(hwnd, (HDC)wp);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintFluentToggle(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case BM_SETCHECK:
    case BM_SETSTATE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_KEYDOWN:
    case WM_KEYUP: {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        HDC dc = GetDC(hwnd);
        if (dc) { PaintFluentToggle(hwnd, dc); ReleaseDC(hwnd, dc); }
        return r;
    }
    case WM_ENABLE:
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return r;
    }
    case WM_MOUSEMOVE:
        if (it != reg.end() && !it->second.hovered) {
            it->second.hovered = true;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (it != reg.end() && it->second.hovered) {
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
    case WM_NCDESTROY:
        reg.erase(hwnd);
        RemoveWindowSubclass(hwnd, ToggleSubclassProc, 2);
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

inline HWND CreateFluentToggle(HWND parent, HINSTANCE instance, const wchar_t* accessibleName, int id,
                               COLORREF parentBg, HFONT font, int dpi) {
    HWND hwnd = CreateWindowExW(0, L"BUTTON", accessibleName,
        WS_CHILD | BS_AUTOCHECKBOX | WS_TABSTOP,
        0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, instance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    ToggleRegistry()[hwnd] = ToggleMeta{parentBg, font, dpi, false};
    SetWindowSubclass(hwnd, ToggleSubclassProc, 2, 0);
    return hwnd;
}

inline void UpdateToggleStyle(HWND hwnd, HFONT font, int dpi) {
    auto& reg = ToggleRegistry();
    if (auto it = reg.find(hwnd); it != reg.end()) {
        it->second.font = font;
        it->second.dpi = dpi;
    }
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

} // namespace ui
