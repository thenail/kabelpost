#pragma once

#include <cstdint>
#include <string>

namespace Kabelpost::Core::Calendar
{
    /// One event as the calendar shows it - one occurrence of a repeating
    /// one - whichever service it came from.
    struct Event
    {
        /// Tells it from the calendar's others, and stays the same from one
        /// sync to the next: the service's id, or the iCalendar UID with the
        /// occurrence's original start for one of a repeating event.
        std::string Key;
        /// Unix seconds, UTC. An all-day event runs from its first day's
        /// midnight to the midnight after its last, in UTC - dates, not
        /// moments, shown on those days wherever the PC is.
        int64_t Start{ 0 };
        int64_t End{ 0 };
        bool AllDay{ false };
        std::wstring Title;
        std::wstring Location;
        std::wstring Notes;
        std::wstring Organizer;
        /// An online meeting's link, or the event's page.
        std::wstring Url;
        bool Tentative{ false };
        /// Shown as free time (iCalendar's TRANSPARENT, "free" in Outlook).
        bool Free{ false };
        /// The user's own - they organize it, or nobody else does - and so
        /// theirs to change or delete, where the calendar lets them.
        bool Own{ false };
        /// One occurrence of a repeating event: a change is to it alone.
        bool Repeats{ false };

        bool operator==(Event const&) const = default;
    };
}
