// ==WindhawkMod==
// @id              start-glass-w10
// @name            Glass Start menu for Windows 10
// @description     Makes the Start menu, search and the right-click lists of the taskbar dark, blurred glass instead of accent coloured
// @version         1.3
// @author          Phenomenal
// @license         MIT
// @include         StartMenuExperienceHost.exe
// @include         ShellExperienceHost.exe
// @include         SearchApp.exe
// @architecture    x86-64
// @compilerOptions -lole32 -loleaut32 -lruntimeobject
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Glass Start menu for Windows 10

The Start menu of Windows 10 is tinted with the accent colour, and so are the search panel, the notification panel
and the lists that a right click on a taskbar icon opens. This makes them dark, blurred glass, like the taskbar and the folder windows. Nothing is drawn
by the mod itself: it only changes the tint of the blur that they already have, when they open.
In the search panel, the results are a page of their own, whose accent colours are replaced by neutral ones, and the
white search box becomes glass with white text.

"Transparency effects" must be on in Windows settings.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- darkness: 0
  $name: Darkness (percent)
  $description: How dark the glass is, from 1 to 100. 0 uses the default of 35.
*/
// ==/WindhawkModSettings==

#include <windhawk_utils.h>

#undef GetCurrentTime

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace wux = winrt::Windows::UI::Xaml;
namespace wuxc = winrt::Windows::UI::Xaml::Controls;
namespace wuxm = winrt::Windows::UI::Xaml::Media;
using winrt::Windows::UI::Color;

std::atomic<int> g_darkness = 35;
std::atomic<bool> g_unloading;
HANDLE g_starter, g_newWindow;

// The Start menu is one window. The other process has several, each with a thread of its own.
struct Changed {
    wuxm::AcrylicBrush brush{nullptr};
    Color tint, fallback;
    double opacity;
    winrt::Windows::Foundation::IReference<double> luminosity;
};
struct State {
    wux::Window window{nullptr};
    winrt::event_token visible, active, closed;
    std::vector<Changed> changed;
    // only in the search panel
    std::vector<std::pair<wuxm::SolidColorBrush, Color>> solid;
    std::vector<std::pair<wuxc::WebView, winrt::event_token>> pages;
    std::vector<std::pair<wuxc::Border, int64_t>> outlines;
};
thread_local State* t_state;

void Tint(wuxm::Brush const& any, bool sidePane) {
    auto brush = any ? any.try_as<wuxm::AcrylicBrush>() : nullptr;
    if (!brush) return;
    bool known = false;
    for (auto& c : t_state->changed) known |= c.brush == brush;
    if (!known) t_state->changed.push_back({brush, brush.TintColor(), brush.FallbackColor(), brush.TintOpacity(), brush.TintLuminosityOpacity()});
    // the side pane lies over the list when it is opened, so it is a little darker
    const double want = std::min(1.0, g_darkness / 100.0 + (sidePane ? 0.2 : 0.0));
    const Color dark{255, 24, 24, 24};
    if (brush.TintColor() == dark && brush.TintOpacity() == want) return;
    brush.TintColor(dark);
    brush.FallbackColor(dark);
    brush.TintOpacity(want);
    brush.TintLuminosityOpacity(want);
    Wh_Log(L"changed a brush, darkness %d%%", (int)(want * 100));
}
// The results of the search panel. The page keeps its accent colours as named ones in one style block, which it adds
// when the first search starts. The same names, set on the page itself, come before those.
constexpr WCHAR kGlassPage[] = LR"JS((function(){
var f=window.__whGlass;if(f){f();return ''}
var last='',names=[];
function grey(c){
 var r,g,b,a=1,m=/^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(c);
 if(m){r=parseInt(m[1],16);g=parseInt(m[2],16);b=parseInt(m[3],16)}
 else{m=/^rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*(?:,\s*([\d.]+)\s*)?\)$/.exec(c);if(!m)return null;r=+m[1];g=+m[2];b=+m[3];if(m[4]!==undefined)a=+m[4]}
 if(a<=0.7)return 'rgba(255,255,255,'+(a*0.5).toFixed(3)+')';
 var top=Math.max(r,g,b),v=a==1&&top>180?top:Math.round(0.3*r+0.59*g+0.11*b);
 return 'rgba('+v+','+v+','+v+','+a+')'}
function run(){
 var from=document.getElementById('accent-style');if(!from||from.textContent===last)return;
 last=from.textContent;
 var re=/(--accent\d+)\s*:\s*([^;}]+)/g,m,css=document.documentElement.style;
 off();
 while(m=re.exec(last)){var v=grey(m[2].trim());if(v){css.setProperty(m[1],v);names.push(m[1])}}}
function off(){for(var i=0;i<names.length;i++)document.documentElement.style.removeProperty(names[i]);names=[]}
var o=new MutationObserver(run);
o.observe(document.head,{childList:true,subtree:true,characterData:true});
window.__whGlass=run;
window.__whGlassOff=function(){o.disconnect();off();delete window.__whGlass;delete window.__whGlassOff};
run();return ''})())JS";
void RunInPage(wuxc::WebView const& page, PCWSTR script) {
    try {
        page.InvokeScriptAsync(L"eval", winrt::single_threaded_vector<winrt::hstring>({winrt::hstring(script)}));
    } catch (...) {
        Wh_Log(L"page: %08X", (unsigned)winrt::to_hresult());
    }
}
void Page(wuxc::WebView const& page) {
    bool known = false;
    for (auto& p : t_state->pages) known |= p.first == page;
    if (!known) t_state->pages.push_back({page, page.DOMContentLoaded([](wuxc::WebView const& p, auto&&) { if (!g_unloading) RunInPage(p, kGlassPage); })});
    RunInPage(page, kGlassPage);
}
// The search box: white layers with black text on them. The layers become clear and the text white.
struct Layer {
    wux::DependencyObject part{nullptr};
    wux::DependencyProperty property{nullptr};
    winrt::Windows::Foundation::IInspectable before{nullptr};
    wuxm::SolidColorBrush own{nullptr};
    int64_t watch;
};
struct SearchBox {
    std::vector<Layer> layers;
    std::vector<std::pair<wux::DependencyObject, std::pair<wux::DependencyProperty, int64_t>>> texts;
    wuxc::RichEditBox edit{nullptr};
    winrt::event_token typed;
    bool busy = false;
};
thread_local SearchBox* t_box;

void Clear(wux::DependencyObject const& part, wux::DependencyProperty const& property, Color color) {
    for (auto& l : t_box->layers)
        if (l.part == part) {
            if (part.GetValue(property).try_as<wuxm::Brush>() != l.own.as<wuxm::Brush>()) part.SetValue(property, l.own);
            return;
        }
    Layer l{part, property, part.ReadLocalValue(property), wuxm::SolidColorBrush(color), 0};
    part.SetValue(property, l.own);
    l.watch = part.RegisterPropertyChangedCallback(property, [](wux::DependencyObject const& o, wux::DependencyProperty const& p) {
        if (!t_box || t_box->busy || g_unloading) return;
        t_box->busy = true;  // setting it here must not call this again
        try {
            for (auto& l : t_box->layers) if (l.part == o) o.SetValue(p, l.own);
        } catch (...) {
        }
        t_box->busy = false;
    });
    t_box->layers.push_back(l);
}
bool Dark(Color c) { return c.A && std::max({c.R, c.G, c.B}) < 0x70; }
// Every state of the box takes the colour of its text from the same brush, so the brush itself is changed.
void Lighten(winrt::Windows::Foundation::IInspectable const& value) {
    auto brush = value ? value.try_as<wuxm::SolidColorBrush>() : nullptr;
    if (!brush) return;
    const Color c = brush.Color();
    if (!Dark(c)) return;
    bool known = false;
    for (auto& p : t_state->solid) known |= p.first == brush;
    if (!known) t_state->solid.push_back({brush, c});
    brush.Color({c.A, 255, 255, 255});
    Wh_Log(L"text is white now");
}
void Text(wux::DependencyObject const& part, wux::DependencyProperty const& property) {
    Lighten(part.GetValue(property));
    for (auto& t : t_box->texts) if (t.first == part) return;
    t_box->texts.push_back({part, {property, part.RegisterPropertyChangedCallback(property, [](wux::DependencyObject const& o, wux::DependencyProperty const& p) {
        if (!t_state || g_unloading) return;
        try {
            Lighten(o.GetValue(p));
        } catch (...) {
        }
    })}});
}
// Typed text can also have a colour of its own.
void Typed(winrt::Windows::Foundation::IInspectable const& sender, wux::RoutedEventArgs const&) {
    if (!t_box || t_box->busy || g_unloading) return;
    t_box->busy = true;
    try {
        auto document = sender.as<wuxc::RichEditBox>().Document();
        for (int at = 0, i = 0; i < 20; i++) {
            auto range = document.GetRange(at, at);
            range.MoveEnd(winrt::Windows::UI::Text::TextRangeUnit::CharacterFormat, 1);
            if (range.EndPosition() <= at) break;
            at = range.EndPosition();
            if (Dark(range.CharacterFormat().ForegroundColor())) range.CharacterFormat().ForegroundColor({255, 255, 255, 255});
        }
    } catch (...) {
    }
    t_box->busy = false;
}
void SearchBoxPart(wux::FrameworkElement const& e) {
    const auto name = e.Name();
    const Color clear{0, 255, 255, 255}, pane{26, 255, 255, 255};
    if (name == L"SticHost" || name == L"SpeechTextInputBorder") Clear(e, wuxc::Border::BackgroundProperty(), clear);
    else if (name == L"STICGrid") Clear(e, wuxc::Panel::BackgroundProperty(), clear);
    else if (name == L"SpeechTextInputGrid") Clear(e, wuxc::Panel::BackgroundProperty(), pane);
    else if (name == L"SearchTextBox" || name == L"PlaceholderTextContentPresenter" || name == L"ContentElement") {
        if (!e.try_as<wuxc::Control>()) return;
        Text(e, wuxc::Control::ForegroundProperty());
        if (auto edit = e.try_as<wuxc::RichEditBox>(); edit && !t_box->edit) t_box->edit = edit, t_box->typed = edit.TextChanged(Typed);
    } else if (name == L"SearchGlyph" && e.try_as<wuxc::TextBlock>()) Text(e, wuxc::TextBlock::ForegroundProperty());
}
void DetachBox() {
    if (!t_box) return;
    for (auto& l : t_box->layers) {
        l.part.UnregisterPropertyChangedCallback(l.property, l.watch);
        l.part.SetValue(l.property, l.before);
    }
    for (auto& t : t_box->texts) t.first.UnregisterPropertyChangedCallback(t.second.first, t.second.second);
    if (t_box->edit) t_box->edit.TextChanged(t_box->typed);
    delete t_box;
    t_box = nullptr;
}
// The outline of the search box turns to the accent colour while typing.
void Outline(wuxc::Border const& b) {
    for (auto const& any : {b.BorderBrush()}) {
        auto brush = any ? any.try_as<wuxm::SolidColorBrush>() : nullptr;
        if (!brush) continue;
        const Color c = brush.Color();
        if (!c.A || std::max({c.R, c.G, c.B}) - std::min({c.R, c.G, c.B}) < 40) continue;
        bool known = false;
        for (auto& p : t_state->solid) known |= p.first == brush;
        if (!known) t_state->solid.push_back({brush, c});
        brush.Color({c.A, 120, 120, 120});
    }
}
void WatchOutline(wuxc::Border const& b) {
    for (auto& p : t_state->outlines) if (p.first == b) return Outline(b);
    t_state->outlines.push_back({b, b.RegisterPropertyChangedCallback(wuxc::Border::BorderBrushProperty(), [](wux::DependencyObject const& o, auto&&) {
        if (!t_state || g_unloading) return;
        try {
            Outline(o.as<wuxc::Border>());
        } catch (...) {
        }
    })});
    Outline(b);
}
void Walk(wux::DependencyObject const& o, int depth) {
    if (!o || depth > 30) return;
    if (auto e = o.try_as<wux::FrameworkElement>()) {
        const bool side = e.Name() == L"BackgroundElement";
        if (t_box) SearchBoxPart(e);
        if (auto b = o.try_as<wuxc::Border>()) {
            Tint(b.Background(), side);
            if (e.Name() == L"SpeechTextInputBorder" || e.Name() == L"SpeechTextInputInnerBorder") WatchOutline(b);
        }
        else if (auto p = o.try_as<wuxc::Panel>()) Tint(p.Background(), side);
        else if (auto r = o.try_as<wux::Shapes::Shape>()) Tint(r.Fill(), side);
        else if (auto c = o.try_as<wuxc::Control>()) Tint(c.Background(), side);
    }
    if (auto page = o.try_as<wuxc::WebView>()) return Page(page);
    if (o.try_as<wuxc::ListViewBase>()) return;  // apps and tiles: hundreds of elements, no backgrounds of this kind
    for (int i = 0, n = wuxm::VisualTreeHelper::GetChildrenCount(o); i < n; i++) Walk(wuxm::VisualTreeHelper::GetChild(o, i), depth + 1);
}
void Apply() {
    if (!t_state || g_unloading) return;
    try {
        static const bool search = [] {
            WCHAR path[MAX_PATH];
            return GetModuleFileNameW(nullptr, path, MAX_PATH) && wcsstr(path, L"SearchApp.exe");
        }();
        if (search && !t_box) t_box = new SearchBox;
        Walk(t_state->window.Content(), 0);
    } catch (...) {
        Wh_Log(L"apply: %08X", (unsigned)winrt::to_hresult());
    }
}
std::atomic<bool> g_done;  // whether the last visit to a window did its work
void Attach() {
    if (t_state) { g_done = true; return; }
    try {
        auto window = wux::Window::Current();
        if (!window || !window.Content()) return;
        t_state = new State;
        t_state->window = window;
        t_state->visible = window.VisibilityChanged([](auto&&, winrt::Windows::UI::Core::VisibilityChangedEventArgs const& a) { if (a.Visible()) Apply(); });
        t_state->active = window.Activated([](auto&&, auto&&) { Apply(); });
        t_state->closed = window.Closed([](auto&&, auto&&) { t_state = nullptr; });
        g_done = true;
        Wh_Log(L"attached");
        Apply();
    } catch (...) {
        Wh_Log(L"attach: %08X", (unsigned)winrt::to_hresult());
    }
}
void Detach() {
    if (t_state) {
        try {
            t_state->window.VisibilityChanged(t_state->visible);
            t_state->window.Activated(t_state->active);
            t_state->window.Closed(t_state->closed);
            DetachBox();
            for (auto& p : t_state->outlines) p.first.UnregisterPropertyChangedCallback(wuxc::Border::BorderBrushProperty(), p.second);
            for (auto& p : t_state->pages) {
                p.first.DOMContentLoaded(p.second);
                RunInPage(p.first, L"window.__whGlassOff&&window.__whGlassOff();''");
            }
            for (auto& p : t_state->solid) p.first.Color(p.second);
            for (auto& c : t_state->changed) {
                c.brush.TintColor(c.tint);
                c.brush.FallbackColor(c.fallback);
                c.brush.TintOpacity(c.opacity);
                c.brush.TintLuminosityOpacity(c.luminosity);
            }
        } catch (...) {
            Wh_Log(L"detach: %08X", (unsigned)winrt::to_hresult());
        }
        delete t_state;
        t_state = nullptr;
    }
    g_done = true;
}

// Runs `f` on the thread of `h`.
using Proc = void (*)();
void RunInWindow(HWND h, Proc f) {
    static const UINT msg = RegisterWindowMessageW(L"Windhawk_Run_" WH_MOD_ID);
    DWORD thread = GetWindowThreadProcessId(h, nullptr);
    if (!thread) return;
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, [](int code, WPARAM w, LPARAM l) -> LRESULT {
        auto* m = (const CWPSTRUCT*)l;
        if (code == HC_ACTION && m->message == msg) ((Proc)m->lParam)();
        return CallNextHookEx(nullptr, code, w, l);
    }, nullptr, thread);
    if (!hook) return;
    DWORD_PTR r;
    SendMessageTimeoutW(h, msg, 0, (LPARAM)f, SMTO_ABORTIFHUNG, 5000, &r);
    UnhookWindowsHookEx(hook);
}
bool IsCoreWindow(HWND h) {
    WCHAR c[40];
    return GetClassNameW(h, c, 40) && !_wcsicmp(c, L"Windows.UI.Core.CoreWindow");
}
std::vector<HWND> FindWindows() {
    std::vector<HWND> r;
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"Windows.UI.Core.CoreWindow", nullptr));) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) r.push_back(h);
        if (r.size() > 200) break;
    }
    return r;
}
std::mutex g_mutex;
std::vector<HWND> g_attached;

// A new window tells the waiting thread below; nothing runs in between.
using CreateInBand_t = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID, DWORD);
using CreateInBandEx_t = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID, DWORD, DWORD);
CreateInBand_t CreateInBand_Orig;
CreateInBandEx_t CreateInBandEx_Orig;
HWND Created(HWND h) {
    if (h && IsCoreWindow(h)) SetEvent(g_newWindow);
    return h;
}
HWND WINAPI CreateInBand_Hook(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID v, DWORD band) {
    return Created(CreateInBand_Orig(ex, c, n, st, x, y, w, h, p, m, i, v, band));
}
HWND WINAPI CreateInBandEx_Hook(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID v, DWORD band, DWORD type) {
    return Created(CreateInBandEx_Orig(ex, c, n, st, x, y, w, h, p, m, i, v, band, type));
}
DWORD WINAPI Starter(LPVOID) {
    while (!g_unloading) {
        // a new window takes a moment to get its content
        for (int i = 0; i < 480 && !g_unloading; i++) {
            bool missing = false;
            const auto windows = FindWindows();
            {
                std::lock_guard lock(g_mutex);
                std::erase_if(g_attached, [&](HWND h) { return std::find(windows.begin(), windows.end(), h) == windows.end(); });
            }
            for (HWND h : windows) {
                {
                    std::lock_guard lock(g_mutex);
                    if (std::find(g_attached.begin(), g_attached.end(), h) != g_attached.end()) continue;
                }
                g_done = false;
                RunInWindow(h, Attach);
                if (g_done) {
                    std::lock_guard lock(g_mutex);
                    g_attached.push_back(h);
                } else missing = true;
            }
            if (!missing && !windows.empty()) break;
            Sleep(i < 40 ? 50 : 250);
        }
        if (!g_unloading) WaitForSingleObject(g_newWindow, INFINITE);
    }
    return 0;
}

void LoadSettings() {
    int d = Wh_GetIntSetting(L"darkness");
    g_darkness = d < 1 || d > 100 ? 35 : d;  // right after compiling, settings are still blank
}
BOOL Wh_ModInit() {
    LoadSettings();
    g_newWindow = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HMODULE user = GetModuleHandleW(L"user32.dll");
    if (auto f = (CreateInBand_t)GetProcAddress(user, "CreateWindowInBand")) WindhawkUtils::SetFunctionHook(f, CreateInBand_Hook, &CreateInBand_Orig);
    if (auto f = (CreateInBandEx_t)GetProcAddress(user, "CreateWindowInBandEx")) WindhawkUtils::SetFunctionHook(f, CreateInBandEx_Hook, &CreateInBandEx_Orig);
    return TRUE;
}
void Wh_ModAfterInit() { g_starter = CreateThread(nullptr, 0, Starter, nullptr, 0, nullptr); }
void Wh_ModSettingsChanged() {
    LoadSettings();
    for (HWND h : FindWindows()) RunInWindow(h, Apply);
}
void Wh_ModUninit() {
    g_unloading = true;
    SetEvent(g_newWindow);
    if (g_starter) WaitForSingleObject(g_starter, INFINITE), CloseHandle(g_starter);
    bool stuck = false;
    for (HWND h : g_attached) {
        g_done = false;
        RunInWindow(h, Detach);
        if (!g_done && IsWindow(h)) stuck = true;
    }
    if (stuck) {
        // a window did not answer and may still call us: keep the code in memory
        HMODULE self;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&Detach, &self);
    }
    CloseHandle(g_newWindow);
}
