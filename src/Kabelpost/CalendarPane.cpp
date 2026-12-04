#include "pch.h"
#include "CalendarPane.h"
#include "Mail/CalendarService.h"
#include "Services.h"
#include "Strings.h"
#include "Calendar/Remote.h"
#include "Calendar/Time.h"
#include "Json.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.System.h>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace Media = Microsoft::UI::Xaml::Media;
namespace Shapes = Microsoft::UI::Xaml::Shapes;
namespace Primitives = Microsoft::UI::Xaml::Controls::Primitives;
namespace Cal = Kabelpost::Core::Calendar;
using winrt::Windows::Foundation::IInspectable;

namespace Kabelpost
{
    namespace
    {
        constexpr int64_t Day = 86400;
        constexpr double GutterWidth = 56;

        Media::Brush Resource(wchar_t const* key)
        {
            return Application::Current().Resources().Lookup(box_value(key)).as<Media::Brush>();
        }

        GridLength Star(double value = 1) { return GridLength{ value, GridUnitType::Star }; }
        GridLength Auto() { return GridLength{ 1, GridUnitType::Auto }; }
        GridLength Pixels(double value) { return GridLength{ value, GridUnitType::Pixel }; }

        TextBlock Text(std::wstring const& text, double size = 14, bool secondary = false)
        {
            TextBlock block;
            block.Text(text);
            block.FontSize(size);
            block.TextTrimming(TextTrimming::CharacterEllipsis);
            if (secondary) block.Foreground(Resource(L"TextFillColorSecondaryBrush"));
            return block;
        }

        std::optional<Windows::UI::Color> ParseColour(std::wstring const& text)
        {
            if (text.size() != 7 || text[0] != L'#') return std::nullopt;
            auto value = wcstoul(text.c_str() + 1, nullptr, 16);
            return Windows::UI::Color{ 255, static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8),
                                       static_cast<uint8_t>(value) };
        }

        /// The colours given to calendars that have none of their own.
        Windows::UI::Color Palette(int64_t id)
        {
            static constexpr uint32_t colours[] = { 0x3a7bd5, 0x2e9e6a, 0xc2410c, 0x8b5cf6,
                                                    0xdb2777, 0x0891b2, 0xca8a04, 0x64748b };
            auto value = colours[static_cast<size_t>(id) % std::size(colours)];
            return { 255, static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value) };
        }

        // Dates and times as the user's region writes them.

        SYSTEMTIME SystemDay(int64_t day)
        {
            auto d = Cal::CivilFromDays(day);
            SYSTEMTIME st{};
            st.wYear = static_cast<WORD>(d.Year);
            st.wMonth = static_cast<WORD>(d.Month);
            st.wDay = static_cast<WORD>(d.Day);
            st.wDayOfWeek = static_cast<WORD>((Cal::Weekday(day) + 1) % 7);
            return st;
        }

        std::wstring DateText(int64_t day, DWORD flags, wchar_t const* format = nullptr)
        {
            wchar_t text[128]{};
            auto st = SystemDay(day);
            if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, format ? 0 : flags, &st, format, text, 128, nullptr)) return {};
            return text;
        }

        /// "november 2026" as a title: "November 2026".
        std::wstring Capitalized(std::wstring text)
        {
            if (!text.empty()) CharUpperBuffW(text.data(), 1);
            return text;
        }

        std::wstring TimeText(int minutes)
        {
            SYSTEMTIME st{};
            st.wYear = 2000;
            st.wMonth = 1;
            st.wDay = 1;
            st.wHour = static_cast<WORD>(minutes / 60 % 24);
            st.wMinute = static_cast<WORD>(minutes % 60);
            wchar_t text[64]{};
            if (!GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, text, 64)) return Cal::ClockText(minutes);
            return text;
        }

        std::wstring WeekdayName(int weekday)
        {
            wchar_t text[64]{};
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDAYNAME1 + weekday, text, 64);
            return text;
        }

        std::wstring WeekdayShort(int weekday)
        {
            wchar_t text[32]{};
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SABBREVDAYNAME1 + weekday, text, 32);
            return text;
        }

        /// The region's long date with its weekday - which some regions'
        /// long dates have already ("Saturday, November 14, 2026") and
        /// others not ("den 14 november 2026").
        std::wstring DayText(int64_t day)
        {
            wchar_t format[80]{};
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SLONGDATE, format, 80);
            auto date = DateText(day, DATE_LONGDATE);
            if (wcsstr(format, L"ddd")) return Capitalized(date);
            return Capitalized(WeekdayName(Cal::Weekday(day))) + L", " + date;
        }

        int FirstWeekday()
        {
            wchar_t text[4]{};
            if (!GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, text, 4)) return 0;
            return std::clamp(_wtoi(text), 0, 6);
        }

        /// ISO 8601: the week its Thursday is in.
        int WeekNumber(int64_t day)
        {
            int64_t thursday = day - Cal::Weekday(day) + 3;
            int64_t january = Cal::DaysFromCivil(Cal::CivilFromDays(thursday).Year, 1, 1);
            return static_cast<int>((thursday - january) / 7 + 1);
        }

        int64_t Today(Cal::Zone const& local)
        {
            return Cal::DayOf(local.ToWall(static_cast<int64_t>(time(nullptr))));
        }

        int MinuteOfDay(int64_t utc, Cal::Zone const& local)
        {
            auto wall = local.ToWall(utc);
            return static_cast<int>((wall - Cal::DayOf(wall) * Day) / 60);
        }

        void Place(FrameworkElement const& element, int row, int column, int columnSpan = 1)
        {
            Grid::SetRow(element, row);
            Grid::SetColumn(element, column);
            if (columnSpan > 1) Grid::SetColumnSpan(element, columnSpan);
        }

        Border Line(bool vertical)
        {
            Border line;
            line.Background(Resource(L"DividerStrokeColorDefaultBrush"));
            if (vertical)
            {
                line.Width(1);
                line.HorizontalAlignment(HorizontalAlignment::Left);
            }
            else
            {
                line.Height(1);
                line.VerticalAlignment(VerticalAlignment::Top);
            }
            line.IsHitTestVisible(false);
            return line;
        }
    }

    CalendarPane::CalendarPane(Grid const& host, std::function<void(int64_t accountId)> allowAccess)
        : m_host(host), m_allowAccess(std::move(allowAccess))
    {
        m_local = Cal::LocalZone();
        m_firstWeekday = FirstWeekday();
        m_day = Today(*m_local);
        auto const& remembered = Services::Get().Settings.CalendarView;
        m_view = remembered == L"day" ? Cal::View::Day
                 : remembered == L"month" ? Cal::View::Month
                 : remembered == L"agenda" ? Cal::View::Agenda
                                           : Cal::View::Week;
        m_writtenToken = Services::Get().EventWritten.Add([this](Core::Json::Value const& message)
        {
            auto request = message.Find(L"request");
            auto problem = message.Find(L"problem");
            OnEventWritten(request ? static_cast<int64_t>(request->AsNumber().value_or(0)) : 0,
                           problem ? problem->AsString().value_or(L"") : L"");
        });
    }

    CalendarPane::~CalendarPane()
    {
        Services::Get().EventWritten.Remove(m_writtenToken);
    }

    void CalendarPane::Show()
    {
        if (!m_built) BuildChrome();
        Load();
        BuildList();
        BuildView();
    }

    void CalendarPane::Refresh()
    {
        if (!m_built || m_host.Visibility() != Visibility::Visible) return;
        Show();
    }

    void CalendarPane::Search(std::wstring const& query)
    {
        auto start = query.find_first_not_of(L" 	");
        std::wstring trimmed = start == std::wstring::npos ? L"" : query.substr(start);
        if (trimmed == m_query) return;
        m_query = trimmed;
        if (!m_built || m_host.Visibility() != Visibility::Visible) return;
        Load();
        BuildView();
    }

    void CalendarPane::BuildChrome()
    {
        m_built = true;
        m_host.Padding({ 20, 4, 16, 16 });
        m_host.RowDefinitions().Clear();
        auto header = RowDefinition();
        header.Height(Auto());
        m_host.RowDefinitions().Append(header);
        auto body = RowDefinition();
        body.Height(Star());
        m_host.RowDefinitions().Append(body);

        // The way about on the left, with what is on show; the calendars,
        // the views and a new event on the right.
        Grid top;
        top.Margin({ 4, 0, 4, 10 });
        top.ColumnSpacing(8);
        for (auto width : { Auto(), Star(), Auto() })
        {
            ColumnDefinition column;
            column.Width(width);
            top.ColumnDefinitions().Append(column);
        }
        auto styleOf = [](wchar_t const* key)
        {
            return Application::Current().Resources().Lookup(box_value(key)).as<Microsoft::UI::Xaml::Style>();
        };
        // An icon and its label - the label let go when the page is narrow.
        auto labelled = [this](wchar_t const* glyph, std::wstring const& label, double size = 14)
        {
            StackPanel content;
            content.Orientation(Orientation::Horizontal);
            content.Spacing(8);
            FontIcon icon;
            icon.Glyph(glyph);
            icon.FontSize(size);
            content.Children().Append(icon);
            auto text = Text(label);
            content.Children().Append(text);
            m_labels.push_back(text);
            return content;
        };

        StackPanel nav;
        nav.Orientation(Orientation::Horizontal);
        nav.Spacing(2);
        nav.VerticalAlignment(VerticalAlignment::Center);
        Button today;
        today.Content(box_value(Strings::Get(L"CalendarToday")));
        today.Margin({ 0, 0, 6, 0 });
        today.Click([this](auto&&, auto&&) { Go(m_view, Today(*m_local)); });
        nav.Children().Append(today);
        auto arrow = [&](wchar_t const* glyph, wchar_t const* name, int direction)
        {
            Button button;
            button.Style(styleOf(L"SubtleButton"));
            FontIcon icon;
            icon.Glyph(glyph);
            icon.FontSize(14);
            button.Content(icon);
            button.Width(36);
            button.Height(32);
            ToolTipService::SetToolTip(button, box_value(Strings::Get(name)));
            Automation::AutomationProperties::SetName(button, Strings::Get(name));
            button.Click([this, direction](auto&&, auto&&) { Go(m_view, Cal::Step(m_view, m_day, direction)); });
            nav.Children().Append(button);
        };
        arrow(L"\xE76B", L"CalendarPrevious", -1);
        arrow(L"\xE76C", L"CalendarNext", 1);
        top.Children().Append(nav);

        StackPanel titles;
        titles.VerticalAlignment(VerticalAlignment::Center);
        titles.Margin({ 8, 0, 0, 0 });
        Place(titles, 0, 1);
        m_title = TextBlock();
        m_title.Style(styleOf(L"PageTitle"));
        m_title.Margin({ 0, 0, 0, 0 });
        m_title.TextWrapping(TextWrapping::NoWrap);
        m_title.TextTrimming(TextTrimming::CharacterEllipsis);
        titles.Children().Append(m_title);
        m_subtitle = Text(L"", 13, true);
        titles.Children().Append(m_subtitle);
        top.Children().Append(titles);

        StackPanel tools;
        tools.Orientation(Orientation::Horizontal);
        tools.Spacing(8);
        tools.VerticalAlignment(VerticalAlignment::Center);
        Place(tools, 0, 2);

        // The calendars - each shown or not - and the feeds, behind a
        // button: the view has the page's width.
        m_listScroller = ScrollViewer();
        m_listScroller.HorizontalScrollMode(ScrollMode::Disabled);
        m_listScroller.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        m_listScroller.Width(300);
        m_listScroller.MaxHeight(560);
        m_list = StackPanel();
        m_list.Padding({ 0, 0, 12, 4 });
        m_list.Spacing(2);
        m_listScroller.Content(m_list);
        m_listFlyout = Flyout();
        m_listFlyout.Content(m_listScroller);
        m_listFlyout.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
        Button calendars;
        Grid calendarsContent;
        auto calendarsLabel = labelled(L"\xE81E", Strings::Get(L"CalendarCalendars"));
        calendarsContent.Children().Append(calendarsLabel);
        Shapes::Ellipse alert;
        alert.Width(8);
        alert.Height(8);
        alert.Fill(Resource(L"SystemFillColorCriticalBrush"));
        alert.HorizontalAlignment(HorizontalAlignment::Left);
        alert.VerticalAlignment(VerticalAlignment::Top);
        alert.Margin({ 10, -3, 0, 0 });
        alert.Visibility(Visibility::Collapsed);
        calendarsContent.Children().Append(alert);
        m_listAlert = alert;
        calendars.Content(calendarsContent);
        calendars.Flyout(m_listFlyout);
        ToolTipService::SetToolTip(calendars, box_value(Strings::Get(L"CalendarCalendars")));
        Automation::AutomationProperties::SetName(calendars, Strings::Get(L"CalendarCalendars"));
        tools.Children().Append(calendars);

        // Day, week, month, agenda: one pressed at a time.
        StackPanel views;
        views.Orientation(Orientation::Horizontal);
        std::pair<Cal::View, wchar_t const*> const kinds[] = { { Cal::View::Day, L"CalendarDay" },
                                                               { Cal::View::Week, L"CalendarWeek" },
                                                               { Cal::View::Month, L"CalendarMonth" },
                                                               { Cal::View::Agenda, L"CalendarAgenda" } };
        for (auto [kind, key] : kinds)
        {
            Primitives::ToggleButton button;
            button.Content(box_value(Strings::Get(key)));
            button.MinWidth(60);
            button.Click([this, kind](auto&&, auto&&) { Go(kind, m_day); });
            views.Children().Append(button);
            m_viewButtons.push_back(button);
        }
        tools.Children().Append(views);

        // A new event: on the day on show, in a calendar that takes one.
        m_newEvent = Button();
        m_newEvent.Style(styleOf(L"AccentButtonStyle"));
        m_newEvent.Content(labelled(L"\xE710", Strings::Get(L"CalendarNewEvent"), 12));
        m_newEvent.IsEnabled(false);
        ToolTipService::SetToolTip(m_newEvent, box_value(Strings::Get(L"CalendarNewEventTip")));
        Automation::AutomationProperties::SetName(m_newEvent, Strings::Get(L"CalendarNewEvent"));
        m_newEvent.Click([this](auto&&, auto&&) { EditEvent(std::nullopt); });
        tools.Children().Append(m_newEvent);
        top.Children().Append(tools);
        m_host.Children().Append(top);

        // Narrow: the toolbar's icons without their labels, so the title
        // keeps its room.
        m_host.SizeChanged([this](auto&&, SizeChangedEventArgs const& args)
        {
            auto shown = args.NewSize().Width < 980 ? Visibility::Collapsed : Visibility::Visible;
            for (auto const& label : m_labels) label.Visibility(shown);
        });

        // The view, on a card the page's width.
        Border card;
        Place(card, 1, 0);
        card.Background(Resource(L"CardBackgroundFillColorDefaultBrush"));
        card.BorderBrush(Resource(L"CardStrokeColorDefaultBrush"));
        card.BorderThickness({ 1, 1, 1, 1 });
        card.CornerRadius(unbox_value<CornerRadius>(Application::Current().Resources().Lookup(box_value(L"OverlayCornerRadius"))));
        m_viewHost = Grid();
        card.Child(m_viewHost);
        m_host.Children().Append(card);
        // Drawn again in the other theme: the colours are mixed for it.
        m_host.ActualThemeChanged([this](auto&&, auto&&) { Refresh(); });

        m_timer = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        m_timer.Interval(std::chrono::seconds(60));
        m_timer.Tick([this](auto&&, auto&&) { UpdateNowLine(); });
        m_timer.Start();
    }

    void CalendarPane::Load()
    {
        m_calendars.clear();
        m_accounts.clear();
        m_events.clear();
        m_eventCalendars.clear();
        auto store = Services::Get().Store();
        if (!store) return;
        auto range = Cal::RangeFor(m_view, m_day, m_firstWeekday);
        try
        {
            m_accounts = store->Accounts();
            m_calendars = store->Calendars();
            // The host has it written by now, or has another answer.
            for (auto const& c : m_calendars)
                if (auto here = m_shownHere.find(c.Id); here != m_shownHere.end() && here->second == c.Shown) m_shownHere.erase(here);
            std::set<int64_t> shown;
            for (auto const& c : m_calendars)
            {
                auto here = m_shownHere.find(c.Id);
                if (here != m_shownHere.end() ? here->second : c.Shown) shown.insert(c.Id);
            }
            // A day either side: an event's day on the PC's wall can be
            // either side of its UTC one. Searched: all that is kept.
            int64_t from = (range.First - 1) * Day, to = (range.Last() + 2) * Day;
            if (!m_query.empty())
            {
                from = (m_day - 800) * Day;
                to = (m_day + 800) * Day;
            }
            for (auto& e : store->Events(from, to, false))
            {
                if (!shown.count(e.CalendarId)) continue;
                if (!m_query.empty() && !Cal::Matches(e, m_query, CalendarName(e.CalendarId))) continue;
                m_eventCalendars.push_back(e.CalendarId);
                m_events.push_back(std::move(e));
            }
        }
        catch (Core::Store::StoreError const& e)
        {
            ::OutputDebugStringW((L"calendar: " + e.Message + L"\n").c_str());
        }
        if (m_newEvent) m_newEvent.IsEnabled(!WritableCalendars().empty());
    }

    Windows::UI::Color CalendarPane::ColourOf(int64_t calendarId) const
    {
        for (auto const& c : m_calendars)
            if (c.Id == calendarId)
                if (auto colour = ParseColour(c.Colour)) return *colour;
        return Palette(calendarId);
    }

    Media::Brush CalendarPane::Tint(int64_t calendarId) const
    {
        // The calendar's colour, light under dark text - or dark under light.
        auto colour = ColourOf(calendarId);
        bool dark = m_host.ActualTheme() == ElementTheme::Dark;
        auto mix = [&](uint8_t channel)
        {
            double base = dark ? 0x2b : 0xff;
            double share = dark ? 0.42 : 0.22;
            return static_cast<uint8_t>(std::lround(base + (channel - base) * share));
        };
        return Media::SolidColorBrush(Windows::UI::Color{ 255, mix(colour.R), mix(colour.G), mix(colour.B) });
    }

    std::wstring CalendarPane::CalendarName(int64_t calendarId) const
    {
        for (auto const& c : m_calendars)
            if (c.Id == calendarId)
            {
                for (auto const& a : m_accounts)
                    if (a.Id == c.AccountId) return c.Name + L"  ·  " + a.Address;
                return c.Name;
            }
        return {};
    }

    void CalendarPane::BuildList()
    {
        m_list.Children().Clear();
        auto heading = [&](std::wstring const& text)
        {
            auto block = Text(text, 12, true);
            block.Margin({ 4, m_list.Children().Size() ? 14.0 : 0.0, 0, 4 });
            m_list.Children().Append(block);
        };
        auto check = [&](Core::Store::CalendarRecord const& c) -> CheckBox
        {
            CheckBox box;
            auto here = m_shownHere.find(c.Id);
            box.IsChecked(here != m_shownHere.end() ? here->second : c.Shown);
            StackPanel label;
            label.Orientation(Orientation::Horizontal);
            label.Spacing(8);
            Border swatch;
            swatch.Width(12);
            swatch.Height(12);
            swatch.CornerRadius({ 3, 3, 3, 3 });
            swatch.Background(Media::SolidColorBrush(ColourOf(c.Id)));
            swatch.VerticalAlignment(VerticalAlignment::Center);
            label.Children().Append(swatch);
            auto name = Text(c.Name.empty() ? Strings::Get(L"CalendarUnnamed") : c.Name);
            label.Children().Append(name);
            box.Content(label);
            ToolTipService::SetToolTip(box, box_value(c.Name));
            auto toggled = [this, id = c.Id](IInspectable const& sender, auto&&)
            {
                bool shown = sender.as<CheckBox>().IsChecked().Value();
                m_shownHere[id] = shown;
                if (auto& set = Services::Get().SetCalendarShown) set(id, shown);
                Load();
                BuildView();
            };
            box.Checked(toggled);
            box.Unchecked(toggled);
            return box;
        };

        bool any = false, alert = false;
        for (auto const& account : m_accounts)
        {
            std::vector<Core::Store::CalendarRecord const*> own;
            for (auto const& c : m_calendars)
                if (c.AccountId == account.Id) own.push_back(&c);
            if (own.empty()) continue;
            any = true;
            heading(account.Address);
            bool needsAccess = false;
            std::wstring problem;
            for (auto c : own)
            {
                if (c->Problem == Mail::CalendarService::NeedsAccess) needsAccess = true;
                else if (!c->Problem.empty()) problem = c->Problem;
                // The account's stand-in, until its calendars can be read.
                if (!c->RemoteId.empty()) m_list.Children().Append(check(*c));
            }
            if (needsAccess)
            {
                StackPanel ask;
                ask.Margin({ 4, 2, 0, 4 });
                auto why = Text(Strings::Get(L"CalendarNeedsAccess"), 12, true);
                why.TextWrapping(TextWrapping::Wrap);
                ask.Children().Append(why);
                HyperlinkButton allow;
                allow.Content(box_value(Strings::Get(L"CalendarAllowAccess")));
                allow.Padding({ 0, 4, 0, 4 });
                allow.Click([this, id = account.Id](auto&&, auto&&)
                {
                    m_listFlyout.Hide();
                    if (m_allowAccess) m_allowAccess(id);
                });
                ask.Children().Append(allow);
                m_list.Children().Append(ask);
                alert = true;
            }
            else if (!problem.empty())
            {
                alert = true;
                auto note = Text(Strings::Get(L"CalendarNotUpdated"), 12);
                note.Foreground(Resource(L"SystemFillColorCriticalBrush"));
                note.Margin({ 4, 2, 0, 4 });
                ToolTipService::SetToolTip(note, box_value(problem));
                m_list.Children().Append(note);
            }
        }

        // Feeds: no account, each removable.
        bool feeds = false;
        for (auto const& c : m_calendars)
        {
            if (c.AccountId != 0) continue;
            if (!feeds) heading(Strings::Get(L"CalendarFeeds"));
            feeds = any = true;
            Grid row;
            auto main = ColumnDefinition();
            main.Width(Star());
            row.ColumnDefinitions().Append(main);
            auto side = ColumnDefinition();
            side.Width(Auto());
            row.ColumnDefinitions().Append(side);
            StackPanel left;
            left.Children().Append(check(c));
            if (!c.Problem.empty())
            {
                alert = true;
                auto note = Text(Strings::Get(L"CalendarNotUpdated"), 12);
                note.Foreground(Resource(L"SystemFillColorCriticalBrush"));
                note.Margin({ 28, 0, 0, 4 });
                ToolTipService::SetToolTip(note, box_value(c.Problem));
                left.Children().Append(note);
            }
            row.Children().Append(left);
            Button remove;
            remove.Style(Application::Current().Resources().Lookup(box_value(L"SubtleButton")).as<Microsoft::UI::Xaml::Style>());
            FontIcon icon;
            icon.Glyph(L"");
            icon.FontSize(10);
            remove.Content(icon);
            remove.Padding({ 8, 6, 8, 6 });
            remove.VerticalAlignment(VerticalAlignment::Center);
            ToolTipService::SetToolTip(remove, box_value(Strings::Get(L"CalendarRemoveFeed")));
            Automation::AutomationProperties::SetName(remove, Strings::Get(L"CalendarRemoveFeed"));
            remove.Click([id = c.Id](auto&&, auto&&) { if (auto& remove = Services::Get().RemoveFeed) remove(id); });
            Place(remove, 0, 1);
            row.Children().Append(remove);
            m_list.Children().Append(row);
        }

        if (!any)
        {
            auto none = Text(Strings::Get(L"CalendarNone"), 12, true);
            none.TextWrapping(TextWrapping::Wrap);
            none.Margin({ 4, 14, 0, 4 });
            m_list.Children().Append(none);
        }

        Button add;
        add.Background(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
        add.BorderBrush(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
        add.Padding({ 8, 6, 8, 6 });
        add.Margin({ -4, 12, 0, 0 });
        StackPanel addContent;
        addContent.Orientation(Orientation::Horizontal);
        addContent.Spacing(8);
        FontIcon plus;
        plus.Glyph(L"");
        plus.FontSize(12);
        addContent.Children().Append(plus);
        addContent.Children().Append(Text(Strings::Get(L"CalendarAddFeed")));
        add.Content(addContent);
        add.Click([this](auto&&, auto&&)
        {
            m_listFlyout.Hide();
            AddFeed();
        });
        m_list.Children().Append(add);
        m_listAlert.Visibility(alert ? Visibility::Visible : Visibility::Collapsed);
    }

    fire_and_forget CalendarPane::AddFeed()
    {
        ContentDialog dialog;
        dialog.XamlRoot(m_host.XamlRoot());
        dialog.Title(box_value(Strings::Get(L"CalendarAddFeed")));
        StackPanel panel;
        panel.Spacing(12);
        panel.MinWidth(360);
        auto help = Text(Strings::Get(L"CalendarFeedHelp"), 14, true);
        help.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(help);
        TextBox address;
        address.Header(box_value(Strings::Get(L"CalendarFeedAddress")));
        address.PlaceholderText(L"https://");
        panel.Children().Append(address);
        TextBox name;
        name.Header(box_value(Strings::Get(L"CalendarFeedName")));
        panel.Children().Append(name);
        dialog.Content(panel);
        dialog.PrimaryButtonText(Strings::Get(L"CalendarAdd"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);
        dialog.IsPrimaryButtonEnabled(false);
        address.TextChanged([dialog, address](auto&&, auto&&)
        {
            std::wstring text{ address.Text() };
            dialog.IsPrimaryButtonEnabled(_wcsnicmp(text.c_str(), L"https://", 8) == 0 || _wcsnicmp(text.c_str(), L"webcal://", 9) == 0);
        });
        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;
        std::wstring url{ address.Text() };
        while (!url.empty() && iswspace(url.back())) url.pop_back();
        while (!url.empty() && iswspace(url.front())) url.erase(url.begin());
        if (auto& add = Services::Get().AddFeed) add(url, std::wstring{ name.Text() });
    }

    void CalendarPane::Go(Cal::View view, int64_t day)
    {
        bool reload = !m_query.empty() || view != m_view ||
                      Cal::RangeFor(view, day, m_firstWeekday).First != Cal::RangeFor(m_view, m_day, m_firstWeekday).First;
        // Anywhere in the calendar: what was searched for is left.
        if (!m_query.empty())
        {
            m_query.clear();
            if (SearchLeft) SearchLeft();
        }
        if (view != m_view)
        {
            // Opened in it next time too.
            auto& services = Services::Get();
            services.Settings.CalendarView = view == Cal::View::Day     ? L"day"
                                             : view == Cal::View::Month ? L"month"
                                             : view == Cal::View::Agenda ? L"agenda"
                                                                         : L"week";
            services.SaveAndNotify();
        }
        m_view = view;
        m_day = day;
        if (reload) Load();
        BuildView();
    }

    void CalendarPane::BuildView()
    {
        for (size_t i = 0; i < m_viewButtons.size(); ++i)
            m_viewButtons[i].IsChecked(static_cast<int>(i) == static_cast<int>(m_view));
        m_viewHost.Children().Clear();
        m_viewHost.RowDefinitions().Clear();
        m_viewHost.ColumnDefinitions().Clear();
        m_nowLine = nullptr;

        if (!m_query.empty())
        {
            for (auto const& button : m_viewButtons) button.IsChecked(false);
            BuildFound();
            return;
        }
        auto range = Cal::RangeFor(m_view, m_day, m_firstWeekday);
        switch (m_view)
        {
        case Cal::View::Day:
            // The weekday as the title, the date under it: regions write a
            // long date in ways that do not all make a title.
            m_title.Text(Capitalized(WeekdayName(Cal::Weekday(m_day))));
            m_subtitle.Text(DateText(m_day, DATE_LONGDATE) + L"  ·  " +
                            Strings::Format(L"CalendarWeekNumber", { std::to_wstring(WeekNumber(m_day)) }));
            BuildDays(range);
            break;
        case Cal::View::Week:
            m_title.Text(Capitalized(DateText(range.First + 3, DATE_YEARMONTH)));
            m_subtitle.Text(Strings::Format(L"CalendarWeekNumber", { std::to_wstring(WeekNumber(range.First + 3)) }));
            BuildDays(range);
            break;
        case Cal::View::Month:
            m_title.Text(Capitalized(DateText(m_day, DATE_YEARMONTH)));
            m_subtitle.Text(L"");
            BuildMonth(range);
            break;
        case Cal::View::Agenda:
            m_title.Text(Capitalized(DateText(m_day, DATE_YEARMONTH)));
            m_subtitle.Text(Strings::Format(L"CalendarAgendaFrom", { DateText(m_day, DATE_LONGDATE) }));
            BuildAgenda(range);
            break;
        }
    }

    FrameworkElement CalendarPane::EventChip(size_t index, bool withTime)
    {
        auto const& e = m_events[index];
        auto colour = ColourOf(m_eventCalendars[index]);
        auto title = e.Title.empty() ? Strings::Get(L"CalendarNoTitle") : e.Title;
        FrameworkElement chip{ nullptr };
        if (Cal::IsBar(e))
        {
            Border bar;
            bar.Background(Tint(m_eventCalendars[index]));
            bar.BorderBrush(Media::SolidColorBrush(colour));
            bar.BorderThickness({ 3, 0, 0, 0 });
            bar.CornerRadius({ 3, 3, 3, 3 });
            bar.Padding({ 6, 1, 4, 1 });
            bar.Child(Text(title, 12));
            chip = bar;
        }
        else
        {
            // Dot, time, title - the title cut short with an ellipsis.
            Grid line;
            line.ColumnSpacing(6);
            line.Padding({ 4, 1, 4, 1 });
            for (auto width : { Auto(), Auto(), Star() })
            {
                ColumnDefinition column;
                column.Width(width);
                line.ColumnDefinitions().Append(column);
            }
            Shapes::Ellipse dot;
            dot.Width(8);
            dot.Height(8);
            dot.Fill(Media::SolidColorBrush(colour));
            dot.VerticalAlignment(VerticalAlignment::Center);
            line.Children().Append(dot);
            if (withTime)
            {
                auto time = Text(TimeText(MinuteOfDay(e.Start, *m_local)), 12, true);
                Place(time, 0, 1);
                line.Children().Append(time);
            }
            auto name = Text(title, 12);
            Place(name, 0, 2);
            line.Children().Append(name);
            line.Background(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
            chip = line;
        }
        chip.Tapped([this, index](IInspectable const& sender, Input::TappedRoutedEventArgs const& args)
        {
            args.Handled(true);
            ShowDetails(sender.as<FrameworkElement>(), index);
        });
        // Twice: one's own into the editor - and not taken for a
        // double-click on the day under it.
        chip.DoubleTapped([this, index](auto&&, Input::DoubleTappedRoutedEventArgs const& args)
        {
            args.Handled(true);
            if (CanChange(index)) EditEvent(index);
        });
        ToolTipService::SetToolTip(chip, box_value(title));
        return chip;
    }

    void CalendarPane::BuildDays(Cal::Range range)
    {
        int64_t today = Today(*m_local);
        auto& grid = m_viewHost;
        auto addRow = [&](GridLength height)
        {
            RowDefinition row;
            row.Height(height);
            grid.RowDefinitions().Append(row);
        };
        addRow(Auto());
        addRow(Auto());
        addRow(Star());
        auto columns = [&](Grid const& target)
        {
            ColumnDefinition gutter;
            gutter.Width(Pixels(GutterWidth));
            target.ColumnDefinitions().Append(gutter);
            for (int d = 0; d < range.Days; ++d)
            {
                ColumnDefinition day;
                day.Width(Star());
                target.ColumnDefinitions().Append(day);
            }
        };
        columns(grid);

        // The days: weekday and date, today in the accent colour.
        for (int d = 0; d < range.Days; ++d)
        {
            int64_t day = range.First + d;
            StackPanel head;
            head.Padding({ 0, 10, 0, 6 });
            head.HorizontalAlignment(HorizontalAlignment::Center);
            auto name = Text(WeekdayShort(Cal::Weekday(day)), 12, true);
            name.HorizontalAlignment(HorizontalAlignment::Center);
            head.Children().Append(name);
            auto date = Cal::CivilFromDays(day);
            Border number;
            number.Width(32);
            number.Height(32);
            number.CornerRadius({ 16, 16, 16, 16 });
            auto digits = Text(std::to_wstring(date.Day), 18);
            digits.HorizontalAlignment(HorizontalAlignment::Center);
            digits.VerticalAlignment(VerticalAlignment::Center);
            if (day == today)
            {
                number.Background(Resource(L"AccentFillColorDefaultBrush"));
                digits.Foreground(Resource(L"TextOnAccentFillColorPrimaryBrush"));
            }
            number.Child(digits);
            head.Children().Append(number);
            Place(head, 0, d + 1);
            if (range.Days > 1)
            {
                head.Tapped([this, day](auto&&, auto&&) { Go(Cal::View::Day, day); });
                ToolTipService::SetToolTip(head, box_value(DayText(day)));
            }
            grid.Children().Append(head);
        }

        // All-day and multi-day events: bars across the days, in lanes.
        auto bars = Cal::LayOutBars(m_events, range, *m_local);
        Grid barGrid;
        columns(barGrid);
        barGrid.Padding({ 0, 0, 0, 4 });
        int lanes = 0;
        for (auto const& bar : bars) lanes = std::max(lanes, bar.Lane + 1);
        for (int lane = 0; lane < lanes; ++lane)
        {
            RowDefinition row;
            row.Height(Auto());
            barGrid.RowDefinitions().Append(row);
        }
        for (auto const& bar : bars)
        {
            auto chip = EventChip(bar.Index, false);
            chip.Margin({ 2, 1, 2, 1 });
            Place(chip, bar.Lane, bar.FirstDay + 1, bar.LastDay - bar.FirstDay + 1);
            barGrid.Children().Append(chip);
        }
        auto allDay = Text(Strings::Get(L"CalendarAllDay"), 11, true);
        allDay.VerticalAlignment(VerticalAlignment::Top);
        allDay.HorizontalAlignment(HorizontalAlignment::Right);
        allDay.Margin({ 0, 2, 8, 0 });
        if (lanes > 0)
        {
            Grid::SetRowSpan(allDay, lanes);
            barGrid.Children().Append(allDay);
        }
        Place(barGrid, 1, 0, range.Days + 1);
        grid.Children().Append(barGrid);
        auto under = Line(false);
        under.VerticalAlignment(VerticalAlignment::Bottom);
        Place(under, 1, 0, range.Days + 1);
        grid.Children().Append(under);

        // The hours, scrolled through: the working day's as high as the
        // room lets them be, the night's lower, above and below it.
        ScrollViewer scroller;
        scroller.HorizontalScrollMode(ScrollMode::Disabled);
        scroller.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        Place(scroller, 2, 0, range.Days + 1);
        Grid hours;
        columns(hours);
        struct Parts
        {
            /// The lines at each hour from one, and their times.
            std::vector<FrameworkElement> Lines;
            std::vector<FrameworkElement> Labels;
            FrameworkElement Morning{ nullptr }, Evening{ nullptr };
            std::vector<std::pair<Canvas, std::shared_ptr<std::vector<Placed>>>> Days;
        };
        auto parts = std::make_shared<Parts>();
        // The night shaded, under all else.
        for (bool morning : { true, false })
        {
            Border night;
            night.Background(Resource(L"SubtleFillColorSecondaryBrush"));
            night.VerticalAlignment(VerticalAlignment::Top);
            night.IsHitTestVisible(false);
            Place(night, 0, 1, range.Days);
            hours.Children().Append(night);
            (morning ? parts->Morning : parts->Evening) = night;
        }
        for (int h = 1; h < 24; ++h)
        {
            auto line = Line(false);
            Place(line, 0, 1, range.Days);
            hours.Children().Append(line);
            parts->Lines.push_back(line);
            auto label = Text(TimeText(h * 60), 11, true);
            label.HorizontalAlignment(HorizontalAlignment::Right);
            label.VerticalAlignment(VerticalAlignment::Top);
            hours.Children().Append(label);
            parts->Labels.push_back(label);
        }
        // Side by side, as wide as the column is; as high as the hours are.
        auto placeBlocks = [this](double width, std::vector<Placed> const& placed)
        {
            for (auto const& p : placed)
            {
                double share = width / p.Block.Columns;
                double top = m_scale.Y(p.Block.StartMinute), bottom = m_scale.Y(p.Block.EndMinute);
                Canvas::SetLeft(p.Element, share * p.Block.Column + 1);
                p.Element.Width(std::max(0.0, share - 3));
                Canvas::SetTop(p.Element, top + 1);
                p.Element.Height(std::max(20.0, bottom - top - 2));
            }
        };
        auto blocks = Cal::LayOutBlocks(m_events, range, *m_local);
        bool writable = !WritableCalendars().empty();
        for (int d = 0; d < range.Days; ++d)
        {
            auto line = Line(true);
            Place(line, 0, d + 1);
            hours.Children().Append(line);
            if (range.First + d == today && range.Days > 1)
            {
                // Today's column, faintly in the accent colour - its head too.
                for (auto const& target : { hours, grid })
                {
                    Border tint;
                    Media::SolidColorBrush brush(
                        unbox_value<Windows::UI::Color>(Application::Current().Resources().Lookup(box_value(L"SystemAccentColor"))));
                    brush.Opacity(0.06);
                    tint.Background(brush);
                    tint.IsHitTestVisible(false);
                    Place(tint, 0, d + 1);
                    if (target == grid) Grid::SetRowSpan(tint, 2);
                    target.Children().InsertAt(0, tint);
                }
            }

            Canvas canvas;
            canvas.Background(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
            Place(canvas, 0, d + 1);
            auto placed = std::make_shared<std::vector<Placed>>();
            for (auto const& b : blocks)
            {
                if (b.Day != d) continue;
                auto const& e = m_events[b.Index];
                auto colour = ColourOf(m_eventCalendars[b.Index]);
                Border block;
                block.Background(Tint(m_eventCalendars[b.Index]));
                block.BorderBrush(Media::SolidColorBrush(colour));
                block.BorderThickness({ 3, 0, 0, 0 });
                block.CornerRadius({ 4, 4, 4, 4 });
                block.Padding({ 6, 2, 4, 2 });
                if (e.Tentative || e.Free) block.Opacity(0.75);
                StackPanel inside;
                auto title = Text(e.Title.empty() ? Strings::Get(L"CalendarNoTitle") : e.Title, 12);
                title.FontWeight(Windows::UI::Text::FontWeight{ 600 });
                title.TextWrapping(TextWrapping::WrapWholeWords);
                title.MaxLines(b.EndMinute - b.StartMinute >= 60 ? 2 : 1);
                inside.Children().Append(title);
                std::wstring when = TimeText(MinuteOfDay(e.Start, *m_local)) + L" – " + TimeText(MinuteOfDay(e.End, *m_local));
                if (!e.Location.empty()) when += L"  ·  " + e.Location;
                inside.Children().Append(Text(when, 11, true));
                block.Child(inside);
                ToolTipService::SetToolTip(block, box_value(e.Title));
                block.Tapped([this, index = b.Index](IInspectable const& sender, Input::TappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    ShowDetails(sender.as<FrameworkElement>(), index);
                });
                // Twice: one's own straight into the editor.
                block.DoubleTapped([this, index = b.Index](auto&&, Input::DoubleTappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    if (CanChange(index)) EditEvent(index);
                });
                canvas.Children().Append(block);
                placed->push_back({ block, b });
            }
            canvas.SizeChanged([placed, placeBlocks](IInspectable const&, SizeChangedEventArgs const& args)
            {
                placeBlocks(args.NewSize().Width, *placed);
            });
            // Twice on a time: a new event from there - the half hour
            // clicked, an hour long.
            if (writable)
                canvas.DoubleTapped([this, day = range.First + d](IInspectable const& sender, Input::DoubleTappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    int minute = m_scale.MinuteAt(args.GetPosition(sender.as<UIElement>()).Y) / 30 * 30;
                    Cal::WallTimes times;
                    times.StartDay = day;
                    times.StartMinute = minute;
                    int end = minute + 60;
                    times.EndDay = day + end / (24 * 60);
                    times.EndMinute = end % (24 * 60);
                    EditEvent(std::nullopt, times);
                });
            if (range.First + d == today)
            {
                Border now;
                now.Height(2);
                now.Background(Resource(L"SystemFillColorCriticalBrush"));
                now.IsHitTestVisible(false);
                canvas.Children().Append(now);
                canvas.SizeChanged([now](IInspectable const&, SizeChangedEventArgs const& args) { now.Width(args.NewSize().Width); });
                m_nowLine = now;
                m_nowDay = today;
            }
            hours.Children().Append(canvas);
            parts->Days.emplace_back(canvas, placed);
        }
        scroller.Content(hours);
        grid.Children().Append(scroller);

        // Everything at the heights the scale gives.
        auto arrange = [this, parts, hours, placeBlocks]
        {
            hours.Height(m_scale.Height());
            for (int h = 1; h < 24; ++h)
            {
                double y = m_scale.Y(h * 60);
                parts->Lines[h - 1].Margin({ 0, y, 0, 0 });
                parts->Labels[h - 1].Margin({ 0, y - 8, 8, 0 });
            }
            parts->Morning.Height(m_scale.Y(m_scale.From));
            parts->Evening.Margin({ 0, m_scale.Y(m_scale.To), 0, 0 });
            parts->Evening.Height(m_scale.Height() - m_scale.Y(m_scale.To));
            for (auto const& [canvas, placed] : parts->Days) placeBlocks(canvas.ActualWidth(), *placed);
            UpdateNowLine();
        };
        arrange();

        // Fitted to the room it has, and opened at the working day - or an
        // hour before now, when today is on show and now is outside it.
        int nowMinute = MinuteOfDay(time(nullptr), *m_local);
        bool showsToday = today >= range.First && today <= range.Last();
        int openAt = showsToday && (nowMinute < m_scale.From || nowMinute > m_scale.To - 60) ? std::max(0, nowMinute - 60)
                                                                                             : m_scale.From;
        auto opened = std::make_shared<bool>(false);
        scroller.SizeChanged([this, arrange, opened](IInspectable const&, SizeChangedEventArgs const& args)
        {
            auto scale = Cal::HourScale::Fitting(args.NewSize().Height);
            if (scale.DayHour == m_scale.DayHour && scale.NightHour == m_scale.NightHour) return;
            m_scale = scale;
            arrange();
            // At the new heights: the working day brought into view again.
            *opened = false;
        });
        // Scrolled there once the hours are laid out at their height -
        // before, there is nothing to scroll.
        hours.SizeChanged([this, opened, openAt, weak = make_weak(scroller)](IInspectable const&, SizeChangedEventArgs const& args)
        {
            if (*opened || std::abs(args.NewSize().Height - m_scale.Height()) > 1) return;
            auto scroller = weak.get();
            if (!scroller) return;
            *opened = true;
            scroller.ChangeView(nullptr, std::max(0.0, m_scale.Y(openAt) - 12), nullptr, true); // its time in sight
        });
    }

    void CalendarPane::UpdateNowLine()
    {
        if (!m_nowLine) return;
        if (Today(*m_local) != m_nowDay)
        {
            // Past midnight: tomorrow is today.
            if (m_host.Visibility() == Visibility::Visible) BuildView();
            return;
        }
        Canvas::SetTop(m_nowLine, m_scale.Y(MinuteOfDay(time(nullptr), *m_local)) - 1);
    }

    void CalendarPane::BuildMonth(Cal::Range range)
    {
        int64_t today = Today(*m_local);
        int month = Cal::CivilFromDays(m_day).Month;
        auto& grid = m_viewHost;
        RowDefinition head;
        head.Height(Auto());
        grid.RowDefinitions().Append(head);
        for (int w = 0; w < 6; ++w)
        {
            RowDefinition row;
            row.Height(Star());
            grid.RowDefinitions().Append(row);
        }
        for (int d = 0; d < 7; ++d)
        {
            ColumnDefinition column;
            column.Width(Star());
            grid.ColumnDefinitions().Append(column);
            auto name = Text(WeekdayShort(Cal::Weekday(range.First + d)), 12, true);
            name.Margin({ 8, 8, 0, 6 });
            Place(name, 0, d);
            grid.Children().Append(name);
        }
        auto lists = Cal::DayLists(m_events, range, *m_local);
        for (int i = 0; i < range.Days; ++i)
        {
            int64_t day = range.First + i;
            Border cell;
            // Weekends a shade apart; the background also makes the whole
            // cell answer a double-click.
            int weekday = Cal::Weekday(day);
            cell.Background(weekday >= 5 ? Resource(L"SubtleFillColorSecondaryBrush")
                                         : Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
            if (!WritableCalendars().empty())
                cell.DoubleTapped([this, day](auto&&, Input::DoubleTappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    EditEvent(std::nullopt, Cal::NewTimes(day, static_cast<int64_t>(time(nullptr)), *m_local));
                });
            cell.BorderBrush(Resource(L"DividerStrokeColorDefaultBrush"));
            cell.BorderThickness({ i % 7 == 0 ? 0.0 : 1.0, 1, 0, 0 });
            Place(cell, 1 + i / 7, i % 7);
            Grid inside;
            inside.Padding({ 4, 2, 4, 2 });
            RowDefinition numberRow;
            numberRow.Height(Auto());
            inside.RowDefinitions().Append(numberRow);
            RowDefinition itemsRow;
            itemsRow.Height(Star());
            inside.RowDefinitions().Append(itemsRow);

            auto date = Cal::CivilFromDays(day);
            Border number;
            number.MinWidth(24);
            number.Height(24);
            number.CornerRadius({ 12, 12, 12, 12 });
            number.HorizontalAlignment(HorizontalAlignment::Left);
            number.Padding({ 6, 0, 6, 0 });
            auto digits = Text(std::to_wstring(date.Day), 12);
            digits.VerticalAlignment(VerticalAlignment::Center);
            digits.HorizontalAlignment(HorizontalAlignment::Center);
            if (day == today)
            {
                number.Background(Resource(L"AccentFillColorDefaultBrush"));
                digits.Foreground(Resource(L"TextOnAccentFillColorPrimaryBrush"));
            }
            else if (date.Month != month)
            {
                digits.Foreground(Resource(L"TextFillColorTertiaryBrush"));
            }
            number.Child(digits);
            number.Tapped([this, day](auto&&, auto&&) { Go(Cal::View::Day, day); });
            ToolTipService::SetToolTip(number, box_value(DayText(day)));
            inside.Children().Append(number);

            // As many as there is room for; the rest counted.
            StackPanel items;
            items.Spacing(1);
            Place(items, 1, 0);
            auto list = std::make_shared<std::vector<size_t>>(lists[i]);
            auto shownCount = std::make_shared<int>(-1);
            items.SizeChanged([this, list, shownCount, day](IInspectable const& sender, SizeChangedEventArgs const& args)
            {
                auto items = sender.as<StackPanel>();
                int room = std::max(0, static_cast<int>(args.NewSize().Height / 21));
                int count = static_cast<int>(list->size());
                int show = count <= room ? count : std::max(0, room - 1);
                // The time only where it leaves the title room.
                bool timed = args.NewSize().Width >= 150;
                if (show * 2 + timed == *shownCount) return;
                *shownCount = show * 2 + timed;
                items.Children().Clear();
                for (int k = 0; k < show; ++k) items.Children().Append(EventChip((*list)[k], timed));
                if (show < count)
                {
                    auto more = Text(Strings::Format(L"CalendarMore", { std::to_wstring(count - show) }), 12, true);
                    more.Padding({ 4, 0, 0, 0 });
                    more.Tapped([this, day](auto&&, auto&&) { Go(Cal::View::Day, day); });
                    items.Children().Append(more);
                }
            });
            // Laid out, it says how much room it has: something to measure.
            items.VerticalAlignment(VerticalAlignment::Stretch);
            Grid holder;
            Place(holder, 1, 0);
            holder.Children().Append(items);
            inside.Children().Append(holder);
            cell.Child(inside);
            grid.Children().Append(cell);
        }
    }

    void CalendarPane::BuildAgenda(Cal::Range range)
    {
        int64_t today = Today(*m_local);
        ScrollViewer scroller;
        scroller.HorizontalScrollMode(ScrollMode::Disabled);
        scroller.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        StackPanel list;
        list.Padding({ 20, 8, 20, 20 });
        auto lists = Cal::DayLists(m_events, range, *m_local);
        bool any = false;
        for (int i = 0; i < range.Days; ++i)
        {
            if (lists[i].empty()) continue;
            any = true;
            int64_t day = range.First + i;
            auto date = DayText(day);
            auto head = Text(day == today       ? Strings::Get(L"CalendarTodayHeading") + L"  ·  " + date
                             : day == today + 1 ? Strings::Get(L"CalendarTomorrow") + L"  ·  " + date
                                                : date,
                             14);
            head.FontWeight(Windows::UI::Text::FontWeight{ 600 });
            head.Margin({ 0, 16, 0, 6 });
            list.Children().Append(head);
            for (auto index : lists[i])
            {
                auto const& e = m_events[index];
                Grid row;
                row.Padding({ 0, 6, 0, 6 });
                row.ColumnSpacing(12);
                auto time = ColumnDefinition();
                time.Width(Pixels(140));
                row.ColumnDefinitions().Append(time);
                auto stripe = ColumnDefinition();
                stripe.Width(Pixels(4));
                row.ColumnDefinitions().Append(stripe);
                auto about = ColumnDefinition();
                about.Width(Star());
                row.ColumnDefinitions().Append(about);
                std::wstring when = Cal::IsBar(e) ? Strings::Get(L"CalendarAllDay")
                                                  : TimeText(MinuteOfDay(e.Start, *m_local)) + L" – " +
                                                        TimeText(MinuteOfDay(e.End, *m_local));
                row.Children().Append(Text(when, 14, true));
                Border bar;
                bar.Background(Media::SolidColorBrush(ColourOf(m_eventCalendars[index])));
                bar.CornerRadius({ 2, 2, 2, 2 });
                Place(bar, 0, 1);
                row.Children().Append(bar);
                StackPanel text;
                Place(text, 0, 2);
                text.Children().Append(Text(e.Title.empty() ? Strings::Get(L"CalendarNoTitle") : e.Title, 14));
                std::wstring where = e.Location;
                auto calendar = CalendarName(m_eventCalendars[index]);
                if (!calendar.empty()) where += (where.empty() ? L"" : L"  ·  ") + calendar;
                if (!where.empty()) text.Children().Append(Text(where, 12, true));
                row.Children().Append(text);
                row.Background(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
                row.Tapped([this, index](IInspectable const& sender, Input::TappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    ShowDetails(sender.as<FrameworkElement>(), index);
                });
                list.Children().Append(row);
            }
        }
        if (!any)
        {
            auto none = Text(Strings::Get(L"CalendarNothing"), 14, true);
            none.Margin({ 0, 16, 0, 0 });
            list.Children().Append(none);
        }
        scroller.Content(list);
        m_viewHost.Children().Append(scroller);
    }

    void CalendarPane::BuildFound()
    {
        m_title.Text(L"“" + m_query + L"”");
        m_subtitle.Text(Strings::Format(L"CalendarFound", { std::to_wstring(m_events.size()) }));

        // What is still to come first, soonest first; then what is past,
        // the latest first.
        int64_t now = static_cast<int64_t>(time(nullptr));
        std::vector<size_t> coming, past;
        for (size_t i = 0; i < m_events.size(); ++i) (m_events[i].End > now ? coming : past).push_back(i);
        std::sort(coming.begin(), coming.end(), [&](size_t a, size_t b) { return m_events[a].Start < m_events[b].Start; });
        std::sort(past.begin(), past.end(), [&](size_t a, size_t b) { return m_events[a].Start > m_events[b].Start; });

        ScrollViewer scroller;
        scroller.HorizontalScrollMode(ScrollMode::Disabled);
        scroller.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
        StackPanel list;
        list.Padding({ 20, 8, 20, 20 });
        auto section = [&](wchar_t const* heading, std::vector<size_t> const& found)
        {
            if (found.empty()) return;
            auto head = Text(Strings::Get(heading), 14);
            head.FontWeight(Windows::UI::Text::FontWeight{ 600 });
            head.Margin({ 0, 16, 0, 6 });
            list.Children().Append(head);
            for (auto index : found)
            {
                auto const& e = m_events[index];
                int64_t day = Cal::StartDay(e, *m_local);
                Grid row;
                row.Padding({ 0, 6, 0, 6 });
                row.ColumnSpacing(12);
                for (auto width : { Pixels(240), Pixels(4), Star() })
                {
                    ColumnDefinition column;
                    column.Width(width);
                    row.ColumnDefinitions().Append(column);
                }
                StackPanel when;
                when.Children().Append(Text(DayText(day), 14));
                when.Children().Append(Text(Cal::IsBar(e) ? Strings::Get(L"CalendarAllDay")
                                                          : TimeText(MinuteOfDay(e.Start, *m_local)) + L" – " +
                                                                TimeText(MinuteOfDay(e.End, *m_local)),
                                            12, true));
                row.Children().Append(when);
                Border bar;
                bar.Background(Media::SolidColorBrush(ColourOf(m_eventCalendars[index])));
                bar.CornerRadius({ 2, 2, 2, 2 });
                Place(bar, 0, 1);
                row.Children().Append(bar);
                StackPanel text;
                Place(text, 0, 2);
                text.Children().Append(Text(e.Title.empty() ? Strings::Get(L"CalendarNoTitle") : e.Title, 14));
                std::wstring where = e.Location;
                auto calendar = CalendarName(m_eventCalendars[index]);
                if (!calendar.empty()) where += (where.empty() ? L"" : L"  ·  ") + calendar;
                if (!where.empty()) text.Children().Append(Text(where, 12, true));
                row.Children().Append(text);
                row.Background(Media::SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
                row.Tapped([this, index](IInspectable const& sender, Input::TappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    ShowDetails(sender.as<FrameworkElement>(), index);
                });
                // Twice: its day, in the calendar.
                row.DoubleTapped([this, day](auto&&, Input::DoubleTappedRoutedEventArgs const& args)
                {
                    args.Handled(true);
                    Go(Cal::View::Day, day);
                });
                ToolTipService::SetToolTip(row, box_value(DayText(day)));
                list.Children().Append(row);
            }
        };
        section(L"CalendarUpcoming", coming);
        section(L"CalendarEarlier", past);
        if (m_events.empty())
        {
            auto none = Text(Strings::Get(L"CalendarNoMatch"), 14, true);
            none.Margin({ 0, 16, 0, 0 });
            list.Children().Append(none);
        }
        scroller.Content(list);
        m_viewHost.Children().Append(scroller);
    }

    void CalendarPane::ShowDetails(FrameworkElement const& anchor, size_t index)
    {
        auto const& e = m_events[index];
        StackPanel panel;
        panel.Spacing(6);
        panel.MaxWidth(380);
        auto title = Text(e.Title.empty() ? Strings::Get(L"CalendarNoTitle") : e.Title, 18);
        title.TextWrapping(TextWrapping::Wrap);
        title.FontWeight(Windows::UI::Text::FontWeight{ 600 });
        panel.Children().Append(title);

        std::wstring when;
        int64_t first = Cal::StartDay(e, *m_local), last = Cal::EndDay(e, *m_local);
        if (e.AllDay)
            when = first == last ? DayText(first)
                                 : DayText(first) + L" – " + DayText(last);
        else if (first == last)
            when = DayText(first) + L"  " + TimeText(MinuteOfDay(e.Start, *m_local)) + L" – " +
                   TimeText(MinuteOfDay(e.End, *m_local));
        else
            when = DateText(first, DATE_SHORTDATE) + L" " + TimeText(MinuteOfDay(e.Start, *m_local)) + L" – " +
                   DateText(last, DATE_SHORTDATE) + L" " + TimeText(MinuteOfDay(e.End, *m_local));
        if (e.Tentative) when += L"  ·  " + Strings::Get(L"CalendarTentative");
        auto whenText = Text(when, 14, true);
        whenText.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(whenText);

        StackPanel calendar;
        calendar.Orientation(Orientation::Horizontal);
        calendar.Spacing(8);
        Shapes::Ellipse dot;
        dot.Width(10);
        dot.Height(10);
        dot.Fill(Media::SolidColorBrush(ColourOf(m_eventCalendars[index])));
        dot.VerticalAlignment(VerticalAlignment::Center);
        calendar.Children().Append(dot);
        calendar.Children().Append(Text(CalendarName(m_eventCalendars[index]), 12, true));
        panel.Children().Append(calendar);

        auto line = [&](wchar_t const* glyph, std::wstring const& text)
        {
            if (text.empty()) return;
            StackPanel row;
            row.Orientation(Orientation::Horizontal);
            row.Spacing(8);
            FontIcon icon;
            icon.Glyph(glyph);
            icon.FontSize(14);
            icon.Foreground(Resource(L"TextFillColorSecondaryBrush"));
            row.Children().Append(icon);
            auto words = Text(text, 14);
            words.TextWrapping(TextWrapping::Wrap);
            words.MaxWidth(340);
            row.Children().Append(words);
            panel.Children().Append(row);
        };
        line(L"", e.Location);
        line(L"", e.Organizer.empty() ? std::wstring() : Strings::Format(L"CalendarOrganizer", { e.Organizer }));
        if (!e.Notes.empty())
        {
            auto notes = Text(e.Notes, 13, true);
            notes.TextWrapping(TextWrapping::Wrap);
            notes.MaxLines(12);
            notes.IsTextSelectionEnabled(true);
            notes.Margin({ 0, 6, 0, 0 });
            panel.Children().Append(notes);
        }
        // A meeting's link, or the event's page: in the browser.
        if (_wcsnicmp(e.Url.c_str(), L"https://", 8) == 0)
        {
            HyperlinkButton open;
            open.Content(box_value(Strings::Get(L"CalendarOpenLink")));
            open.Padding({ 0, 4, 0, 0 });
            open.Click([url = e.Url](auto&&, auto&&) { Windows::System::Launcher::LaunchUriAsync(Windows::Foundation::Uri(url)); });
            panel.Children().Append(open);
        }

        Flyout flyout;
        // The user's own: to change or delete, in the editor or for good.
        if (CanChange(index))
        {
            StackPanel actions;
            actions.Orientation(Orientation::Horizontal);
            actions.Spacing(8);
            actions.Margin({ 0, 10, 0, 0 });
            auto action = [&](wchar_t const* glyph, std::wstring const& name, std::function<void()> act)
            {
                Button button;
                StackPanel content;
                content.Orientation(Orientation::Horizontal);
                content.Spacing(8);
                FontIcon icon;
                icon.Glyph(glyph);
                icon.FontSize(12);
                content.Children().Append(icon);
                content.Children().Append(Text(name));
                button.Content(content);
                button.Click([flyout, act](auto&&, auto&&)
                {
                    flyout.Hide();
                    act();
                });
                actions.Children().Append(button);
            };
            // By calendar and key, not index: the page may have been read
            // again while the details were open.
            auto find = [this, calendar = m_eventCalendars[index], key = e.Key]() -> std::optional<size_t>
            {
                for (size_t i = 0; i < m_events.size(); ++i)
                    if (m_eventCalendars[i] == calendar && m_events[i].Key == key) return i;
                return std::nullopt;
            };
            action(L"", Strings::Get(L"CalendarEdit"), [this, find] { if (auto i = find()) EditEvent(*i); });
            action(L"", Strings::Get(L"Delete"), [this, find] { if (auto i = find()) DeleteEvent(*i); });
            panel.Children().Append(actions);
        }
        else
        {
            // Its account's sign-in lets Kabelpost read it but not change
            // it (signed in before writing came): say so, and how.
            for (auto const& c : m_calendars)
            {
                if (c.Id != m_eventCalendars[index] || c.AccountId == 0) continue;
                // Someone else's, in a calendar that may be written to: to
                // turn down, not to change.
                if (CanDecline(index))
                {
                    auto why = Text(Strings::Get(L"CalendarNotOwn"), 12, true);
                    why.TextWrapping(TextWrapping::Wrap);
                    why.Margin({ 0, 10, 0, 0 });
                    panel.Children().Append(why);
                    Button decline;
                    StackPanel content;
                    content.Orientation(Orientation::Horizontal);
                    content.Spacing(8);
                    FontIcon icon;
                    icon.Glyph(L"ç11");
                    icon.FontSize(12);
                    content.Children().Append(icon);
                    content.Children().Append(Text(Strings::Get(L"CalendarDecline")));
                    decline.Content(content);
                    decline.Margin({ 0, 6, 0, 0 });
                    decline.Click([this, flyout, index](auto&&, auto&&)
                    {
                        flyout.Hide();
                        DeclineEvent(index);
                    });
                    panel.Children().Append(decline);
                    continue;
                }
                if (c.Problem != Mail::CalendarService::NeedsAccess) continue;
                auto why = Text(Strings::Get(L"CalendarChangeNeedsAccess"), 12, true);
                why.TextWrapping(TextWrapping::Wrap);
                why.Margin({ 0, 10, 0, 0 });
                panel.Children().Append(why);
                HyperlinkButton allow;
                allow.Content(box_value(Strings::Get(L"CalendarAllowAccess")));
                allow.Padding({ 0, 4, 0, 0 });
                allow.Click([this, flyout, id = c.AccountId](auto&&, auto&&)
                {
                    flyout.Hide();
                    if (m_allowAccess) m_allowAccess(id);
                });
                panel.Children().Append(allow);
            }
        }
        flyout.Content(panel);
        flyout.ShowAt(anchor);
    }

    // ------------------------------------------------------------- writing

    std::vector<Core::Store::CalendarRecord const*> CalendarPane::WritableCalendars() const
    {
        std::vector<Core::Store::CalendarRecord const*> writable;
        for (auto const& c : m_calendars)
            if (c.AccountId != 0 && c.Writable && !c.RemoteId.empty()) writable.push_back(&c);
        return writable;
    }

    bool CalendarPane::CanChange(size_t index) const
    {
        if (index >= m_events.size() || !m_events[index].Own) return false;
        for (auto c : WritableCalendars())
            if (c->Id == m_eventCalendars[index]) return true;
        return false;
    }

    bool CalendarPane::CanDecline(size_t index) const
    {
        if (index >= m_events.size() || m_events[index].Own || m_events[index].Key.empty()) return false;
        for (auto const& c : m_calendars)
            if (c.Id == m_eventCalendars[index])
                return c.AccountId != 0 && c.Writable && !c.RemoteId.empty() && c.Problem.empty();
        return false;
    }

    fire_and_forget CalendarPane::DeclineEvent(size_t index)
    {
        if (!CanDecline(index)) co_return;
        auto const event = m_events[index];
        auto calendarId = m_eventCalendars[index];

        ContentDialog dialog;
        dialog.XamlRoot(m_host.XamlRoot());
        dialog.Title(box_value(Strings::Get(L"CalendarDeclineTitle")));
        StackPanel panel;
        panel.Spacing(8);
        auto name = Text(event.Title.empty() ? Strings::Get(L"CalendarNoTitle") : event.Title);
        name.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(name);
        auto told = Text(Strings::Get(event.Repeats ? L"CalendarDeclineOccurrence" : L"CalendarDeclineTold"), 12, true);
        told.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(told);
        dialog.Content(panel);
        dialog.PrimaryButtonText(Strings::Get(L"CalendarDecline"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        ContentDialogResult result = ContentDialogResult::None;
        try
        {
            result = co_await dialog.ShowAsync();
        }
        catch (winrt::hresult_error const&)
        {
            co_return;
        }
        if (result != ContentDialogResult::Primary) co_return;
        SendWrite(calendarId, event, event, false, true);
    }

    fire_and_forget CalendarPane::EditEvent(std::optional<size_t> index, std::optional<Cal::WallTimes> preset)
    {
        auto writable = WritableCalendars();
        if (writable.empty() || (index && !CanChange(*index))) co_return;

        Cal::Event event;
        int64_t calendarId = 0;
        if (index)
        {
            event = m_events[*index];
            calendarId = m_eventCalendars[*index];
        }
        else
        {
            event.Own = true;
            Cal::SetTimes(event, preset ? *preset : Cal::NewTimes(m_day, static_cast<int64_t>(time(nullptr)), *m_local), *m_local);
            calendarId = writable.front()->Id;
            for (auto c : writable)
                if (c->Id == m_lastCalendar) calendarId = c->Id;
        }
        auto const before = event;
        auto times = Cal::TimesOf(event, *m_local);
        auto local = m_local;

        ContentDialog dialog;
        dialog.XamlRoot(m_host.XamlRoot());
        dialog.Title(box_value(Strings::Get(index ? L"CalendarEditEvent" : L"CalendarNewEvent")));
        StackPanel panel;
        panel.Spacing(12);
        panel.MinWidth(420);

        TextBox title;
        title.Header(box_value(Strings::Get(L"CalendarEventTitle")));
        title.Text(event.Title);
        panel.Children().Append(title);

        // Which calendar: chosen for a new one, shown for one that is there.
        ComboBox calendars;
        calendars.Header(box_value(Strings::Get(L"CalendarEventCalendar")));
        calendars.HorizontalAlignment(HorizontalAlignment::Stretch);
        std::vector<int64_t> calendarIds;
        bool manyAccounts = false;
        for (auto c : writable)
            if (c->AccountId != writable.front()->AccountId) manyAccounts = true;
        for (auto c : writable)
        {
            auto name = c->Name.empty() ? Strings::Get(L"CalendarUnnamed") : c->Name;
            if (manyAccounts)
                for (auto const& a : m_accounts)
                    if (a.Id == c->AccountId && a.Address != name) name += L" (" + a.Address + L")";
            calendars.Items().Append(box_value(name));
            if (c->Id == calendarId) calendars.SelectedIndex(static_cast<int32_t>(calendarIds.size()));
            calendarIds.push_back(c->Id);
        }
        calendars.IsEnabled(!index);
        panel.Children().Append(calendars);

        CheckBox allDay;
        allDay.Content(box_value(Strings::Get(L"CalendarAllDay")));
        allDay.IsChecked(times.AllDay);
        panel.Children().Append(allDay);

        // Each end: a date, and a time unless all day.
        auto toDate = [local](int64_t day)
        {
            // Noon: the date, whatever the clocks do that night.
            return winrt::clock::from_time_t(static_cast<time_t>(local->ToUtc(day * Day + 12 * 3600)));
        };
        auto fromDate = [local](CalendarDatePicker const& picker, int64_t fallback)
        {
            auto date = picker.Date();
            if (!date) return fallback;
            return Cal::DayOf(local->ToWall(static_cast<int64_t>(winrt::clock::to_time_t(date.Value()))));
        };
        bool fives = times.StartMinute % 5 == 0 && times.EndMinute % 5 == 0;
        auto row = [&](wchar_t const* header, int64_t day, int minute, CalendarDatePicker& date, TimePicker& clock)
        {
            Grid grid;
            grid.ColumnSpacing(8);
            for (auto width : { Star(), Auto() })
            {
                ColumnDefinition column;
                column.Width(width);
                grid.ColumnDefinitions().Append(column);
            }
            date = CalendarDatePicker();
            date.Header(box_value(Strings::Get(header)));
            date.HorizontalAlignment(HorizontalAlignment::Stretch);
            date.Date(toDate(day));
            date.FirstDayOfWeek(static_cast<Windows::Globalization::DayOfWeek>((m_firstWeekday + 1) % 7));
            grid.Children().Append(date);
            clock = TimePicker();
            clock.MinuteIncrement(fives ? 5 : 1);
            clock.Time(std::chrono::minutes(minute));
            clock.VerticalAlignment(VerticalAlignment::Bottom);
            Place(clock, 0, 1);
            grid.Children().Append(clock);
            panel.Children().Append(grid);
        };
        CalendarDatePicker startDate{ nullptr }, endDate{ nullptr };
        TimePicker startTime{ nullptr }, endTime{ nullptr };
        row(L"CalendarStarts", times.StartDay, times.StartMinute, startDate, startTime);
        row(L"CalendarEnds", times.EndDay, times.EndMinute, endDate, endTime);

        TextBox location;
        location.Header(box_value(Strings::Get(L"CalendarLocation")));
        location.Text(event.Location);
        panel.Children().Append(location);
        TextBox notes;
        notes.Header(box_value(Strings::Get(L"CalendarNotes")));
        notes.Text(event.Notes);
        notes.AcceptsReturn(true);
        notes.TextWrapping(TextWrapping::Wrap);
        notes.Height(110);
        panel.Children().Append(notes);
        if (event.Repeats)
        {
            auto only = Text(Strings::Get(L"CalendarOccurrenceOnly"), 12, true);
            only.TextWrapping(TextWrapping::Wrap);
            panel.Children().Append(only);
        }

        ScrollViewer scroller;
        scroller.Content(panel);
        scroller.Padding({ 0, 0, 12, 0 });
        dialog.Content(scroller);
        dialog.PrimaryButtonText(Strings::Get(L"Save"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);

        // What the editor says now; the end kept as far after the start as
        // it was when the start moves, and Save only for an end not before
        // the start.
        auto read = [=]
        {
            Cal::WallTimes now;
            now.AllDay = allDay.IsChecked() && allDay.IsChecked().Value();
            now.StartDay = fromDate(startDate, times.StartDay);
            now.EndDay = fromDate(endDate, times.EndDay);
            now.StartMinute = static_cast<int>(std::chrono::duration_cast<std::chrono::minutes>(startTime.Time()).count());
            now.EndMinute = static_cast<int>(std::chrono::duration_cast<std::chrono::minutes>(endTime.Time()).count());
            return now;
        };
        auto wall = [](int64_t day, int minute) { return day * Day + minute * 60; };
        auto span = std::make_shared<int64_t>(wall(times.EndDay, times.EndMinute) - wall(times.StartDay, times.StartMinute));
        auto moving = std::make_shared<bool>(false);
        auto check = [=]
        {
            auto now = read();
            bool ok = now.AllDay ? now.EndDay >= now.StartDay : wall(now.EndDay, now.EndMinute) >= wall(now.StartDay, now.StartMinute);
            dialog.IsPrimaryButtonEnabled(ok);
        };
        auto startMoved = [=]
        {
            if (*moving) return;
            *moving = true;
            auto now = read();
            int64_t end = wall(now.StartDay, now.StartMinute) + std::max<int64_t>(0, *span);
            endDate.Date(toDate(Cal::DayOf(end)));
            endTime.Time(std::chrono::minutes((end - Cal::DayOf(end) * Day) / 60));
            *moving = false;
            check();
        };
        auto endMoved = [=]
        {
            if (*moving) return;
            auto now = read();
            *span = wall(now.EndDay, now.EndMinute) - wall(now.StartDay, now.StartMinute);
            check();
        };
        auto showTimes = [=]
        {
            bool timed = !(allDay.IsChecked() && allDay.IsChecked().Value());
            startTime.Visibility(timed ? Visibility::Visible : Visibility::Collapsed);
            endTime.Visibility(timed ? Visibility::Visible : Visibility::Collapsed);
            check();
        };
        startDate.DateChanged([=](auto&&, auto&&) { startMoved(); });
        startTime.TimeChanged([=](auto&&, auto&&) { startMoved(); });
        endDate.DateChanged([=](auto&&, auto&&) { endMoved(); });
        endTime.TimeChanged([=](auto&&, auto&&) { endMoved(); });
        allDay.Checked([=](auto&&, auto&&) { showTimes(); });
        allDay.Unchecked([=](auto&&, auto&&) { showTimes(); });
        showTimes();

        ContentDialogResult result = ContentDialogResult::None;
        try
        {
            result = co_await dialog.ShowAsync();
        }
        catch (winrt::hresult_error const&)
        {
            // Another dialog open already.
            co_return;
        }
        if (result != ContentDialogResult::Primary) co_return;

        event.Title = std::wstring{ title.Text() };
        event.Location = std::wstring{ location.Text() };
        event.Notes = std::wstring{ notes.Text() };
        // A text box writes a new line as a lone carriage return.
        for (auto& c : event.Notes)
            if (c == L'\r') c = L'\n';
        Cal::SetTimes(event, read(), *m_local);
        if (!index)
        {
            auto chosen = calendars.SelectedIndex();
            if (chosen >= 0 && chosen < static_cast<int32_t>(calendarIds.size())) calendarId = calendarIds[chosen];
            m_lastCalendar = calendarId;
        }
        if (index && event == before) co_return;
        SendWrite(calendarId, index ? before : Cal::Event{}, event, false);
    }

    fire_and_forget CalendarPane::DeleteEvent(size_t index)
    {
        if (!CanChange(index)) co_return;
        auto const event = m_events[index];
        auto calendarId = m_eventCalendars[index];

        ContentDialog dialog;
        dialog.XamlRoot(m_host.XamlRoot());
        dialog.Title(box_value(Strings::Get(L"CalendarDeleteEvent")));
        StackPanel panel;
        panel.Spacing(8);
        auto name = Text(event.Title.empty() ? Strings::Get(L"CalendarNoTitle") : event.Title);
        name.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(name);
        if (event.Repeats)
        {
            auto only = Text(Strings::Get(L"CalendarDeleteOccurrence"), 12, true);
            only.TextWrapping(TextWrapping::Wrap);
            panel.Children().Append(only);
        }
        dialog.Content(panel);
        dialog.PrimaryButtonText(Strings::Get(L"Delete"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        ContentDialogResult result = ContentDialogResult::None;
        try
        {
            result = co_await dialog.ShowAsync();
        }
        catch (winrt::hresult_error const&)
        {
            co_return;
        }
        if (result != ContentDialogResult::Primary) co_return;
        SendWrite(calendarId, event, event, true);
    }

    void CalendarPane::SendWrite(int64_t calendarId, Cal::Event const& before, Cal::Event const& after, bool remove,
                                 bool decline)
    {
        auto& save = Services::Get().SaveEvent;
        if (!save) return;
        int64_t request = m_nextRequest++;
        m_writes[request] = decline ? L"CalendarNotDeclined" : remove ? L"CalendarNotDeleted" : L"CalendarNotSaved";
        auto write = Core::Json::Value::MakeObject();
        write.Set(L"request", static_cast<double>(request));
        write.Set(L"calendar", static_cast<double>(calendarId));
        write.Set(L"before", Cal::EventToJson(before));
        write.Set(L"after", Cal::EventToJson(after));
        write.Set(L"remove", remove);
        write.Set(L"decline", decline);
        save(write);
    }

    fire_and_forget CalendarPane::OnEventWritten(int64_t request, std::wstring problem)
    {
        auto pending = m_writes.find(request);
        if (pending == m_writes.end()) co_return;
        auto failed = pending->second;
        m_writes.erase(pending);
        // Written: the store has it, and the page is read again.
        if (problem.empty() || !m_host.XamlRoot()) co_return;

        ContentDialog dialog;
        dialog.XamlRoot(m_host.XamlRoot());
        dialog.Title(box_value(Strings::Get(failed)));
        auto why = Text(problem == Mail::CalendarService::NeedsAccess ? Strings::Get(L"CalendarWriteAccess") : problem);
        why.TextWrapping(TextWrapping::Wrap);
        dialog.Content(why);
        dialog.CloseButtonText(Strings::Get(L"Close"));
        try
        {
            co_await dialog.ShowAsync();
        }
        catch (winrt::hresult_error const&)
        {
        }
    }
}
