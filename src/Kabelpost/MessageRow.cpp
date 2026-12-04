#include "pch.h"
#include "MessageRow.h"
#include "Controls/SenderPicture.h"
#include "Services.h"
#include "Strings.h"
#include "Ui/MainModel.h"

using namespace winrt;
using namespace Microsoft::UI;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using ::Kabelpost::Services;
namespace Strings = ::Kabelpost::Strings;

namespace Kabelpost::Rows
{
    namespace
    {
        /// The sender's picture at the row's start (Pictures).
        Border MakePicture(::Kabelpost::Core::Ui::RowParts const& parts, Media::ImageSource const& logo)
        {
            auto picture = ::Kabelpost::Pictures::Picture(parts.Initial, parts.Colour, logo);
            picture.Tag(box_value(L"picture"));
            picture.VerticalAlignment(VerticalAlignment::Top);
            return picture;
        }
    }

    Grid MakeMessageRow(::Kabelpost::Core::Store::MessageRecord const& m, std::wstring const& location,
                        Media::ImageSource const& logo, wchar_t const* locationGlyph)
    {
        auto parts = ::Kabelpost::Core::Ui::RowOf(m, Services::Get().Settings);
        auto style = [](wchar_t const* key)
        {
            return Application::Current().Resources().Lookup(box_value(key)).as<Style>();
        };

        Grid grid;
        grid.ColumnSpacing(10);
        grid.Padding(ThicknessHelper::FromLengths(0, 8, 0, 8));
        ColumnDefinition dot;
        dot.Width(GridLength{ 8, GridUnitType::Pixel });
        grid.ColumnDefinitions().Append(dot);
        // The picture, between the unread dot and the text: the dot close
        // to it, the text a little further off.
        int textColumn = 1;
        if (parts.Picture)
        {
            grid.ColumnSpacing(0);
            ColumnDefinition pictureColumn;
            pictureColumn.Width(GridLengthHelper::Auto());
            grid.ColumnDefinitions().Append(pictureColumn);
            auto picture = MakePicture(parts, logo);
            picture.Margin(ThicknessHelper::FromLengths(6, 2, 12, 0));
            Grid::SetColumn(picture, 1);
            grid.Children().Append(picture);
            textColumn = 2;
        }
        grid.ColumnDefinitions().Append(ColumnDefinition());

        // What changes - read, flagged, the preview - is always there,
        // shown or not, and named, to be set on the row (UpdateRow).
        Shapes::Ellipse unread;
        unread.Tag(box_value(L"dot"));
        unread.Width(8);
        unread.Height(8);
        unread.VerticalAlignment(VerticalAlignment::Top);
        unread.Margin(ThicknessHelper::FromLengths(0, 7, 0, 0));
        unread.Fill(Application::Current().Resources().Lookup(box_value(L"AccentFillColorDefaultBrush")).as<Media::Brush>());
        unread.Visibility(m.Seen ? Visibility::Collapsed : Visibility::Visible);
        grid.Children().Append(unread);

        StackPanel lines;
        lines.Spacing(2);
        Grid::SetColumn(lines, textColumn);

        Grid top;
        top.ColumnDefinitions().Append(ColumnDefinition());
        ColumnDefinition timeColumn;
        timeColumn.Width(GridLengthHelper::Auto());
        top.ColumnDefinitions().Append(timeColumn);

        TextBlock from;
        from.Tag(box_value(L"from"));
        auto sender = parts.Sender;
        if (!parts.SenderAddress.empty())
        {
            // The name, then its address, quieter.
            Documents::Run name;
            name.Text(sender);
            from.Inlines().Append(name);
            Documents::Run address;
            address.Text(L"  " + parts.SenderAddress);
            address.FontWeight(Windows::UI::Text::FontWeights::Normal());
            address.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Media::Brush>());
            from.Inlines().Append(address);
        }
        else
            from.Text(sender);
        from.TextTrimming(TextTrimming::CharacterEllipsis);
        if (!m.Seen) from.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        top.Children().Append(from);

        StackPanel right;
        right.Orientation(Orientation::Horizontal);
        right.Spacing(6);
        right.Margin(ThicknessHelper::FromLengths(8, 0, 0, 0));
        Grid::SetColumn(right, 1);
        FontIcon flag;
        flag.Tag(box_value(L"flag"));
        flag.Glyph(L"\uE7C1");
        flag.FontSize(12);
        flag.Foreground(Media::SolidColorBrush(Windows::UI::Color{ 255, 0xC4, 0x2B, 0x1C }));
        flag.Visibility(m.Flagged ? Visibility::Visible : Visibility::Collapsed);
        right.Children().Append(flag);
        if (m.HasAttachments)
        {
            FontIcon clip;
            clip.Glyph(L"\uE723");
            clip.FontSize(12);
            clip.Style(style(L"SecondaryIcon"));
            right.Children().Append(clip);
        }
        if (parts.Size)
        {
            TextBlock size;
            size.Text(Strings::Size(m.Size));
            size.Style(style(L"SecondaryCaption"));
            size.VerticalAlignment(VerticalAlignment::Center);
            right.Children().Append(size);
        }
        auto when = Strings::When(m.Received);
        if (parts.Date)
        {
            TextBlock date;
            date.Text(when);
            date.Style(style(L"SecondaryCaption"));
            date.VerticalAlignment(VerticalAlignment::Center);
            right.Children().Append(date);
        }
        top.Children().Append(right);
        lines.Children().Append(top);

        TextBlock subject;
        subject.Tag(box_value(L"subject"));
        subject.Text(m.Subject.empty() ? Strings::Get(L"NoSubject") : m.Subject);
        subject.TextTrimming(TextTrimming::CharacterEllipsis);
        // The subject smaller and quieter under the sender; unread shows
        // in the dot and the bold sender.
        subject.Style(style(L"SecondaryCaption"));
        // Two lines at most: a long subject is mostly there to read, and
        // the ellipsis comes at the end of the second. It turns a little
        // short of the row's end, so the lines read as a block of their
        // own under the sender and the date.
        subject.TextWrapping(TextWrapping::Wrap);
        subject.MaxLines(2);
        subject.Margin(ThicknessHelper::FromLengths(0, 0, 40, 0));
        // A little darker than secondary text, between it and the sender.
        subject.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorPrimaryBrush")).as<Media::Brush>());
        subject.Opacity(0.82);
        lines.Children().Append(subject);

        if (!parts.To.empty())
        {
            TextBlock to;
            to.Text(Strings::Format(L"ToLine", { parts.To }));
            to.TextTrimming(TextTrimming::CharacterEllipsis);
            to.Style(style(L"SecondaryCaption"));
            to.TextWrapping(TextWrapping::NoWrap);
            lines.Children().Append(to);
        }
        if (Services::Get().Settings.ListPreview)
        {
            TextBlock preview;
            preview.Tag(box_value(L"preview"));
            preview.Visibility(parts.Preview ? Visibility::Visible : Visibility::Collapsed);
            // The start of the text, a step quieter than the subject and
            // at most two lines - a long link no longer fills the row.
            preview.Text(m.Preview);
            preview.Style(style(L"SecondaryCaption"));
            preview.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorTertiaryBrush")).as<Media::Brush>());
            preview.TextWrapping(TextWrapping::Wrap);
            preview.MaxLines(2);
            preview.TextTrimming(TextTrimming::CharacterEllipsis);
            lines.Children().Append(preview);
            // Three lines under the sender at most: a subject on two
            // leaves the preview one, so no row stands out by its height.
            subject.SizeChanged([preview](Windows::Foundation::IInspectable const& sender, SizeChangedEventArgs const&)
            {
                auto text = sender.as<TextBlock>();
                int lines = text.ActualHeight() > text.FontSize() * 2 ? 1 : 2;
                if (preview.MaxLines() != lines) preview.MaxLines(lines);
            });
        }
        if (!location.empty())
        {
            StackPanel where;
            where.Orientation(Orientation::Horizontal);
            where.Spacing(4);
            where.Margin(ThicknessHelper::FromLengths(0, 2, 0, 0));
            FontIcon folder;
            folder.Glyph(locationGlyph);
            folder.FontSize(11);
            folder.Style(style(L"SecondaryIcon"));
            where.Children().Append(folder);
            TextBlock text;
            text.Text(location);
            text.TextTrimming(TextTrimming::CharacterEllipsis);
            text.Style(style(L"SecondaryCaption"));
            text.TextWrapping(TextWrapping::NoWrap);
            where.Children().Append(text);
            lines.Children().Append(where);
        }
        grid.Children().Append(lines);

        Automation::AutomationProperties::SetName(grid, hstring{ RowName(m) });
        return grid;
    }

    /// A row's name, as a screen reader says it.
    std::wstring RowName(::Kabelpost::Core::Store::MessageRecord const& m)
    {
        auto parts = ::Kabelpost::Core::Ui::RowOf(m, Services::Get().Settings);
        return (m.Seen ? L"" : L"● ") + parts.Sender + L", " + (m.Subject.empty() ? Strings::Get(L"NoSubject") : m.Subject) +
               L", " + Strings::When(m.Received);
    }
}
