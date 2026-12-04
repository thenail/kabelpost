#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "Calendar/Event.h"
#include "Calendar/Time.h"

/// iCalendar (RFC 5545), as calendar feeds are published - a .ics address:
/// holidays, a team's matches, a calendar shared from another service. Read
/// only: the events in a stretch of time, repeating ones expanded, each at
/// its moment in UTC.
namespace Kabelpost::Core::Calendar
{
    /// A repeat rule (RRULE): what calendars write, which is most of RFC
    /// 5545's - not BYWEEKNO, nor repeats within a day (BYHOUR and finer).
    struct Rule
    {
        enum class Frequency { Daily, Weekly, Monthly, Yearly };
        Frequency Freq{ Frequency::Daily };
        int Interval{ 1 };
        std::optional<int> Count;
        /// The last wall time it may fall on (inclusive); the event's zone
        /// turns a UTC UNTIL into one (Expand's caller).
        std::optional<int64_t> Until;
        bool UntilIsUtc{ false };
        bool UntilIsDate{ false };
        /// Weekday (0 Monday) with its place in the month or year (2: the
        /// second; -1: the last; 0: every one).
        std::vector<std::pair<int, int>> ByDay;
        std::vector<int> ByMonthDay;
        std::vector<int> ByMonth;
        std::vector<int> ByYearDay;
        std::vector<int> BySetPos;
        int WeekStart{ 0 };
    };

    std::optional<Rule> ParseRule(std::string_view text);

    /// The wall times a rule repeats on from start (a wall time, the first
    /// itself), in order, until one past limit, until - or once fn says
    /// stop (false). Count and Until as the rule has them; until a UTC rule
    /// as the caller turned it.
    void Expand(Rule const& rule, int64_t start, int64_t limit, std::function<bool(int64_t wall)> const& fn);

    struct Feed
    {
        /// The calendar's own name (X-WR-CALNAME), if it gives one.
        std::wstring Name;
        std::vector<Event> Events;
    };

    /// The events of a feed that are on between from and to (UTC). A time
    /// with no zone ("floating") is on local's wall.
    Feed ParseICalendar(std::string_view text, int64_t from, int64_t to, Zone const& local);
}
