#pragma once

#include <d2d1_3.h>
#include <dwrite_3.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "MailSummary.h"
#include "Settings.h"

/// The taskbar panel's content (DESIGN.md section 9), drawn with Direct2D in
/// the host process, so that the panel opens without starting WinUI. What it
/// draws is what the WinUI panel drew before it, value for value: the rows
/// are the message list's (Rows::MakeMessageRow), the colours Fluent's.
///
/// The view lays out and draws; PanelWindow puts it on the screen and turns
/// the user's input into what the view should show. Sizes are in DIPs.
namespace Kabelpost::Panel
{
    /// What the panel shows: the latest mail across the addresses it is set
    /// to, and the settings that shape a row.
    struct Content
    {
        std::vector<Core::MessageSummary> Messages;
        /// The address the mail came to goes on each row: more than one shown.
        bool ShowIdentity{ false };
        bool NoAccounts{ false };
        Core::AppSettings Settings;
    };

    /// The content from the host's summary and settings, as the panel picks it.
    Content ContentOf(Core::MailSummary const& mail, Core::AppSettings const& settings);

    /// How to colour it: the app's theme, high contrast, and whether the
    /// acrylic behind it shows through (transparency effects on).
    struct Theme
    {
        bool Dark{ false };
        bool HighContrast{ false };
        bool Translucent{ true };
        D2D1_COLOR_F Accent{ 0.0f, 0.37f, 0.72f, 1.0f };
    };

    /// The theme Windows has now (or --theme's).
    Theme CurrentTheme();

    /// Something in the panel the user can point at or move to.
    struct Target
    {
        enum class Kind { None, Row, Open, Settings } What{ Kind::None };
        size_t Row{ 0 };

        bool operator==(Target const& other) const { return What == other.What && (What != Kind::Row || Row == other.Row); }
        bool operator!=(Target const& other) const { return !(*this == other); }
        explicit operator bool() const { return What != Kind::None; }
    };

    class View
    {
    public:
        static constexpr float Width = 360;

        View(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

        void SetContent(Content content);
        void SetTheme(Theme const& theme);
        Theme const& CurrentThemeOf() const { return m_theme; }

        /// Lays the panel out, its rows scrolled when it would be taller than
        /// maxHeight. Returns its height.
        float Layout(float maxHeight);
        float Height() const { return m_height; }

        /// Draws it all, at scale screen pixels to the DIP (for lines a
        /// pixel wide). opaque: under nothing, as the probe's picture is -
        /// the acrylic's place taken by a colour of its own.
        void Draw(ID2D1DeviceContext* dc, float scale, bool opaque = false);

        /// Releases what was made for a device that is gone.
        void DeviceLost();

        Target HitTest(D2D1_POINT_2F point) const;
        D2D1_RECT_F Bounds(Target const& target) const;

        void SetHover(Target const& target) { m_hover = target; }
        void SetPressed(Target const& target) { m_pressed = target; }
        /// The keyboard's place, with its focus rectangle when visible - not
        /// after a click, as in Windows.
        void SetFocus(Target const& target, bool visible)
        {
            m_focus = target;
            m_focusVisible = visible;
        }
        Target Focus() const { return m_focus; }
        bool PointerInRows(D2D1_POINT_2F point) const;
        /// Whether any of it is where the rows can be seen, not scrolled away.
        bool IsInView(Target const& target) const;
        void SetPointerInRows(bool inRows) { m_pointerInRows = inRows; }

        /// Everything that takes the keyboard, in Tab order.
        std::vector<Target> Focusables() const;

        /// Scrolls the rows; false when they cannot move that way.
        bool ScrollBy(float dy);
        void ScrollToTop() { m_scroll = 0; }
        void ScrollIntoView(Target const& target);

        size_t RowCount() const { return m_rows.size(); }
        int64_t MessageId(size_t row) const { return row < m_content.Messages.size() ? m_content.Messages[row].Id : 0; }

        /// What a screen reader says, and what a tooltip shows.
        std::wstring NameOf(Target const& target) const;
        std::wstring TitleText() const;
        /// "No mail to show", or empty when there are rows.
        std::wstring StatusText() const;
        D2D1_RECT_F TitleBounds() const { return m_titleRect; }
        D2D1_RECT_F StatusBounds() const { return m_statusRect; }

        /// A domain whose logo is not known yet: the window looks it up, off
        /// its own thread, and calls LogoKnown when it is.
        std::function<void(std::string const& domain)> NeedLogo;
        void LogoKnown(std::string const& domain);

    private:
        struct Row
        {
            D2D1_RECT_F Rect{};       // the row's whole target, in content space
            float TextLeft{ 0 };
            bool Unread{ false };
            bool Flagged{ false };
            bool Attachment{ false };
            bool Picture{ false };
            std::wstring Initial;
            D2D1_COLOR_F Colour{};
            std::string Brand;
            winrt::com_ptr<IDWriteTextLayout> Sender, Size, Date, Subject, To, Preview, Location, Letter;
            uint32_t NameLength{ 0 };
            bool HasAddress{ false };
            float Top{ 0 }, SubjectTop{ 0 }, ToTop{ 0 }, PreviewTop{ 0 }, LocationTop{ 0 };
            float SenderHeight{ 0 };
            float RightWidth{ 0 };
            bool Divider{ false };
        };

        winrt::com_ptr<IDWriteTextFormat> MakeFormat(float size, DWRITE_FONT_WEIGHT weight, bool icons = false) const;
        winrt::com_ptr<IDWriteTextLayout> MakeLayout(std::wstring const& text, IDWriteTextFormat* format, float width,
                                                     int maxLines, bool trimmed) const;
        static float HeightOf(IDWriteTextLayout* layout);
        static float WidthOf(IDWriteTextLayout* layout);
        void LayoutRow(Row& row, Core::MessageSummary const& message, float top);

        /// A logo's SVG made into a document for this device context, once;
        /// null when there is none, or it is not known yet.
        ID2D1SvgDocument* LogoFor(ID2D1DeviceContext5* dc, std::string const& domain);
        void DrawPicture(ID2D1DeviceContext* dc, Row const& row, D2D1_POINT_2F at, ID2D1Brush* white);
        void DrawFocus(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float radius, float scale);
        ID2D1Geometry* Gear(ID2D1DeviceContext* dc);

        winrt::com_ptr<ID2D1Factory1> m_d2d;
        winrt::com_ptr<IDWriteFactory> m_dwrite;
        std::wstring m_textFamily;
        std::wstring m_iconFamily;
        winrt::com_ptr<IDWriteTextFormat> m_body, m_bodyStrong, m_caption, m_icon12, m_icon16, m_letter;

        Content m_content;
        Theme m_theme;

        std::vector<Row> m_rows;
        float m_height{ 0 };
        float m_rowsTop{ 0 };
        float m_rowsHeight{ 0 };   // the rows' own height
        float m_viewport{ 0 };     // how much of it is in view
        float m_scroll{ 0 };
        float m_footerTop{ 0 };
        D2D1_RECT_F m_titleRect{}, m_statusRect{};
        winrt::com_ptr<IDWriteTextLayout> m_title, m_status, m_openGlyph;

        Target m_hover, m_pressed, m_focus;
        bool m_focusVisible{ false };
        bool m_pointerInRows{ false };

        // Made for one device context, and made again for another.
        ID2D1DeviceContext* m_device{ nullptr };
        std::map<std::string, winrt::com_ptr<ID2D1SvgDocument>> m_logos;
        winrt::com_ptr<ID2D1Geometry> m_gear;
        std::map<std::string, bool> m_logoAsked;
    };
}
