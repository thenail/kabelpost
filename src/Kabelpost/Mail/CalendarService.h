#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "Calendar/Event.h"

namespace Kabelpost::Mail
{
    /// Keeps the calendar's events in the store (DESIGN.md section 18): each
    /// Microsoft and Google account's calendars, and each feed subscribed
    /// to, fetched from two months back to a year ahead - every quarter of
    /// an hour, and when asked. And writes the user's events to their
    /// service: added, changed, deleted. On a thread of its own, with its
    /// own database connection; Changed and Written are raised on the
    /// host's thread.
    class CalendarService
    {
    public:
        /// An event to write: new (Before's key empty), changed, deleted -
        /// or an invitation declined.
        struct Write
        {
            /// The page's, to know the answer by.
            int64_t Request{ 0 };
            int64_t CalendarId{ 0 };
            Core::Calendar::Event Before;
            Core::Calendar::Event After;
            bool Remove{ false };
            /// Before is someone else's invitation, turned down: the
            /// organizer is told, and it leaves the calendar.
            bool Decline{ false };
        };

        /// How a write went: Problem empty when it was written, or
        /// NeedsAccess, or what went wrong.
        using Written = std::function<void(int64_t request, std::wstring const& problem)>;

        CalendarService(winrt::Windows::System::DispatcherQueue const& host, std::function<void()> changed,
                        Written written);

        /// Written ahead of the next fetch; in the store once the service
        /// has taken it.
        void Save(Write write);
        ~CalendarService();

        CalendarService(CalendarService const&) = delete;
        CalendarService& operator=(CalendarService const&) = delete;

        /// Everything fetched now, rather than at its next turn: a feed
        /// added, the user signed in to let Kabelpost read a calendar.
        void SyncNow();

        /// What a calendar's problem is when the account has not let
        /// Kabelpost read its calendar: the page offers to sign in again.
        static constexpr wchar_t NeedsAccess[] = L"access";

        /// --probe-calendar-write: a test event added to the first
        /// writable calendar of a Google account, moved an hour, then
        /// deleted, each through the same write the calendar page makes,
        /// and each checked against what Google then holds. Says how it
        /// went line by line; nothing of the calendar's own events.
        static int ProbeWrite(std::function<void(std::wstring const&)> const& say);

    private:
        struct Shared
        {
            winrt::Windows::System::DispatcherQueue Host{ nullptr };
            std::function<void()> Changed;
            Written Written;
            std::atomic<bool> Alive{ true };
        };

        void Run();

        std::shared_ptr<Shared> m_shared;
        std::mutex m_lock;
        std::condition_variable m_wake;
        std::vector<Write> m_writes;
        bool m_requested{ true };
        bool m_stop{ false };
        std::thread m_thread;
    };
}
