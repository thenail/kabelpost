#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <winrt/Microsoft.UI.Dispatching.h>
#include "Calendar/Layout.h"
#include "Store/MailStore.h"

namespace Kabelpost
{
    /// The Calendar page (DESIGN.md section 18): every account's calendars
    /// and the feeds subscribed to, in one calendar - each in a colour of its
    /// own, each shown or hidden on its own - by day, week or month, or as
    /// an agenda. Built in code into the grid the main window gives it.
    /// Read from the store, as the message list reads it; what the user
    /// changes - a calendar hidden, a feed added, an event added, changed
    /// or deleted - goes to the host.
    class CalendarPane
    {
    public:
        /// allowAccess: the user would let Kabelpost read an account's
        /// calendar - the window signs them in again.
        CalendarPane(winrt::Microsoft::UI::Xaml::Controls::Grid const& host,
                     std::function<void(int64_t accountId)> allowAccess);
        ~CalendarPane();

        CalendarPane(CalendarPane const&) = delete;
        CalendarPane& operator=(CalendarPane const&) = delete;

        /// Put on show: read afresh.
        void Show();
        /// The store changed: read again, if on show.
        void Refresh();
        /// The search box's words, as typed (empty: no search) - the events
        /// they find, in place of the view.
        void Search(std::wstring const& query);
        /// The user went back to the calendar from what was found: the
        /// window empties the search box.
        std::function<void()> SearchLeft;

    private:
        struct Placed
        {
            winrt::Microsoft::UI::Xaml::FrameworkElement Element{ nullptr };
            Core::Calendar::Block Block;
        };

        void BuildChrome();
        void Load();
        void BuildList();
        void BuildView();
        void BuildDays(Core::Calendar::Range range);
        void BuildMonth(Core::Calendar::Range range);
        void BuildAgenda(Core::Calendar::Range range);
        void BuildFound();
        void Go(Core::Calendar::View view, int64_t day);
        void ShowDetails(winrt::Microsoft::UI::Xaml::FrameworkElement const& anchor, size_t index);
        winrt::fire_and_forget AddFeed();
        void UpdateNowLine();

        /// Writing (DESIGN.md section 18): an event added (no index) or
        /// changed in the editor, or deleted - sent to the host, which
        /// writes it to the calendar's service and answers.
        /// A new event (no index) at the times given, or as NewTimes has
        /// them on the day on show.
        winrt::fire_and_forget EditEvent(std::optional<size_t> index,
                                         std::optional<Core::Calendar::WallTimes> preset = std::nullopt);
        winrt::fire_and_forget DeleteEvent(size_t index);
        /// Someone else's invitation turned down: the organizer is told.
        winrt::fire_and_forget DeclineEvent(size_t index);
        void SendWrite(int64_t calendarId, Core::Calendar::Event const& before, Core::Calendar::Event const& after,
                       bool remove, bool decline = false);
        winrt::fire_and_forget OnEventWritten(int64_t request, std::wstring problem);
        /// The user's own event, in a calendar that may be written to.
        bool CanChange(size_t index) const;
        /// Someone else's, in an account's calendar that may be written to.
        bool CanDecline(size_t index) const;
        std::vector<Core::Store::CalendarRecord const*> WritableCalendars() const;

        winrt::Windows::UI::Color ColourOf(int64_t calendarId) const;
        winrt::Microsoft::UI::Xaml::Media::Brush Tint(int64_t calendarId) const;
        std::wstring CalendarName(int64_t calendarId) const;
        winrt::Microsoft::UI::Xaml::FrameworkElement EventChip(size_t index, bool withTime);

        winrt::Microsoft::UI::Xaml::Controls::Grid m_host{ nullptr };
        std::function<void(int64_t)> m_allowAccess;

        Core::Calendar::View m_view{ Core::Calendar::View::Week };
        int64_t m_day{ 0 };
        int m_firstWeekday{ 0 };
        std::shared_ptr<Core::Calendar::Zone const> m_local;

        std::vector<Core::Store::CalendarRecord> m_calendars;
        std::vector<Core::Store::AccountRecord> m_accounts;
        /// The events on show, and the calendar of each.
        std::vector<Core::Calendar::Event> m_events;
        std::vector<int64_t> m_eventCalendars;
        /// Shown or hidden here, ahead of the host writing it.
        std::map<int64_t, bool> m_shownHere;

        /// Writes sent and not yet answered: what to call each one's
        /// failure (a string's key).
        std::map<int64_t, wchar_t const*> m_writes;
        int64_t m_nextRequest{ 1 };
        int m_writtenToken{ 0 };
        /// The calendar a new event went to last.
        int64_t m_lastCalendar{ 0 };
        winrt::Microsoft::UI::Xaml::Controls::Button m_newEvent{ nullptr };
        /// The labels beside the toolbar's icons, hidden when the page is narrow.
        std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> m_labels;

        winrt::Microsoft::UI::Xaml::Controls::TextBlock m_title{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock m_subtitle{ nullptr };
        std::vector<winrt::Microsoft::UI::Xaml::Controls::Primitives::ToggleButton> m_viewButtons;
        winrt::Microsoft::UI::Xaml::Controls::ScrollViewer m_listScroller{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Flyout m_listFlyout{ nullptr };
        /// On the Calendars button: one of them could not be read.
        winrt::Microsoft::UI::Xaml::FrameworkElement m_listAlert{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::StackPanel m_list{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Grid m_viewHost{ nullptr };

        /// The red line at the time it is now, in today's column.
        winrt::Microsoft::UI::Xaml::FrameworkElement m_nowLine{ nullptr };
        /// The hours' heights, as fit the room the day and week views have.
        Core::Calendar::HourScale m_scale;
        std::wstring m_query;
        int64_t m_nowDay{ 0 };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer m_timer{ nullptr };
        bool m_built{ false };
    };
}
