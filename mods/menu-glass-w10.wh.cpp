// ==WindhawkMod==
// @id              menu-glass-w10
// @name            Glass menus for Windows 10
// @description     Makes the standard Windows menus of other programs, such as those of tray icons, dark, blurred glass
// @version         1.0
// @author          Phenomenal
// @license         MIT
// @include         *
// @exclude         explorer.exe
// @exclude         notepad.exe
// @exclude         regedit.exe
// @exclude         control.exe
// @exclude         rundll32.exe
// @exclude         winver.exe
// @exclude         msinfo32.exe
// @exclude         charmap.exe
// @exclude         SystemPropertiesAdvanced.exe
// @exclude         SystemPropertiesPerformance.exe
// @exclude         *\steamapps\*
// @exclude         *\Riot Games\*
// @exclude         *\Riot Vanguard\*
// @exclude         *\Epic Games\*
// @exclude         *\Ubisoft\*
// @exclude         *\EasyAntiCheat*\*
// @exclude         *\BattlEye\*
// @exclude         *\FACEIT*\*
// @exclude         cs2.exe
// @exclude         csgo.exe
// @exclude         VALORANT*.exe
// @exclude         RainbowSix*.exe
// @exclude         FortniteClient*.exe
// @exclude         BEService*.exe
// @exclude         EasyAntiCheat*.exe
// @exclude         vgtray.exe
// @exclude         vgc.exe
// @exclude         TextInputHost.exe
// @exclude         ShellExperienceHost.exe
// @exclude         StartMenuExperienceHost.exe
// @exclude         SearchApp.exe
// @exclude         SearchHost.exe
// @exclude         dwm.exe
// @exclude         conhost.exe
// @compilerOptions -luser32 -lgdi32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Glass menus for Windows 10

Many programs use the menus of Windows itself, for example when their tray icon is right-clicked. This makes those
menus dark, blurred glass, like the ones of the desktop.

* Only the menu changes. Nothing else in a program is touched.
* Programs that draw menus of their own, such as Steam, stay as they are.
* It does not load into games or anti-cheat programs.
* Until a menu opens there is a single hook in a program and nothing runs.

The menus of File Explorer and the desktop belong to "Translucent Windows for Windows 10".
*/
// ==/WindhawkModReadme==

#include <windhawk_utils.h>

#include <uxtheme.h>
#include <vssym32.h>

#include <algorithm>
#include <atomic>
#include <mutex>

std::atomic<int> g_open;  // menus open in this program right now
std::atomic<bool> g_unloading;
std::atomic<HWND> g_owner;
thread_local int t_depth;
thread_local HHOOK t_watch, t_done;

// uxtheme.dll is only loaded when a menu opens
decltype(&DrawThemeBackground) DrawThemeBackground_Orig;
decltype(&DrawThemeText) DrawThemeText_Orig;
decltype(&DrawThemeTextEx) DrawThemeTextEx_Orig;
using ThemeClass_t = HRESULT(WINAPI*)(HTHEME, PWSTR, int);
using AppMode_t = int(WINAPI*)(int);
using Flush_t = void(WINAPI*)();
using Flag_t = BOOL(WINAPI*)();
using Props_t = DWORD(WINAPI*)();
HMODULE g_theme;
ThemeClass_t g_themeClass;
AppMode_t g_appMode;
Flush_t g_flush;
Flag_t g_themed;
Props_t g_props;

// ---- the window of a menu ----

struct AccentPolicy { int state; UINT flags; DWORD color; LONG anim; };
struct AttribData { int attr; void* data; SIZE_T size; };
using SetWca_t = BOOL(WINAPI*)(HWND, const AttribData*);
void SetBlur(HWND h, bool on) {
    static const auto set = (SetWca_t)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (!set) return;
    AccentPolicy p{on ? 4 : 0, 0, on ? 0x90232323u : 0u, 0};
    AttribData d{19, &p, sizeof(p)};
    set(h, &d);
}
bool IsMenu(HWND h) {
    WCHAR c[8];
    return GetClassNameW(h, c, 8) == 6 && !wcscmp(c, L"#32768");
}
// Windows draws a frame of three pixels around a menu; it is cut off the shape of the window.
constexpr int kFrame = 3;
constexpr WCHAR kTrim[] = L"MenuGlassW10";
void Trim(HWND h, int w, int hgt) {
    if (w <= 2 * kFrame || hgt <= 2 * kFrame) return;
    HANDLE size = (HANDLE)(ULONG_PTR)(DWORD)MAKELONG(w, hgt);
    if (GetPropW(h, kTrim) == size) return;
    SetPropW(h, kTrim, size);
    if (HRGN shape = CreateRectRgn(kFrame, kFrame, w - kFrame, hgt - kFrame))
        if (!SetWindowRgn(h, shape, FALSE)) DeleteObject(shape);
}
// Menu windows can be used again.
void Restore(HWND h) {
    if (!RemovePropW(h, kTrim)) return;
    SetWindowRgn(h, nullptr, FALSE);
    SetBlur(h, false);
}
void Prepare(HWND h) {
    RECT rc;
    SetBlur(h, true);
    if (GetWindowRect(h, &rc)) Trim(h, rc.right - rc.left, rc.bottom - rc.top);
}
LRESULT CALLBACK Watch(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        auto* m = (const CWPSTRUCT*)l;
        const UINT msg = m->message;
        if ((msg == WM_NCPAINT || msg == WM_PRINT || msg == WM_ERASEBKGND || msg == WM_WINDOWPOSCHANGING || (msg == WM_SHOWWINDOW && m->wParam)) && IsMenu(m->hwnd)) {
            auto* pos = (const WINDOWPOS*)m->lParam;
            if (msg != WM_WINDOWPOSCHANGING) Prepare(m->hwnd);
            else if (!(pos->flags & (SWP_NOSIZE | SWP_HIDEWINDOW))) SetBlur(m->hwnd, true), Trim(m->hwnd, pos->cx, pos->cy);
            else if (pos->flags & SWP_SHOWWINDOW) Prepare(m->hwnd);
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
LRESULT CALLBACK Done(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        auto* m = (const CWPRETSTRUCT*)l;
        if (m->message == WM_WINDOWPOSCHANGED && (((const WINDOWPOS*)m->lParam)->flags & SWP_HIDEWINDOW) && IsMenu(m->hwnd)) Restore(m->hwnd);
    }
    return CallNextHookEx(nullptr, code, w, l);
}

// ---- what is drawn in it ----

// Windows fills a menu with a brush that its theme code makes. Black counts as clear on a blurred window.
decltype(&CreateSolidBrush) CreateSolidBrush_Orig;
HBRUSH WINAPI CreateSolidBrush_Hook(COLORREF color) {
    if (g_open && t_depth > 0 && color) {
        HMODULE caller = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)__builtin_return_address(0), &caller);
        if (caller && caller == g_theme) color = 0;
    }
    return CreateSolidBrush_Orig(color);
}
struct Canvas {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    DWORD* px = nullptr;
    int w, h;
    Canvas(HDC like, int w, int h) : w(w), h(h) {
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        dc = CreateCompatibleDC(like);
        void* bits = nullptr;
        if (dc) bmp = CreateDIBSection(like, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp) old = SelectObject(dc, bmp), px = (DWORD*)bits;
    }
    ~Canvas() {
        if (bmp) SelectObject(dc, old), DeleteObject(bmp);
        if (dc) DeleteDC(dc);
    }
    Canvas(const Canvas&) = delete;
};
using Blend_t = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION);
Blend_t g_blend;
bool Lay(HDC hdc, const Canvas& c, int x, int y, BYTE strength = 255) {
    return g_blend && g_blend(hdc, x, y, c.w, c.h, c.dc, 0, 0, c.w, c.h, {AC_SRC_OVER, 0, strength, AC_SRC_ALPHA});
}
void Pane(HDC hdc, const RECT& rc, int alpha, double radius) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || w > 8192 || h > 4096) return;
    Canvas c(hdc, w, h);
    if (!c.px) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            // how far this pixel reaches out of a rounded corner
            const double dx = std::max({radius - x - 0.5, x + 0.5 - (w - radius), 0.0}), dy = std::max({radius - y - 0.5, y + 0.5 - (h - radius), 0.0});
            const double cover = dx > 0 && dy > 0 ? std::clamp(radius + 0.5 - __builtin_sqrt(dx * dx + dy * dy), 0.0, 1.0) : 1.0;
            c.px[y * w + x] = (DWORD)(alpha * cover + 0.5) * 0x01010101u;
        }
    Lay(hdc, c, rc.left, rc.top);
}
bool IsMenuTheme(HTHEME t) {
    WCHAR name[64] = L"";
    return g_themeClass && SUCCEEDED(g_themeClass(t, name, 64)) && !_wcsicmp(name, L"Menu");
}
HRESULT WINAPI DrawThemeBackground_Hook(HTHEME t, HDC hdc, int part, int state, LPCRECT rc, LPCRECT clip) {
    if (!g_open || t_depth <= 0 || !rc || part < MENU_POPUPBACKGROUND || !IsMenuTheme(t)) return DrawThemeBackground_Orig(t, hdc, part, state, rc, clip);
    const bool item = part == MENU_POPUPITEM || part == 26 || part == 27;
    // (the part left of the text comes first in every row, and is as high as the row)
    static thread_local RECT row;
    if (part == MENU_POPUPGUTTER) row = *rc;
    if (part == MENU_POPUPSEPARATOR || (item && state == MPI_HOT)) {
        RECT all = *rc;
        if (part == MENU_POPUPSEPARATOR) {
            if (row.top <= all.top && row.bottom >= all.bottom && row.bottom - row.top < 40) all.top = row.top, all.bottom = row.bottom;
            else all.top--, all.bottom++;
        }
        PatBlt(hdc, all.left, all.top, all.right - all.left, all.bottom - all.top, BLACKNESS);
        if (item) Pane(hdc, *rc, 52, 4.0 * GetDeviceCaps(hdc, LOGPIXELSY) / 96);
        else {
            const int mid = (rc->top + rc->bottom) / 2;
            Pane(hdc, {rc->left, mid, rc->right, mid + 1}, 96, 0);
        }
        return S_OK;
    }
    if (item || part == MENU_POPUPBACKGROUND || part == MENU_POPUPBORDERS || part == MENU_POPUPGUTTER || part == MENU_POPUPCHECKBACKGROUND) {
        RECT area = *rc;
        if (clip && !IntersectRect(&area, rc, clip)) return S_OK;
        PatBlt(hdc, area.left, area.top, area.right - area.left, area.bottom - area.top, BLACKNESS);
        return S_OK;
    }
    return DrawThemeBackground_Orig(t, hdc, part, state, rc, clip);
}
// Text is white with soft edges, and half clear for what cannot be chosen, so it can be read on dark and bright glass.
bool MenuText(HTHEME t, HDC hdc, int part, int state, PCWSTR text, int count, DWORD flags, const RECT& rc) {
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || w > 4096 || h > 1024) return false;
    Canvas c(hdc, w, h);
    if (!c.px || !g_blend) return false;
    HGDIOBJ font = SelectObject(c.dc, GetCurrentObject(hdc, OBJ_FONT));
    SetBkMode(c.dc, TRANSPARENT);
    DTTOPTS o{sizeof(o)};
    o.dwFlags = DTT_COMPOSITED | DTT_TEXTCOLOR;
    o.crText = RGB(255, 255, 255);
    const bool off = state == MPI_DISABLED || state == MPI_DISABLEDHOT;
    RECT at{0, 0, w, h};
    const bool ok = SUCCEEDED(DrawThemeTextEx_Orig(t, c.dc, part, state, text, count, flags, &at, &o));
    GdiFlush();
    const bool laid = ok && Lay(hdc, c, rc.left, rc.top, off ? 125 : 255);
    SelectObject(c.dc, font);
    return laid;
}
bool IsMenuText(HTHEME t, int part) {
    return g_open && t_depth > 0 && (part == MENU_POPUPITEM || part == 26 || part == 27) && IsMenuTheme(t);
}
HRESULT WINAPI DrawThemeText_Hook(HTHEME t, HDC hdc, int part, int state, LPCWSTR text, int count, DWORD flags, DWORD flags2, LPCRECT rc) {
    if (rc && IsMenuText(t, part) && !(flags & DT_CALCRECT) && MenuText(t, hdc, part, state, text, count, flags, *rc)) return S_OK;
    return DrawThemeText_Orig(t, hdc, part, state, text, count, flags, flags2, rc);
}
HRESULT WINAPI DrawThemeTextEx_Hook(HTHEME t, HDC hdc, int part, int state, LPCWSTR text, int count, DWORD flags, LPRECT rc, const DTTOPTS* o) {
    if (rc && IsMenuText(t, part) && !(flags & DT_CALCRECT) && !(o && o->dwFlags & (DTT_CALCRECT | DTT_COMPOSITED)) && MenuText(t, hdc, part, state, text, count, flags, *rc)) return S_OK;
    return DrawThemeTextEx_Orig(t, hdc, part, state, text, count, flags, rc, o);
}

// Some pictures come without saying how solid they are and would shine through: they are made solid.
decltype(&BitBlt) BitBlt_Orig;
decltype(&StretchBlt) StretchBlt_Orig;
void Solid(HDC hdc, int x, int y, int w, int h) {
    if (w < 8 || h < 8 || w > 64 || h > 64) return;
    Canvas c(hdc, w, h);
    if (!c.px || !BitBlt_Orig(c.dc, 0, 0, w, h, hdc, x, y, SRCCOPY)) return;
    GdiFlush();
    const int all = w * h;
    int bare = 0, empty = 0;
    for (int i = 0; i < all; i++)
        if (!(c.px[i] >> 24)) (c.px[i] ? bare : empty)++;
    if (bare * 4 < all) return;
    const bool whole = bare + empty == all && empty * 2 < all;
    for (int i = 0; i < all; i++) {
        const DWORD p = c.px[i], r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
        if (p >> 24 || (!p && !whole)) continue;
        const DWORD top = std::max({r, g, b}), low = std::min({r, g, b});
        c.px[i] = top <= 0x30 && top - low <= 8 ? 0xFF000000 : p | 0xFF000000;
    }
    BitBlt_Orig(hdc, x, y, w, h, c.dc, 0, 0, SRCCOPY);
}
BOOL WINAPI BitBlt_Hook(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, DWORD rop) {
    const BOOL r = BitBlt_Orig(d, x, y, w, h, s, sx, sy, rop);
    if (g_open && t_depth > 0) Solid(d, x, y, w, h);
    return r;
}
BOOL WINAPI StretchBlt_Hook(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, int sw, int sh, DWORD rop) {
    const BOOL r = StretchBlt_Orig(d, x, y, w, h, s, sx, sy, sw, sh, rop);
    if (g_open && t_depth > 0) Solid(d, x, y, w, h);
    return r;
}

// ---- opening a menu ----

bool g_ready;
void GetReady() {
    static std::once_flag once;
    std::call_once(once, [] {
        g_theme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        if (!g_theme || !gdi) return;
        auto get = [](const char* name) { return GetProcAddress(g_theme, name); };
        g_themeClass = (ThemeClass_t)get(MAKEINTRESOURCEA(74));
        g_appMode = (AppMode_t)get(MAKEINTRESOURCEA(135));
        g_flush = (Flush_t)get(MAKEINTRESOURCEA(136));
        g_themed = (Flag_t)get("IsAppThemed");
        g_props = (Props_t)get("GetThemeAppProperties");
        g_blend = (Blend_t)GetProcAddress(gdi, "GdiAlphaBlend");
        auto background = (decltype(&DrawThemeBackground))get("DrawThemeBackground");
        auto text = (decltype(&DrawThemeText))get("DrawThemeText");
        auto textEx = (decltype(&DrawThemeTextEx))get("DrawThemeTextEx");
        if (!g_themeClass || !g_appMode || !g_flush || !g_themed || !g_props || !g_blend || !background || !text || !textEx) return;
        g_ready = WindhawkUtils::SetFunctionHook(background, DrawThemeBackground_Hook, &DrawThemeBackground_Orig) &&
                  WindhawkUtils::SetFunctionHook(text, DrawThemeText_Hook, &DrawThemeText_Orig) &&
                  WindhawkUtils::SetFunctionHook(textEx, DrawThemeTextEx_Hook, &DrawThemeTextEx_Orig) &&
                  WindhawkUtils::SetFunctionHook(CreateSolidBrush, CreateSolidBrush_Hook, &CreateSolidBrush_Orig) &&
                  WindhawkUtils::SetFunctionHook(BitBlt, BitBlt_Hook, &BitBlt_Orig) &&
                  WindhawkUtils::SetFunctionHook(StretchBlt, StretchBlt_Hook, &StretchBlt_Orig) && Wh_ApplyHookOperations();
    });
}
// A menu that a program paints by itself, or gives a background of its own, stays as it is.
bool OwnLook(HMENU menu, int depth = 0) {
    MENUINFO info{sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    if (GetMenuInfo(menu, &info) && info.hbrBack) return true;
    for (int i = 0, n = GetMenuItemCount(menu); i < n; i++) {
        MENUITEMINFOW m{sizeof(m)};
        m.fMask = MIIM_FTYPE | MIIM_SUBMENU;
        if (!GetMenuItemInfoW(menu, i, TRUE, &m)) continue;
        if (m.fType & MFT_OWNERDRAW) return true;
        if (m.hSubMenu && depth < 8 && OwnLook(m.hSubMenu, depth + 1)) return true;
    }
    return false;
}
BOOL CALLBACK RestoreAll(HWND h, LPARAM) {
    if (IsMenu(h)) Restore(h);
    return TRUE;
}
using Track_t = BOOL(WINAPI*)(HMENU, UINT, int, int, HWND, LPTPMPARAMS);
Track_t Track_Orig;
BOOL WINAPI Track_Hook(HMENU menu, UINT flags, int x, int y, HWND owner, LPTPMPARAMS params) {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    bool glass = !g_unloading && !t_depth && !OwnLook(menu) &&
                 !(SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && contrast.dwFlags & HCF_HIGHCONTRASTON);
    if (glass) GetReady();
    glass = glass && g_ready && g_themed() && g_props() & STAP_ALLOW_NONCLIENT;
    if (!glass) return Track_Orig(menu, flags, x, y, owner, params);
    g_open++;
    t_depth++;
    g_owner = owner;
    const int mode = g_appMode(2);  // dark menus, for as long as this one is open
    g_flush();
    t_watch = SetWindowsHookExW(WH_CALLWNDPROC, Watch, nullptr, GetCurrentThreadId());
    t_done = SetWindowsHookExW(WH_CALLWNDPROCRET, Done, nullptr, GetCurrentThreadId());
    const BOOL ret = Track_Orig(menu, flags, x, y, owner, params);
    const DWORD error = GetLastError();
    if (t_watch) UnhookWindowsHookEx(t_watch);
    if (t_done) UnhookWindowsHookEx(t_done);
    t_watch = t_done = nullptr;
    t_depth--;
    EnumThreadWindows(GetCurrentThreadId(), RestoreAll, 0);
    g_appMode(mode);
    g_flush();
    SetLastError(error);
    g_open--;
    return ret;
}

BOOL Wh_ModInit() {
    HMODULE win = GetModuleHandleW(L"win32u.dll");
    auto track = win ? (Track_t)GetProcAddress(win, "NtUserTrackPopupMenuEx") : nullptr;
    if (!track) return FALSE;  // a program without windows
    return WindhawkUtils::SetFunctionHook(track, Track_Hook, &Track_Orig);
}
void Wh_ModUninit() {
    g_unloading = true;
    // an open menu still has to come back here
    for (int i = 0; i < 100 && g_open; i++) {
        if (HWND h = g_owner; h && i % 10 == 0) PostMessageW(h, WM_CANCELMODE, 0, 0);
        Sleep(50);
    }
    if (g_open) {
        HMODULE self;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&Track_Hook, &self);
    }
}
