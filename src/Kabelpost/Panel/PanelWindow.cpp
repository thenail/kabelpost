#include "pch.h"
#include "Panel/PanelWindow.h"

#include <UIAutomationCoreApi.h>
#include <windowsx.h>

#include "CommandLine.h"
#include "Logos.h"
#include "Trace.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")

namespace Kabelpost::Panel
{
    namespace
    {
        constexpr wchar_t ClassName[] = L"Kabelpost.Panel";
        constexpr wchar_t TipClassName[] = L"Kabelpost.PanelTip";

        constexpr UINT WM_PANEL_FRAME = WM_APP + 7;
        constexpr UINT WM_PANEL_LOGO = WM_APP + 8;
        constexpr UINT WM_PANEL_INVOKE = WM_APP + 9; // PanelAccess posts it
        constexpr UINT_PTR TipTimer = 1;

        /// Gap between the panel and the taskbar / screen edges, in DIPs.
        constexpr double Gap = 12;

        /// Quick Settings decelerates hard into place, and drops back faster.
        constexpr double OpenMs = 300;
        constexpr double CloseMs = 180;

        /// Must exceed the close so the whole close is covered, while staying
        /// short enough that a deliberate reopen still feels immediate.
        constexpr double ToggleGuardMs = 250;

        double QuinticOut(double t)
        {
            double u = 1 - t;
            return 1 - u * u * u * u * u;
        }
        double CubicIn(double t) { return t * t * t; }

        double NowMs() { return Trace::NowMs(); }

        /// The shell's own answer, used only when the work area cannot say -
        /// an auto-hiding taskbar reserves none. Checked for having been
        /// filled in: on Windows 11 this call reports success and writes
        /// nothing, and a zeroed uEdge reads as "left".
        std::optional<Core::ScreenEdge> AskShellForEdge()
        {
            APPBARDATA data{ sizeof(data) };
            if (!SHAppBarMessage(ABM_GETTASKBARPOS, &data)) return std::nullopt;
            if (data.rc.right <= data.rc.left || data.rc.bottom <= data.rc.top) return std::nullopt;
            switch (data.uEdge)
            {
            case ABE_LEFT: return Core::ScreenEdge::Left;
            case ABE_TOP: return Core::ScreenEdge::Top;
            case ABE_RIGHT: return Core::ScreenEdge::Right;
            default: return Core::ScreenEdge::Bottom;
            }
        }

        void SetCloaked(HWND hwnd, bool cloaked)
        {
            BOOL value = cloaked;
            DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &value, sizeof(value));
        }

        /// The frame DWM draws round a window: its light one, a bright
        /// outline round a dark window. On a window without a caption the
        /// dark mode flag alone does not change it, so in dark the colour is
        /// given outright: Fluent's SurfaceStrokeColorDefault (#757575 at
        /// 40%) over the dark page colour #202020, as DWM takes only an
        /// opaque colour. Light keeps DWM's own.
        void PaintBorder(HWND hwnd, Theme const& theme)
        {
            BOOL dark = theme.Dark && !theme.HighContrast;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
            COLORREF border = dark ? RGB(0x42, 0x42, 0x42) : DWMWA_COLOR_DEFAULT;
            DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
        }

        void RegisterClasses(WNDPROC panel, WNDPROC tip)
        {
            static bool registered = false;
            if (registered) return;
            registered = true;
            WNDCLASSEXW wc{ sizeof(wc) };
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpfnWndProc = panel;
            wc.lpszClassName = ClassName;
            RegisterClassExW(&wc);
            wc.lpfnWndProc = tip;
            wc.lpszClassName = TipClassName;
            RegisterClassExW(&wc);
        }
    }

    Window::Window(Actions actions) : m_actions(std::move(actions))
    {
        m_pinned = CommandLine::Has(L"--pin");

        winrt::check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.put()));
        winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                 reinterpret_cast<IUnknown**>(m_dwrite.put())));
        m_view = std::make_unique<View>(m_d2d.get(), m_dwrite.get());
        m_view->NeedLogo = [this](std::string const& domain) { LookUpLogo(domain); };
        m_theme = CurrentTheme();
        m_view->SetTheme(m_theme);

        RegisterClasses(&Window::Proc, &Window::TipProc);

        // A borderless, always-on-top panel that stays out of the taskbar and
        // Alt+Tab, like Quick Settings. It has a dialog frame only for DWM's
        // sake - its shadow, its border, its backdrop - and claims the whole
        // window as client area (WM_NCCALCSIZE), so the frame itself is
        // nowhere to be seen.
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, ClassName, L"Kabelpost", WS_POPUP | WS_DLGFRAME, 0, 0, 0, 0,
                        nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!m_hwnd) winrt::throw_last_error();
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

        // Rounded as Windows 11 rounds its flyouts, and on the acrylic
        // Windows' own flyouts have: the whole window is "frame", so DWM
        // puts its backdrop under all of it, and what is drawn on it with
        // some transparency lets it show.
        DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        MARGINS whole{ -1, -1, -1, -1 };
        DwmExtendFrameIntoClientArea(m_hwnd, &whole);
        DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_TRANSIENTWINDOW;
        DwmSetWindowAttribute(m_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
        PaintFrame();

        m_alive = std::make_shared<Accessible*>(this);
        m_access = Access::MakeRoot(m_alive);
    }

    Window::~Window()
    {
        *m_alive = nullptr;
        {
            std::lock_guard lock(m_clockMutex);
            m_quitting = true;
        }
        m_clockWake.notify_all();
        if (m_clock.joinable()) m_clock.join();

        if (m_tip)
        {
            SetWindowLongPtrW(m_tip, GWLP_USERDATA, 0);
            DestroyWindow(m_tip);
        }
        if (m_hwnd)
        {
            UiaReturnRawElementProvider(m_hwnd, 0, 0, nullptr);
            SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
            DestroyWindow(m_hwnd);
        }
        if (m_access) UiaDisconnectProvider(m_access.get());
    }

    // ------------------------------------------------------------ content

    void Window::SetContent(Content content)
    {
        m_view->SetContent(std::move(content));
        if (m_hover.What == Target::Kind::Row) m_hover = {};
        if (m_pressed.What == Target::Kind::Row) m_pressed = {};
        Access::RaiseChildrenChanged(m_access.get());
        RepositionIfVisible();

        // The first layout loads the fonts, some 30 ms: done now, with the
        // first mail, rather than on the first click.
        if (!m_warmed)
        {
            m_warmed = true;
            Measure(CurrentPlacement());
        }
    }

    void Window::LookUpLogo(std::string const& domain)
    {
        // Not known yet: the initial meanwhile, the logo when it comes.
        std::thread([hwnd = m_hwnd, domain]
        {
            bool found = !Logos::LookUp(domain).empty();
            auto name = std::make_unique<std::string>(domain);
            if (PostMessageW(hwnd, WM_PANEL_LOGO, found, reinterpret_cast<LPARAM>(name.get()))) name.release();
        }).detach();
    }

    // ------------------------------------------------------------ placement

    Window::Placement Window::CurrentPlacement() const
    {
        // The monitor the taskbar is on, which is where the tray icon was.
        HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
        HMONITOR monitor = taskbar ? MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY)
                                   : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(monitor, &info);

        UINT dpiX = 96, dpiY = 96;
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);

        // The edge comes from how the work area is inset, not from the shell
        // - see FlyoutPlacement::DockedEdge. The shell is only the fallback
        // for an auto-hiding taskbar, which reserves no work area.
        auto edge = Core::FlyoutPlacement::DockedEdge(info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right,
                                                      info.rcMonitor.bottom, info.rcWork.left, info.rcWork.top,
                                                      info.rcWork.right, info.rcWork.bottom);
        if (!edge) edge = AskShellForEdge();
        return { info.rcWork, dpiX / 96.0, edge.value_or(Core::ScreenEdge::Bottom) };
    }

    POINT Window::RestingPosition(Placement const& p) const
    {
        // The arithmetic is done in DIPs, as the tests pin it, and converted
        // to pixels only at the end.
        double s = p.Scale;
        auto rest = Core::FlyoutPlacement::Rest(p.Edge, p.Work.left / s, p.Work.top / s, p.Work.right / s,
                                                p.Work.bottom / s, m_width / s, m_height / s, Gap);
        return { static_cast<LONG>(std::lround(rest.Left * s)), static_cast<LONG>(std::lround(rest.Top * s)) };
    }

    POINT Window::SlideOrigin(Placement const& p, POINT rest) const
    {
        double s = p.Scale;
        auto origin = Core::FlyoutPlacement::SlideOrigin(p.Edge, rest.x / s, rest.y / s, m_width / s, m_height / s,
                                                         p.Work.left / s, p.Work.top / s, p.Work.right / s,
                                                         p.Work.bottom / s);
        return { static_cast<LONG>(std::lround(origin.Left * s)), static_cast<LONG>(std::lround(origin.Top * s)) };
    }

    RECT Window::VisiblePart(POINT at) const
    {
        RECT window{ at.x, at.y, at.x + m_width, at.y + m_height };
        RECT visible{};
        IntersectRect(&visible, &window, &m_workArea);
        return visible;
    }

    void Window::ClipTo(POINT at)
    {
        // Quick Settings is cut off at the taskbar's edge rather than passing
        // under it: the taskbar is translucent, and a panel behind it shows
        // through as a pale patch. So the window is clipped to the work area
        // while any of it lies outside - a region, redone every frame of the
        // slide - and whole again once it is clear.
        RECT visible = VisiblePart(at);
        RECT window{ at.x, at.y, at.x + m_width, at.y + m_height };
        if (EqualRect(&visible, &window))
        {
            if (m_clipped) SetWindowRgn(m_hwnd, nullptr, TRUE);
            m_clipped = false;
            return;
        }

        // A region takes DWM's rounding away, so the corners are cut into it:
        // Windows 11 rounds by 8 pixels at 100%.
        int diameter = static_cast<int>(std::lround(16 * m_scale));
        HRGN shape = CreateRoundRectRgn(0, 0, m_width + 1, m_height + 1, diameter, diameter);
        OffsetRect(&visible, -at.x, -at.y);
        HRGN cut = CreateRectRgnIndirect(&visible);
        CombineRgn(shape, shape, cut, RGN_AND);
        DeleteObject(cut);

        // The window owns the region from here.
        SetWindowRgn(m_hwnd, shape, TRUE);
        m_clipped = true;
    }

    POINT Window::Position() const
    {
        RECT r{};
        GetWindowRect(m_hwnd, &r);
        return { r.left, r.top };
    }

    void Window::MoveClipped(POINT to)
    {
        // The move and the clip land separately, so they go in the order
        // that never shows more than the new clip allows: a panel coming out
        // moves first and then shows more; one going back shows less first.
        auto area = [](RECT const& r) { return static_cast<long long>(r.right - r.left) * (r.bottom - r.top); };
        bool shrinking = area(VisiblePart(to)) < area(VisiblePart(Position()));

        if (shrinking) ClipTo(to);
        SetWindowPos(m_hwnd, nullptr, to.x, to.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (!shrinking) ClipTo(to);
    }

    void Window::TuckUnderTaskbar()
    {
        // The slide starts and ends behind the taskbar, so the panel has to
        // be under it: just below it among the always-on-top windows, where
        // the taskbar covers whatever part has not come out yet. Activation
        // lifts the panel above everything, so this follows it.
        if (HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr))
            SetWindowPos(m_hwnd, taskbar, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    void Window::Measure(Placement const& p)
    {
        // The rows as tall as they are - unless the panel would then not fit
        // between the screen's edges: then they scroll, the panel as tall as
        // there is room for.
        m_scale = p.Scale;
        m_workArea = p.Work;
        float room = static_cast<float>((p.Work.bottom - p.Work.top) / p.Scale - 2 * Gap);
        float height = m_view->Layout(room);
        m_width = static_cast<int>(std::lround(View::Width * p.Scale));
        m_height = static_cast<int>(std::lround(std::ceil(height) * p.Scale));
    }

    void Window::PlaceAtSlideOrigin()
    {
        auto p = CurrentPlacement();
        Measure(p);
        m_rest = RestingPosition(p);
        auto start = SlideOrigin(p, m_rest);
        ClipTo(start);
        SetWindowPos(m_hwnd, nullptr, start.x, start.y, m_width, m_height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void Window::RepositionIfVisible()
    {
        if (!m_visible || m_closing) return;

        // No animation: this is a correction, not a transition.
        auto p = CurrentPlacement();
        Measure(p);
        m_rest = RestingPosition(p);
        m_animation.reset();
        SetWindowPos(m_hwnd, nullptr, m_rest.x, m_rest.y, m_width, m_height, SWP_NOZORDER | SWP_NOACTIVATE);
        ClipTo(m_rest);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    // ------------------------------------------------------------ show / hide

    void Window::Toggle()
    {
        double sinceClose = NowMs() - m_closeStartedAt;
        Trace::Log(L"panel: toggle, open=" + std::to_wstring(m_visible) + L" closing=" + std::to_wstring(m_closing) +
                   L" sinceClose=" + std::to_wstring(std::lround(sinceClose)));

        // The click on the tray icon that closes the panel first takes the
        // focus from it, which has closed it already: that click meant
        // "close", not "open again".
        if (m_closing || sinceClose < ToggleGuardMs) return;

        if (m_visible) Hide();
        else Show();
    }

    void Window::Show(bool activate)
    {
        if (m_visible && !m_closing) return;

        // Opening the panel is looking at the mail: the tray icon's dot goes.
        if (m_actions.Seen) m_actions.Seen();

        m_showStartedAt = NowMs();
        m_frameLogged = false;
        m_animation.reset();
        m_closing = false;
        m_visible = true;

        // Opened at the newest mail, wherever it was scrolled to before, and
        // with nothing under the keyboard: a panel opened by the mouse has no
        // focus rectangle. Tab takes it to the first row.
        m_view->ScrollToTop();
        m_hover = m_pressed = {};
        m_inRows = false;
        m_view->SetHover({});
        m_view->SetPressed({});
        m_view->SetFocus({}, false);
        m_view->SetPointerInRows(false);
        m_theme = CurrentTheme();
        m_view->SetTheme(m_theme);
        PaintFrame();

        // Drawn before it is seen: DWM keeps it off the screen meanwhile.
        SetCloaked(m_hwnd, true);
        PlaceAtSlideOrigin();
        double placed = NowMs();
        ShowWindow(m_hwnd, activate ? SW_SHOW : SW_SHOWNOACTIVATE);

        // The click on our own tray icon is what grants the right to take the
        // foreground; without it the panel would open behind the taskbar's
        // focus and never receive the deactivation that closes it.
        if (activate) SetForegroundWindow(m_hwnd);
        TuckUnderTaskbar();
        double showing = NowMs();
        Render();
        ValidateRect(m_hwnd, nullptr);
        SetCloaked(m_hwnd, false);
        double drawn = NowMs();
        Trace::Log(L"panel: laid out in " + std::to_wstring(std::lround(placed - m_showStartedAt)) + L" ms, shown in " +
                   std::to_wstring(std::lround(showing - placed)) + L" ms, drawn in " + std::to_wstring(std::lround(drawn - showing)) +
                   L" ms");

        Animate(Position(), m_rest, OpenMs, &QuinticOut, [this]
        {
            if (Opened) Opened();
        });
    }

    void Window::Hide()
    {
        if (!m_visible || m_closing) return;
        HideTip();

        m_closing = true;
        m_closeStartedAt = NowMs();

        // The reverse of the open: back behind the taskbar it slid out of.
        TuckUnderTaskbar();
        auto p = CurrentPlacement();
        m_workArea = p.Work;
        auto from = Position();
        auto to = SlideOrigin(p, from);

        Animate(from, to, CloseMs, &CubicIn, [this]
        {
            ShowWindow(m_hwnd, SW_HIDE);
            m_visible = false;
            m_closing = false;
            if (GetCapture() == m_hwnd) ReleaseCapture();
            Trace::Log(L"panel: hidden");
        });
    }

    // ------------------------------------------------------------ the slide

    void Window::Animate(POINT from, POINT to, double durationMs, double (*ease)(double), std::function<void()> done)
    {
        // The window itself moves, as Quick Settings does, so the acrylic
        // travels with the content rather than the content sliding inside a
        // stationary panel.
        m_animation = Animation{ from, to, NowMs(), durationMs, ease, std::move(done) };
        StartClock();
    }

    void Window::StartClock()
    {
        {
            std::lock_guard lock(m_clockMutex);
            m_ticking = true;
        }
        if (!m_clock.joinable()) m_clock = std::thread([this] { ClockLoop(); });
        m_clockWake.notify_all();
    }

    void Window::ClockLoop()
    {
        // The compositor's own clock where Windows has one (11), DWM's
        // present otherwise: a frame of the slide for each frame on the
        // screen, the move landing in the next.
        using WaitForClock = DWORD(WINAPI*)(UINT, HANDLE const*, DWORD);
        auto dcomp = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto wait = dcomp ? reinterpret_cast<WaitForClock>(GetProcAddress(dcomp, "DCompositionWaitForCompositorClock")) : nullptr;

        for (;;)
        {
            {
                std::unique_lock lock(m_clockMutex);
                m_clockWake.wait(lock, [this] { return m_ticking || m_quitting; });
                if (m_quitting) return;
            }
            double before = NowMs();
            if (!wait || wait(0, nullptr, 100) == WAIT_TIMEOUT) DwmFlush();
            // Never a spin, should neither wait at all.
            if (NowMs() - before < 2) Sleep(4);
            if (!m_framePending.exchange(true)) PostMessageW(m_hwnd, WM_PANEL_FRAME, 0, 0);
        }
    }

    void Window::OnFrame()
    {
        m_framePending = false;
        if (!m_frameLogged && m_visible && !m_closing)
        {
            // The first frame after showing is what the user sees, so that is
            // where the clock stops.
            m_frameLogged = true;
            Trace::Log(L"panel: shown, first frame after " + std::to_wstring(std::lround(NowMs() - m_showStartedAt)) + L" ms");
        }

        if (m_animation)
        {
            auto& a = *m_animation;
            double t = std::clamp((NowMs() - a.Start) / a.Duration, 0.0, 1.0);
            double e = a.Ease(t);
            MoveClipped({ a.From.x + static_cast<LONG>(std::lround((a.To.x - a.From.x) * e)),
                          a.From.y + static_cast<LONG>(std::lround((a.To.y - a.From.y) * e)) });
            if (t >= 1)
            {
                auto done = std::move(a.Done);
                m_animation.reset();
                if (done) done();
            }
        }

        if (!m_animation)
        {
            std::lock_guard lock(m_clockMutex);
            m_ticking = false;
        }
    }

    // ------------------------------------------------------------ drawing

    void Window::PaintFrame() { PaintBorder(m_hwnd, m_theme); }

    void Window::ApplyTheme()
    {
        m_theme = CurrentTheme();
        m_view->SetTheme(m_theme);
        PaintFrame();
        if (m_visible) InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Window::Render()
    {
        if (m_width <= 0 || m_height <= 0) return;
        float dpi = static_cast<float>(96 * m_scale);
        if (!m_target)
        {
            // Premultiplied: where the view leaves it see-through, DWM's
            // acrylic shows. Drawn by the CPU: a panel of text is a few
            // milliseconds' work there, and a GPU device would cost the
            // tray process some 60 MB and the first open 150 ms.
            auto properties = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                dpi, dpi);
            auto window = D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(m_width, m_height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
            if (FAILED(m_d2d->CreateHwndRenderTarget(properties, window, m_target.put())))
            {
                Trace::Log(L"panel: could not make its render target");
                return;
            }
            m_dc = m_target.as<ID2D1DeviceContext>();
        }
        else
        {
            auto size = m_target->GetPixelSize();
            if (size.width != static_cast<UINT32>(m_width) || size.height != static_cast<UINT32>(m_height))
                m_target->Resize(D2D1::SizeU(m_width, m_height));
            m_target->SetDpi(dpi, dpi);
        }

        m_target->BeginDraw();
        m_view->Draw(m_dc.get(), static_cast<float>(m_scale));
        HRESULT hr = m_target->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
        {
            // The GPU went (a driver update, a reset): made again next time.
            m_dc = nullptr;
            m_target = nullptr;
            m_view->DeviceLost();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    // ------------------------------------------------------------ input

    D2D1_POINT_2F Window::ToDips(POINT client) const
    {
        return { static_cast<float>(client.x / m_scale), static_cast<float>(client.y / m_scale) };
    }

    void Window::OnPointer(POINT client, bool inside)
    {
        if (inside && !m_tracking)
        {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hwnd, 0 };
            TrackMouseEvent(&track);
            m_tracking = true;
        }
        auto at = ToDips(client);
        Target hover = inside ? m_view->HitTest(at) : Target{};
        bool inRows = inside && m_view->PointerInRows(at);
        if (hover == m_hover && inRows == m_inRows) return;

        bool moved = hover != m_hover;
        m_hover = hover;
        m_inRows = inRows;
        m_view->SetHover(hover);
        m_view->SetPointerInRows(inRows);
        InvalidateRect(m_hwnd, nullptr, FALSE);

        if (moved)
        {
            if (hover.What == Target::Kind::Open || hover.What == Target::Kind::Settings) ShowTipLater(hover);
            else HideTip();
        }
    }

    void Window::OnPress(POINT client)
    {
        HideTip();
        auto hit = m_view->HitTest(ToDips(client));
        m_pressed = hit;
        m_view->SetPressed(hit);
        if (hit)
        {
            SetCapture(m_hwnd);
            // A click gives the keyboard its place, without the rectangle -
            // as in Windows.
            m_view->SetFocus(hit, false);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void Window::OnRelease(POINT client)
    {
        // Taken before the capture goes: letting it go sends
        // WM_CAPTURECHANGED at once, which forgets the press.
        auto target = m_pressed;
        m_pressed = {};
        if (GetCapture() == m_hwnd) ReleaseCapture();
        m_view->SetPressed({});
        InvalidateRect(m_hwnd, nullptr, FALSE);
        if (target && m_view->HitTest(ToDips(client)) == target) Invoke(target);
    }

    void Window::OnWheel(int delta)
    {
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        if (lines == WHEEL_PAGESCROLL) lines = 10;
        HideTip();
        if (!m_view->ScrollBy(-delta / static_cast<float>(WHEEL_DELTA) * lines * 16)) return;

        // The rows moved under the pointer: what it is over has changed.
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(m_hwnd, &cursor);
        m_hover = {};
        OnPointer(cursor, true);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    bool Window::OnKey(WPARAM key)
    {
        bool shift = GetKeyState(VK_SHIFT) < 0;
        switch (key)
        {
        case VK_TAB: MoveFocus(shift ? -1 : 1, true); return true;
        case VK_DOWN: MoveFocus(1, false); return true;
        case VK_UP: MoveFocus(-1, false); return true;
        case VK_RETURN:
        case VK_SPACE:
            if (auto focus = m_view->Focus()) Invoke(focus);
            return true;
        case VK_ESCAPE: Hide(); return true;
        default: return false;
        }
    }

    void Window::MoveFocus(int step, bool wrap)
    {
        auto all = m_view->Focusables();
        if (all.empty()) return;
        auto at = std::find(all.begin(), all.end(), m_view->Focus());
        long size = static_cast<long>(all.size());
        long next = 0;
        if (at == all.end()) next = step > 0 ? 0 : size - 1;
        else
        {
            next = static_cast<long>(at - all.begin()) + step;
            if (next < 0 || next >= size) next = wrap ? (next + size) % size : std::clamp(next, 0L, size - 1);
        }
        SetKeyboardFocus(all[next], true);
    }

    void Window::SetKeyboardFocus(Target target, bool visible)
    {
        m_view->SetFocus(target, visible);
        m_view->ScrollIntoView(target);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        Access::RaiseFocus(m_access.get(), target);
        // As WinUI does, the keyboard shows a button's tooltip too.
        if (visible && (target.What == Target::Kind::Open || target.What == Target::Kind::Settings)) ShowTipLater(target);
        else HideTip();
    }

    void Window::Invoke(Target const& target)
    {
        HideTip();
        // Whatever it opens takes the foreground, which would close the panel
        // anyway; it goes at once rather than after.
        int64_t id = target.What == Target::Kind::Row ? m_view->MessageId(target.Row) : 0;
        Trace::Log(target.What == Target::Kind::Row ? L"panel: opening message " + std::to_wstring(id)
                   : target.What == Target::Kind::Open ? std::wstring(L"panel: opening the main window")
                                                       : std::wstring(L"panel: opening settings"));
        if (!m_pinned) Hide();
        switch (target.What)
        {
        case Target::Kind::Row:
            if (id && m_actions.OpenMessage) m_actions.OpenMessage(id);
            else if (m_actions.OpenMain) m_actions.OpenMain();
            break;
        case Target::Kind::Open:
            if (m_actions.OpenMain) m_actions.OpenMain();
            break;
        case Target::Kind::Settings:
            if (m_actions.OpenSettings) m_actions.OpenSettings();
            break;
        default: break;
        }
    }

    // ------------------------------------------------------------ tooltip

    void Window::ShowTipLater(Target target)
    {
        if (target == m_tipFor) return;
        HideTip();
        m_tipFor = target;
        UINT delay = 400;
        SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &delay, 0);
        SetTimer(m_hwnd, TipTimer, delay, nullptr);
    }

    void Window::HideTip()
    {
        KillTimer(m_hwnd, TipTimer);
        m_tipFor = {};
        if (m_tip) ShowWindow(m_tip, SW_HIDE);
    }

    void Window::ShowTip()
    {
        if (!m_tipFor || !m_visible || m_closing) return;

        if (!m_tip)
        {
            // Framed for DWM's sake as the panel is - its shadow, its border,
            // its rounding - and never in the way: the pointer goes through.
            m_tip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, TipClassName,
                                    L"", WS_POPUP | WS_DLGFRAME, 0, 0, 0, 0, m_hwnd, nullptr, GetModuleHandleW(nullptr), this);
            if (!m_tip) return;
            SetWindowPos(m_tip, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
            DwmSetWindowAttribute(m_tip, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        }
        PaintBorder(m_tip, m_theme);

        // WinUI's ToolTip: caption text, 9,6,9,8 round it, at most 320 wide.
        m_tipText = m_view->NameOf(m_tipFor);
        winrt::com_ptr<IDWriteTextFormat> format;
        m_dwrite->CreateTextFormat(L"Segoe UI Variable Small", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, 12, L"", format.put());
        m_tipLayout = nullptr;
        m_dwrite->CreateTextLayout(m_tipText.c_str(), static_cast<UINT32>(m_tipText.size()), format.get(), 320 - 18, 1000,
                                   m_tipLayout.put());
        if (!m_tipLayout) return;
        DWRITE_TEXT_METRICS metrics{};
        m_tipLayout->GetMetrics(&metrics);
        m_tipLayout->SetMaxWidth(std::ceil(metrics.width));

        m_tipScale = static_cast<float>(m_scale);
        int w = static_cast<int>(std::lround((std::ceil(metrics.width) + 18) * m_scale));
        int h = static_cast<int>(std::lround((std::ceil(metrics.height) + 14) * m_scale));

        // Above the pointer when the pointer brought it, above the button
        // when the keyboard did; on the screen either way.
        RECT button = ScreenRectOf(m_tipFor);
        POINT cursor{};
        GetCursorPos(&cursor);
        bool byPointer = m_hover == m_tipFor;
        int centre = byPointer ? cursor.x : (button.left + button.right) / 2;
        int bottom = byPointer ? cursor.y - static_cast<int>(std::lround(12 * m_scale))
                               : button.top - static_cast<int>(std::lround(4 * m_scale));
        int x = std::clamp(centre - w / 2, static_cast<int>(m_workArea.left), static_cast<int>(m_workArea.right) - w);
        int y = std::max(static_cast<int>(m_workArea.top), bottom - h);
        SetWindowPos(m_tip, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(m_tip, nullptr, FALSE);
    }

    void Window::PaintTip()
    {
        RECT client{};
        GetClientRect(m_tip, &client);
        float dpi = 96 * m_tipScale;
        auto size = D2D1::SizeU(client.right, client.bottom);
        if (!m_tipTarget)
        {
            auto properties = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
            if (FAILED(m_d2d->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(m_tip, size),
                                                     m_tipTarget.put())))
                return;
        }
        else
        {
            m_tipTarget->Resize(size);
            m_tipTarget->SetDpi(dpi, dpi);
        }

        // AcrylicInAppFillColorDefault's solid fallback, and the text on it.
        D2D1_COLOR_F back, text;
        if (m_theme.HighContrast)
        {
            auto b = GetSysColor(COLOR_INFOBK), t = GetSysColor(COLOR_INFOTEXT);
            back = D2D1::ColorF(GetRValue(b) / 255.0f, GetGValue(b) / 255.0f, GetBValue(b) / 255.0f);
            text = D2D1::ColorF(GetRValue(t) / 255.0f, GetGValue(t) / 255.0f, GetBValue(t) / 255.0f);
        }
        else if (m_theme.Dark)
        {
            back = D2D1::ColorF(0x2C / 255.0f, 0x2C / 255.0f, 0x2C / 255.0f);
            text = D2D1::ColorF(1, 1, 1);
        }
        else
        {
            back = D2D1::ColorF(0xF9 / 255.0f, 0xF9 / 255.0f, 0xF9 / 255.0f);
            text = D2D1::ColorF(0, 0, 0, 0.894f);
        }

        m_tipTarget->BeginDraw();
        m_tipTarget->Clear(back);
        winrt::com_ptr<ID2D1SolidColorBrush> brush;
        m_tipTarget->CreateSolidColorBrush(text, brush.put());
        m_tipTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (m_tipLayout && brush) m_tipTarget->DrawTextLayout({ 9, 6 }, m_tipLayout.get(), brush.get());
        if (m_tipTarget->EndDraw() == D2DERR_RECREATE_TARGET) m_tipTarget = nullptr;
    }

    LRESULT CALLBACK Window::TipProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg)
        {
        case WM_NCCALCSIZE:
            if (wParam) return 0;
            break;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            if (self && self->m_tip == hwnd) self->PaintTip();
            ValidateRect(hwnd, nullptr);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    // ------------------------------------------------------------ the window's messages

    LRESULT CALLBACK Window::Proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            auto self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            self->m_hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        auto self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return self ? self->OnMessage(msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT Window::OnMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_NCCALCSIZE:
            // The whole window is client area: no frame to paint.
            if (wParam) return 0;
            break;
        case WM_NCHITTEST: return HTCLIENT;
        case WM_ERASEBKGND: return 1;
        case WM_CLOSE:
            // Alt+F4: the panel goes, as Esc takes it; the window stays for
            // the next click.
            Hide();
            return 0;
        case WM_PAINT:
            Render();
            ValidateRect(m_hwnd, nullptr);
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && m_visible && !m_pinned)
            {
                Trace::Log(L"panel: deactivated -> hiding");
                Hide();
            }
            break;

        case WM_MOUSEMOVE: OnPointer({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, true); return 0;
        case WM_MOUSELEAVE:
            m_tracking = false;
            OnPointer({ -1, -1 }, false);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: OnPress({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }); return 0;
        case WM_LBUTTONUP: OnRelease({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }); return 0;
        case WM_CAPTURECHANGED:
            if (m_pressed)
            {
                m_pressed = {};
                m_view->SetPressed({});
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: OnWheel(GET_WHEEL_DELTA_WPARAM(wParam)); return 0;
        case WM_KEYDOWN:
            if (OnKey(wParam)) return 0;
            break;

        case WM_GETOBJECT:
            if (static_cast<long>(lParam) == static_cast<long>(UiaRootObjectId) && m_access)
                return UiaReturnRawElementProvider(m_hwnd, wParam, lParam, m_access.get());
            break;

        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETHIGHCONTRAST ||
                (lParam && CompareStringOrdinal(reinterpret_cast<wchar_t const*>(lParam), -1, L"ImmersiveColorSet", -1, TRUE) == CSTR_EQUAL))
                ApplyTheme();
            if (wParam == SPI_SETWORKAREA) RepositionIfVisible();
            break;
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_DWMCOLORIZATIONCOLORCHANGED: ApplyTheme(); break;
        case WM_DISPLAYCHANGE: RepositionIfVisible(); break;
        case WM_DPICHANGED: return 0; // placed by hand, for the taskbar's screen

        case WM_TIMER:
            if (wParam == TipTimer)
            {
                KillTimer(m_hwnd, TipTimer);
                ShowTip();
                return 0;
            }
            break;

        case WM_PANEL_FRAME: OnFrame(); return 0;
        case WM_PANEL_LOGO:
        {
            std::unique_ptr<std::string> domain(reinterpret_cast<std::string*>(lParam));
            if (wParam)
            {
                m_view->LogoKnown(*domain);
                if (m_visible) InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_PANEL_INVOKE:
            if (auto target = FindById(static_cast<Target::Kind>(wParam), static_cast<int64_t>(lParam))) Invoke(*target);
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    // ------------------------------------------------------------ Accessible

    std::vector<Target> Window::Items() const { return m_view->Focusables(); }
    std::wstring Window::NameOf(Target const& target) const { return m_view->NameOf(target); }
    std::wstring Window::Title() const { return m_view->TitleText(); }
    std::wstring Window::Status() const { return m_view->StatusText(); }

    RECT Window::ScreenRectOf(Target const& target) const
    {
        if (!m_visible) return {};
        auto r = m_view->Bounds(target);
        auto at = Position();
        return { at.x + static_cast<LONG>(std::lround(r.left * m_scale)), at.y + static_cast<LONG>(std::lround(r.top * m_scale)),
                 at.x + static_cast<LONG>(std::lround(r.right * m_scale)), at.y + static_cast<LONG>(std::lround(r.bottom * m_scale)) };
    }

    bool Window::InView(Target const& target) const { return m_visible && m_view->IsInView(target); }
    Target Window::Focused() const { return m_visible ? m_view->Focus() : Target{}; }

    int64_t Window::IdOf(Target const& target) const
    {
        return target.What == Target::Kind::Row ? m_view->MessageId(target.Row) : 0;
    }

    std::optional<Target> Window::FindById(Target::Kind kind, int64_t id) const
    {
        if (kind == Target::Kind::Open || kind == Target::Kind::Settings) return Target{ kind, 0 };
        if (kind != Target::Kind::Row) return std::nullopt;
        for (size_t i = 0; i < m_view->RowCount(); ++i)
            if (m_view->MessageId(i) == id) return Target{ Target::Kind::Row, i };
        return std::nullopt;
    }

    Target Window::TargetAt(POINT screen) const
    {
        if (!m_visible) return {};
        ScreenToClient(m_hwnd, &screen);
        return m_view->HitTest(ToDips(screen));
    }

    void Window::FocusOn(Target const& target) { SetKeyboardFocus(target, true); }
}
