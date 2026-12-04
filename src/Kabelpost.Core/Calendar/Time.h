#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Dates and times for the calendar (DESIGN.md section 18): moments are Unix
/// seconds in UTC; what a clock on a wall shows - a "wall time" - is kept the
/// same way, as seconds since 1970-01-01 00:00 on that wall, so the same
/// arithmetic serves both. A zone turns one into the other.
namespace Kabelpost::Core::Calendar
{
    struct Date
    {
        int Year{ 1970 };
        int Month{ 1 };
        int Day{ 1 };
        bool operator==(Date const&) const = default;
    };

    /// Days since 1970-01-01, the proleptic Gregorian calendar.
    int64_t DaysFromCivil(int year, int month, int day);
    inline int64_t DaysFrom(Date const& d) { return DaysFromCivil(d.Year, d.Month, d.Day); }
    Date CivilFromDays(int64_t days);
    /// 0 Monday ... 6 Sunday.
    int Weekday(int64_t days);
    int DaysInMonth(int year, int month);

    /// Floor division by a day, for times before 1970 too.
    inline int64_t DayOf(int64_t seconds) { return seconds >= 0 ? seconds / 86400 : -((-seconds + 86399) / 86400); }

    /// A wall time's seconds.
    inline int64_t WallSeconds(int year, int month, int day, int hour = 0, int minute = 0, int second = 0)
    {
        return DaysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
    }

    /// A time zone: how far its clocks are ahead of UTC.
    class Zone
    {
    public:
        virtual ~Zone() = default;
        /// Seconds ahead of UTC at a moment.
        virtual int OffsetAt(int64_t utc) const = 0;
        int64_t ToWall(int64_t utc) const { return utc + OffsetAt(utc); }
        /// The moment a wall time names. A time the clocks skip (spring
        /// forward) is taken as the clock before the change read it - an
        /// hour later; one they show twice, the first.
        int64_t ToUtc(int64_t wall) const;
    };

    class FixedZone : public Zone
    {
    public:
        explicit FixedZone(int offsetSeconds) : m_offset(offsetSeconds) {}
        int OffsetAt(int64_t) const override { return m_offset; }

    private:
        int m_offset;
    };

    std::shared_ptr<Zone const> Utc();

    /// A zone by its IANA name ("Europe/Stockholm"), or by Windows' name for
    /// it ("W. Europe Standard Time"), from Windows' own time zone data;
    /// null when it is not known - or Windows has none (before 1903).
    std::shared_ptr<Zone const> NamedZone(std::string_view name);

    /// The PC's own zone, as Windows keeps it.
    std::shared_ptr<Zone const> LocalZone();

    /// RFC 3339, as Google and Microsoft write times: "2026-11-19T17:00:00Z",
    /// "...+01:00", fractions of a second ignored. Without an offset, the time
    /// on the given zone's wall (UTC when none). Nothing when not a time.
    std::optional<int64_t> ParseRfc3339(std::string_view text, Zone const* zone = nullptr);
    /// "2026-11-19": the day's number (DaysFromCivil); nothing when not a date.
    std::optional<int64_t> ParseIsoDate(std::string_view text);
}
