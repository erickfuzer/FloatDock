// FloatDock TAP: loaded into explorer.exe through XAML Diagnostics
// (InitializeXamlDiagnosticsEx). It turns the Windows 11 taskbar into a
// floating dock: the background is hidden, the apps and the system tray are
// grouped in the center, and a blurred rounded island is drawn behind them.
//
// Everything is event driven (visual tree callbacks + LayoutUpdated); no
// polling. If an expected element is missing (new Windows build), the bar is
// left untouched.
#include <windows.h>
#include <dwmapi.h>
#include <unknwn.h>
#include <ocidl.h>
#include <xamlOM.h>
#undef GetCurrentTime  // clashes with Storyboard::GetCurrentTime

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace wf = winrt::Windows::Foundation;
namespace wux = winrt::Windows::UI::Xaml;
namespace wuc = winrt::Windows::UI::Composition;
using winrt::Windows::Foundation::Numerics::float2;

// {7C1E3D52-9A4B-4F0E-8D21-5B6F2A9C4E17}
static constexpr GUID CLSID_FloatDockTap = {0x7c1e3d52, 0x9a4b, 0x4f0e, {0x8d, 0x21, 0x5b, 0x6f, 0x2a, 0x9c, 0x4e, 0x17}};
static constexpr wchar_t kOffEvent[] = L"Local\\FloatDock.Off";

static HMODULE g_module;
static std::atomic<bool> g_active{false};

// ---------------------------------------------------------------- utilities

static std::wstring ModuleDir() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_module, path, MAX_PATH);
    std::wstring s(path);
    return s.substr(0, s.find_last_of(L'\\') + 1);
}

static void Log(const std::wstring& line) {
    static std::mutex m;
    std::lock_guard lock(m);
    FILE* f = nullptr;
    if (_wfopen_s(&f, (ModuleDir() + L"floatdock.log").c_str(), L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fwprintf(f, L"%02d:%02d:%02d [%lu] %s\n", t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(), line.c_str());
        fclose(f);
    }
}

struct Config {
    uint32_t tint = 0x99181818;    // AARRGGBB over the blur
    uint32_t border = 0x26FFFFFF;  // AARRGGBB, 1px outline (00 = none)
    float radius = 14;             // island corner radius
    float marginY = 2;             // gap between island and bar top/bottom
    float padX = 14;               // island padding left/right of the icons
    uint32_t divider = 0x59FFFFFF; // AARRGGBB, 1px line between apps and tray (00 = none)
    float gap = 48;                // space between apps and tray (also where apps can be dropped)
    bool blur = true;              // false = tint only (no backdrop blur)
    bool moveTray = true;          // false = keep the tray at the right
};

static Config LoadConfig() {
    Config c;
    std::wstring ini = ModuleDir() + L"floatdock.ini";
    auto str = [&](const wchar_t* key, const wchar_t* def) {
        wchar_t buf[64];
        GetPrivateProfileStringW(L"dock", key, def, buf, 64, ini.c_str());
        return std::wstring(buf);
    };
    auto hex = [&](const wchar_t* key, uint32_t def) {
        std::wstring v = str(key, L"");
        if (v.empty()) return def;
        if (v[0] == L'#') v.erase(0, 1);
        return static_cast<uint32_t>(wcstoul(v.c_str(), nullptr, 16));
    };
    auto num = [&](const wchar_t* key, float def) {
        std::wstring v = str(key, L"");
        return v.empty() ? def : static_cast<float>(_wtof(v.c_str()));
    };
    c.tint = hex(L"TintColor", c.tint);
    c.border = hex(L"BorderColor", c.border);
    c.divider = hex(L"DividerColor", c.divider);
    c.radius = num(L"CornerRadius", c.radius);
    c.marginY = num(L"MarginY", c.marginY);
    c.padX = num(L"PaddingX", c.padX);
    c.gap = num(L"Gap", c.gap);
    c.blur = num(L"Blur", 1) != 0;
    c.moveTray = num(L"MoveTray", 1) != 0;
    return c;
}

static winrt::Windows::UI::Color ToColor(uint32_t argb) {
    return {static_cast<uint8_t>(argb >> 24), static_cast<uint8_t>(argb >> 16), static_cast<uint8_t>(argb >> 8),
            static_cast<uint8_t>(argb)};
}

static wux::FrameworkElement FindByName(wux::DependencyObject const& root, std::wstring_view name, int depth = 0) {
    if (!root || depth > 12) return nullptr;
    int n = wux::Media::VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < n; i++) {
        auto child = wux::Media::VisualTreeHelper::GetChild(root, i);
        if (auto fe = child.try_as<wux::FrameworkElement>(); fe && fe.Name() == name) return fe;
        if (auto r = FindByName(child, name, depth + 1)) return r;
    }
    return nullptr;
}

static wux::FrameworkElement FindSiblingByClass(wux::DependencyObject const& el, std::wstring_view cls) {
    auto parent = wux::Media::VisualTreeHelper::GetParent(el);
    if (!parent) return nullptr;
    int n = wux::Media::VisualTreeHelper::GetChildrenCount(parent);
    for (int i = 0; i < n; i++) {
        auto c = wux::Media::VisualTreeHelper::GetChild(parent, i);
        if (winrt::get_class_name(c) == cls) return c.try_as<wux::FrameworkElement>();
    }
    return nullptr;
}

static wux::FrameworkElement FindByClass(wux::DependencyObject const& root, std::wstring_view cls, int maxDepth) {
    if (!root || maxDepth <= 0) return nullptr;
    int n = wux::Media::VisualTreeHelper::GetChildrenCount(root);
    for (int i = 0; i < n; i++) {
        auto child = wux::Media::VisualTreeHelper::GetChild(root, i);
        if (winrt::get_class_name(child) == cls) return child.try_as<wux::FrameworkElement>();
        if (auto r = FindByClass(child, cls, maxDepth - 1)) return r;
    }
    return nullptr;
}

static float OffsetX(wux::UIElement const& el, wux::UIElement const& relativeTo) {
    return el.TransformToVisual(relativeTo).TransformPoint({0, 0}).X;
}

// ---------------------------------------------------------------- window attributes
//
// The island's blur is a HostBackdropBrush, which needs the taskbar window to
// opt in (DWMWA_USE_HOSTBACKDROPBRUSH) and to have a fully transparent accent,
// otherwise the rest of the bar is painted. Taskbar.dll sets the accent itself
// (Start menu, theme changes...), so its import of SetWindowCompositionAttribute
// is redirected in memory to keep ours while the dock is on.

struct AccentPolicy { int state, flags; uint32_t color; int anim; };
struct WcaData { DWORD attr; void* data; SIZE_T size; };
using PFN_SWCA = BOOL(WINAPI*)(HWND, WcaData*);
static constexpr int WCA_ACCENT_POLICY = 19;
static constexpr DWORD DWMWA_USE_HOSTBACKDROPBRUSH_ = 17;

static PFN_SWCA g_swca;              // real user32 function
static void** g_swcaSlot;            // patched IAT slot in Taskbar.dll
static std::atomic<bool> g_dockOn{false};
static std::mutex g_accentLock;
static std::vector<std::pair<HWND, AccentPolicy>> g_origAccent;  // last policy explorer asked for

static bool IsTaskbarWindow(HWND h) {
    wchar_t cls[64];
    if (!GetClassNameW(h, cls, 64)) return false;
    return !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
}

static void ApplyDockAccent(HWND h) {
    if (!g_swca) return;
    // Order matters: enabling the host backdrop after the accent makes the bar opaque again.
    BOOL on = TRUE;
    HRESULT hr = DwmSetWindowAttribute(h, DWMWA_USE_HOSTBACKDROPBRUSH_, &on, sizeof(on));
    AccentPolicy p{2 /*ACCENT_ENABLE_TRANSPARENTGRADIENT*/, 2 /*use color*/, 0 /*AABBGGRR*/, 0};
    WcaData d{WCA_ACCENT_POLICY, &p, sizeof(p)};
    BOOL ok = g_swca(h, &d);
    static std::atomic<int> logged{0};
    if (logged++ < 4) Log(L"accent applied: dwm=0x" + std::to_wstring(static_cast<unsigned>(hr)) + L" swca=" + std::to_wstring(ok));
}

static BOOL WINAPI SwcaHook(HWND h, WcaData* d) {
    if (d && d->attr == WCA_ACCENT_POLICY && d->data && d->size >= sizeof(AccentPolicy) && IsTaskbarWindow(h)) {
        {
            std::lock_guard lock(g_accentLock);
            auto p = *static_cast<AccentPolicy*>(d->data);
            bool found = false;
            for (auto& e : g_origAccent) if (e.first == h) { e.second = p; found = true; }
            if (!found) g_origAccent.push_back({h, p});
        }
        if (g_dockOn) {
            ApplyDockAccent(h);
            return TRUE;
        }
    }
    return g_swca(h, d);
}

static void** FindImport(HMODULE mod, const char* func) {
    auto base = reinterpret_cast<BYTE*>(mod);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; imp++) {
        if (!imp->OriginalFirstThunk) continue;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (!strcmp(byName->Name, func)) return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}

static void InstallAccentHook() {
    if (g_swcaSlot) return;
    g_swca = reinterpret_cast<PFN_SWCA>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    HMODULE taskbar = GetModuleHandleW(L"Taskbar.dll");
    if (!g_swca || !taskbar) return;
    void** slot = FindImport(taskbar, "SetWindowCompositionAttribute");
    if (!slot) { Log(L"accent hook: import not found"); return; }
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
    *slot = reinterpret_cast<void*>(&SwcaHook);  // stays in place; passes through while the dock is off
    VirtualProtect(slot, sizeof(void*), old, &old);
    g_swcaSlot = slot;
    Log(L"accent hook installed");
}

static BOOL CALLBACK ForEachTaskbar(HWND h, LPARAM fn) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsTaskbarWindow(h)) reinterpret_cast<void (*)(HWND)>(fn)(h);
    return TRUE;
}

static void DockWindowsOn() {
    g_dockOn = true;
    EnumWindows(ForEachTaskbar, reinterpret_cast<LPARAM>(&ApplyDockAccent));
}

static void DockWindowsOff() {
    g_dockOn = false;
    std::lock_guard lock(g_accentLock);
    for (auto& [h, p] : g_origAccent) {  // give explorer back what it last asked for
        WcaData d{WCA_ACCENT_POLICY, &p, sizeof(p)};
        if (IsWindow(h) && g_swca) g_swca(h, &d);
    }
}

// ---------------------------------------------------------------- one taskbar

struct Bar {
    InstanceHandle handle = 0;
    Config cfg;
    wux::FrameworkElement frame{nullptr}, bg{nullptr}, repeater{nullptr}, tray{nullptr}, showDesktop{nullptr};
    wuc::Visual trayHost{nullptr};  // 26H2+: extension element that hosts the tray in the repeater
    wux::Shapes::Shape fill{nullptr}, stroke{nullptr}, edge{nullptr};

    // originals, restored on revert
    wux::Media::Brush origFill{nullptr};
    double origStrokeOpacity = 1, origEdgeOpacity = 1;
    wux::Media::Transform origAppsRT{nullptr}, origTrayRT{nullptr}, origDeskRT{nullptr};
    double origDeskOpacity = 1;
    wuc::Visual origHostPFT{nullptr};

    wux::Media::SolidColorBrush clear{nullptr};
    wux::Media::TranslateTransform appsTx{nullptr}, trayTx{nullptr}, deskTx{nullptr};
    wuc::ContainerVisual island{nullptr};
    wuc::SpriteVisual divider{nullptr};
    wuc::CompositionRoundedRectangleGeometry clipGeo{nullptr}, borderGeo{nullptr};

    winrt::event_token layoutToken{};
    bool ready = false, reverted = false;
    bool trayInRepeater = false;  // 26H2+: the tray is an item of the repeater and moves along with the apps
    float last[4] = {-1, -1, -1, -1};

    bool Setup() {
        bg = FindByName(frame, L"BackgroundControl");
        repeater = FindByName(frame, L"TaskbarFrameRepeater");
        if (!bg || !repeater) return false;
        fill = FindByName(bg, L"BackgroundFill").try_as<wux::Shapes::Shape>();
        stroke = FindByName(bg, L"BackgroundStroke").try_as<wux::Shapes::Shape>();
        edge = FindByName(frame, L"ScreenEdgeStroke").try_as<wux::Shapes::Shape>();
        if (!fill) return false;

        clear = wux::Media::SolidColorBrush(winrt::Windows::UI::Colors::Transparent());
        origFill = fill.Fill();
        if (stroke) origStrokeOpacity = stroke.Opacity();
        if (edge) origEdgeOpacity = edge.Opacity();
        HideBackground();

        appsTx = wux::Media::TranslateTransform();
        origAppsRT = repeater.RenderTransform();
        repeater.RenderTransform(appsTx);

        // Island: host-backdrop blur + tint + 1px outline, clipped to a rounded rect.
        auto comp = wux::Hosting::ElementCompositionPreview::GetElementVisual(bg).Compositor();
        island = comp.CreateContainerVisual();
        clipGeo = comp.CreateRoundedRectangleGeometry();
        clipGeo.CornerRadius({cfg.radius, cfg.radius});
        island.Clip(comp.CreateGeometricClip(clipGeo));
        if (cfg.blur) {
            auto blur = comp.CreateSpriteVisual();
            blur.RelativeSizeAdjustment({1, 1});
            blur.Brush(comp.CreateHostBackdropBrush());
            island.Children().InsertAtTop(blur);
        }
        auto tint = comp.CreateSpriteVisual();
        tint.RelativeSizeAdjustment({1, 1});
        tint.Brush(comp.CreateColorBrush(ToColor(cfg.tint)));
        island.Children().InsertAtTop(tint);
        if (cfg.border >> 24) {
            auto shapes = comp.CreateShapeVisual();
            shapes.RelativeSizeAdjustment({1, 1});
            borderGeo = comp.CreateRoundedRectangleGeometry();
            borderGeo.CornerRadius({cfg.radius - 0.5f, cfg.radius - 0.5f});
            borderGeo.Offset({0.5f, 0.5f});
            auto shape = comp.CreateSpriteShape(borderGeo);
            shape.StrokeBrush(comp.CreateColorBrush(ToColor(cfg.border)));
            shape.StrokeThickness(1);
            shapes.Shapes().Append(shape);
            island.Children().InsertAtTop(shapes);
        }
        if (cfg.moveTray && (cfg.divider >> 24)) {
            divider = comp.CreateSpriteVisual();
            divider.Brush(comp.CreateColorBrush(ToColor(cfg.divider)));
            island.Children().InsertAtTop(divider);
        }
        island.IsVisible(false);
        wux::Hosting::ElementCompositionPreview::SetElementChildVisual(bg, island);

        InstallAccentHook();
        DockWindowsOn();  // also covers secondary taskbars created later
        ready = true;
        Log(L"bar ready");
        return true;
    }

    // Up to 25H2 the tray is a sibling of the frame; since 26H2 it is hosted by an
    // extension element inside the repeater. It may also show up after the apps, or
    // be rebuilt later, so this runs on every update and only acts on a change.
    void TrackTray(wux::FrameworkElement const& hosted, wux::FrameworkElement const& host) {
        wux::FrameworkElement found = hosted;
        if (!found && cfg.moveTray) found = FindSiblingByClass(frame, L"SystemTray.SystemTrayFrame");
        if (found == tray) {
            ReleaseHost();  // cheap; explorer may set it again
            return;
        }
        DetachTray();
        if (!found) return;
        tray = found;
        trayInRepeater = hosted != nullptr;
        trayTx = wux::Media::TranslateTransform();
        origTrayRT = tray.RenderTransform();
        tray.RenderTransform(trayTx);
        if (trayInRepeater) {
            trayHost = wux::Hosting::ElementCompositionPreview::GetElementVisual(host);
            origHostPFT = trayHost.ParentForTransform();
            ReleaseHost();
        }
        last[0] = -1e9f;  // force a new layout pass
        Log(trayInRepeater ? L"tray found (inside the apps list)" : L"tray found (next to the apps)");
    }

    // Explorer pins the host's drawing to the whole bar (ParentForTransform), so it would
    // ignore the move of the repeater and be drawn away from where it takes clicks.
    void ReleaseHost() {
        if (trayHost && trayHost.ParentForTransform()) trayHost.ParentForTransform(nullptr);
    }

    void DetachTray() {
        // Cleared first: explorer may have destroyed the elements, and then restoring them throws.
        auto host = std::exchange(trayHost, nullptr);
        auto hostPFT = std::exchange(origHostPFT, nullptr);
        auto desk = std::exchange(showDesktop, nullptr);
        auto old = std::exchange(tray, nullptr);
        deskTx = nullptr;
        trayTx = nullptr;
        trayInRepeater = false;
        try {
            if (host) host.ParentForTransform(hostPFT);
            if (desk) {
                desk.RenderTransform(origDeskRT);
                desk.Opacity(origDeskOpacity);
            }
            if (old) old.RenderTransform(origTrayRT);
        } catch (...) {
        }
    }

    // "Show desktop" stays in the screen corner: invisible, still clickable.
    void TrackShowDesktop() {
        if (!tray || !cfg.moveTray || showDesktop) return;
        showDesktop = FindByName(tray, L"ShowDesktopStack");
        if (!showDesktop) return;
        deskTx = wux::Media::TranslateTransform();
        origDeskRT = showDesktop.RenderTransform();
        origDeskOpacity = showDesktop.Opacity();
        showDesktop.RenderTransform(deskTx);
        showDesktop.Opacity(0.01);  // not 0, so it surely keeps taking clicks
        last[0] = -1e9f;
    }

    void HideBackground() {
        if (fill && fill.Fill() != clear) fill.Fill(clear);
        if (stroke && stroke.Opacity() != 0) stroke.Opacity(0);
        if (edge && edge.Opacity() != 0) edge.Opacity(0);
    }

    void Update() {
        HideBackground();  // cheap; re-applies if explorer reset it (theme change)

        // Visible app buttons, relative to the repeater (recycled items sit at negative coords).
        float rw = static_cast<float>(repeater.ActualWidth());
        float minX = 1e9f, maxX = -1e9f;
        wux::FrameworkElement hostedTray{nullptr}, trayHostEl{nullptr};
        int n = wux::Media::VisualTreeHelper::GetChildrenCount(repeater);
        for (int i = 0; i < n; i++) {
            auto c = wux::Media::VisualTreeHelper::GetChild(repeater, i).try_as<wux::FrameworkElement>();
            if (!c || c.Visibility() == wux::Visibility::Collapsed || c.ActualWidth() <= 0) continue;
            float x = OffsetX(c, repeater);
            if (x < 0 || x >= rw) continue;
            if (winrt::get_class_name(c) == L"Taskbar.TaskbarExtensionElement") {  // not an app
                if (!hostedTray && (hostedTray = FindByClass(c, L"SystemTray.SystemTrayFrame", 4))) trayHostEl = c;
                continue;
            }
            minX = (std::min)(minX, x);
            maxX = (std::max)(maxX, x + static_cast<float>(c.ActualWidth()));
        }
        TrackTray(hostedTray, trayHostEl);
        TrackShowDesktop();
        if (maxX <= minX) return;

        float barW = static_cast<float>(bg.ActualWidth()), barH = static_cast<float>(bg.ActualHeight());
        float appsLeft = OffsetX(repeater, bg) - static_cast<float>(appsTx.X()) + minX;
        float appsW = maxX - minX;
        float trayW = 0, trayLeft = 0;
        if (cfg.moveTray && tray && tray.Visibility() == wux::Visibility::Visible && tray.ActualWidth() > 0) {
            trayW = static_cast<float>(tray.ActualWidth());
            trayLeft = OffsetX(tray, bg) - static_cast<float>(trayTx.X());
            if (trayInRepeater) trayLeft -= static_cast<float>(appsTx.X());
            if (showDesktop) trayW -= static_cast<float>(showDesktop.ActualWidth());  // not part of the island
        }

        float groupW = appsW + (trayW > 0 ? cfg.gap + trayW : 0);
        float groupLeft = std::round((barW - groupW) / 2);
        float appsDx = groupLeft - appsLeft;
        float trayDx = trayW > 0 ? groupLeft + appsW + cfg.gap - trayLeft : 0;

        float cur[4] = {appsDx, trayDx, groupW, barW + barH * 10000};
        bool same = true;
        for (int i = 0; i < 4; i++) same &= std::fabs(cur[i] - last[i]) < 0.5f;
        if (same) return;
        memcpy(last, cur, sizeof(last));

        appsTx.X(appsDx);
        if (trayTx) trayTx.X(trayInRepeater ? trayDx - appsDx : trayDx);
        if (deskTx) deskTx.X(-trayDx);  // cancels the tray's move

        float2 size{groupW + 2 * cfg.padX, barH - 2 * cfg.marginY};
        island.Offset({groupLeft - cfg.padX, cfg.marginY, 0});
        island.Size(size);
        clipGeo.Size(size);
        if (borderGeo) borderGeo.Size({size.x - 1, size.y - 1});
        if (divider) {
            float h = (std::max)(0.0f, size.y - 16);
            divider.Size({1, h});
            divider.Offset({std::floor(cfg.padX + appsW + cfg.gap / 2), (size.y - h) / 2, 0});
            divider.IsVisible(trayW > 0);
        }
        island.IsVisible(true);
    }

    void Revert() {
        if (reverted) return;
        reverted = true;
        try {
            if (frame && layoutToken.value) frame.LayoutUpdated(layoutToken);
            if (!ready) return;
            if (fill) fill.Fill(origFill);
            if (stroke) stroke.Opacity(origStrokeOpacity);
            if (edge) edge.Opacity(origEdgeOpacity);
            repeater.RenderTransform(origAppsRT);
            DetachTray();
            wux::Hosting::ElementCompositionPreview::SetElementChildVisual(bg, nullptr);
        } catch (...) {
        }
    }
};

// ---------------------------------------------------------------- TAP object

struct Tap : winrt::implements<Tap, IObjectWithSite, IVisualTreeServiceCallback2> {
    winrt::com_ptr<IXamlDiagnostics> m_diag;
    std::vector<std::shared_ptr<Bar>> m_bars;
    winrt::Windows::System::DispatcherQueue m_queue{nullptr};
    std::atomic<bool> m_off{false};
    Config m_cfg;

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override {
        try {
            m_diag = nullptr;
            if (!site) return S_OK;
            if (g_active.exchange(true)) return S_OK;  // an instance is already running here
            winrt::check_hresult(site->QueryInterface(IID_PPV_ARGS(m_diag.put())));
            m_cfg = LoadConfig();
            Log(L"attached");
            // Advising from SetSite's thread can deadlock; do it from a worker.
            std::thread([self = get_strong()] {
                try {
                    winrt::init_apartment(winrt::apartment_type::multi_threaded);
                    winrt::com_ptr<IVisualTreeService3> vts;
                    winrt::check_hresult(self->m_diag->QueryInterface(IID_PPV_ARGS(vts.put())));
                    winrt::check_hresult(vts->AdviseVisualTreeChange(self.get()));
                } catch (...) {
                    Log(L"advise failed " + std::to_wstring(winrt::to_hresult()));
                }
            }).detach();
            // Kill switch: floatdock.exe --off signals this event.
            std::thread([self = get_strong()] {
                HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, kOffEvent);
                if (!ev) return;
                WaitForSingleObject(ev, INFINITE);
                CloseHandle(ev);
                self->m_off = true;
                if (self->m_queue) self->m_queue.TryEnqueue([self] { self->RevertAll(); });
            }).detach();
            return S_OK;
        } catch (...) {
            return winrt::to_hresult();
        }
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID riid, void** ppv) noexcept override {
        if (!m_diag) { *ppv = nullptr; return E_FAIL; }
        return m_diag->QueryInterface(riid, ppv);
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement el, VisualMutationType mt) noexcept override {
        try {
            if (m_off || !el.Type || wcscmp(el.Type, L"Taskbar.TaskbarFrame") != 0) return S_OK;
            if (mt == Remove) {
                for (auto it = m_bars.begin(); it != m_bars.end(); ++it)
                    if ((*it)->handle == el.Handle) { (*it)->Revert(); m_bars.erase(it); break; }
                return S_OK;
            }
            wf::IInspectable insp;
            if (FAILED(m_diag->GetIInspectableFromHandle(el.Handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(insp)))))
                return S_OK;
            auto frame = insp.try_as<wux::FrameworkElement>();
            if (!frame) return S_OK;
            if (!m_queue) m_queue = winrt::Windows::System::DispatcherQueue::GetForCurrentThread();

            auto bar = std::make_shared<Bar>();
            bar->handle = el.Handle;
            bar->cfg = m_cfg;
            bar->frame = frame;
            std::weak_ptr<Bar> weak = bar;
            // Children are not there yet; LayoutUpdated finishes setup and keeps the dock in place.
            bar->layoutToken = frame.LayoutUpdated([weak](auto&&, auto&&) {
                auto b = weak.lock();
                if (!b || b->reverted) return;
                try {
                    if (!b->ready && !b->Setup()) return;
                    b->Update();
                } catch (...) {
                }
            });
            m_bars.push_back(bar);
            frame.InvalidateArrange();
        } catch (...) {
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override { return S_OK; }

    void RevertAll() {
        for (auto& b : m_bars) b->Revert();
        m_bars.clear();
        DockWindowsOff();
        g_active = false;  // allow a fresh injection to take over
        Log(L"reverted");
    }
};

struct TapFactory : winrt::implements<TapFactory, IClassFactory> {
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID riid, void** ppv) noexcept override {
        *ppv = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        try {
            auto tap = winrt::make_self<Tap>();
            return static_cast<IObjectWithSite*>(tap.get())->QueryInterface(riid, ppv);
        } catch (...) {
            return winrt::to_hresult();
        }
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv) {
    *ppv = nullptr;
    if (clsid != CLSID_FloatDockTap) return CLASS_E_CLASSNOTAVAILABLE;
    try {
        auto f = winrt::make_self<TapFactory>();
        return static_cast<IClassFactory*>(f.get())->QueryInterface(riid, ppv);
    } catch (...) {
        return winrt::to_hresult();
    }
}

STDAPI DllCanUnloadNow() { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = h;
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}
