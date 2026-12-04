#include "pch.h"
#include "Calendar/Layout.h"

namespace Kabelpost::Core::Calendar
{
    namespace
    {
        constexpr int64_t Day = 86400;
    }

    Range RangeFor(View view, int64_t day, int firstWeekday)
    {
        auto weekStart = [&](int64_t d) { return d - (Weekday(d) - firstWeekday + 7) % 7; };
        switch (view)
        {
        case View::Day:
            return { day, 1 };
        case View::Week:
            return { weekStart(day), 7 };
        case View::Month:
        {
            auto date = CivilFromDays(day);
            return { weekStart(DaysFromCivil(date.Year, date.Month, 1)), 42 };
        }
        case View::Agenda:
        default:
            return { day, AgendaDays };
        }
    }

    int64_t Step(View view, int64_t day, int direction)
    {
        switch (view)
        {
        case View::Day:
            return day + direction;
        case View::Week:
            return day + 7 * direction;
        case View::Month:
        {
            auto date = CivilFromDays(day);
            int index = date.Year * 12 + (date.Month - 1) + direction;
            int year = index / 12, month = index % 12 + 1;
            return DaysFromCivil(year, month, std::min(date.Day, DaysInMonth(year, month)));
        }
        case View::Agenda:
        default:
            return day + AgendaDays * direction;
        }
    }

    int64_t StartDay(Event const& event, Zone const& local)
    {
        return event.AllDay ? DayOf(event.Start) : DayOf(local.ToWall(event.Start));
    }

    int64_t EndDay(Event const& event, Zone const& local)
    {
        if (event.End <= event.Start) return StartDay(event, local);
        // The end is the moment after: an event to midnight is not on the
        // next day.
        return event.AllDay ? DayOf(event.End - 1) : DayOf(local.ToWall(event.End) - 1);
    }

    bool IsBar(Event const& event)
    {
        return event.AllDay || event.End - event.Start >= Day;
    }

    std::vector<Block> LayOutBlocks(std::vector<Event> const& events, Range range, Zone const& local)
    {
        std::vector<Block> blocks;
        for (size_t i = 0; i < events.size(); ++i)
        {
            auto const& e = events[i];
            if (IsBar(e)) continue;
            int64_t wallStart = local.ToWall(e.Start), wallEnd = local.ToWall(std::max(e.End, e.Start));
            for (int64_t day = std::max(StartDay(e, local), range.First); day <= std::min(EndDay(e, local), range.Last()); ++day)
            {
                Block b;
                b.Index = i;
                b.Day = static_cast<int>(day - range.First);
                b.StartMinute = static_cast<int>(std::clamp<int64_t>((wallStart - day * Day) / 60, 0, 1440));
                b.EndMinute = static_cast<int>(std::clamp<int64_t>((wallEnd - day * Day) / 60, 0, 1440));
                blocks.push_back(b);
            }
        }

        // Day by day, those that overlap side by side: each in the first
        // column free when it starts, as many columns as the busiest moment
        // of the group they overlap in needs. A block of no length takes
        // room as if half an hour long, as it is drawn.
        auto shownEnd = [](Block const& b) { return std::max(b.EndMinute, b.StartMinute + 30); };
        std::sort(blocks.begin(), blocks.end(), [&](Block const& a, Block const& b)
        {
            if (a.Day != b.Day) return a.Day < b.Day;
            if (a.StartMinute != b.StartMinute) return a.StartMinute < b.StartMinute;
            if (shownEnd(a) != shownEnd(b)) return shownEnd(a) > shownEnd(b);
            return a.Index < b.Index;
        });
        size_t groupStart = 0;
        std::vector<int> columnEnds;
        int groupEnd = -1;
        auto close = [&](size_t upTo)
        {
            for (size_t j = groupStart; j < upTo; ++j) blocks[j].Columns = static_cast<int>(columnEnds.size());
            columnEnds.clear();
            groupStart = upTo;
        };
        for (size_t i = 0; i < blocks.size(); ++i)
        {
            auto& b = blocks[i];
            if (i > groupStart && (b.Day != blocks[groupStart].Day || b.StartMinute >= groupEnd))
            {
                close(i);
                groupEnd = -1;
            }
            int column = 0;
            while (column < static_cast<int>(columnEnds.size()) && columnEnds[column] > b.StartMinute) ++column;
            if (column == static_cast<int>(columnEnds.size())) columnEnds.push_back(0);
            columnEnds[column] = shownEnd(b);
            b.Column = column;
            groupEnd = std::max(groupEnd, shownEnd(b));
        }
        close(blocks.size());
        return blocks;
    }

    std::vector<Bar> LayOutBars(std::vector<Event> const& events, Range range, Zone const& local)
    {
        std::vector<Bar> bars;
        for (size_t i = 0; i < events.size(); ++i)
        {
            auto const& e = events[i];
            if (!IsBar(e)) continue;
            int64_t first = StartDay(e, local), last = EndDay(e, local);
            if (last < range.First || first > range.Last()) continue;
            Bar bar;
            bar.Index = i;
            bar.Before = first < range.First;
            bar.After = last > range.Last();
            bar.FirstDay = static_cast<int>(std::max(first, range.First) - range.First);
            bar.LastDay = static_cast<int>(std::min(last, range.Last()) - range.First);
            bars.push_back(bar);
        }
        // The earliest first, the longest of those first; each in the
        // lowest lane free over all its days.
        std::sort(bars.begin(), bars.end(), [&](Bar const& a, Bar const& b)
        {
            if (a.FirstDay != b.FirstDay) return a.FirstDay < b.FirstDay;
            if (a.LastDay != b.LastDay) return a.LastDay > b.LastDay;
            return events[a.Index].Start != events[b.Index].Start ? events[a.Index].Start < events[b.Index].Start
                                                                  : a.Index < b.Index;
        });
        std::vector<std::vector<bool>> taken; // lane, day
        for (auto& bar : bars)
        {
            int lane = 0;
            for (;; ++lane)
            {
                if (lane == static_cast<int>(taken.size())) taken.emplace_back(range.Days, false);
                bool free = true;
                for (int d = bar.FirstDay; d <= bar.LastDay && free; ++d)
                    if (taken[lane][d]) free = false;
                if (free) break;
            }
            for (int d = bar.FirstDay; d <= bar.LastDay; ++d) taken[lane][d] = true;
            bar.Lane = lane;
        }
        return bars;
    }

    std::vector<std::vector<size_t>> DayLists(std::vector<Event> const& events, Range range, Zone const& local)
    {
        std::vector<std::vector<size_t>> days(range.Days);
        for (size_t i = 0; i < events.size(); ++i)
        {
            auto const& e = events[i];
            for (int64_t day = std::max(StartDay(e, local), range.First); day <= std::min(EndDay(e, local), range.Last()); ++day)
                days[day - range.First].push_back(i);
        }
        for (auto& list : days)
            std::stable_sort(list.begin(), list.end(), [&](size_t a, size_t b)
            {
                auto const& x = events[a];
                auto const& y = events[b];
                if (IsBar(x) != IsBar(y)) return IsBar(x);
                if (IsBar(x) && x.End - x.Start != y.End - y.Start) return x.End - x.Start > y.End - y.Start;
                return x.Start < y.Start;
            });
        return days;
    }

    std::wstring ClockText(int minutes)
    {
        wchar_t text[8];
        swprintf(text, 8, L"%02d:%02d", minutes / 60 % 24, minutes % 60);
        return text;
    }

    double HourScale::Y(int minute) const
    {
        minute = std::clamp(minute, 0, 24 * 60);
        double y = std::min(minute, From) / 60.0 * NightHour;
        y += std::clamp(minute - From, 0, To - From) / 60.0 * DayHour;
        y += std::max(0, minute - To) / 60.0 * NightHour;
        return y;
    }

    int HourScale::MinuteAt(double y) const
    {
        double morning = Y(From), evening = Y(To);
        double minute = y <= morning ? y / NightHour * 60
                        : y <= evening ? From + (y - morning) / DayHour * 60
                                       : To + (y - evening) / NightHour * 60;
        return std::clamp(static_cast<int>(minute), 0, 24 * 60 - 1);
    }

    HourScale HourScale::Fitting(double room)
    {
        HourScale scale;
        scale.DayHour = std::max(40.0, std::floor(room / ((scale.To - scale.From) / 60.0)));
        scale.NightHour = std::max(20.0, std::floor(scale.DayHour * 0.45));
        return scale;
    }

    bool Matches(Event const& event, std::wstring const& query, std::wstring const& also)
    {
        std::wstring all = event.Title + L"\n" + event.Location + L"\n" + event.Notes + L"\n" + event.Organizer + L"\n" + also;
        bool any = false;
        size_t at = 0;
        while (at < query.size())
        {
            while (at < query.size() && iswspace(query[at])) ++at;
            size_t end = at;
            while (end < query.size() && !iswspace(query[end])) ++end;
            if (end == at) break;
            any = true;
            if (FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
                                all.c_str(), static_cast<int>(all.size()), query.c_str() + at, static_cast<int>(end - at),
                                nullptr, nullptr, nullptr, 0) < 0)
                return false;
            at = end;
        }
        return any;
    }

    namespace
    {
        void SplitWall(int64_t wall, int64_t& day, int& minute)
        {
            day = DayOf(wall);
            minute = static_cast<int>((wall - day * Day) / 60);
        }
    }

    WallTimes TimesOf(Event const& event, Zone const& local)
    {
        WallTimes times;
        times.AllDay = event.AllDay;
        if (event.AllDay)
        {
            times.StartDay = DayOf(event.Start);
            times.EndDay = std::max(times.StartDay, DayOf(event.End - 1));
            times.StartMinute = 9 * 60;
            times.EndMinute = 10 * 60;
            return times;
        }
        SplitWall(local.ToWall(event.Start), times.StartDay, times.StartMinute);
        SplitWall(local.ToWall(std::max(event.Start, event.End)), times.EndDay, times.EndMinute);
        return times;
    }

    void SetTimes(Event& event, WallTimes const& times, Zone const& local)
    {
        event.AllDay = times.AllDay;
        if (times.AllDay)
        {
            // Dates: from the first day's midnight to the one after the last.
            event.Start = times.StartDay * Day;
            event.End = (std::max(times.StartDay, times.EndDay) + 1) * Day;
            return;
        }
        event.Start = local.ToUtc(times.StartDay * Day + times.StartMinute * 60);
        event.End = std::max(event.Start, local.ToUtc(times.EndDay * Day + times.EndMinute * 60));
    }

    WallTimes NewTimes(int64_t day, int64_t now, Zone const& local)
    {
        int64_t nowWall = local.ToWall(now);
        int64_t start = day * Day + 9 * 3600;
        if (DayOf(nowWall) == day) start = (nowWall / 3600 + 1) * 3600;
        WallTimes times;
        SplitWall(start, times.StartDay, times.StartMinute);
        SplitWall(start + 3600, times.EndDay, times.EndMinute);
        return times;
    }
}
