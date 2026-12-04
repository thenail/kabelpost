#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "Calendar/Event.h"
#include "Calendar/Time.h"

/// Where the calendar's views put events (DESIGN.md section 18), worked out
/// here so the tests can check it: the days a view covers, the timed events
/// in their day columns side by side where they overlap, all-day and
/// multi-day events as bars across the days, and each day's list.
namespace Kabelpost::Core::Calendar
{
    enum class View { Day, Week, Month, Agenda };

    /// The days on show: from the first (a day number, DaysFromCivil),
    /// so many.
    struct Range
    {
        int64_t First{ 0 };
        int Days{ 1 };
        int64_t Last() const { return First + Days - 1; }
    };

    /// How many days the agenda looks ahead.
    inline constexpr int AgendaDays = 30;

    /// The days a view shows around a day: that day; its week, from the
    /// week's first day as the user's region has it (0 Monday ... 6 Sunday);
    /// the whole weeks its month touches - six, so the grid keeps its size;
    /// the agenda's days from it.
    Range RangeFor(View view, int64_t day, int firstWeekday);

    /// The day a step back (-1) or on (+1) goes to: a day, a week, a month,
    /// the agenda's length.
    int64_t Step(View view, int64_t day, int direction);

    /// The day on the PC's wall an event starts on - its date for an
    /// all-day one.
    int64_t StartDay(Event const& event, Zone const& local);
    /// The last day it is on.
    int64_t EndDay(Event const& event, Zone const& local);

    /// All-day, or a day or more long: a bar across the days, not a block
    /// in the hours.
    bool IsBar(Event const& event);

    /// A timed event's part on one day of the range, in minutes from that
    /// day's midnight, and its place among those it overlaps: column of
    /// columns.
    struct Block
    {
        size_t Index{ 0 };
        int Day{ 0 };
        int StartMinute{ 0 };
        int EndMinute{ 0 };
        int Column{ 0 };
        int Columns{ 1 };
    };
    std::vector<Block> LayOutBlocks(std::vector<Event> const& events, Range range, Zone const& local);

    /// A bar from one day of the range to another (inclusive), in a lane
    /// of its own on those days.
    struct Bar
    {
        size_t Index{ 0 };
        int FirstDay{ 0 };
        int LastDay{ 0 };
        int Lane{ 0 };
        /// It began before the range, or goes on after it.
        bool Before{ false };
        bool After{ false };
    };
    std::vector<Bar> LayOutBars(std::vector<Event> const& events, Range range, Zone const& local);

    /// Each day's events (indices), in the order a day lists them: bars
    /// first, longest first, then the rest by time.
    std::vector<std::vector<size_t>> DayLists(std::vector<Event> const& events, Range range, Zone const& local);

    /// "08:00" style minutes into a day.
    std::wstring ClockText(int minutes);

    /// How far down the hours a minute of the day is drawn: the working
    /// day's hours (From to To) at their full height, the night's before
    /// and after them lower, so the day has the room.
    struct HourScale
    {
        double DayHour{ 48 };
        double NightHour{ 20 };
        int From{ 7 * 60 };
        int To{ 20 * 60 };

        double Y(int minute) const;
        /// The minute of the day drawn at a height - Y's inverse.
        int MinuteAt(double y) const;
        /// All 24 hours.
        double Height() const { return Y(24 * 60); }
        /// The working day's hours as high as fit in so much room, the
        /// night's a little under half of that; neither under a least.
        static HourScale Fitting(double room);
    };

    /// Whether an event is one searched for: every word of the query in its
    /// title, location, notes or organizer, or in what else is said of it
    /// (its calendar's name) - case and accents aside.
    bool Matches(Event const& event, std::wstring const& query, std::wstring const& also = {});

    /// An event's times as its editor shows them, on the PC's wall: the
    /// day and minute it starts and ends - for an all-day one, its first
    /// and last days (the minutes then only what a timed one would get).
    struct WallTimes
    {
        int64_t StartDay{ 0 };
        int StartMinute{ 0 };
        int64_t EndDay{ 0 };
        int EndMinute{ 0 };
        bool AllDay{ false };
    };
    WallTimes TimesOf(Event const& event, Zone const& local);
    /// The editor's times put back into the event's Start and End. An end
    /// before the start is taken as the start.
    void SetTimes(Event& event, WallTimes const& times, Zone const& local);
    /// A new event's on a day: from the next whole hour when the day is
    /// today, from nine otherwise - an hour long.
    WallTimes NewTimes(int64_t day, int64_t now, Zone const& local);
}
