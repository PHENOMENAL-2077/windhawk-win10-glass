// ==WindhawkMod==
// @id              taskbar-dock-w10
// @name            Taskbar Dock for Windows 10
// @description     Windows 11-style blurred taskbar with centred, larger, sharp icons and dock hover animation, for the Windows 10 taskbar
// @version         2.14
// @author          Phenomenal
// @license         MIT
// @include         explorer.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lshell32 -luuid -lgdi32 -lcomctl32 -ldwmapi -lmsimg32
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Taskbar Dock for Windows 10

Brings the look of a Windows 11 taskbar set up with *Taskbar Styler (Translucent
Taskbar)*, *Taskbar Dock Animation Plus* and *Taskbar height and icon size* to
the original Windows 10 taskbar.

* Blurred or acrylic taskbar, set where Explorer sets its own colour, so the two
  never compete.
* Centred icons that glide when apps open and close.
* Larger icons drawn from the 256 px originals. The icon under the pointer grows
  smoothly; all the others stay exactly where they are.
* No plate behind the active icon or the one under the pointer, and short running lines.

It draws as part of the taskbar itself. There are no overlay windows, input
hooks or simulated input, and it only runs inside explorer.exe.

The original button drawing is used whenever the taskbar is vertical or shows
labels, or if this Windows build draws its icons in an unknown way.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- background: acrylic
  $name: Taskbar background
  $options:
  - acrylic: Strong blur (acrylic)
  - blur: Light blur
  - clear: Clear
  - default: Windows default
- tint: "25323232"
  $name: Background tint (AARRGGBB)
  $description: The first two digits are the strength, 00 to FF
- center: true
  $name: Centre the icons
- iconSize: 32
  $name: Icon size
- MaxScale: 118
  $name: Size of the icon under the pointer (%)
- hoverMs: 180
  $name: Time the icon takes to grow or shrink (ms)
- roundedButtons: true
  $name: Rounded progress background and short running lines
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <uiautomation.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- settings

enum class Background { Default, Clear, Blur, Acrylic };

struct Settings {
    Background background;
    DWORD tint;  // AABBGGRR
    bool center;
    int iconSize;
    double maxScale;
    double hoverMs;
    bool rounded;
} g_set;

void LoadSettings() {
    if (!Wh_GetIntSetting(L"iconSize")) {  // nothing saved yet: Windhawk hands out zeros
        g_set = {Background::Acrylic, 0x25323232, true, 32, 1.18, 180, true};
        return;
    }
    auto bg = WindhawkUtils::StringSetting::make(L"background");
    g_set.background = !wcscmp(bg, L"default") ? Background::Default
                       : !wcscmp(bg, L"clear") ? Background::Clear
                       : !wcscmp(bg, L"blur")  ? Background::Blur
                                               : Background::Acrylic;
    auto tint = WindhawkUtils::StringSetting::make(L"tint");
    DWORD c = wcstoul(tint.get(), nullptr, 16);
    g_set.tint = (c & 0xFF00FF00) | ((c & 0xFF) << 16) | ((c >> 16) & 0xFF);
    g_set.center = Wh_GetIntSetting(L"center");
    g_set.iconSize = std::clamp(Wh_GetIntSetting(L"iconSize"), 16, 64);
    int scale = Wh_GetIntSetting(L"MaxScale"), ms = Wh_GetIntSetting(L"hoverMs");
    g_set.maxScale = std::clamp(scale ? scale : 118, 100, 200) / 100.0;
    g_set.hoverMs = std::clamp(ms ? ms : 180, 40, 1000);
    g_set.rounded = Wh_GetIntSetting(L"roundedButtons");
}

// ---------------------------------------------------------------- pixels

struct Image {
    int w = 0, h = 0;
    std::vector<DWORD> px;  // premultiplied BGRA
};
using ImagePtr = std::shared_ptr<const Image>;

class Dib {
   public:
    HDC dc = nullptr;
    DWORD* px = nullptr;
    int w = 0, h = 0;
    Dib() = default;
    Dib(const Dib&) = delete;
    Dib& operator=(const Dib&) = delete;
    ~Dib() { Free(); }
    bool Size(int nw, int nh) {
        if (dc && nw == w && nh == h) return true;
        Free();
        if (nw <= 0 || nh <= 0) return false;
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), nw, -nh, 1, 32, BI_RGB};
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
        if (!bmp) {
            DeleteDC(dc);
            dc = nullptr;
            return false;
        }
        old = SelectObject(dc, bmp);
        w = nw;
        h = nh;
        return true;
    }
    void Clear() {
        GdiFlush();
        memset(px, 0, (size_t)w * h * 4);
    }

   private:
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    void Free() {
        if (dc) {
            SelectObject(dc, old);
            DeleteObject(bmp);
            DeleteDC(dc);
        }
        dc = nullptr;
        px = nullptr;
        w = h = 0;
    }
};

inline DWORD Over(DWORD d, DWORD s) {
    DWORD ia = 255 - (s >> 24);
    if (ia == 255) return d;
    auto ch = [&](int sh) {
        DWORD v = ((s >> sh) & 0xFF) + (((d >> sh) & 0xFF) * ia + 127) / 255;
        return (v > 255 ? 255 : v) << sh;
    };
    return ch(24) | ch(16) | ch(8) | ch(0);
}
inline DWORD Fade(DWORD s, double k) {
    auto ch = [&](int sh) { return (DWORD)(((s >> sh) & 0xFF) * k + 0.5) << sh; };
    return ch(24) | ch(16) | ch(8) | ch(0);
}

// Area-averaged resize: exact coverage of every source pixel, no blur and no ringing.
Image Resize(const Image& s, int n) {
    Image o;
    o.w = o.h = n;
    o.px.resize((size_t)n * n);
    if (s.w == n && s.h == n) {
        o.px = s.px;
        return o;
    }
    double fx = (double)s.w / n, fy = (double)s.h / n;
    for (int y = 0; y < n; y++) {
        double y0 = y * fy, y1 = y0 + fy;
        if (fy < 1) { double c = (y0 + y1) / 2; y0 = c - 0.5; y1 = c + 0.5; }
        for (int x = 0; x < n; x++) {
            double x0 = x * fx, x1 = x0 + fx;
            if (fx < 1) { double c = (x0 + x1) / 2; x0 = c - 0.5; x1 = c + 0.5; }
            double a[4] = {}, tw = 0;
            for (int j = (int)floor(y0); j < y1; j++) {
                double wy = std::min(y1, j + 1.0) - std::max(y0, (double)j);
                if (wy <= 0) continue;
                int jj = std::clamp(j, 0, s.h - 1);
                for (int i = (int)floor(x0); i < x1; i++) {
                    double wt = (std::min(x1, i + 1.0) - std::max(x0, (double)i)) * wy;
                    if (wt <= 0) continue;
                    DWORD p = s.px[(size_t)jj * s.w + std::clamp(i, 0, s.w - 1)];
                    for (int k = 0; k < 4; k++) a[k] += ((p >> (8 * k)) & 0xFF) * wt;
                    tw += wt;
                }
            }
            DWORD v = 0;
            for (int k = 0; k < 4; k++) v |= (DWORD)std::clamp(a[k] / tw + 0.5, 0.0, 255.0) << (8 * k);
            o.px[(size_t)y * n + x] = v;
        }
    }
    return o;
}

// ---------------------------------------------------------------- icons

struct Icon {
    Image source;                  // large and verified; empty if none was found
    std::map<int, ImagePtr> size;  // ready-made sizes, UI thread only
    bool sharp = true;             // false: worth another look later
    int tries = 0;
    double again = 0;
    bool ran = false;              // it was looked for again after the program had started
};
struct Need {  // a small icon whose sharp version is wanted
    size_t key;
    Image img;
    int cx;
};
struct Button {
    RECT rc;  // in task list client coordinates
    std::wstring id;
};

std::recursive_mutex g_mutex;                    // guards g_lists, g_icons and List::needs
std::map<size_t, std::shared_ptr<Icon>> g_icons;  // by the pixels Explorer draws

UINT g_msgFrame, g_msgFresh, g_msgAttach;
std::atomic<bool> g_unloading;
HANDLE g_workEvent, g_animEvent, g_workThread, g_animThread;

// ---------------------------------------------------------------- one task list

struct Drawn {  // an icon Explorer tried to draw
    RECT rc;
    Image img;
};
struct Slot {
    RECT btn;       // whole button
    Image native;   // Explorer's own small icon, used until the sharp one is ready
    size_t key = 0;
    std::map<int, ImagePtr> nativeSize;
    Image badge;
    POINT badgeAt{};
    DWORD fill = 0;           // button background
    std::vector<DWORD> cols;  // background per column (progress, flashing)
    int line = 0;             // 0 none, 1 running, 2 active
    double grow = 0, speed = 0;  // 0 at rest, 1 fully grown
};

struct List {
    HWND wnd;
    std::atomic<bool> animating{false};
    Dib native, out;
    std::vector<Drawn> drawn;
    std::vector<Slot> slots;
    std::vector<Need> needs;  // guarded by g_mutex
    bool custom = false;      // our drawing is active
    bool hover = false;
    double mouse = 0;
    LONGLONG last = 0;
    double shift = 0;
    int shiftTo = 0;
    bool placed = false;
    int logged = 0;
};

std::vector<std::unique_ptr<List>> g_lists;

List* Find(HWND h) {
    std::lock_guard lock(g_mutex);
    for (auto& l : g_lists)
        if (l->wnd == h) return l.get();
    return nullptr;
}
double Now() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / f.QuadPart;
}
double Dpi(HWND h) {
    UINT d = GetDpiForWindow(h);
    return (d ? d : 96) / 96.0;
}

// ---- catching Explorer's painting ----

struct Capture {
    List* list = nullptr;
    HDC dc = nullptr;
    bool began = false;
};
thread_local Capture t_cap;

using BeginPaint_t = decltype(&BeginPaint);
BeginPaint_t BeginPaint_Orig;
// The window previews are painted in the accent colour, then copied to the screen in one go. On the way there the
// colour is taken out and replaced by dark, clear glass.
std::atomic<HWND> g_preview;       // the last one seen; Explorer drops its effect and still paints it
std::atomic<DWORD> g_previewColour;  // the accent colour, as it was in the last complete picture
constexpr DWORD kPreviewGlass = 0xA60C0C0C;  // premultiplied
DWORD Accent();
constexpr DWORD kPreviewLight = 0xB4323232;   // the one pointed at, and the active one
bool GlassPreview(DWORD* px, int n, bool whole, DWORD glass = kPreviewGlass, DWORD light = kPreviewLight) {
    // Windows draws a soft black shadow around the previews of a clicked button. On glass it looks like an outline.
    if (glass == kPreviewGlass)
        for (int i = 0; i < n; i++)
            if (const DWORD c = px[i]; c && c >> 24 < 0xC0 && std::max({c >> 16 & 255, c >> 8 & 255, c & 255}) * 8 <= c >> 24) px[i] = 0;
    // the colours that fill whole previews
    DWORD top[8]{};
    int count[8]{}, seen = 0;
    for (int i = 0; i < n; i += 7) {
        const DWORD c = px[i];
        if (!c) continue;
        seen++;
        int k = 0;
        while (k < 8 && !(count[k] && top[k] == c)) k++;
        if (k == 8) for (k = 0; k < 8 && count[k]; k++) {}
        if (k < 8) top[k] = c, count[k]++;
        else for (int j = 0; j < 8; j++) count[j]--;
    }
    if (!seen) return false;
    std::fill_n(count, 8, 0);
    for (int i = 0; i < n; i += 7) for (int k = 0; k < 8; k++) if (px[i] && px[i] == top[k]) { count[k]++; break; }
    DWORD block[8];
    int blocks = 0;
    // In the hidden icons menu Windows paints them all a little see-through, and a solid colour is part of an icon. In the
    // previews the active or chosen one can be solid too.
    const bool icons = glass != kPreviewGlass;
    for (int k = 0; k < 8; k++) {
        if (count[k] * 25 <= seen || top[k] == glass || top[k] == light || top[k] == 0xFFFFFFFF) continue;
        if (icons && (top[k] >> 24 >= 0xF0 || top[k] >> 24 < 0x80)) continue;
        block[blocks++] = top[k];
    }
    if (!blocks) return false;
    // the plainest of them is the background; the others are highlights
    auto weight = [](DWORD c) { return (int)(c >> 24) * 4 + (int)(c >> 16 & 255) + (int)(c >> 8 & 255) + (int)(c & 255); };
    DWORD plain = block[0];
    for (int k = 1; k < blocks; k++) if (weight(block[k]) < weight(plain)) plain = block[k];
    // (a highlight that is just fading in must not be taken for it, so it only changes for a plainer one, or with the
    // accent colour)
    static DWORD accent;
    if (const DWORD now = Accent(); now != accent) accent = now, g_previewColour = 0;
    if (const DWORD known = g_previewColour; !known || (whole && weight(plain) < weight(known))) g_previewColour = plain;
    plain = g_previewColour;

    DWORD from = 0;  // which of them lies under the current piece of the line
    for (int i = 0; i < n; i++) {
        const DWORD c = px[i];
        if (!c) { from = 0; continue; }
        bool pure = false;
        for (int k = 0; k < blocks; k++) if (c == block[k]) from = c, pure = true;
        if (!from) {
            for (int j = i + 1; j < n && px[j] && !from; j++) for (int k = 0; k < blocks; k++) if (px[j] == block[k]) from = px[j];
            if (!from) from = plain;
        }
        const DWORD to = from == plain ? glass : light;
        if (pure) { px[i] = to; continue; }
        const int a = from >> 24;
        int rest;  // how much of the block still shows here, of 255
        if (a < 240) {
            const int over = (int)(c >> 24) - a;
            if (over < 0) continue;
            rest = 255 - over * 255 / (255 - a);
        } else {
            // nothing shines through the block, so what lies on it has to be told by its colour: white text moves
            // all three colours towards white alike, an icon does not
            int lo = 255, hi = 0;
            for (int k = 0; k < 3; k++) {
                const int f = from >> (k * 8) & 255, v = c >> (k * 8) & 255;
                if (f > 240) continue;
                const int t = (v - f) * 255 / (255 - f);
                lo = std::min(lo, t), hi = std::max(hi, t);
            }
            if (lo < -8 || hi - lo > 40) continue;
            rest = 255 - std::clamp((lo + hi) / 2, 0, 255);
        }
        int v[4];
        for (int k = 0; k < 4; k++) v[k] = std::clamp((int)(c >> (k * 8) & 255) + ((int)(to >> (k * 8) & 255) - (int)(from >> (k * 8) & 255)) * rest / 255, 0, 255);
        DWORD o = 0;
        for (int k = 0; k < 4; k++) o |= (DWORD)(k < 3 ? std::min(v[k], v[3]) : v[3]) << (k * 8);
        px[i] = o;
    }
    return true;
}
using BitBlt_t = decltype(&BitBlt);
BitBlt_t BitBlt_Orig;
// The hidden icons of the tray are painted in the same way: a small window with a toolbar in it. That one has a blur.
std::atomic<HWND> g_overflow;
constexpr DWORD kTrayGlass = 0x4C0C0C0C, kTrayLight = 0x66303030;
void BlurOverflow(HWND h, bool on);
void RenewBar(HWND h, bool rest);
void WholeWindow(HWND h);
bool IsTray(HWND h);
bool OnGlass(HWND h) {
    if (!h) return false;
    if (h == g_preview || h == g_overflow) return true;
    const HWND o = g_overflow;
    return o && GetAncestor(h, GA_PARENT) == o;
}
// `d` becomes the piece of the preview in `src`, as glass.
bool PreviewCopy(HWND p, Dib& d, int w, int h, HDC src, int sx, int sy) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 4096 || g_unloading || g_set.background == Background::Default) return false;
    if (!d.Size(w, h) || !BitBlt_Orig(d.dc, 0, 0, w, h, src, sx, sy, SRCCOPY)) return false;
    GdiFlush();
    RECT rc;
    GetClientRect(p, &rc);
    const bool whole = w >= rc.right && h >= rc.bottom;
    return p == g_preview ? GlassPreview((DWORD*)d.px, w * h, whole) : GlassPreview((DWORD*)d.px, w * h, whole, kTrayGlass, kTrayLight);
}
BOOL WINAPI BitBlt_Hook(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop) {
    if (HWND p = rop == SRCCOPY && (g_preview.load() || g_overflow.load()) ? WindowFromDC(dst) : nullptr; OnGlass(p)) {
        Dib d;
        if (PreviewCopy(p, d, w, h, src, sx, sy)) return BitBlt_Orig(dst, x, y, w, h, d.dc, 0, 0, SRCCOPY);
    }
    return BitBlt_Orig(dst, x, y, w, h, src, sx, sy, rop);
}
HDC WINAPI BeginPaint_Hook(HWND h, LPPAINTSTRUCT ps) {
    if (t_cap.list && t_cap.list->wnd == h) {
        t_cap.began = true;
        *ps = {};
        ps->hdc = t_cap.dc;
        GetClientRect(h, &ps->rcPaint);
        return t_cap.dc;
    }
    if (h != g_preview)
        if (WCHAR c[28]; GetClassNameW(h, c, 28)) {
            if (!wcscmp(c, L"TaskListThumbnailWnd")) g_preview = h;
            else if (!wcscmp(c, L"NotifyIconOverflowWindow")) g_overflow = h, BlurOverflow(h, true);
        }
    return BeginPaint_Orig(h, ps);
}
using EndPaint_t = decltype(&EndPaint);
EndPaint_t EndPaint_Orig;
BOOL WINAPI EndPaint_Hook(HWND h, const PAINTSTRUCT* ps) {
    if (t_cap.list && t_cap.list->wnd == h && ps && ps->hdc == t_cap.dc) return TRUE;
    const BOOL done = EndPaint_Orig(h, ps);
    // the clock, the Start button, the icons beside the clock and the hidden icons
    if (const HWND root = h && !g_unloading ? GetAncestor(h, GA_ROOT) : nullptr) {
        if (root == g_overflow) WholeWindow(root);
        else if (IsTray(root) && GetWindowThreadProcessId(root, nullptr) == GetCurrentThreadId()) RenewBar(root, false);
    }
    return done;
}

// Returns true if this was a button icon (or its badge) and must not be drawn.
bool TakeIcon(HDC dst, int x, int y, int w, int h, const char* how, auto&& paint) {
    List* l = t_cap.list;
    if (!l || w != h) return false;
    double s = Dpi(l->wnd);
    if (w < 12 * s || w > 48 * s) return false;
    // badges are first put together in a scratch bitmap of their own size; only the final step counts
    BITMAP target{};
    if (GetObjectW(GetCurrentObject(dst, OBJ_BITMAP), sizeof(target), &target) && target.bmWidth <= w * 3 / 2) return false;
    static thread_local Dib tmp;
    if (!tmp.Size(w, h)) return false;
    tmp.Clear();
    List* keep = t_cap.list;
    t_cap.list = nullptr;  // the helper draw must not be caught again
    paint(tmp.dc);
    t_cap.list = keep;
    GdiFlush();
    Drawn d;
    d.rc = {x, y, x + w, y + h};
    d.img.w = w;
    d.img.h = h;
    d.img.px.assign(tmp.px, tmp.px + (size_t)w * h);
    bool any = false;
    for (DWORD p : d.img.px) any |= (p >> 24) != 0;
    if (l->logged < 2) Wh_Log(L"icon via %S at %d,%d size %d alpha %d", how, x, y, w, any);
    if (!any) return false;
    l->drawn.push_back(std::move(d));
    return true;
}

using GdiAlphaBlend_t = decltype(&GdiAlphaBlend);
GdiAlphaBlend_t GdiAlphaBlend_Orig;
BOOL WINAPI GdiAlphaBlend_Hook(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, int sw, int sh, BLENDFUNCTION f) {
    if (t_cap.list && TakeIcon(d, x, y, w, h, "GdiAlphaBlend", [&](HDC t) { GdiAlphaBlend_Orig(t, 0, 0, w, h, s, sx, sy, sw, sh, f); }))
        return TRUE;
    if (HWND p = w == sw && h == sh && (g_preview.load() || g_overflow.load()) ? WindowFromDC(d) : nullptr; OnGlass(p)) {
        Dib own;
        if (PreviewCopy(p, own, w, h, s, sx, sy)) return GdiAlphaBlend_Orig(d, x, y, w, h, own.dc, 0, 0, w, h, f);
    }
    return GdiAlphaBlend_Orig(d, x, y, w, h, s, sx, sy, sw, sh, f);
}
using DrawIconEx_t = decltype(&DrawIconEx);
DrawIconEx_t DrawIconEx_Orig;
BOOL WINAPI DrawIconEx_Hook(HDC d, int x, int y, HICON i, int w, int h, UINT step, HBRUSH b, UINT fl) {
    if (t_cap.list && w && TakeIcon(d, x, y, w, h, "DrawIconEx", [&](HDC t) { DrawIconEx_Orig(t, 0, 0, i, w, h, step, nullptr, fl); }))
        return TRUE;
    return DrawIconEx_Orig(d, x, y, i, w, h, step, b, fl);
}

DWORD Accent() {
    DWORD c = 0xFFD47800, n = 4;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr, &c, &n);
    return 0xFF000000 | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
}

// ---- understanding what was painted ----

DWORD At(const Dib& d, int x, int y) {
    return d.px[(size_t)std::clamp(y, 0, d.h - 1) * d.w + std::clamp(x, 0, d.w - 1)];
}
int Diff(DWORD a, DWORD b) {
    int m = 0;
    for (int k = 0; k < 32; k += 8) m = std::max(m, abs((int)((a >> k) & 0xFF) - (int)((b >> k) & 0xFF)));
    return m;
}

// Is this (premultiplied) button background only a highlight, white or in the accent colour?
bool PlainBack(DWORD c, DWORD accent) {
    int part[3], want[3], top = 1, low = 255, most = 1;
    for (int k = 0; k < 3; k++) {
        part[k] = c >> (8 * k) & 0xFF;
        want[k] = accent >> (8 * k) & 0xFF;
        top = std::max(top, part[k]);
        low = std::min(low, part[k]);
        most = std::max(most, want[k]);
    }
    if (c >> 24 < 8 || (top - low) * 4 <= top) return true;
    int gap = 0;
    for (int k = 0; k < 3; k++) gap = std::max(gap, abs(part[k] * 255 / top - want[k] * 255 / most));
    return gap < 90;
}

// Turns the captured painting into slots. Returns false if Explorer's drawing should be shown as it is.
bool Analyse(List* l) {
    double s = Dpi(l->wnd);
    int W = l->native.w, H = l->native.h;
    if (W < H * 2) return false;  // vertical
    const DWORD accent = Accent();
    std::vector<Drawn*> icons, badges;
    int big = 0;
    for (auto& d : l->drawn) big = std::max<int>(big, d.rc.right - d.rc.left);
    for (auto& d : l->drawn) (d.rc.right - d.rc.left == big ? icons : badges).push_back(&d);
    if (icons.empty()) return false;
    std::sort(icons.begin(), icons.end(), [](Drawn* a, Drawn* b) { return a->rc.left < b->rc.left; });
    // the same icon can be painted twice while a hover fade runs
    icons.erase(std::unique(icons.begin(), icons.end(), [](Drawn* a, Drawn* b) { return abs(a->rc.left - b->rc.left) < 4; }), icons.end());

    std::vector<Slot> old = std::move(l->slots);
    l->slots.clear();
    for (size_t i = 0; i < icons.size(); i++) {
        Drawn* d = icons[i];
        Slot o;
        int cx = (d->rc.left + d->rc.right) / 2;
        int half = (int)(24 * s);
        if (icons.size() > 1) {
            int g = 1 << 20;
            if (i) g = std::min<int>(g, d->rc.left - icons[i - 1]->rc.left);
            if (i + 1 < icons.size()) g = std::min<int>(g, icons[i + 1]->rc.left - d->rc.left);
            if (g > 90 * s) return false;  // labels are shown
            half = std::min(half, g / 2);
        }
        o.btn = {cx - half, 0, cx + half, H};
        o.native = d->img;
        o.key = 1469598103934665603ull;
        for (DWORD p : o.native.px) o.key = (o.key ^ p) * 1099511628211ull;
        for (auto* b : badges) {
            int bx = (b->rc.left + b->rc.right) / 2;
            if (bx >= o.btn.left && bx < o.btn.right) {
                o.badge = b->img;
                o.badgeAt = {b->rc.right - d->rc.right, b->rc.bottom - d->rc.bottom};
            }
        }
        // background, taken above the icon; running line, taken at the bottom edge
        int row = std::max(1, (int)(3 * s)), ref = H - (int)(6 * s), count = 0;
        for (int x = o.btn.left; x < o.btn.right; x++) {
            o.cols.push_back(At(l->native, x, row));
            if (Diff(At(l->native, x, H - 1), At(l->native, x, ref)) > 40) count++;
        }
        o.fill = o.cols[o.cols.size() / 2];
        int bw = o.btn.right - o.btn.left;
        o.line = count < bw * 0.3 ? 0 : count > bw * 0.9 ? 2 : 1;
        // No plate behind the active button (accent colour) or the one under the pointer (white): the icon grows instead.
        // Progress (green, yellow, red) and flashing (orange) keep their own colours.
        for (DWORD& c : o.cols) c = PlainBack(c, accent) ? 0 : c;
        // a sliver at the edge is only what is left of the button's border (progress starts at the left)
        for (size_t x = 0, n = o.cols.size(); x < n;) {
            size_t e = x;
            while (e < n && o.cols[e]) e++;
            if (x > 4 * s && e - x <= 4 * s) std::fill(o.cols.begin() + x, o.cols.begin() + e, 0);
            x = e + 1;
        }
        // carry the motion over: the button in the same place first (two apps can share one picture),
        // otherwise the same picture somewhere else
        Slot* from = nullptr;
        for (auto& p : old)
            if (abs(p.btn.left - o.btn.left) < 6) from = &p;
        if (!from)
            for (auto& p : old)
                if (p.key == o.key) { from = &p; break; }
        if (from) {
            o.grow = from->grow;
            o.speed = from->speed;
        }
        for (auto& p : old)
            if (p.key == o.key) { o.nativeSize = p.nativeSize; break; }
        l->slots.push_back(std::move(o));
    }
    return true;
}

// ---- layout ----

void Recenter(List* l) {
    int to = 0;
    HWND parent = GetParent(l->wnd), tray = GetAncestor(l->wnd, GA_ROOT);
    if (g_set.center && l->custom && !l->slots.empty()) {
        RECT pr, tr;
        GetWindowRect(parent, &pr);
        GetWindowRect(tray, &tr);
        int left = l->slots.front().btn.left, right = l->slots.back().btn.right;
        int mid = (tr.left + tr.right) / 2 - pr.left;
        to = std::clamp<int>(mid - (left + right) / 2, 0, std::max<int>(0, pr.right - pr.left - right));
    }
    if (!l->placed) {
        l->shift = to;
        l->placed = true;
    }
    l->shiftTo = to;
}
void PlaceList(List* l) {
    RECT r;
    GetWindowRect(l->wnd, &r);
    MapWindowPoints(nullptr, GetParent(l->wnd), (POINT*)&r, 2);
    int x = (int)lround(l->shift);
    if (r.left != x) SetWindowPos(l->wnd, nullptr, x, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---- drawing ----

void Fill(Dib& d, int x0, int y0, int x1, int y1, double r, auto&& color) {
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0, hx = (x1 - x0) / 2.0 - r, hy = (y1 - y0) / 2.0 - r;
    for (int y = std::max(0, y0); y < std::min(d.h, y1); y++)
        for (int x = std::max(0, x0); x < std::min(d.w, x1); x++) {
            double dx = std::max(0.0, fabs(x + 0.5 - cx) - hx), dy = std::max(0.0, fabs(y + 0.5 - cy) - hy);
            double k = std::clamp(r + 0.5 - sqrt(dx * dx + dy * dy), 0.0, 1.0);
            if (k > 0) {
                DWORD& p = d.px[(size_t)y * d.w + x];
                p = Over(p, Fade(color(x), k));
            }
        }
}
void Blit(Dib& d, const Image& i, int x0, int y0) {
    for (int y = 0; y < i.h; y++) {
        int yy = y0 + y;
        if (yy < 0 || yy >= d.h) continue;
        for (int x = 0; x < i.w; x++) {
            int xx = x0 + x;
            if (xx < 0 || xx >= d.w) continue;
            DWORD& p = d.px[(size_t)yy * d.w + xx];
            p = Over(p, i.px[(size_t)y * i.w + x]);
        }
    }
}
ImagePtr IconAt(Slot& o, int n) {
    std::shared_ptr<Icon> ic;
    {
        std::lock_guard lock(g_mutex);
        auto it = g_icons.find(o.key);
        if (it != g_icons.end() && it->second->source.w) ic = it->second;
    }
    auto& e = (ic ? ic->size : o.nativeSize)[n];
    if (!e) e = std::make_shared<const Image>(Resize(ic ? ic->source : o.native, n));
    return e;
}

// Draws a square icon at any position and size, fractions included, so growing has no visible steps.
void BlitScaled(Dib& d, const Image& s, double x0, double y0, double n) {
    double f = s.w / n;
    int X0 = std::max(0, (int)floor(x0)), X1 = std::min(d.w, (int)ceil(x0 + n));
    int Y0 = std::max(0, (int)floor(y0)), Y1 = std::min(d.h, (int)ceil(y0 + n));
    for (int y = Y0; y < Y1; y++) {
        double v0 = std::max(0.0, (y - y0) * f), v1 = std::min((double)s.h, (y + 1 - y0) * f);
        for (int x = X0; x < X1; x++) {
            double u0 = std::max(0.0, (x - x0) * f), u1 = std::min((double)s.w, (x + 1 - x0) * f);
            float a[4] = {};
            for (int j = (int)v0; j < v1; j++) {
                float wy = (float)(std::min(v1, j + 1.0) - std::max(v0, (double)j));
                const DWORD* row = &s.px[(size_t)j * s.w];
                for (int i = (int)u0; i < u1; i++) {
                    float w = wy * (float)(std::min(u1, i + 1.0) - std::max(u0, (double)i));
                    DWORD p = row[i];
                    a[0] += w * (p & 0xFF); a[1] += w * ((p >> 8) & 0xFF); a[2] += w * ((p >> 16) & 0xFF); a[3] += w * (p >> 24);
                }
            }
            // divided by a whole pixel's area: partly covered edge pixels come out partly transparent
            float k = (float)(1 / (f * f));
            DWORD v = 0;
            for (int c = 0; c < 4; c++) v |= (DWORD)std::clamp(a[c] * k + 0.5f, 0.0f, 255.0f) << (8 * c);
            DWORD& t = d.px[(size_t)y * d.w + x];
            t = Over(t, v);
        }
    }
}
const Image& SourceOf(Slot& o, std::shared_ptr<Icon>& keep) {
    std::lock_guard lock(g_mutex);
    auto it = g_icons.find(o.key);
    if (it != g_icons.end() && it->second->source.w) {
        keep = it->second;
        return keep->source;
    }
    return o.native;
}

void Compose(List* l, HDC target) {
    if (!l->out.Size(l->native.w, l->native.h)) return;
    Dib& d = l->out;
    d.Clear();
    double s = Dpi(l->wnd);
    int H = d.h, base = (int)lround(std::min(g_set.iconSize * s, H - 4 * s));
    // both end sizes are whole and equally even or odd, so the icon is pixel-exact before and after
    int full = std::min(H, (int)lround(base * g_set.maxScale));
    if ((full - base) % 2) full += full < H ? 1 : -1;
    for (auto& o : l->slots) {
        int cx = (o.btn.left + o.btn.right) / 2;
        if (g_set.rounded) {
            int m = (int)lround(2 * s);
            Fill(d, o.btn.left + m / 2, m, o.btn.right - m / 2, H - m, 5 * s, [&](int x) {
                return o.cols[std::clamp<int>(x - o.btn.left, 0, (int)o.cols.size() - 1)];
            });
        } else {
            Fill(d, o.btn.left, 0, o.btn.right, H, 0, [&](int x) { return o.cols[std::clamp<int>(x - o.btn.left, 0, (int)o.cols.size() - 1)]; });
        }
        int x = (int)lround(cx - base / 2.0), y = (H - base) / 2;
        double g = std::clamp(o.grow, 0.0, 1.0), n = base + (full - base) * g;
        double fx = x - (n - base) / 2, fy = y + (std::max(0, y - (full - base) / 2) - y) * g;
        if (g == 0 || g == 1) Blit(d, *IconAt(o, (int)lround(n)), (int)lround(fx), (int)lround(fy));
        else {
            std::shared_ptr<Icon> keep;
            BlitScaled(d, SourceOf(o, keep), fx, fy, n);
        }
        if (o.badge.w) Blit(d, o.badge, (int)lround(fx + n) + o.badgeAt.x - o.badge.w, (int)lround(fy + n) + o.badgeAt.y - o.badge.h);
        if (o.line) {
            int lw = (int)lround((g_set.rounded ? (o.line == 2 ? 16 : 6) : (o.btn.right - o.btn.left) / s) * s), lh = (int)lround(3 * s);
            DWORD c = o.line == 2 ? Accent() : 0xC88D8D8D;  // premultiplied light grey
            int lx = (int)lround(cx - lw / 2.0);
            Fill(d, lx, H - lh, lx + lw, H, lh / 2.0, [&](int) { return c; });
        }
    }
    BitBlt(target, 0, 0, d.w, d.h, d.dc, 0, 0, SRCCOPY);
}

// The button under the pointer; there is no dead gap between two neighbours.
Slot* SlotAt(List* l, double x) {
    Slot* best = nullptr;
    double closest = 1e9;
    for (auto& o : l->slots) {
        double d = fabs(x + 0.5 - (o.btn.left + o.btn.right) / 2.0);
        if (d < closest && d <= (o.btn.right - o.btn.left) / 2.0 + 1) { closest = d; best = &o; }
    }
    return best;
}

// Advances the animation. Returns true while something still moves.
bool Step(List* l) {
    double now = Now(), dt = l->last ? std::clamp(now - l->last / 1e6, 0.0005, 0.05) : 0.008;
    l->last = (LONGLONG)(now * 1e6);
    bool moving = false;
    // a critically damped spring: starts and stops softly and can turn round half way without a jerk
    double w = 5.8 / (g_set.hoverMs / 1000);
    Slot* hot = l->hover ? SlotAt(l, l->mouse) : nullptr;
    for (auto& o : l->slots) {
        double to = &o == hot ? 1 : 0;
        double x = o.grow - to, v = o.speed, e = exp(-w * dt), c = (v + w * x) * dt;
        o.grow = to + (x + c) * e;
        o.speed = (v - w * c) * e;
        if (fabs(o.grow - to) < 0.004 && fabs(o.speed) < 0.1) {
            o.grow = to;
            o.speed = 0;
        } else moving = true;
    }
    double sa = 1 - exp(-16 * dt);
    if (fabs(l->shift - l->shiftTo) > 0.4) {
        l->shift += (l->shiftTo - l->shift) * sa;
        moving = true;
    } else l->shift = l->shiftTo;
    return moving;
}
void Animate(List* l) {
    if (!l->animating.exchange(true)) {
        l->last = 0;
        SetEvent(g_animEvent);
    }
}

// ---- messages ----

// Hands icons that were not seen before to the worker.
void AskWorker(List* l) {
    bool any = false;
    std::lock_guard lock(g_mutex);
    for (auto& o : l->slots) {
        auto known = g_icons.find(o.key);
        // some pictures can only be found once the program runs, so starting it is a reason to look again
        if (known != g_icons.end() && !known->second->sharp && o.line && !known->second->ran) known->second->ran = true, known->second->tries = 0, known->second->again = 0;
        if (known != g_icons.end() && (known->second->sharp || known->second->tries >= 5 || Now() < known->second->again)) continue;
        if (std::any_of(l->needs.begin(), l->needs.end(), [&](Need& n) { return n.key == o.key; })) continue;
        l->needs.push_back({o.key, o.native, (o.btn.left + o.btn.right) / 2});
        any = true;
    }
    if (any) SetEvent(g_workEvent);
}

// Windows does not report the pointer leaving when the bar slides away underneath it, so while an icon
// is hovered this is checked a few times a second.
constexpr UINT_PTR kHoverTimer = 0x57D0C4;
void SetHover(List* l, bool on) {
    if (l->hover == on) return;
    l->hover = on;
    if (on) SetTimer(l->wnd, kHoverTimer, 150, nullptr);
    else KillTimer(l->wnd, kHoverTimer);
    if (l->custom) Animate(l);
}

LRESULT CALLBACK ListProc(HWND h, UINT m, WPARAM w, LPARAM lp, DWORD_PTR) {
    List* l = Find(h);
    if (!l || g_unloading) return DefSubclassProc(h, m, w, lp);
    if (m == g_msgFrame) {
        bool more = Step(l);
        PlaceList(l);
        if (l->custom) {
            HDC dc = GetDC(h);
            Compose(l, dc);
            ReleaseDC(h, dc);
            RenewBar(GetAncestor(h, GA_ROOT), false);
        }
        l->animating = more;
        if (more) SetEvent(g_animEvent);
        return 0;
    }
    if (m == g_msgFresh) {
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (m) {
        case WM_PAINT: {
            RECT rc;
            GetClientRect(h, &rc);
            PAINTSTRUCT ps;
            HDC dc = BeginPaint_Orig(h, &ps);
            if (dc && l->native.Size(rc.right, rc.bottom)) {
                l->native.Clear();
                l->drawn.clear();
                t_cap = {l, l->native.dc, false};
                DefSubclassProc(h, WM_PAINT, 0, 0);
                bool began = t_cap.began;
                t_cap = {};
                GdiFlush();
                bool was = l->custom;
                l->custom = began && Analyse(l);
                if (l->logged < 2) {
                    l->logged++;
                    Wh_Log(L"paint %dx%d began %d icons %d custom %d buttons %d", (int)rc.right, (int)rc.bottom, began, (int)l->drawn.size(), l->custom, (int)l->slots.size());
                }
                if (l->custom) {
                    Recenter(l);
                    if (fabs(l->shift - l->shiftTo) > 0.4) Animate(l);
                    PlaceList(l);
                    Compose(l, dc);
                } else {
                    // unknown drawing: put the caught icons back and show Explorer's own picture
                    for (auto& i : l->drawn) Blit(l->native, i.img, i.rc.left, i.rc.top);
                    BitBlt(dc, 0, 0, rc.right, rc.bottom, l->native.dc, 0, 0, SRCCOPY);
                    if (was) Recenter(l);
                }
                AskWorker(l);
            }
            EndPaint_Orig(h, &ps);
            RenewBar(GetAncestor(h, GA_ROOT), false);
            return 0;
        }
        case WM_MOUSEMOVE:
        {
            double was = l->mouse;
            l->mouse = GET_X_LPARAM(lp);
            bool same = l->hover && SlotAt(l, was) == SlotAt(l, l->mouse);
            SetHover(l, true);
            if (l->custom && !same) Animate(l);
            break;
        }
        case WM_MOUSELEAVE:
            SetHover(l, false);
            break;
        case WM_TIMER:
            if (w == kHoverTimer) {
                POINT p;
                if (!GetCursorPos(&p) || WindowFromPoint(p) != h) SetHover(l, false);
                return 0;
            }
            break;
        case WM_WINDOWPOSCHANGING: {
            auto* p = (WINDOWPOS*)lp;
            LRESULT r = DefSubclassProc(h, m, w, lp);
            if (!(p->flags & SWP_NOMOVE) && l->custom) p->x = (int)lround(l->shift);
            return r;
        }
        case WM_NCDESTROY: {
            LRESULT r = DefSubclassProc(h, m, w, lp);
            std::lock_guard lock(g_mutex);
            std::erase_if(g_lists, [&](auto& x) { return x->wnd == h; });
            return r;
        }
    }
    return DefSubclassProc(h, m, w, lp);
}

void Attach(HWND h) {
    if (Find(h) || g_unloading) return;
    auto l = std::make_unique<List>();
    l->wnd = h;
    {
        std::lock_guard lock(g_mutex);
        g_lists.push_back(std::move(l));
    }
    WindhawkUtils::SetWindowSubclassFromAnyThread(h, ListProc, 0);
    InvalidateRect(h, nullptr, FALSE);
    Wh_Log(L"attached to task list %p", h);
}
bool IsClass(HWND h, PCWSTR c) {
    WCHAR b[40];
    return GetClassNameW(h, b, 40) && !_wcsicmp(b, c);
}
bool IsTray(HWND h) { return IsClass(h, L"Shell_TrayWnd") || IsClass(h, L"Shell_SecondaryTrayWnd"); }

void AttachTray(HWND h);

using CreateWindowExW_t = decltype(&CreateWindowExW);
CreateWindowExW_t CreateWindowExW_Orig;
HWND WINAPI CreateWindowExW_Hook(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID v) {
    HWND r = CreateWindowExW_Orig(ex, cls, name, st, x, y, w, h, p, m, i, v);
    if (r && ((ULONG_PTR)cls >> 16) && !_wcsicmp(cls, L"MSTaskListWClass")) Attach(r);
    if (r && !p && !g_unloading && IsTray(r)) AttachTray(r);
    return r;
}

// ---------------------------------------------------------------- background

struct ACCENTPOLICY { int state; UINT flags; DWORD color; LONG anim; };
struct WCADATA { int attr; void* data; UINT size; };
using SetWca_t = BOOL(WINAPI*)(HWND, const WCADATA*);
SetWca_t SetWca_Orig;

bool InView(HWND h);
constexpr UINT_PTR kRenewTimer = 0x7D05;
// Windows works the blur out again only for the part that was drawn, and looks at nothing beside it. A button that was
// drawn alone then shows as a box, the strip of icons as an edge. So the blur of the whole bar is renewed along with
// it: a tint that differs by one step makes Windows do that.
//
// That call is slow and makes Explorer draw the bar again, so it is made once, when everything has come to rest. While
// icons move, the bar is copied onto itself instead: no pixel changes, but all of it counts as drawn, at next to no cost.
void WholeWindow(HWND h) {
    RECT r;
    if (!GetWindowRect(h, &r)) return;
    if (HDC dc = GetDCEx(h, nullptr, DCX_WINDOW | DCX_CACHE)) {
        BitBlt_Orig(dc, 0, 0, r.right - r.left, r.bottom - r.top, dc, 0, 0, SRCCOPY);
        ReleaseDC(h, dc);
    }
}
void RenewBar(HWND h, bool rest) {
    if (g_unloading || (g_set.background != Background::Blur && g_set.background != Background::Acrylic) || !InView(h)) return;
    static thread_local std::map<HWND, double> renewed;
    static thread_local DWORD step;
    if (!rest) {
        WholeWindow(h);
        // what Explorer draws in answer to the call must not lead to the next call
        if (Now() - renewed[h] > 0.15) SetTimer(h, kRenewTimer, 90, nullptr);  // starts again with every drawing
        return;
    }
    ACCENTPOLICY p{g_set.background == Background::Acrylic ? 4 : 3, 0, (g_set.tint >> 24 ? g_set.tint : g_set.tint | 0x01000000) ^ (step ^= 1), 0};
    WCADATA d{19, &p, sizeof(p)};
    SetWca_Orig(h, &d);
    renewed[h] = Now();
}
BOOL ApplyBackground(HWND h) {
    // Windows loses a blur that is set while the bar is hidden. A bar that already has it is left alone
    // until it is back; one that never had it gets it when it appears.
    const bool in = InView(h);
    const HANDLE now = (HANDLE)(ULONG_PTR)(((ULONG_PTR)g_set.tint << 4 | (ULONG_PTR)g_set.background << 1 | 1) & 0x7FFFFFFFFull);
    if (!in && GetPropW(h, L"TaskbarDockW10_Set") == now) return TRUE;
    if (in) SetPropW(h, L"TaskbarDockW10_Set", now);
    else {
        RemovePropW(h, L"TaskbarDockW10_Set");
        SetPropW(h, L"TaskbarDockW10_Lost", (HANDLE)1);
    }
    ACCENTPOLICY p{2, 0x13, g_set.tint, 0};
    if (g_set.background == Background::Blur) p = {3, 0, g_set.tint, 0};
    if (g_set.background == Background::Acrylic) p = {4, 0, g_set.tint >> 24 ? g_set.tint : g_set.tint | 0x01000000, 0};
    WCADATA d{19, &p, sizeof(p)};
    return SetWca_Orig(h, &d);
}
std::map<HWND, ACCENTPOLICY> g_explorerPolicy;  // what Explorer itself last asked for; guarded by g_mutex
BOOL WINAPI SetWca_Hook(HWND h, const WCADATA* d) {
    if (d && d->attr == 19 && d->data && d->size >= sizeof(ACCENTPOLICY) && IsTray(h)) {
        std::lock_guard lock(g_mutex);
        g_explorerPolicy[h] = *(const ACCENTPOLICY*)d->data;
    }
    if (d && d->attr == 19 && g_set.background != Background::Default && !g_unloading && IsTray(h)) return ApplyBackground(h);
    // The window of the previews is as wide as the screen: a blur of its own would cover all of that
    if (d && d->attr == 19 && IsClass(h, L"TaskListThumbnailWnd")) g_preview = h;
    if (d && d->attr == 19 && g_overflow == h && !g_unloading && g_set.background != Background::Default) return BlurOverflow(h, true), TRUE;
    return SetWca_Orig(h, d);
}

void BlurOverflow(HWND h, bool on) {
    if (on && (g_set.background == Background::Default || g_unloading)) return;
    ACCENTPOLICY p{on ? 4 : 0, 0, on ? 0x26101010u : 0u, 0};
    WCADATA d{19, &p, sizeof(p)};
    SetWca_Orig(h, &d);
}

// Called when a bar comes back into view. Only does something if the blur was set while it was hidden.
// It has to go through "none"; nothing less makes Windows build the blur again.
constexpr UINT_PTR kRevealTimer = 0x7D02;
void RenewBackground(HWND h) {
    if (g_set.background == Background::Default || g_unloading || !RemovePropW(h, L"TaskbarDockW10_Lost")) return;
    ACCENTPOLICY none{0, 0, 0, 0};
    WCADATA d{19, &none, sizeof(none)};
    SetWca_Orig(h, &d);
    ApplyBackground(h);
}
bool InView(HWND h) {
    RECT w, x;
    MONITORINFO mi{sizeof(mi)};
    if (!GetWindowRect(h, &w) || !GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    if (!IntersectRect(&x, &w, &mi.rcMonitor)) return false;
    return (x.right - x.left) * 2 > w.right - w.left && (x.bottom - x.top) * 2 > w.bottom - w.top;
}
LRESULT CALLBACK TrayProc(HWND h, UINT m, WPARAM w, LPARAM lp, DWORD_PTR) {
    if (!g_unloading) {
        if (m == WM_WINDOWPOSCHANGED) {
            auto* p = (const WINDOWPOS*)lp;
            if (!(p->flags & SWP_NOMOVE) || (p->flags & SWP_SHOWWINDOW)) {
                bool in = InView(h), was = GetPropW(h, L"TaskbarDockW10_In") != nullptr;
                if (in && !was) {
                    SetPropW(h, L"TaskbarDockW10_In", (HANDLE)1);
                    RenewBackground(h);
                    SetTimer(h, kRevealTimer, 250, nullptr);
                } else if (!in && was) RemovePropW(h, L"TaskbarDockW10_In");
            }
        } else if (m == WM_TIMER && w == kRenewTimer) {
            KillTimer(h, kRenewTimer);
            RenewBar(h, true);
            return 0;
        } else if (m == WM_TIMER && w == kRevealTimer) {
            KillTimer(h, kRevealTimer);
            Wh_Log(L"bar %p back in view: %d", h, InView(h));
            if (InView(h)) RenewBackground(h);
            return 0;
        }
    }
    return DefSubclassProc(h, m, w, lp);
}
void AttachTray(HWND h) {
    if (InView(h)) SetPropW(h, L"TaskbarDockW10_In", (HANDLE)1);
    else RemovePropW(h, L"TaskbarDockW10_In");
    WindhawkUtils::SetWindowSubclassFromAnyThread(h, TrayProc, 0);
}

void EachTray(auto&& f) {
    struct Ctx { std::vector<HWND> v; } c;
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        DWORD pid;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId() && IsTray(h)) ((Ctx*)l)->v.push_back(h);
        return TRUE;
    }, (LPARAM)&c);
    for (HWND h : c.v) f(h);
}
void RefreshBackground() {
    EachTray([](HWND h) {
        if (g_set.background != Background::Default && !g_unloading) ApplyBackground(h);
        else {
            ACCENTPOLICY p{2, 0x13, 0, 0};  // Explorer's own starting point
            {
                std::lock_guard lock(g_mutex);
                auto it = g_explorerPolicy.find(h);
                if (it != g_explorerPolicy.end()) p = it->second;
            }
            WCADATA d{19, &p, sizeof(p)};
            SetWca_Orig(h, &d);
            // makes Explorer work out its colour again, on every monitor
            SendMessageTimeoutW(h, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 1000, nullptr);
        }
    });
}

// ---------------------------------------------------------------- worker threads

// Average difference between two pictures, both seen at the size of `ref`.
double Distance(const Image& big, const Image& ref) {
    Image a = big.w == ref.w && big.h == ref.h ? big : Resize(big, ref.w);
    double d = 0, n = 0;
    for (size_t i = 0; i < ref.px.size() && i < a.px.size(); i++) {
        DWORD x = Over(0xFF808080, a.px[i]), y = Over(0xFF808080, ref.px[i]);
        if (!(a.px[i] >> 24) && !(ref.px[i] >> 24)) continue;
        for (int k = 0; k < 24; k += 8) d += abs((int)((x >> k) & 0xFF) - (int)((y >> k) & 0xFF));
        n += 3;
    }
    return n ? d / n : 255;
}

Image FromBitmap(HBITMAP bmp) {
    Image o;
    BITMAP b{};
    if (!bmp || !GetObjectW(bmp, sizeof(b), &b)) return o;
    int w = b.bmWidth, h = abs(b.bmHeight);
    std::vector<DWORD> px((size_t)w * h);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    HDC dc = GetDC(nullptr);
    int ok = GetDIBits(dc, bmp, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (!ok || w != h) return o;
    o.w = w;
    o.h = h;
    o.px = std::move(px);
    return o;
}
// Some old icons arrive small in the middle of an empty 256 px canvas; this cuts the picture out.
Image Trim(const Image& s) {
    int x0 = s.w, y0 = s.h, x1 = -1, y1 = -1;
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < s.w; x++)
            if (s.px[(size_t)y * s.w + x] >> 24 > 8) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    Image c;
    if (x1 < 0) return c;
    int side = std::max(x1 - x0, y1 - y0) + 1, l = (x0 + x1 + 1) / 2 - side / 2, t = (y0 + y1 + 1) / 2 - side / 2;
    c.w = c.h = side;
    c.px.assign((size_t)side * side, 0);
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++)
            if (l + x >= 0 && l + x < s.w && t + y >= 0 && t + y < s.h) c.px[(size_t)y * side + x] = s.px[(size_t)(t + y) * s.w + l + x];
    return c;
}
Image ShellIcon(const std::wstring& name) {
    Image o;
    IShellItemImageFactory* f = nullptr;
    if (FAILED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&f)))) return o;
    HBITMAP bmp = nullptr;
    if (SUCCEEDED(f->GetImage({256, 256}, SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT, &bmp)) && bmp) {
        o = FromBitmap(bmp);
        DeleteObject(bmp);
    }
    f->Release();
    return o;
}

// The icon stored in a program file, at the largest size it really contains.
Image FileIcon(const std::wstring& path) {
    auto get = [&](int n) {
        Image o;
        HICON h = nullptr;
        UINT id;
        if (PrivateExtractIconsW(path.c_str(), 0, n, n, &h, &id, 1, 0) != 1 || !h) return o;
        Dib d;
        if (d.Size(n, n)) {
            d.Clear();
            DrawIconEx_Orig(d.dc, 0, 0, h, n, n, 0, nullptr, DI_NORMAL);
            GdiFlush();
            o.w = o.h = n;
            o.px.assign(d.px, d.px + (size_t)n * n);
            bool alpha = false;
            for (DWORD p : o.px) alpha |= (p >> 24) != 0;
            if (!alpha) o = {};
        }
        DestroyIcon(h);
        return o;
    };
    Image big = get(256);
    for (int n : {48, 64, 128}) {
        if (!big.w) break;
        Image real = get(n);
        // Windows enlarges the nearest size when a big one is missing; then the original is better
        if (real.w && Distance(Resize(real, 256), big) < 4) return real;
    }
    return big;
}
struct Link { std::wstring target, icon, id; };
// Where a shortcut leads, which picture it asks for and which taskbar button it belongs to.
Link ReadLink(const std::wstring& lnk) {
    Link o;
    WCHAR b[1024] = L"", x[1024];
    int index = 0;
    IShellLinkW* l = nullptr;
    IPersistFile* f = nullptr;
    IPropertyStore* s = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return o;
    if (SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&f)))) {
        if (SUCCEEDED(f->Load(lnk.c_str(), STGM_READ))) {
            if (SUCCEEDED(l->GetPath(b, 1024, nullptr, 0))) o.target = b;
            b[0] = 0;
            if (SUCCEEDED(l->GetIconLocation(b, 1024, &index)) && b[0] && index == 0 && ExpandEnvironmentStringsW(b, x, 1024)) o.icon = x;
            if (SUCCEEDED(l->QueryInterface(IID_PPV_ARGS(&s)))) {
                const PROPERTYKEY key{{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
                PROPVARIANT v{};
                if (SUCCEEDED(s->GetValue(key, &v))) {
                    if (v.vt == VT_LPWSTR && v.pwszVal) o.id = v.pwszVal;
                    PropVariantClear(&v);
                }
                s->Release();
            }
        }
        f->Release();
    }
    l->Release();
    return o;
}
// Is `lnk` the shortcut behind the button `id`? Checked by id, then by program, then by name (Steam in Valve.Steam.Client).
bool Belongs(const std::wstring& lnk, const Link& l, const std::wstring& id, const std::wstring& path) {
    if (id.empty()) return false;
    if (!l.id.empty()) return !_wcsicmp(l.id.c_str(), id.c_str());
    if (!l.target.empty() && !_wcsicmp(l.target.c_str(), path.c_str())) return true;
    size_t a = lnk.find_last_of(L'\\') + 1, e = lnk.size() - 4;
    std::wstring name = lnk.substr(a, e - a);
    if (name.size() < 4 || id.find(L'\\') != std::wstring::npos) return false;
    for (size_t p = 0; p <= id.size();) {
        size_t q = std::min(id.find(L'.', p), id.size());
        if (q - p == name.size() && !_wcsnicmp(id.c_str() + p, name.c_str(), name.size())) return true;
        p = q + 1;
    }
    return false;
}

// Taskbar ids may start with a folder id: {7C5A40EF-...}\\Program\\program.exe
std::wstring RealPath(const std::wstring& id) {
    size_t e = id.find(L'}');
    if (id.empty() || id[0] != L'{' || e == std::wstring::npos) return id;
    GUID g;
    PWSTR dir = nullptr;
    if (FAILED(CLSIDFromString(id.substr(0, e + 1).c_str(), &g)) || FAILED(SHGetKnownFolderPath(g, 0, nullptr, &dir))) return id;
    std::wstring p = std::wstring(dir) + id.substr(e + 1);
    CoTaskMemFree(dir);
    return p;
}

// Apps from the Store (and others installed that way, such as Claude) have no program path in their taskbar id:
// Claude_pzs8sxrjxfjjc!Claude. Their package tells where the program and the pictures are, running or not.
std::vector<std::wstring> PackageIcons(const std::wstring& id) {
    std::vector<std::wstring> v;
    const size_t bang = id.find(L'!');
    if (bang == std::wstring::npos || id.find(L'\\') != std::wstring::npos) return v;
    using Find_t = LONG(WINAPI*)(PCWSTR, UINT32*, PWSTR*, UINT32*, WCHAR*);
    using Path_t = LONG(WINAPI*)(PCWSTR, UINT32*, PWSTR);
    static const HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    static const auto find = (Find_t)GetProcAddress(base, "GetPackagesByPackageFamily");
    static const auto where = (Path_t)GetProcAddress(base, "GetPackagePathByFullName");
    if (!find || !where) return v;
    const std::wstring family = id.substr(0, bang), app = id.substr(bang + 1);
    UINT32 count = 0, chars = 0;
    if (find(family.c_str(), &count, nullptr, &chars, nullptr) != ERROR_INSUFFICIENT_BUFFER || !count || !chars) return v;
    std::vector<PWSTR> names(count);
    std::vector<WCHAR> text(chars);
    if (find(family.c_str(), &count, names.data(), &chars, text.data()) != ERROR_SUCCESS || !count) return v;
    WCHAR dir[1024];
    UINT32 n = 1024;
    if (where(names[0], &n, dir) != ERROR_SUCCESS) return v;
    const std::wstring root = std::wstring(dir) + L"\\";

    HANDLE f = CreateFileW((root + L"AppxManifest.xml").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return v;
    std::string raw((size_t)std::min<DWORD>(GetFileSize(f, nullptr), 1 << 20), 0);
    DWORD got = 0;
    if (!ReadFile(f, raw.data(), (DWORD)raw.size(), &got, nullptr)) got = 0;
    CloseHandle(f);
    std::wstring xml((size_t)got, 0);
    xml.resize((size_t)MultiByteToWideChar(CP_UTF8, 0, raw.data(), (int)got, xml.data(), (int)xml.size()));
    auto value = [](const std::wstring& s, const std::wstring& name) {
        for (size_t p = s.find(name); p != std::wstring::npos; p = s.find(name, p + 1)) {
            size_t q = p + name.size();
            if (!p || !iswspace(s[p - 1])) continue;
            while (q < s.size() && (iswspace(s[q]) || s[q] == L'=')) q++;
            if (q >= s.size() || (s[q] != L'"' && s[q] != L'\'')) continue;
            size_t e = s.find(s[q], q + 1);
            return e == std::wstring::npos ? std::wstring() : s.substr(q + 1, e - q - 1);
        }
        return std::wstring();
    };
    for (size_t p = xml.find(L"<Application"); p != std::wstring::npos; p = xml.find(L"<Application", p + 1)) {
        if (p + 12 < xml.size() && !iswspace(xml[p + 12])) continue;  // <Applications>
        const size_t head = xml.find(L'>', p), end = std::min(xml.find(L"</Application>", p), xml.size());
        if (head == std::wstring::npos) break;
        const std::wstring tag = xml.substr(p, head - p), body = xml.substr(p, end - p);
        if (_wcsicmp(value(tag, L"Id").c_str(), app.c_str())) continue;
        std::wstring exe = value(tag, L"Executable"), logo = value(body, L"Square44x44Logo");
        if (exe.ends_with(L".exe")) v.push_back(root + exe);
        const size_t dot = logo.rfind(L'.'), slash = logo.rfind(L'\\');
        if (dot == std::wstring::npos) break;
        const std::wstring folder = root + (slash == std::wstring::npos ? L"" : logo.substr(0, slash + 1));
        // the same picture exists in many sizes: Logo.targetsize-256_altform-unplated.png, Logo.scale-200.png
        std::vector<std::pair<int, std::wstring>> files;
        WIN32_FIND_DATAW fd;
        HANDLE all = FindFirstFileW((root + logo.substr(0, dot) + L"*" + logo.substr(dot)).c_str(), &fd);
        if (all != INVALID_HANDLE_VALUE) {
            do {
                std::wstring name = fd.cFileName;
                for (WCHAR& c : name) c = (WCHAR)towlower(c);
                if (name.find(L"contrast") != std::wstring::npos) continue;
                int size = 44;
                if (size_t t = name.find(L"targetsize-"); t != std::wstring::npos) size = _wtoi(name.c_str() + t + 11);
                else if (size_t t = name.find(L"scale-"); t != std::wstring::npos) size = 44 * _wtoi(name.c_str() + t + 6) / 100;
                if (size < 40) continue;
                files.push_back({size * 2 + (name.find(L"unplated") != std::wstring::npos), folder + fd.cFileName});
            } while (FindNextFileW(all, &fd));
            FindClose(all);
        }
        std::sort(files.rbegin(), files.rend());
        for (size_t i = 0; i < files.size() && i < 4; i++) v.push_back(files[i].second);
        break;
    }
    return v;
}
Image PictureFile(const std::wstring& path) {
    Image o;
    IWICImagingFactory* w = nullptr;
    IWICBitmapDecoder* d = nullptr;
    IWICBitmapFrameDecode* f = nullptr;
    IWICFormatConverter* c = nullptr;
    const GUID factory{0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
    const GUID pbgra{0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};
    UINT x = 0, y = 0;
    if (SUCCEEDED(CoCreateInstance(factory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&w))) &&
        SUCCEEDED(w->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) &&
        SUCCEEDED(d->GetFrame(0, &f)) && SUCCEEDED(w->CreateFormatConverter(&c)) &&
        SUCCEEDED(c->Initialize(f, pbgra, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(c->GetSize(&x, &y)) && x == y && x >= 16 && x <= 1024) {
        std::vector<DWORD> px((size_t)x * y);
        if (SUCCEEDED(c->CopyPixels(nullptr, x * 4, x * y * 4, (BYTE*)px.data()))) {
            o.w = o.h = (int)x;
            o.px = std::move(px);
        }
    }
    if (c) c->Release();
    if (f) f->Release();
    if (d) d->Release();
    if (w) w->Release();
    return o;
}

// Keeps the best verified picture for one small icon.
// How much real detail a picture has, 0 to 1. Windows gladly hands out a small icon blown up to 256 px;
// shrinking that to 28 px loses next to nothing, while a real large icon loses a lot.
double Detail(const Image& c) {
    if (c.w < 40) return 0;
    Image a = c.w == 128 ? c : Resize(c, 128);
    auto loss = [&](int n) {
        Image s = Resize(a, n);
        double e = 0, count = 0;
        for (int y = 0; y < a.h; y++)
            for (int x = 0; x < a.w; x++) {
                // smooth enlargement, the way Windows does it
                double u = std::clamp((x + 0.5) * n / a.w - 0.5, 0.0, n - 1.0), v = std::clamp((y + 0.5) * n / a.h - 0.5, 0.0, n - 1.0);
                int x0 = (int)u, y0 = (int)v, x1 = std::min(x0 + 1, n - 1), y1 = std::min(y0 + 1, n - 1);
                double fx = u - x0, fy = v - y0;
                DWORD p = a.px[(size_t)y * a.w + x];
                if (!(p >> 24)) continue;
                for (int k = 0; k < 32; k += 8) {
                    auto at = [&](int xx, int yy) { return (double)((s.px[(size_t)yy * n + xx] >> k) & 0xFF); };
                    double q = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                    double d = q - ((p >> k) & 0xFF);
                    e += d * d;
                }
                count += 4;
            }
        return count ? sqrt(e / count) : 0;
    };
    double fine = loss(40), coarse = loss(16);
    return coarse < 0.5 ? 1 : std::clamp(fine / coarse, 0.0, 1.0);
}
constexpr double kSharp = 0.34;

struct Match {
    const Image& ref;
    double best = 1000, second = 1000;  // closest and next closest different picture
    bool own = false;                   // the closest one belongs to this very button
    double detail = 0;                  // of the picture that was picked
    Image img;
    std::wstring from;
    struct Found { double v; bool own; double detail; Image img; std::wstring from; };
    std::vector<Found> all;
    std::wstring missed;
    void Try(const Image& c, const std::wstring& name, bool mine = false) {
        if (!c.w) return;
        double d = c.w >= ref.w * 5 / 4 ? Distance(c, ref) : 1000;
        Image t = Trim(c);
        double e = t.w >= ref.w * 5 / 4 && t.w < c.w * 0.97 ? Distance(t, ref) : 1000;
        bool cut = e < d - 1;
        double v = cut ? e : d;
        if (v > (mine ? 75 : 60)) {
            missed += L"\n    too different (" + std::to_wstring((int)v) + (mine ? L", its own) " : L") ") + name;
            return;
        }
        Found f{v, mine, 0, cut ? std::move(t) : c, name};
        f.detail = Detail(f.img);
        all.push_back(std::move(f));
        Pick();
    }
    // The closest picture tells which program it is. Among all that look like it, the sharpest wins.
    void Pick() {
        const Found* near1 = nullptr;
        for (auto& f : all) if (!near1 || f.v < near1->v) near1 = &f;
        best = near1->v;
        own = near1->own;
        second = 1000;
        for (auto& f : all) if (f.v > best + 2) second = std::min(second, f.v);
        const Found* pick = near1;
        for (auto& f : all) {
            // an enlarged small icon is always "closest", because it is the small icon
            bool same = f.v <= best + 6 || (f.v < 30 && f.own) || f.v < 18;
            if (same && f.detail > pick->detail + 0.08) pick = &f;
        }
        // Many programs draw their small icon separately, and then a stranger's can look closer than their own.
        // Unless something is a clear match, what is known to belong to this button wins.
        if (best >= 18) {
            const Found* mine = nullptr;
            for (auto& f : all) if (f.own && (!mine || f.detail > mine->detail)) mine = &f;
            if (mine && mine->detail >= kSharp) pick = mine, own = true, best = mine->v;
        }
        detail = pick->detail;
        img = pick->img;
        from = pick->from;
    }
    bool Sure() const { return best < 14 && detail >= kSharp; }
    // Many programs ship a separately drawn small icon, so the large one never matches it exactly.
    bool Good() const { return best < 30 || (own && best <= 75) || (best < 50 && second > best + 12); }
};

std::vector<std::wstring> PinnedShortcuts() {
    std::vector<std::wstring> v;
    WCHAR b[MAX_PATH];
    if (!ExpandEnvironmentStringsW(LR"(%APPDATA%\Microsoft\Internet Explorer\Quick Launch\User Pinned\)", b, MAX_PATH)) return v;
    auto each = [](const std::wstring& dir, const WCHAR* mask, auto&& fn) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((dir + mask).c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) return;
        do fn(fd);
        while (FindNextFileW(f, &fd));
        FindClose(f);
    };
    auto links = [&](const std::wstring& dir) {
        each(dir, L"*.lnk", [&](WIN32_FIND_DATAW& fd) { v.push_back(dir + fd.cFileName); });
    };
    links(std::wstring(b) + L"TaskBar\\");
    // programs with an id of their own, such as Steam, are kept here, each in its own folder
    std::wstring other = std::wstring(b) + L"ImplicitAppShortcuts\\";
    each(other, L"*", [&](WIN32_FIND_DATAW& fd) {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') links(other + fd.cFileName + L"\\");
    });
    return v;
}
// Programs that own a visible window. Only the path is asked for, with the most limited right there is.
std::vector<std::wstring> OpenPrograms() {
    std::set<DWORD> pids;
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        DWORD p = 0;
        if (IsWindowVisible(h) && !GetWindow(h, GW_OWNER) && !(GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
            GetWindowThreadProcessId(h, &p);
            ((std::set<DWORD>*)l)->insert(p);
        }
        return TRUE;
    }, (LPARAM)&pids);
    std::vector<std::wstring> v;
    for (DWORD p : pids) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p);
        if (!h) continue;
        WCHAR b[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(h, 0, b, &n)) v.push_back(b);
        CloseHandle(h);
    }
    return v;
}

std::vector<Button> ReadButtons(IUIAutomation* u, HWND h) {
    std::vector<Button> v;
    IUIAutomationElement* root = nullptr;
    IUIAutomationCacheRequest* req = nullptr;
    IUIAutomationCondition* all = nullptr;
    IUIAutomationElementArray* arr = nullptr;
    if (SUCCEEDED(u->ElementFromHandle(h, &root)) && SUCCEEDED(u->CreateCacheRequest(&req)) && SUCCEEDED(u->CreateTrueCondition(&all))) {
        req->AddProperty(UIA_BoundingRectanglePropertyId);
        req->AddProperty(UIA_AutomationIdPropertyId);
        int n = 0;
        if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Children, all, req, &arr)) && arr) arr->get_Length(&n);
        RECT wr;
        GetWindowRect(h, &wr);
        for (int i = 0; i < n; i++) {
            IUIAutomationElement* e = nullptr;
            if (FAILED(arr->GetElement(i, &e)) || !e) continue;
            Button b{};
            BSTR id = nullptr;
            e->get_CachedBoundingRectangle(&b.rc);
            e->get_CachedAutomationId(&id);
            if (id) b.id = id;
            SysFreeString(id);
            e->Release();
            OffsetRect(&b.rc, -wr.left, -wr.top);
            if (b.rc.right > b.rc.left) v.push_back(std::move(b));
        }
    }
    if (arr) arr->Release();
    if (all) all->Release();
    if (req) req->Release();
    if (root) root->Release();
    return v;
}

DWORD WINAPI Worker(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* u = nullptr;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&u));
    bool settled = false;
    DWORD retry = INFINITE;  // an icon is still missing: look again after this time, five times at most
    for (;;) {
        DWORD wait = WaitForSingleObject(g_workEvent, settled ? retry : 2000);
        if (g_unloading) break;
        if (wait == WAIT_TIMEOUT && settled) {
            retry = INFINITE;
            std::lock_guard lock(g_mutex);
            for (auto& l : g_lists) PostMessageW(l->wnd, g_msgFresh, 0, 0);  // painting asks for what is missing
            continue;
        }
        if (wait == WAIT_TIMEOUT) {
            // an older copy of this mod may have been unloaded after this one started and undone the background
            settled = true;
            RefreshBackground();
            continue;
        }
        Sleep(60);  // several repaints usually arrive together
        std::vector<std::pair<HWND, std::vector<Need>>> todo;
        {
            std::lock_guard lock(g_mutex);
            for (auto& l : g_lists)
                if (!l->needs.empty()) todo.push_back({l->wnd, l->needs});
        }
        std::map<std::wstring, Image> loaded;  // for this round only
        std::vector<std::wstring> others;
        std::map<std::wstring, Link> links;
        bool listed = false;
        auto load = [&](const std::wstring& n) -> const Image& {
            auto it = loaded.find(n);
            if (it == loaded.end()) it = loaded.emplace(n, ShellIcon(n)).first;
            return it->second;
        };
        auto file = [&](const std::wstring& n) -> const Image& {
            std::wstring key = n + L"|", path = n;
            auto it = loaded.find(key);
            if (it == loaded.end()) {
                if (path.ends_with(L".lnk")) path = ReadLink(path).target;
                it = loaded.emplace(key, path.empty() ? Image{} : FileIcon(path)).first;
            }
            return it->second;
        };
        for (auto& [h, needs] : todo) {
            auto buttons = u ? ReadButtons(u, h) : std::vector<Button>{};
            std::set<size_t> done;
            for (auto& n : needs) {
                if (g_unloading) break;
                Match m{n.img};
                std::wstring id;
                for (auto& b : buttons)
                    if (n.cx >= b.rc.left && n.cx < b.rc.right) id = b.id;
                if (!id.empty()) {
                    m.Try(load(L"shell:AppsFolder\\" + id), id, true);
                    if (!m.Sure())
                        for (auto& p : PackageIcons(id)) {
                            if (m.Sure()) break;
                            if (p.ends_with(L".exe")) m.Try(load(p), p + L" (package)", true);
                            else m.Try(PictureFile(p), p + L" (package)", true);
                        }
                    if (!m.Sure() && id.find(L'\\') != std::wstring::npos) {
                        std::wstring path = RealPath(id);
                        m.Try(load(path), path, true);
                        if (!m.Sure()) m.Try(file(path), path + L" (file)", true);
                    }
                }
                if (!m.Sure() && !listed) {
                    listed = true;
                    others = PinnedShortcuts();
                    for (auto& e : others) {
                        Link& l = links[e] = ReadLink(e);
                        Wh_Log(L"shortcut %s: id [%s] icon [%s] target [%s]", e.substr(e.find_last_of(L'\\') + 1).c_str(), l.id.c_str(), l.icon.c_str(), l.target.c_str());
                    }
                    for (auto& e : OpenPrograms()) others.push_back(e);
                }
                if (!m.Sure()) {
                    std::wstring path = RealPath(id);
                    for (auto& [lnk, l] : links) {
                        if (!Belongs(lnk, l, id, path)) continue;
                        m.Try(load(lnk), lnk + L" (its own)", true);
                        for (auto& p : {l.icon, l.target})
                            if (!p.empty() && !m.Sure()) {
                                m.Try(load(p), p + L" (its own)", true);
                                m.Try(file(p), p + L" (its own file)", true);
                            }
                    }
                }
                // shortcuts with a picture chosen by the user
                for (auto& [lnk, l] : links) {
                    if (m.Sure() || g_unloading) break;
                    if (!l.icon.empty() && _wcsicmp(l.icon.c_str(), l.target.c_str())) m.Try(file(l.icon), l.icon + L" (chosen in " + lnk.substr(lnk.find_last_of(L'\\') + 1) + L")");
                }
                for (auto& o : others) {
                    if (m.Sure() || g_unloading) break;
                    m.Try(load(o), o);
                    if (!m.Sure()) m.Try(file(o), o + L" (file)");
                }
                auto ic = std::make_shared<Icon>();
                if (!m.Good()) m.img = {};
                ic->source = m.img.w > 128 ? Resize(m.img, 128) : m.img;
                Wh_Log(L"icon at %d [%s]: %d px, distance %d (next %d), detail %d%%, from %s", n.cx, id.c_str(), m.img.w, (int)m.best, (int)m.second, (int)(m.detail * 100), m.from.c_str());
                for (auto& f : m.all) Wh_Log(L"    %d px distance %d detail %d%% %s", f.img.w, (int)f.v, (int)(f.detail * 100), f.from.c_str());
                if (m.detail < kSharp) Wh_Log(L"    not sharp yet%s", m.missed.c_str());
                std::lock_guard lock(g_mutex);
                // right after signing in, programs and shortcuts may not be readable yet: look again later
                // (a simple drawing has little fine detail; an exact match at its real size is as good as it gets)
                ic->sharp = ic->source.w && (m.detail >= kSharp || (m.best < 14 && m.img.w >= 48 && m.img.w <= 128));
                auto known = g_icons.find(n.key);
                ic->tries = known != g_icons.end() ? known->second->tries + 1 : 1;
                ic->again = Now() + 4 * ic->tries;
                ic->ran = known != g_icons.end() && known->second->ran;
                if (!ic->sharp && ic->tries < 5) retry = std::min<DWORD>(retry, 4000 * ic->tries + 200);
                g_icons[n.key] = ic;
                done.insert(n.key);
            }
            {
                std::lock_guard lock(g_mutex);
                if (List* l = Find(h)) std::erase_if(l->needs, [&](Need& n) { return done.count(n.key) != 0; });
                // animated or ever-changing icons must not pile up
                if (g_icons.size() > 150) g_icons.clear();
            }
            PostMessageW(h, g_msgFresh, 0, 0);
        }
    }
    if (u) u->Release();
    CoUninitialize();
    return 0;
}

// One message per composed screen frame, only while something moves.
DWORD WINAPI Animator(void*) {
    while (WaitForSingleObject(g_animEvent, INFINITE) == WAIT_OBJECT_0 && !g_unloading) {
        if (FAILED(DwmFlush())) Sleep(8);
        std::vector<HWND> v;
        {
            std::lock_guard lock(g_mutex);
            for (auto& l : g_lists)
                if (l->animating) v.push_back(l->wnd);
        }
        for (HWND h : v) PostMessageW(h, g_msgFrame, 0, 0);
    }
    return 0;
}

// ---------------------------------------------------------------- mod entry points

void AttachExisting() {
    EachTray([](HWND t) {
        AttachTray(t);
        EnumChildWindows(t, [](HWND h, LPARAM) -> BOOL {
            if (IsClass(h, L"MSTaskListWClass")) Attach(h);
            return TRUE;
        }, 0);
    });
}

BOOL Wh_ModInit() {
    LoadSettings();
    g_msgFrame = RegisterWindowMessageW(L"TaskbarDockW10_Frame");
    g_msgFresh = RegisterWindowMessageW(L"TaskbarDockW10_Fresh");
    HMODULE user = GetModuleHandleW(L"user32.dll"), gdi = GetModuleHandleW(L"gdi32.dll");
    SetWca_t wca = (SetWca_t)GetProcAddress(user, "SetWindowCompositionAttribute");
    if (!wca || !gdi) return FALSE;
    WindhawkUtils::SetFunctionHook(wca, SetWca_Hook, &SetWca_Orig);
    WindhawkUtils::SetFunctionHook(BeginPaint, BeginPaint_Hook, &BeginPaint_Orig);
    WindhawkUtils::SetFunctionHook(BitBlt, BitBlt_Hook, &BitBlt_Orig);
    WindhawkUtils::SetFunctionHook(EndPaint, EndPaint_Hook, &EndPaint_Orig);
    WindhawkUtils::SetFunctionHook(DrawIconEx, DrawIconEx_Hook, &DrawIconEx_Orig);
    WindhawkUtils::SetFunctionHook((GdiAlphaBlend_t)GetProcAddress(gdi, "GdiAlphaBlend"), GdiAlphaBlend_Hook, &GdiAlphaBlend_Orig);
    WindhawkUtils::SetFunctionHook(CreateWindowExW, CreateWindowExW_Hook, &CreateWindowExW_Orig);
    g_workEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_animEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return TRUE;
}
void Wh_ModAfterInit() {
    g_workThread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    g_animThread = CreateThread(nullptr, 0, Animator, nullptr, 0, nullptr);
    AttachExisting();
    RefreshBackground();
}
void Wh_ModBeforeUninit() {
    g_unloading = true;
    SetEvent(g_workEvent);
    SetEvent(g_animEvent);
}
void Wh_ModUninit() {
    HANDLE t[] = {g_workThread, g_animThread};
    for (HANDLE h : t)
        if (h) {
            WaitForSingleObject(h, INFINITE);
            CloseHandle(h);
        }
    std::vector<HWND> v;
    for (auto& l : g_lists) v.push_back(l->wnd);
    for (HWND h : v) {
        KillTimer(h, kHoverTimer);
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(h, ListProc);
        SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(h, nullptr, TRUE);
    }
    g_lists.clear();
    if (HWND h = g_overflow; h && IsWindow(h)) BlurOverflow(h, false), RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    EachTray([](HWND h) {
        KillTimer(h, kRevealTimer);
        KillTimer(h, kRenewTimer);
        WindhawkUtils::RemoveWindowSubclassFromAnyThread(h, TrayProc);
        RemovePropW(h, L"TaskbarDockW10_In");
        RemovePropW(h, L"TaskbarDockW10_Lost");
        RemovePropW(h, L"TaskbarDockW10_Set");
    });
    RefreshBackground();
    CloseHandle(g_workEvent);
    CloseHandle(g_animEvent);
}
void Wh_ModSettingsChanged() {
    LoadSettings();
    RefreshBackground();
    std::lock_guard lock(g_mutex);
    for (auto& l : g_lists) PostMessageW(l->wnd, g_msgFresh, 0, 0);
}
