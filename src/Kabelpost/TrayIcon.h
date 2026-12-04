#pragma once

namespace Kabelpost
{
    /// The notification-area icon, on a message-only window of its own.
    ///
    /// WinUI has no tray API, so this is plain Shell_NotifyIcon. Left-click
    /// (and Enter/Space when the icon has keyboard focus) opens the panel;
    /// right-click is the host's to answer, with a menu.
    ///
    /// When mail has arrived since the user last looked, the glyph carries a
    /// small accent-coloured dot (DESIGN.md section 9) - the quiet signal
    /// that stands in for a notification, which is off by default.
    class TrayIcon
    {
    public:
        TrayIcon(wchar_t glyph, std::function<void()> clicked, std::function<void()> rightClicked);
        ~TrayIcon();

        TrayIcon(TrayIcon const&) = delete;
        TrayIcon& operator=(TrayIcon const&) = delete;

        /// The new-mail dot, and the tooltip that says the same in words.
        void SetBadge(bool badge, std::wstring const& tip);

        /// Repaints for the current taskbar theme and accent colour. The icon
        /// lives for the whole session, so a theme switch would otherwise
        /// strand a white glyph on a now-light taskbar.
        void Repaint() { Update(); }

        /// The icon's window, for a context menu to belong to.
        HWND Hwnd() const { return m_hwnd; }

        /// The PC woke from sleep. The icon's window is the host's one
        /// top-level window, so it is the one Windows tells.
        std::function<void()> Resumed;

    private:
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
        void Add();
        void Update();
        HICON MakeIcon() const;

        HWND m_hwnd{};
        HICON m_icon{};
        wchar_t m_glyph{};
        bool m_badge{ false };
        std::wstring m_tip;
        UINT m_taskbarCreated{};
        std::function<void()> m_clicked;
        std::function<void()> m_rightClicked;
    };

    /// Draws a Segoe Fluent Icons glyph into an HICON of the given pixel size,
    /// in white or black to suit the taskbar, with the new-mail dot when
    /// badge is set. The caller destroys it.
    HICON CreateGlyphIcon(wchar_t glyph, int size, bool badge = false);
}
