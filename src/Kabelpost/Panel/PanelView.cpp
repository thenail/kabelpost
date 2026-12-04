#include "pch.h"
#include "Panel/PanelView.h"

#include <shlwapi.h>

#include "CommandLine.h"
#include "Logos.h"
#include "Strings.h"
#include "Ui/MainModel.h"

#pragma comment(lib, "shlwapi.lib")

namespace Kabelpost::Panel
{
    namespace
    {
        D2D1_COLOR_F Argb(uint32_t value)
        {
            return D2D1::ColorF(((value >> 16) & 0xFF) / 255.0f, ((value >> 8) & 0xFF) / 255.0f, (value & 0xFF) / 255.0f,
                                ((value >> 24) & 0xFF) / 255.0f);
        }

        D2D1_COLOR_F System(int index)
        {
            auto c = GetSysColor(index);
            return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
        }

        D2D1_COLOR_F Faded(D2D1_COLOR_F c, float opacity)
        {
            c.a *= opacity;
            return c;
        }

        /// Fluent's colours, by the names WinUI gives them, for the theme.
        struct Palette
        {
            D2D1_COLOR_F Surface, Footer, Backdrop, Divider;
            D2D1_COLOR_F Primary, Secondary, Tertiary, Strong;
            D2D1_COLOR_F Accent, Flag;
            // A row is a Button: ControlFill on hover; the footer's are subtle.
            D2D1_COLOR_F RowHover, RowPressed, SubtleHover, SubtlePressed;
            D2D1_COLOR_F FocusOuter, FocusInner;
            // High contrast: what is hovered is drawn in the highlight.
            bool HoverInverts{ false };
            D2D1_COLOR_F HoverText;
        };

        Palette PaletteOf(Theme const& theme)
        {
            Palette p{};
            p.Flag = Argb(0xFFC42B1C);
            if (theme.HighContrast)
            {
                p.Surface = p.Footer = p.Backdrop = System(COLOR_WINDOW);
                p.Divider = p.Primary = p.Secondary = p.Tertiary = p.Strong = System(COLOR_WINDOWTEXT);
                p.Accent = System(COLOR_HIGHLIGHT);
                p.RowHover = p.RowPressed = p.SubtleHover = p.SubtlePressed = System(COLOR_HIGHLIGHT);
                p.FocusOuter = System(COLOR_WINDOWTEXT);
                p.FocusInner = System(COLOR_WINDOW);
                p.HoverInverts = true;
                p.HoverText = System(COLOR_HIGHLIGHTTEXT);
                return p;
            }
            // The surface over the acrylic, as the WinUI panel's brushes had
            // it (App.xaml: SolidBackgroundFillColorBase and Secondary at
            // 88%) - whole where there is no acrylic to see through.
            float over = theme.Translucent ? 0.88f : 1.0f;
            if (theme.Dark)
            {
                p.Surface = Faded(Argb(0xFF202020), over);
                p.Footer = Faded(Argb(0xFF1C1C1C), over);
                p.Backdrop = Argb(0xFF2C2C2C);
                p.Divider = Argb(0x15FFFFFF);
                p.Primary = Argb(0xFFFFFFFF);
                p.Secondary = Argb(0xC5FFFFFF);
                p.Tertiary = Argb(0x87FFFFFF);
                p.Strong = Argb(0x8BFFFFFF);
                p.RowHover = Argb(0x15FFFFFF);
                p.RowPressed = Argb(0x08FFFFFF);
                p.SubtleHover = Argb(0x0FFFFFFF);
                p.SubtlePressed = Argb(0x0AFFFFFF);
                p.FocusOuter = Argb(0xFFFFFFFF);
                p.FocusInner = Argb(0xB3000000);
            }
            else
            {
                p.Surface = Faded(Argb(0xFFF3F3F3), over);
                p.Footer = Faded(Argb(0xFFEEEEEE), over);
                p.Backdrop = Argb(0xFFE4E4E4);
                p.Divider = Argb(0x0F000000);
                p.Primary = Argb(0xE4000000);
                p.Secondary = Argb(0x9E000000);
                p.Tertiary = Argb(0x72000000);
                p.Strong = Argb(0x72000000);
                p.RowHover = Argb(0x80F9F9F9);
                p.RowPressed = Argb(0x4DF9F9F9);
                p.SubtleHover = Argb(0x09000000);
                p.SubtlePressed = Argb(0x06000000);
                p.FocusOuter = Argb(0xE4000000);
                p.FocusInner = Argb(0xB3FFFFFF);
            }
            p.Accent = theme.Accent;
            return p;
        }

        /// "#0f6cbd" as a colour.
        D2D1_COLOR_F HexColour(std::wstring const& hex)
        {
            unsigned value = hex.size() == 7 ? std::wcstoul(hex.c_str() + 1, nullptr, 16) : 0x0f6cbdu;
            return Argb(0xFF000000u | value);
        }

        // The panel's measures, as FlyoutWindow.xaml and Rows::MakeMessageRow
        // had them.
        constexpr float Outer = 4;          // the top part's padding, left and right
        constexpr float Top = 12;           // ... and above
        constexpr float Bottom = 8;         // ... and below
        constexpr float TitleGap = 6;
        constexpr float RowPadding = 12;    // a row's button, left and right
        constexpr float RowInset = 8;       // a row's grid, above and below
        constexpr float FooterHeight = 48;
        constexpr float ButtonSize = 36;
        constexpr float Radius = 4;
        constexpr float PictureSize = 32;

        constexpr wchar_t Ellipsis[] = L"…";

        // Quick Settings' gear: Fluent System Icons' ic_fluent_settings_20_regular.
        constexpr wchar_t GearSvg[] =
            L"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'><path d='M1.91099 7.38266C2.28028 6.24053 "
            L"2.88863 5.19213 3.69133 4.30364C3.82707 4.15339 4.04002 4.09984 4.23069 4.16802L6.14897 4.85392C6.66905 "
            L"5.03977 7.24131 4.76883 7.42716 4.24875C7.44544 4.19762 7.45952 4.14507 7.46925 4.09173L7.83471 "
            L"2.08573C7.87104 1.88627 8.02422 1.7285 8.22251 1.6863C8.8027 1.5628 9.39758 1.5 10.0003 1.5C10.6026 1.5 "
            L"11.1971 1.56273 11.7769 1.68607C11.9752 1.72824 12.1284 1.88591 12.1648 2.08529L12.5313 4.09165C12.6303 "
            L"4.63497 13.1511 4.9951 13.6944 4.89601C13.7479 4.88627 13.8004 4.87219 13.8515 4.85395L15.7698 "
            L"4.16802C15.9605 4.09984 16.1734 4.15339 16.3092 4.30364C17.1119 5.19213 17.7202 6.24053 18.0895 "
            L"7.38266C18.1518 7.57534 18.0918 7.78658 17.9374 7.91764L16.3825 9.23773C15.9615 9.5952 15.9101 10.2263 "
            L"16.2675 10.6473C16.3027 10.6887 16.3411 10.7271 16.3825 10.7623L17.9374 12.0824C18.0918 12.2134 18.1518 "
            L"12.4247 18.0895 12.6173C17.7202 13.7595 17.1119 14.8079 16.3092 15.6964C16.1734 15.8466 15.9605 15.9002 "
            L"15.7698 15.832L13.8515 15.1461C13.3315 14.9602 12.7592 15.2312 12.5733 15.7512C12.5551 15.8024 12.541 "
            L"15.8549 12.5312 15.9085L12.1648 17.9147C12.1284 18.1141 11.9752 18.2718 11.7769 18.3139C11.1971 18.4373 "
            L"10.6026 18.5 10.0003 18.5C9.39758 18.5 8.8027 18.4372 8.22251 18.3137C8.02422 18.2715 7.87104 18.1137 "
            L"7.83471 17.9143L7.46926 15.9084C7.37018 15.365 6.8494 15.0049 6.30608 15.104C6.25265 15.1137 6.20011 "
            L"15.1278 6.14906 15.1461L4.23069 15.832C4.04002 15.9002 3.82707 15.8466 3.69133 15.6964C2.88863 14.8079 "
            L"2.28028 13.7595 1.91099 12.6173C1.84869 12.4247 1.90876 12.2134 2.06313 12.0824L3.61798 10.7623C4.03897 "
            L"10.4048 4.09046 9.77373 3.73299 9.35274C3.69784 9.31135 3.65937 9.27288 3.618 9.23775L2.06313 "
            L"7.91764C1.90876 7.78658 1.84869 7.57534 1.91099 7.38266ZM2.97154 7.37709L4.26523 8.47546C4.34803 8.54576 "
            L"4.42496 8.62269 4.49526 8.70548C5.2102 9.54746 5.10721 10.8096 4.26521 11.5246L2.97154 12.6229C3.26359 "
            L"13.4051 3.68504 14.1322 4.21648 14.7751L5.81246 14.2044C5.91473 14.1679 6.01982 14.1397 6.12667 "
            L"14.1202C7.21332 13.922 8.25487 14.6423 8.45305 15.729L8.75702 17.3975C9.16489 17.4655 9.58024 17.5 "
            L"10.0003 17.5C10.42 17.5 10.8351 17.4656 11.2427 17.3976L11.5475 15.7289C11.567 15.6221 11.5951 15.517 "
            L"11.6317 15.4147C12.0034 14.3746 13.1479 13.8327 14.1881 14.2044L15.784 14.7751C16.3155 14.1322 16.7369 "
            L"13.4051 17.029 12.6229L15.7353 11.5245C15.6525 11.4542 15.5756 11.3773 15.5053 11.2945C14.7903 10.4525 "
            L"14.8933 9.1904 15.7353 8.47544L17.029 7.37709C16.7369 6.59486 16.3155 5.86783 15.784 5.22494L14.1881 "
            L"5.79559C14.0858 5.83214 13.9807 5.8603 13.8738 5.87979C12.7872 6.07796 11.7456 5.3577 11.5475 "
            L"4.27119L11.2427 2.60235C10.8351 2.53443 10.42 2.5 10.0003 2.5C9.58024 2.5 9.16489 2.53448 8.75702 "
            L"2.60249L8.45304 4.27105C8.43355 4.37791 8.40539 4.48299 8.36884 4.58527C7.99714 5.62542 6.8526 6.1673 "
            L"5.81237 5.79556L4.21648 5.22494C3.68504 5.86783 3.26359 6.59486 2.97154 7.37709ZM7.50026 10C7.50026 "
            L"8.61929 8.61954 7.5 10.0003 7.5C11.381 7.5 12.5003 8.61929 12.5003 10C12.5003 11.3807 11.381 12.5 10.0003 "
            L"12.5C8.61954 12.5 7.50026 11.3807 7.50026 10ZM8.50026 10C8.50026 10.8284 9.17183 11.5 10.0003 "
            L"11.5C10.8287 11.5 11.5003 10.8284 11.5003 10C11.5003 9.17157 10.8287 8.5 10.0003 8.5C9.17183 8.5 8.50026 "
            L"9.17157 8.50026 10Z'/></svg>";

        winrt::com_ptr<IStream> StreamOf(void const* data, size_t bytes)
        {
            winrt::com_ptr<IStream> stream;
            stream.attach(SHCreateMemStream(static_cast<BYTE const*>(data), static_cast<UINT>(bytes)));
            return stream;
        }

        bool HasFamily(IDWriteFontCollection* fonts, wchar_t const* name)
        {
            UINT32 index = 0;
            BOOL exists = FALSE;
            return fonts && SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists;
        }

        D2D1_RECT_F Offset(D2D1_RECT_F r, float dy) { return { r.left, r.top + dy, r.right, r.bottom + dy }; }
        bool Contains(D2D1_RECT_F r, D2D1_POINT_2F p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }
    }

    // ------------------------------------------------------------ content and theme

    Content ContentOf(Core::MailSummary const& mail, Core::AppSettings const& settings)
    {
        Content content;
        content.Messages = mail.LatestFor(settings.PanelHiddenIdentities, static_cast<size_t>(settings.PanelMessageCount));
        // The address goes on each row only when there is more than one it
        // could be.
        auto shown = std::count_if(mail.Identities.begin(), mail.Identities.end(),
                                   [&](auto const& i) { return !settings.PanelHiddenIdentities.contains(i.Address); });
        content.ShowIdentity = shown > 1;
        content.NoAccounts = mail.Identities.empty();
        content.Settings = settings;
        return content;
    }

    Theme CurrentTheme()
    {
        Theme theme;
        HIGHCONTRASTW contrast{ sizeof(contrast) };
        theme.HighContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                             (contrast.dwFlags & HCF_HIGHCONTRASTON);

        // The app's theme is Windows' app mode, as WinUI's is - or --theme's.
        DWORD light = 1, size = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        theme.Dark = light == 0;
        if (auto forced = CommandLine::Value(L"--theme"))
        {
            if (_wcsicmp(forced->c_str(), L"dark") == 0) theme.Dark = true;
            if (_wcsicmp(forced->c_str(), L"light") == 0) theme.Dark = false;
        }

        try
        {
            using namespace winrt::Windows::UI::ViewManagement;
            UISettings ui;
            theme.Translucent = ui.AdvancedEffectsEnabled();
            // AccentFillColorDefault: the accent a step darker in light,
            // two lighter in dark.
            auto c = ui.GetColorValue(theme.Dark ? UIColorType::AccentLight2 : UIColorType::AccentDark1);
            theme.Accent = D2D1::ColorF(c.R / 255.0f, c.G / 255.0f, c.B / 255.0f, 1.0f);
        }
        catch (winrt::hresult_error const&)
        {
        }
        return theme;
    }

    // ------------------------------------------------------------ text

    View::View(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    {
        m_d2d.copy_from(d2d);
        m_dwrite.copy_from(dwrite);

        // WinUI's own font where there is one - Segoe UI Variable, its
        // optical size following the text's - otherwise Segoe UI.
        winrt::com_ptr<IDWriteFontCollection> fonts;
        m_dwrite->GetSystemFontCollection(fonts.put());
        if (auto six = m_dwrite.try_as<IDWriteFactory6>())
        {
            winrt::com_ptr<IDWriteFontCollection2> typographic;
            if (SUCCEEDED(six->GetSystemFontCollection(FALSE, DWRITE_FONT_FAMILY_MODEL_TYPOGRAPHIC, typographic.put())) &&
                HasFamily(typographic.get(), L"Segoe UI Variable"))
                m_textFamily = L"Segoe UI Variable";
        }
        if (m_textFamily.empty()) m_textFamily = L"Segoe UI";
        m_iconFamily = HasFamily(fonts.get(), L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";

        m_body = MakeFormat(14, DWRITE_FONT_WEIGHT_NORMAL);
        m_bodyStrong = MakeFormat(14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        m_caption = MakeFormat(12, DWRITE_FONT_WEIGHT_NORMAL);
        m_letter = MakeFormat(14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        m_icon12 = MakeFormat(12, DWRITE_FONT_WEIGHT_NORMAL, true);
        m_icon16 = MakeFormat(16, DWRITE_FONT_WEIGHT_NORMAL, true);
    }

    winrt::com_ptr<IDWriteTextFormat> View::MakeFormat(float size, DWRITE_FONT_WEIGHT weight, bool icons) const
    {
        winrt::com_ptr<IDWriteTextFormat> format;
        if (!icons && m_textFamily == L"Segoe UI Variable")
        {
            auto six = m_dwrite.as<IDWriteFactory6>();
            DWRITE_FONT_AXIS_VALUE axes[] = { { DWRITE_FONT_AXIS_TAG_WEIGHT, static_cast<float>(weight) } };
            winrt::com_ptr<IDWriteTextFormat3> typographic;
            if (SUCCEEDED(six->CreateTextFormat(m_textFamily.c_str(), nullptr, axes, 1, size, L"", typographic.put())))
            {
                typographic->SetAutomaticFontAxes(DWRITE_AUTOMATIC_FONT_AXES_OPTICAL_SIZE);
                format = typographic;
            }
        }
        if (!format)
            m_dwrite->CreateTextFormat(icons ? m_iconFamily.c_str() : (m_textFamily == L"Segoe UI Variable" ? L"Segoe UI" : m_textFamily.c_str()),
                                       nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"",
                                       format.put());
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        return format;
    }

    winrt::com_ptr<IDWriteTextLayout> View::MakeLayout(std::wstring const& text, IDWriteTextFormat* format, float width,
                                                       int maxLines, bool trimmed) const
    {
        winrt::com_ptr<IDWriteTextLayout> layout;
        m_dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, std::max(width, 1.0f), 100000.0f,
                                   layout.put());
        layout->SetWordWrapping(maxLines == 1 ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP);
        if (trimmed)
        {
            DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            winrt::com_ptr<IDWriteInlineObject> sign;
            m_dwrite->CreateEllipsisTrimmingSign(layout.get(), sign.put());
            layout->SetTrimming(&trimming, sign.get());
        }
        // At most so many lines, the last ending in an ellipsis where the
        // text goes on: the layout cut to their height, the trimming does
        // the rest.
        if (maxLines > 1)
        {
            UINT32 count = 0;
            layout->GetLineMetrics(nullptr, 0, &count);
            if (count > static_cast<UINT32>(maxLines))
            {
                std::vector<DWRITE_LINE_METRICS> lines(count);
                layout->GetLineMetrics(lines.data(), count, &count);
                float height = 0;
                for (int i = 0; i < maxLines; ++i) height += lines[i].height;
                layout->SetMaxHeight(height);
            }
        }
        return layout;
    }

    float View::HeightOf(IDWriteTextLayout* layout)
    {
        if (!layout) return 0;
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        return std::min(metrics.height, layout->GetMaxHeight());
    }

    float View::WidthOf(IDWriteTextLayout* layout)
    {
        if (!layout) return 0;
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        return metrics.widthIncludingTrailingWhitespace;
    }

    // ------------------------------------------------------------ layout

    void View::SetContent(Content content)
    {
        m_content = std::move(content);
        if (m_hover.What == Target::Kind::Row) m_hover = {};
        if (m_pressed.What == Target::Kind::Row) m_pressed = {};
        if (m_focus.What == Target::Kind::Row && m_focus.Row >= m_content.Messages.size()) m_focus = {};
    }

    void View::SetTheme(Theme const& theme)
    {
        m_theme = theme;
    }

    void View::LayoutRow(Row& row, Core::MessageSummary const& message, float top)
    {
        // As the panel's WinUI rows were made (FlyoutWindow's MakeRow): the
        // summary as the store's record, then the list's own parts.
        Core::Store::MessageRecord record;
        record.Id = message.Id;
        record.Seen = !message.Unread;
        record.Flagged = message.Flagged;
        record.HasAttachments = message.HasAttachments;
        record.Received = message.Received;
        record.FromAddress = message.FromAddress;
        if (message.From != message.FromAddress) record.FromName = message.From;
        record.To = message.To;
        record.Subject = message.Subject;
        record.Preview = message.Preview;
        record.Size = message.Size;
        if (!message.Brand.empty()) record.Brand = message.Brand;
        auto parts = Core::Ui::RowOf(record, m_content.Settings);

        row = Row{};
        row.Unread = message.Unread;
        row.Flagged = message.Flagged;
        row.Attachment = message.HasAttachments;
        row.Top = top;

        float left = Outer + RowPadding;
        float right = View::Width - Outer - RowPadding;
        float y = top + RowInset;
        // The unread dot's column, then the picture's, then the text's.
        if (parts.Picture)
        {
            row.Picture = true;
            row.Initial = parts.Initial;
            row.Colour = HexColour(parts.Colour);
            row.Brand = parts.Brand;
            row.Letter = MakeLayout(parts.Initial, m_letter.get(), PictureSize, 1, false);
            row.TextLeft = left + 8 + 6 + PictureSize + 12;
        }
        else
            row.TextLeft = left + 8 + 10;
        float width = right - row.TextLeft;

        // The top line: the sender, and at its end the flag, the paper clip,
        // the size and the date.
        float rightWidth = 0;
        int items = 0;
        auto add = [&](float w)
        {
            rightWidth += w + (items++ ? 6.0f : 0.0f);
        };
        if (row.Flagged) add(12);
        if (row.Attachment) add(12);
        if (parts.Size)
        {
            row.Size = MakeLayout(Strings::Size(message.Size), m_caption.get(), 1000, 1, false);
            add(WidthOf(row.Size.get()));
        }
        if (parts.Date)
        {
            row.Date = MakeLayout(Strings::When(message.Received), m_caption.get(), 1000, 1, false);
            add(WidthOf(row.Date.get()));
        }
        row.RightWidth = rightWidth;

        std::wstring sender = parts.Sender;
        row.NameLength = static_cast<uint32_t>(sender.size());
        row.HasAddress = !parts.SenderAddress.empty();
        if (row.HasAddress) sender += L"  " + parts.SenderAddress;
        row.Sender = MakeLayout(sender, m_body.get(), width - 8 - rightWidth, 1, true);
        if (row.Unread)
        {
            DWRITE_TEXT_RANGE name{ 0, row.NameLength };
            if (auto four = row.Sender.try_as<IDWriteTextLayout4>(); four && m_textFamily == L"Segoe UI Variable")
            {
                DWRITE_FONT_AXIS_VALUE semibold{ DWRITE_FONT_AXIS_TAG_WEIGHT, 600 };
                four->SetFontAxisValues(&semibold, 1, name);
            }
            else
                row.Sender->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, name);
        }
        row.SenderHeight = std::max({ HeightOf(row.Sender.get()), HeightOf(row.Date.get()), HeightOf(row.Size.get()) });

        float lines = y + row.SenderHeight;
        // The subject, on two lines at most, a little short of the end.
        std::wstring subject = message.Subject.empty() ? Strings::Get(L"NoSubject") : message.Subject;
        row.SubjectTop = lines + 2;
        row.Subject = MakeLayout(subject, m_caption.get(), width - 40, 2, true);
        float subjectHeight = HeightOf(row.Subject.get());
        lines = row.SubjectTop + subjectHeight;
        bool twoLineSubject = subjectHeight > 12 * 2;

        if (!parts.To.empty())
        {
            row.ToTop = lines + 2;
            row.To = MakeLayout(Strings::Format(L"ToLine", { parts.To }), m_caption.get(), width, 1, true);
            lines = row.ToTop + HeightOf(row.To.get());
        }
        if (parts.Preview)
        {
            // Three lines under the sender at most: a subject on two leaves
            // the preview one.
            row.PreviewTop = lines + 2;
            row.Preview = MakeLayout(message.Preview, m_caption.get(), width, twoLineSubject ? 1 : 2, true);
            lines = row.PreviewTop + HeightOf(row.Preview.get());
        }
        if (m_content.ShowIdentity && !message.Identity.empty())
        {
            row.LocationTop = lines + 2 + 2;
            row.Location = MakeLayout(message.Identity, m_caption.get(), width, 1, true);
            lines = row.LocationTop + HeightOf(row.Location.get());
        }

        float content = std::max(lines, row.Picture ? y + 2 + PictureSize : y + 7 + 8);
        row.Rect = { Outer, top, View::Width - Outer, content + RowInset };
    }

    float View::Layout(float maxHeight)
    {
        float textWidth = View::Width - 2 * Outer - 2 * RowPadding;
        m_title = MakeLayout(TitleText(), m_bodyStrong.get(), textWidth, 1, true);
        float titleHeight = HeightOf(m_title.get());
        m_titleRect = { Outer + RowPadding, Top, Outer + RowPadding + textWidth, Top + titleHeight };
        m_rowsTop = Top + titleHeight + TitleGap;

        m_rows.resize(m_content.Messages.size());
        float y = m_rowsTop;
        for (size_t i = 0; i < m_rows.size(); ++i)
        {
            LayoutRow(m_rows[i], m_content.Messages[i], y);
            m_rows[i].Divider = i + 1 < m_rows.size();
            y = m_rows[i].Rect.bottom;
        }
        m_rowsHeight = y - m_rowsTop;

        float statusBlock = 0;
        m_status = nullptr;
        m_statusRect = {};
        if (m_rows.empty())
        {
            m_status = MakeLayout(StatusText(), m_caption.get(), textWidth, 0, false);
            float h = HeightOf(m_status.get());
            m_statusRect = { Outer + RowPadding, m_rowsTop + 10, Outer + RowPadding + textWidth, m_rowsTop + 10 + h };
            statusBlock = 10 + h + 10;
        }

        // Taller than there is room for: the rows scroll, the panel as tall
        // as the room.
        float full = m_rowsTop + m_rowsHeight + statusBlock + Bottom + FooterHeight;
        m_viewport = m_rowsHeight;
        if (full > maxHeight && maxHeight > 0) m_viewport = std::max(0.0f, m_rowsHeight - (full - maxHeight));
        m_scroll = std::clamp(m_scroll, 0.0f, m_rowsHeight - m_viewport);
        m_footerTop = m_rowsTop + m_viewport + statusBlock + Bottom;
        m_height = m_footerTop + FooterHeight;
        m_openGlyph = MakeLayout(L"", m_icon16.get(), ButtonSize, 1, false);
        return m_height;
    }

    // ------------------------------------------------------------ what is where

    D2D1_RECT_F View::Bounds(Target const& target) const
    {
        float buttonTop = m_footerTop + (FooterHeight - ButtonSize) / 2;
        switch (target.What)
        {
        case Target::Kind::Row:
            if (target.Row < m_rows.size()) return Offset(m_rows[target.Row].Rect, -m_scroll);
            break;
        case Target::Kind::Open: return { 8, buttonTop, 8 + ButtonSize, buttonTop + ButtonSize };
        case Target::Kind::Settings:
            return { View::Width - 8 - ButtonSize, buttonTop, View::Width - 8, buttonTop + ButtonSize };
        default: break;
        }
        return {};
    }

    bool View::PointerInRows(D2D1_POINT_2F point) const
    {
        return point.y >= m_rowsTop && point.y < m_rowsTop + m_viewport && point.x >= 0 && point.x < View::Width;
    }

    bool View::IsInView(Target const& target) const
    {
        if (target.What != Target::Kind::Row) return target.What != Target::Kind::None;
        auto r = Bounds(target);
        return r.bottom > m_rowsTop && r.top < m_rowsTop + m_viewport;
    }

    Target View::HitTest(D2D1_POINT_2F point) const
    {
        if (PointerInRows(point))
            for (size_t i = 0; i < m_rows.size(); ++i)
                if (Contains(Bounds({ Target::Kind::Row, i }), point)) return { Target::Kind::Row, i };
        for (auto kind : { Target::Kind::Open, Target::Kind::Settings })
            if (Contains(Bounds({ kind, 0 }), point)) return { kind, 0 };
        return {};
    }

    std::vector<Target> View::Focusables() const
    {
        std::vector<Target> all;
        for (size_t i = 0; i < m_rows.size(); ++i) all.push_back({ Target::Kind::Row, i });
        all.push_back({ Target::Kind::Open, 0 });
        all.push_back({ Target::Kind::Settings, 0 });
        return all;
    }

    bool View::ScrollBy(float dy)
    {
        float before = m_scroll;
        m_scroll = std::clamp(m_scroll + dy, 0.0f, std::max(0.0f, m_rowsHeight - m_viewport));
        return m_scroll != before;
    }

    void View::ScrollIntoView(Target const& target)
    {
        if (target.What != Target::Kind::Row || target.Row >= m_rows.size()) return;
        auto const& r = m_rows[target.Row].Rect;
        float top = r.top - m_rowsTop, bottom = r.bottom - m_rowsTop;
        if (top < m_scroll) m_scroll = top;
        else if (bottom > m_scroll + m_viewport) m_scroll = bottom - m_viewport;
        m_scroll = std::clamp(m_scroll, 0.0f, std::max(0.0f, m_rowsHeight - m_viewport));
    }

    std::wstring View::TitleText() const
    {
        return Strings::Get(L"PanelTitle/Text");
    }

    std::wstring View::StatusText() const
    {
        if (!m_content.Messages.empty()) return {};
        return Strings::Get(m_content.NoAccounts ? L"PanelNoAccounts" : L"PanelNoMail");
    }

    std::wstring View::NameOf(Target const& target) const
    {
        switch (target.What)
        {
        case Target::Kind::Row:
        {
            if (target.Row >= m_content.Messages.size()) return {};
            auto const& m = m_content.Messages[target.Row];
            // As the list's rows are named (Rows::RowName).
            std::wstring subject = m.Subject.empty() ? Strings::Get(L"NoSubject") : m.Subject;
            return (m.Unread ? L"● " : L"") + m.From + L", " + subject + L", " + Strings::When(m.Received);
        }
        case Target::Kind::Open: return Strings::Get(L"PanelOpen/[using:Microsoft.UI.Xaml.Automation]AutomationProperties/Name");
        case Target::Kind::Settings:
            return Strings::Get(L"FlyoutSettings/[using:Microsoft.UI.Xaml.Automation]AutomationProperties/Name");
        default: return {};
        }
    }

    // ------------------------------------------------------------ logos

    void View::LogoKnown(std::string const& domain)
    {
        m_logos.erase(domain);
        m_logoAsked.erase(domain);
    }

    ID2D1SvgDocument* View::LogoFor(ID2D1DeviceContext5* dc, std::string const& domain)
    {
        if (domain.empty() || !dc) return nullptr;
        if (auto found = m_logos.find(domain); found != m_logos.end()) return found->second.get();

        auto svg = Logos::KeptSvg(domain);
        if (!svg)
        {
            // Not known yet: the initial meanwhile, the logo when it comes.
            if (!m_logoAsked[domain] && NeedLogo)
            {
                m_logoAsked[domain] = true;
                NeedLogo(domain);
            }
            return nullptr;
        }
        winrt::com_ptr<ID2D1SvgDocument> document;
        if (!svg->empty())
        {
            auto stream = StreamOf(svg->data(), svg->size());
            if (stream && SUCCEEDED(dc->CreateSvgDocument(stream.get(), { PictureSize, PictureSize }, document.put())))
            {
                // Filling the rounded square, as the WinUI rows' UniformToFill
                // did: "slice", centred. One without a viewBox gets one from
                // its own size, or it would be drawn at that size.
                winrt::com_ptr<ID2D1SvgElement> root;
                document->GetRoot(root.put());
                if (root && !root->IsAttributeSpecified(L"viewBox"))
                {
                    D2D1_SVG_LENGTH w{}, h{};
                    if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &w, sizeof(w))) &&
                        SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &h, sizeof(h))) &&
                        w.value > 0 && h.value > 0)
                    {
                        D2D1_SVG_VIEWBOX box{ 0, 0, w.value, h.value };
                        root->SetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &box, sizeof(box));
                    }
                }
                if (root)
                {
                    D2D1_SVG_PRESERVE_ASPECT_RATIO fill{ FALSE, D2D1_SVG_ASPECT_ALIGN_X_MID_Y_MID, D2D1_SVG_ASPECT_SCALING_SLICE };
                    root->SetAttributeValue(L"preserveAspectRatio", D2D1_SVG_ATTRIBUTE_POD_TYPE_PRESERVE_ASPECT_RATIO, &fill,
                                            sizeof(fill));
                    D2D1_SVG_LENGTH whole{ PictureSize, D2D1_SVG_LENGTH_UNITS_NUMBER };
                    root->SetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &whole, sizeof(whole));
                    root->SetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &whole, sizeof(whole));
                }
            }
            else
                document = nullptr; // a logo Direct2D cannot draw: the initial
        }
        m_logos[domain] = document;
        return document.get();
    }

    ID2D1Geometry* View::Gear(ID2D1DeviceContext* dc)
    {
        if (m_gear) return m_gear.get();
        winrt::com_ptr<ID2D1DeviceContext5> five;
        if (FAILED(dc->QueryInterface(IID_PPV_ARGS(five.put())))) return nullptr;
        std::string svg = winrt::to_string(GearSvg);
        auto stream = StreamOf(svg.data(), svg.size());
        winrt::com_ptr<ID2D1SvgDocument> document;
        if (!stream || FAILED(five->CreateSvgDocument(stream.get(), { 20, 20 }, document.put()))) return nullptr;
        winrt::com_ptr<ID2D1SvgElement> root, path;
        document->GetRoot(root.put());
        if (!root) return nullptr;
        root->GetFirstChild(path.put());
        if (!path) return nullptr;
        winrt::com_ptr<ID2D1SvgPathData> data;
        if (FAILED(path->GetAttributeValue(L"d", IID_PPV_ARGS(data.put()))) || !data) return nullptr;
        winrt::com_ptr<ID2D1PathGeometry1> geometry;
        if (FAILED(data->CreatePathGeometry(D2D1_FILL_MODE_WINDING, geometry.put()))) return nullptr;
        m_gear = geometry;
        return m_gear.get();
    }

    void View::DeviceLost()
    {
        m_device = nullptr;
        m_logos.clear();
        m_gear = nullptr;
    }

    // ------------------------------------------------------------ drawing

    void View::DrawPicture(ID2D1DeviceContext* dc, Row const& row, D2D1_POINT_2F at, ID2D1Brush* white)
    {
        D2D1_ROUNDED_RECT square{ { at.x, at.y, at.x + PictureSize, at.y + PictureSize }, 8, 8 };
        winrt::com_ptr<ID2D1DeviceContext5> five;
        dc->QueryInterface(IID_PPV_ARGS(five.put()));
        ID2D1SvgDocument* logo = row.Brand.empty() ? nullptr : LogoFor(five.get(), row.Brand);

        if (logo)
        {
            // On white, inside the rounded square, its edge drawn smooth.
            dc->FillRoundedRectangle(square, white);
            winrt::com_ptr<ID2D1RoundedRectangleGeometry> clip;
            m_d2d->CreateRoundedRectangleGeometry(square, clip.put());
            dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip.get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE), nullptr);
            D2D1_MATRIX_3X2_F before;
            dc->GetTransform(&before);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(at.x, at.y) * before);
            five->DrawSvgDocument(logo);
            dc->SetTransform(before);
            dc->PopLayer();
            return;
        }

        winrt::com_ptr<ID2D1SolidColorBrush> colour;
        dc->CreateSolidColorBrush(row.Colour, colour.put());
        dc->FillRoundedRectangle(square, colour.get());
        if (!row.Letter) return;
        // The letter's ink in the middle of the square, as WinUI's tight
        // line bounds put it.
        DWRITE_OVERHANG_METRICS ink{};
        row.Letter->GetOverhangMetrics(&ink);
        DWRITE_TEXT_METRICS metrics{};
        row.Letter->GetMetrics(&metrics);
        float inkLeft = -ink.left, inkRight = metrics.layoutWidth + ink.right;
        float inkTop = -ink.top, inkBottom = metrics.layoutHeight + ink.bottom;
        float x = at.x + (PictureSize - (inkRight - inkLeft)) / 2 - inkLeft;
        float y = at.y + (PictureSize - (inkBottom - inkTop)) / 2 - inkTop;
        dc->DrawTextLayout({ x, y }, row.Letter.get(), white, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    void View::DrawFocus(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float radius, float scale)
    {
        // WinUI's: two pixels of the outer colour round one of the inner,
        // three outside the control.
        winrt::com_ptr<ID2D1SolidColorBrush> outer, inner;
        auto p = PaletteOf(m_theme);
        dc->CreateSolidColorBrush(p.FocusOuter, outer.put());
        dc->CreateSolidColorBrush(p.FocusInner, inner.put());
        float px = 1.0f / scale;
        D2D1_RECT_F o{ rect.left - 3 + px, rect.top - 3 + px, rect.right + 3 - px, rect.bottom + 3 - px };
        dc->DrawRoundedRectangle({ o, radius + 3, radius + 3 }, outer.get(), 2 * px);
        D2D1_RECT_F i{ rect.left - 1 + px / 2, rect.top - 1 + px / 2, rect.right + 1 - px / 2, rect.bottom + 1 - px / 2 };
        dc->DrawRoundedRectangle({ i, radius + 1, radius + 1 }, inner.get(), px);
    }

    void View::Draw(ID2D1DeviceContext* dc, float scale, bool opaque)
    {
        if (m_device != dc)
        {
            DeviceLost();
            m_device = dc;
        }
        auto p = PaletteOf(m_theme);
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        dc->Clear(opaque ? p.Backdrop : D2D1::ColorF(0, 0, 0, 0));

        auto brush = [&](D2D1_COLOR_F c)
        {
            winrt::com_ptr<ID2D1SolidColorBrush> b;
            dc->CreateSolidColorBrush(c, b.put());
            return b;
        };
        auto surface = brush(p.Surface), footer = brush(p.Footer), divider = brush(p.Divider);
        auto primary = brush(p.Primary), secondary = brush(p.Secondary), tertiary = brush(p.Tertiary);
        auto subject = brush(Faded(p.Primary, 0.82f)), accent = brush(p.Accent), flag = brush(p.Flag);
        auto white = brush(D2D1::ColorF(1, 1, 1, 1)), strong = brush(p.Strong);
        float px = 1.0f / scale;
        auto snap = [scale](float v) { return std::round(v * scale) / scale; };

        // The surface, and the title on it.
        dc->FillRectangle({ 0, 0, View::Width, m_footerTop }, surface.get());
        if (m_title) dc->DrawTextLayout({ m_titleRect.left, m_titleRect.top }, m_title.get(), primary.get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);

        // The rows, cut off where they scroll.
        dc->PushAxisAlignedClip({ 0, m_rowsTop, View::Width, m_rowsTop + m_viewport }, D2D1_ANTIALIAS_MODE_ALIASED);
        for (size_t i = 0; i < m_rows.size(); ++i)
        {
            auto const& row = m_rows[i];
            Target target{ Target::Kind::Row, i };
            auto rect = Bounds(target);
            if (rect.bottom < m_rowsTop || rect.top > m_rowsTop + m_viewport) continue;
            float dy = -m_scroll;

            bool pressed = m_pressed == target && m_hover == target;
            bool hovered = m_hover == target;
            if (pressed || hovered)
            {
                auto fill = brush(pressed ? p.RowPressed : p.RowHover);
                dc->FillRoundedRectangle({ rect, Radius, Radius }, fill.get());
            }
            bool inverted = p.HoverInverts && hovered;
            auto text = [&](winrt::com_ptr<ID2D1SolidColorBrush> const& b) { return inverted ? brush(p.HoverText) : b; };

            float left = Outer + RowPadding;
            float right = View::Width - Outer - RowPadding;
            float y = row.Top + dy + RowInset;
            if (row.Unread)
                dc->FillEllipse({ { left + 4, y + 7 + 4 }, 4, 4 }, accent.get());
            if (row.Picture) DrawPicture(dc, row, { left + 8 + 6, y + 2 }, white.get());

            // The top line, its end first.
            float x = right;
            auto centred = [&](float h) { return y + (row.SenderHeight - h) / 2; };
            if (row.Date)
            {
                x -= WidthOf(row.Date.get());
                dc->DrawTextLayout({ x, centred(HeightOf(row.Date.get())) }, row.Date.get(), text(secondary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                x -= 6;
            }
            if (row.Size)
            {
                x -= WidthOf(row.Size.get());
                dc->DrawTextLayout({ x, centred(HeightOf(row.Size.get())) }, row.Size.get(), text(secondary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                x -= 6;
            }
            auto glyph = [&](wchar_t const* g, ID2D1Brush* b)
            {
                auto layout = MakeLayout(g, m_icon12.get(), 12, 1, false);
                layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                x -= 12;
                dc->DrawTextLayout({ x, centred(HeightOf(layout.get())) }, layout.get(), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                x -= 6;
            };
            if (row.Attachment) glyph(L"", text(secondary).get());
            if (row.Flagged) glyph(L"", flag.get());

            if (row.Sender)
            {
                // The name, then its address, quieter.
                if (row.HasAddress)
                {
                    auto quiet = text(secondary);
                    row.Sender->SetDrawingEffect(quiet.get(), { row.NameLength, UINT32_MAX - row.NameLength });
                }
                dc->DrawTextLayout({ row.TextLeft, y }, row.Sender.get(), text(primary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
            if (row.Subject) dc->DrawTextLayout({ row.TextLeft, row.SubjectTop + dy }, row.Subject.get(), text(subject).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            if (row.To) dc->DrawTextLayout({ row.TextLeft, row.ToTop + dy }, row.To.get(), text(secondary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            if (row.Preview) dc->DrawTextLayout({ row.TextLeft, row.PreviewTop + dy }, row.Preview.get(), text(tertiary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            if (row.Location)
                dc->DrawTextLayout({ row.TextLeft, row.LocationTop + dy }, row.Location.get(), text(secondary).get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);

            // A line between rows, as in the message list: a whole screen
            // pixel, inside the highlight at either end.
            if (row.Divider)
            {
                float bottom = snap(rect.bottom);
                dc->FillRectangle({ left, bottom - px, right, bottom }, divider.get());
            }
        }

        // The rows' scroll bar, thin, while the pointer is over them.
        if (m_viewport < m_rowsHeight && m_pointerInRows && m_rowsHeight > 0)
        {
            float track = m_viewport - 8;
            float thumb = std::max(24.0f, track * m_viewport / m_rowsHeight);
            float at = m_rowsTop + 4 + (track - thumb) * (m_scroll / (m_rowsHeight - m_viewport));
            dc->FillRoundedRectangle({ { View::Width - Outer - 4, at, View::Width - Outer - 2, at + thumb }, 1, 1 }, strong.get());
        }
        dc->PopAxisAlignedClip();

        if (m_status) dc->DrawTextLayout({ m_statusRect.left, m_statusRect.top }, m_status.get(), secondary.get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);

        // The footer strip, a line along its top, and its two buttons.
        dc->FillRectangle({ 0, m_footerTop, View::Width, m_height }, footer.get());
        dc->FillRectangle({ 0, m_footerTop, View::Width, m_footerTop + 1 }, divider.get());
        for (auto kind : { Target::Kind::Open, Target::Kind::Settings })
        {
            Target target{ kind, 0 };
            auto rect = Bounds(target);
            bool hovered = m_hover == target, pressed = hovered && m_pressed == target;
            if (hovered || pressed)
            {
                auto fill = brush(pressed ? p.SubtlePressed : p.SubtleHover);
                dc->FillRoundedRectangle({ rect, Radius, Radius }, fill.get());
            }
            auto ink = (p.HoverInverts && hovered) ? brush(p.HoverText) : primary;
            if (kind == Target::Kind::Open && m_openGlyph)
            {
                m_openGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                float h = HeightOf(m_openGlyph.get());
                dc->DrawTextLayout({ rect.left, rect.top + (ButtonSize - h) / 2 }, m_openGlyph.get(), ink.get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
            else if (kind == Target::Kind::Settings)
                if (auto gear = Gear(dc))
                {
                    // The 20-unit icon in a 16 DIP box, in the button's middle.
                    D2D1_MATRIX_3X2_F before;
                    dc->GetTransform(&before);
                    float s = 16.0f / 20.0f;
                    dc->SetTransform(D2D1::Matrix3x2F::Scale(s, s) *
                                     D2D1::Matrix3x2F::Translation(rect.left + (ButtonSize - 16) / 2,
                                                                   rect.top + (ButtonSize - 16) / 2) *
                                     before);
                    dc->FillGeometry(gear, ink.get());
                    dc->SetTransform(before);
                }
        }

        if (m_focusVisible && m_focus)
        {
            auto rect = Bounds(m_focus);
            bool row = m_focus.What == Target::Kind::Row;
            if (row) dc->PushAxisAlignedClip({ 0, m_rowsTop - 3, View::Width, m_rowsTop + m_viewport + 3 }, D2D1_ANTIALIAS_MODE_ALIASED);
            DrawFocus(dc, rect, Radius, scale);
            if (row) dc->PopAxisAlignedClip();
        }
    }
}
