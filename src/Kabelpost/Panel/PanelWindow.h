#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "FlyoutPlacement.h"
#include "Panel/PanelAccess.h"
#include "Panel/PanelView.h"

/// The taskbar panel's window (DESIGN.md section 9): a plain Win32 popup in
/// the host process, on DWM's own acrylic, that slides out of the taskbar as
/// Quick Settings does. What it shows is View's; this is the window round it -
/// where it goes, how it moves, and what the mouse, the keyboard and a screen
/// reader do to it.
///
/// It replaces the WinUI panel the UI process had (FlyoutWindow), which had to
/// start that process - and WinUI with it - before it could show anything.
namespace Kabelpost::Panel
{
    /// What the panel asks the host to do.
    struct Actions
    {
        std::function<void(int64_t messageId)> OpenMessage;
        std::function<void()> OpenMain;
        std::function<void()> OpenSettings;
        /// Opening the panel is looking at the mail: the tray icon's dot goes.
        std::function<void()> Seen;
    };

    class Window final : public Accessible
    {
    public:
        explicit Window(Actions actions);
        ~Window();

        Window(Window const&) = delete;
        Window& operator=(Window const&) = delete;

        void SetContent(Content content);

        /// The tray icon's click: open, or close - unless it is the click that
        /// has just closed it by taking the focus away.
        void Toggle();
        /// activate: false only for the probe, which leaves the user's own
        /// window in front.
        void Show(bool activate = true);
        void Hide();
        bool IsOpen() const { return m_visible && !m_closing; }

        /// --pin: stays open when it loses the focus, for looking at it.
        void Pin(bool pinned) { m_pinned = pinned; }

        /// When the slide out has ended (the probe's moment to look).
        std::function<void()> Opened;

        // Accessible
        HWND Hwnd() const override { return m_hwnd; }
        std::vector<Target> Items() const override;
        std::wstring NameOf(Target const& target) const override;
        std::wstring Title() const override;
        std::wstring Status() const override;
        RECT ScreenRectOf(Target const& target) const override;
        bool InView(Target const& target) const override;
        Target Focused() const override;
        int64_t IdOf(Target const& target) const override;
        std::optional<Target> FindById(Target::Kind kind, int64_t id) const override;
        Target TargetAt(POINT screen) const override;
        void Invoke(Target const& target) override;
        void FocusOn(Target const& target) override;

    private:
        struct Placement
        {
            RECT Work{};
            double Scale{ 1 };
            Core::ScreenEdge Edge{ Core::ScreenEdge::Bottom };
        };

        struct Animation
        {
            POINT From{};
            POINT To{};
            double Start{ 0 };
            double Duration{ 0 };
            double (*Ease)(double){ nullptr };
            std::function<void()> Done;
        };

        static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT OnMessage(UINT msg, WPARAM wParam, LPARAM lParam);

        // Placement, as the WinUI panel had it.
        Placement CurrentPlacement() const;
        POINT RestingPosition(Placement const& p) const;
        POINT SlideOrigin(Placement const& p, POINT rest) const;
        RECT VisiblePart(POINT at) const;
        void ClipTo(POINT at);
        void MoveClipped(POINT to);
        void TuckUnderTaskbar();
        /// Lays the view out for the screen it is going to, and sizes the
        /// window to it.
        void Measure(Placement const& p);
        void PlaceAtSlideOrigin();
        void RepositionIfVisible();
        POINT Position() const;

        // The slide.
        void Animate(POINT from, POINT to, double durationMs, double (*ease)(double), std::function<void()> done);
        void OnFrame();
        void StartClock();
        void ClockLoop();

        // Drawing.
        void Render();
        void ApplyTheme();
        void PaintFrame();

        // Input.
        void OnPointer(POINT client, bool inside);
        void OnPress(POINT client);
        void OnRelease(POINT client);
        void OnWheel(int delta);
        bool OnKey(WPARAM key);
        void MoveFocus(int step, bool wrap);
        void SetKeyboardFocus(Target target, bool visible);
        D2D1_POINT_2F ToDips(POINT client) const;

        // The tooltip of the footer's buttons.
        void ShowTipLater(Target target);
        void ShowTip();
        void HideTip();
        static LRESULT CALLBACK TipProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        void PaintTip();

        void LookUpLogo(std::string const& domain);

        Actions m_actions;
        HWND m_hwnd{};

        winrt::com_ptr<ID2D1Factory1> m_d2d;
        winrt::com_ptr<IDWriteFactory> m_dwrite;
        std::unique_ptr<View> m_view;
        winrt::com_ptr<ID2D1HwndRenderTarget> m_target;
        winrt::com_ptr<ID2D1DeviceContext> m_dc;
        Theme m_theme;

        int m_width{ 0 };
        int m_height{ 0 };
        double m_scale{ 1 };
        RECT m_workArea{};
        POINT m_rest{};
        bool m_clipped{ false };
        bool m_warmed{ false };

        bool m_visible{ false };
        bool m_closing{ false };
        bool m_pinned{ false };
        double m_showStartedAt{ 0 };
        double m_closeStartedAt{ -1e9 };
        bool m_frameLogged{ false };

        std::optional<Animation> m_animation;

        // The frame clock: a thread that waits for the compositor's next
        // frame and posts it here, while something moves.
        std::thread m_clock;
        std::mutex m_clockMutex;
        std::condition_variable m_clockWake;
        bool m_ticking{ false };
        bool m_quitting{ false };
        std::atomic<bool> m_framePending{ false };

        // The pointer.
        bool m_tracking{ false };
        Target m_hover;
        Target m_pressed;
        bool m_inRows{ false };

        // The tooltip.
        HWND m_tip{};
        Target m_tipFor;
        std::wstring m_tipText;
        winrt::com_ptr<ID2D1HwndRenderTarget> m_tipTarget;
        winrt::com_ptr<IDWriteTextLayout> m_tipLayout;
        float m_tipScale{ 1 };

        winrt::com_ptr<IRawElementProviderSimple> m_access;
        std::shared_ptr<Accessible*> m_alive;
    };
}
