#pragma once
#include "tray/icon.hpp"
#include <windows.h>
#include <cwctype>
#include <deque>
#include <string>

namespace vstmic {

inline bool isHighContrast() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
           (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

inline void enableDarkMenus() {
    static bool initialized = false;
    if (initialized || isHighContrast()) return;
    initialized = true;
    auto uxtheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxtheme) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    auto flushThemes = reinterpret_cast<FlushMenuThemesFn>(
        GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(2); // ForceDark
    if (flushThemes) flushThemes();
}

class TrayMenu {
public:
    enum class Kind { header, action, separator, info };

    struct Item {
        Kind kind;
        std::wstring text;
        std::wstring version;
        std::wstring subtitle;
        COLORREF statusColor = 0;
        bool bold = false;
        bool isSubmenu = false;
        wchar_t icon = 0;
        wchar_t checkedIcon = 0;
        bool accentIcon = false;
    };

private:
    static constexpr COLORREF bgColor = RGB(0x1B, 0x1C, 0x1F);
    static constexpr COLORREF headerBgColor = RGB(0x22, 0x23, 0x27);
    static constexpr COLORREF hoverBgColor = RGB(0x36, 0x38, 0x3E);
    static constexpr COLORREF hoverBorderColor = RGB(0x56, 0x58, 0x60);
    static constexpr COLORREF checkedHoverBgColor = RGB(0x4B, 0x39, 0x2C);
    static constexpr COLORREF separatorColor = RGB(0x34, 0x35, 0x38);
    static constexpr COLORREF textPrimary = RGB(0xE8, 0xE8, 0xEA);
    static constexpr COLORREF textSecondary = RGB(0xC3, 0xC4, 0xC9);
    static constexpr COLORREF textMuted = RGB(0x95, 0x96, 0x9C);
    static constexpr COLORREF iconMuted = RGB(0xCC, 0xCC, 0xCE);
    static constexpr COLORREF accentColor = RGB(0xFF, 0x87, 0x3C);

    UINT dpi;
    bool highContrast;
    HBRUSH bgBrush = nullptr;
    HICON brandIcon = nullptr;
    HFONT fontRegular = nullptr;
    HFONT fontBold = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontIcon = nullptr;
    std::deque<Item> items;

    int scale(int px) const {
        return MulDiv(px, int(dpi), 96);
    }

    static COLORREF rgbToColorRef(DWORD rgb) {
        return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    }

    HFONT makeFont(int ptSize, int weight, const wchar_t* face) const {
        return CreateFontW(-MulDiv(ptSize, int(dpi), 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    }

    void applyBackground(HMENU menu) const {
        if (highContrast || !bgBrush) return;
        MENUINFO mi{};
        mi.cbSize = sizeof(mi);
        mi.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        mi.hbrBack = bgBrush;
        SetMenuInfo(menu, &mi);
    }

    Item* push(Item item) {
        items.push_back(std::move(item));
        return &items.back();
    }

    static void fillRect(HDC dc, const RECT& r, COLORREF color) {
        auto brush = CreateSolidBrush(color);
        if (brush) {
            FillRect(dc, &r, brush);
            DeleteObject(brush);
        }
    }

public:
    explicit TrayMenu(UINT windowDpi = 96)
        : dpi(windowDpi ? windowDpi : 96), highContrast(isHighContrast()) {
        if (!highContrast) {
            bgBrush = CreateSolidBrush(bgColor);
            brandIcon = chainIcon(0xFF853A);
            fontRegular = makeFont(10, FW_NORMAL, L"Segoe UI Variable Text");
            fontBold = makeFont(10, FW_SEMIBOLD, L"Segoe UI Variable Text");
            fontSmall = makeFont(9, FW_NORMAL, L"Segoe UI Variable Text");
            fontIcon = makeFont(10, FW_NORMAL, L"Segoe Fluent Icons");
        }
    }

    ~TrayMenu() {
        if (brandIcon) DestroyIcon(brandIcon);
        if (fontIcon) DeleteObject(fontIcon);
        if (fontSmall) DeleteObject(fontSmall);
        if (fontBold) DeleteObject(fontBold);
        if (fontRegular) DeleteObject(fontRegular);
        if (bgBrush) DeleteObject(bgBrush);
    }

    TrayMenu(const TrayMenu&) = delete;
    TrayMenu& operator=(const TrayMenu&) = delete;

    HMENU createPopup() const {
        auto menu = CreatePopupMenu();
        if (menu) applyBackground(menu);
        return menu;
    }

    void addHeader(HMENU menu, std::wstring title, std::wstring version,
                   std::wstring subtitle, DWORD statusRgb) {
        if (highContrast) {
            auto combined = title + L" " + version + L"  |  " + subtitle;
            AppendMenuW(menu, MF_DISABLED, 0, combined.c_str());
            return;
        }
        auto item = push({Kind::header, std::move(title), std::move(version),
                          std::move(subtitle), rgbToColorRef(statusRgb), true, false});
        AppendMenuW(menu, MF_OWNERDRAW | MF_DISABLED, 0, reinterpret_cast<LPCWSTR>(item));
    }

    void addAction(HMENU menu, UINT id, std::wstring label, bool checked = false,
                   bool bold = false, bool enabled = true,
                   wchar_t icon = 0, wchar_t checkedIcon = 0, bool accentIcon = false) {
        UINT flags = (checked ? MF_CHECKED : 0u) | (enabled ? 0u : MF_GRAYED);
        if (highContrast) {
            AppendMenuW(menu, flags, id, label.c_str());
            return;
        }
        auto item = push({Kind::action, std::move(label), {}, {}, 0, bold, false,
                          icon, checkedIcon, accentIcon});
        AppendMenuW(menu, MF_OWNERDRAW | flags, id, reinterpret_cast<LPCWSTR>(item));
    }

    HMENU addSubmenu(HMENU parent, std::wstring label, wchar_t icon = 0) {
        auto child = createPopup();
        if (!child) return nullptr;
        bool ok = false;
        if (highContrast) {
            ok = AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(child), label.c_str()) != 0;
        } else {
            auto item = push({Kind::action, std::move(label), {}, {}, 0, false, true, icon});
            ok = AppendMenuW(parent, MF_OWNERDRAW | MF_POPUP,
                             reinterpret_cast<UINT_PTR>(child),
                             reinterpret_cast<LPCWSTR>(item)) != 0;
        }
        if (!ok) {
            DestroyMenu(child);
            return nullptr;
        }
        return child;
    }

    void addInfo(HMENU menu, std::wstring text) {
        if (highContrast) {
            AppendMenuW(menu, MF_DISABLED, 0, text.c_str());
            return;
        }
        auto item = push({Kind::info, std::move(text), {}, {}, 0, false, false});
        AppendMenuW(menu, MF_OWNERDRAW | MF_DISABLED, 0, reinterpret_cast<LPCWSTR>(item));
    }

    void addSeparator(HMENU menu) {
        if (highContrast) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            return;
        }
        auto item = push({Kind::separator, {}, {}, {}, 0, false, false});
        AppendMenuW(menu, MF_OWNERDRAW | MF_SEPARATOR, 0, reinterpret_cast<LPCWSTR>(item));
    }

    LRESULT menuChar(HMENU menu, wchar_t ch) const {
        const int count = GetMenuItemCount(menu);
        for (int idx = 0; idx < count; ++idx) {
            MENUITEMINFOW info{sizeof(info)};
            info.fMask = MIIM_DATA | MIIM_STATE | MIIM_FTYPE;
            if (!GetMenuItemInfoW(menu, idx, TRUE, &info) ||
                !(info.fType & MFT_OWNERDRAW) || (info.fState & MFS_DISABLED)) continue;
            auto item = reinterpret_cast<const Item*>(info.dwItemData);
            if (!item || item->kind != Kind::action) continue;
            const auto& label = item->text;
            for (size_t i = 0; i + 1 < label.size(); ++i) {
                if (label[i] != L'&') continue;
                if (label[++i] == L'&') continue;
                if (std::towlower(label[i]) == std::towlower(ch))
                    return MAKELRESULT(idx, MNC_EXECUTE);
            }
        }
        return MAKELRESULT(0, MNC_IGNORE);
    }

    void measure(MEASUREITEMSTRUCT* mis) const {
        if (!mis || mis->CtlType != ODT_MENU) return;
        auto item = reinterpret_cast<const Item*>(mis->itemData);
        if (!item) return;

        if (item->kind == Kind::separator) {
            mis->itemWidth = UINT(scale(16));
            mis->itemHeight = UINT(scale(9));
            return;
        }

        auto dc = GetDC(nullptr);
        int width = 0;
        auto measureText = [&](const std::wstring& s, HFONT font, UINT dtFlags) {
            if (!dc || s.empty()) return 0;
            auto old = font ? SelectObject(dc, font) : nullptr;
            RECT rc{};
            DrawTextW(dc, s.c_str(), int(s.size()), &rc,
                      DT_CALCRECT | DT_SINGLELINE | dtFlags);
            if (old) SelectObject(dc, old);
            return int(rc.right - rc.left);
        };

        switch (item->kind) {
        case Kind::header: {
            int iconW = brandIcon ? scale(22) : 0;
            int topW = iconW + measureText(item->text, fontBold, DT_NOPREFIX) +
                       scale(16) + measureText(item->version, fontSmall, DT_NOPREFIX);
            int subW = scale(14) + measureText(item->subtitle, fontSmall, DT_NOPREFIX);
            int inner = topW > subW ? topW : subW;
            width = inner + scale(28);
            if (width < scale(230)) width = scale(230);
            mis->itemWidth = UINT(width);
            mis->itemHeight = UINT(scale(58));
            break;
        }
        case Kind::action: {
            int textW = measureText(item->text, item->bold ? fontBold : fontRegular, 0);
            int rightPad = item->isSubmenu ? scale(34) : scale(24);
            width = scale(36) + textW + rightPad;
            int minW = item->isSubmenu ? scale(196) : scale(230);
            if (width < minW) width = minW;
            mis->itemWidth = UINT(width);
            mis->itemHeight = UINT(scale(34));
            break;
        }
        case Kind::info: {
            int textW = measureText(item->text, fontSmall, DT_NOPREFIX);
            width = scale(14) + textW + scale(24);
            if (width < scale(196)) width = scale(196);
            mis->itemWidth = UINT(width);
            mis->itemHeight = UINT(scale(24));
            break;
        }
        case Kind::separator:
            break;
        }
        if (dc) ReleaseDC(nullptr, dc);
    }

    void draw(DRAWITEMSTRUCT* dis) const {
        if (!dis || dis->CtlType != ODT_MENU) return;
        auto item = reinterpret_cast<const Item*>(dis->itemData);
        if (!item) return;

        auto dc = dis->hDC;
        int saved = SaveDC(dc);
        SetBkMode(dc, TRANSPARENT);
        RECT rc = dis->rcItem;

        switch (item->kind) {
        case Kind::separator: {
            fillRect(dc, rc, bgColor);
            RECT line{rc.left + scale(10), (rc.top + rc.bottom) / 2,
                      rc.right - scale(10), (rc.top + rc.bottom) / 2 + 1};
            fillRect(dc, line, separatorColor);
            break;
        }
        case Kind::header: {
            fillRect(dc, rc, headerBgColor);
            RECT border{rc.left, rc.bottom - 1, rc.right, rc.bottom};
            fillRect(dc, border, separatorColor);

            int left = rc.left + scale(14);
            int right = rc.right - scale(14);
            int titleLeft = left;
            if (brandIcon) {
                int iconSize = scale(16);
                int iconTop = rc.top + scale(12);
                DrawIconEx(dc, left, iconTop, brandIcon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                titleLeft += iconSize + scale(7);
            }
            RECT titleRc{titleLeft, rc.top + scale(8), right - scale(48), rc.top + scale(31)};
            if (fontBold) SelectObject(dc, fontBold);
            SetTextColor(dc, textPrimary);
            DrawTextW(dc, item->text.c_str(), int(item->text.size()), &titleRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

            if (!item->version.empty()) {
                RECT verRc{left, rc.top + scale(8), right, rc.top + scale(31)};
                if (fontSmall) SelectObject(dc, fontSmall);
                SetTextColor(dc, textMuted);
                DrawTextW(dc, item->version.c_str(), int(item->version.size()), &verRc,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }

            RECT dotRc{left, rc.top + scale(30), left + scale(12), rc.bottom - scale(6)};
            if (fontSmall) SelectObject(dc, fontSmall);
            SetTextColor(dc, item->statusColor);
            DrawTextW(dc, L"\u25CF", 1, &dotRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            RECT subRc{left + scale(14), rc.top + scale(30), right, rc.bottom - scale(6)};
            if (fontSmall) SelectObject(dc, fontSmall);
            SetTextColor(dc, textPrimary);
            DrawTextW(dc, item->subtitle.c_str(), int(item->subtitle.size()), &subRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        case Kind::action: {
            fillRect(dc, rc, bgColor);
            bool disabled = (dis->itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
            bool selected = (dis->itemState & ODS_SELECTED) != 0 && !disabled;
            bool checked = (dis->itemState & ODS_CHECKED) != 0;
            if (selected) {
                auto hoverBrush = CreateSolidBrush(checked ? checkedHoverBgColor : hoverBgColor);
                auto borderPen = CreatePen(PS_SOLID, 1, hoverBorderColor);
                if (hoverBrush && borderPen) {
                    auto oldBrush = SelectObject(dc, hoverBrush);
                    auto oldPen = SelectObject(dc, borderPen);
                    int r = scale(6);
                    RoundRect(dc, rc.left + scale(5), rc.top + scale(2),
                              rc.right - scale(5), rc.bottom - scale(2), r, r);
                    SelectObject(dc, oldPen);
                    SelectObject(dc, oldBrush);
                }
                if (borderPen) DeleteObject(borderPen);
                if (hoverBrush) DeleteObject(hoverBrush);
            }
            if (checked) {
                int pillH = scale(16);
                int pillTop = rc.top + (rc.bottom - rc.top - pillH) / 2;
                auto pillBrush = CreateSolidBrush(disabled ? textMuted : accentColor);
                if (pillBrush) {
                    auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
                    auto oldBrush = SelectObject(dc, pillBrush);
                    RoundRect(dc, rc.left + scale(5), pillTop,
                              rc.left + scale(8), pillTop + pillH, scale(2), scale(2));
                    SelectObject(dc, oldBrush);
                    SelectObject(dc, oldPen);
                    DeleteObject(pillBrush);
                }
            }
            wchar_t glyph = checked ? (item->checkedIcon ? item->checkedIcon : L'\uE73E') : item->icon;
            if (glyph) {
                RECT iconRc{rc.left + scale(8), rc.top, rc.left + scale(32), rc.bottom};
                if (fontIcon) SelectObject(dc, fontIcon);
                COLORREF glyphColor = disabled ? textMuted
                                    : (checked || item->accentIcon) ? accentColor
                                    : iconMuted;
                SetTextColor(dc, glyphColor);
                DrawTextW(dc, &glyph, 1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            RECT textRc{rc.left + scale(36), rc.top,
                        rc.right - (item->isSubmenu ? scale(28) : scale(14)), rc.bottom};
            auto font = item->bold ? fontBold : fontRegular;
            if (font) SelectObject(dc, font);
            SetTextColor(dc, disabled ? textMuted : textPrimary);
            UINT dtFlags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
            if ((dis->itemState & ODS_NOACCEL) != 0) dtFlags |= DT_HIDEPREFIX;
            DrawTextW(dc, item->text.c_str(), int(item->text.size()), &textRc, dtFlags);
            if (item->isSubmenu) {
                RECT chevRc{rc.right - scale(24), rc.top, rc.right - scale(8), rc.bottom};
                if (fontIcon) SelectObject(dc, fontIcon);
                SetTextColor(dc, disabled ? textMuted : iconMuted);
                DrawTextW(dc, L"\uE76C", 1, &chevRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            break;
        }
        case Kind::info: {
            fillRect(dc, rc, bgColor);
            RECT textRc{rc.left + scale(14), rc.top, rc.right - scale(14), rc.bottom};
            if (fontSmall) SelectObject(dc, fontSmall);
            SetTextColor(dc, textMuted);
            DrawTextW(dc, item->text.c_str(), int(item->text.size()), &textRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        }

        if (saved) RestoreDC(dc, saved);
        if (item->kind == Kind::action && item->isSubmenu)
            ExcludeClipRect(dc, rc.right - scale(22), rc.top, rc.right, rc.bottom);
    }
};

} // namespace vstmic
