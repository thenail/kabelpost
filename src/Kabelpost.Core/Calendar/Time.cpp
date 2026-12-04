#include "pch.h"
#include "Calendar/Time.h"

#include <chrono>
#include <mutex>

namespace Kabelpost::Core::Calendar
{
    int64_t DaysFromCivil(int year, int month, int day)
    {
        // Howard Hinnant's days_from_civil.
        int64_t y = static_cast<int64_t>(year) - (month <= 2 ? 1 : 0);
        int64_t era = (y >= 0 ? y : y - 399) / 400;
        int64_t yoe = y - era * 400;
        int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
        int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + doe - 719468;
    }

    Date CivilFromDays(int64_t z)
    {
        z += 719468;
        int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        int64_t doe = z - era * 146097;
        int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        int64_t y = yoe + era * 400;
        int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        int64_t mp = (5 * doy + 2) / 153;
        int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
        int m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
        return { static_cast<int>(y + (m <= 2 ? 1 : 0)), m, d };
    }

    int Weekday(int64_t days)
    {
        // 1970-01-01 was a Thursday (3).
        return static_cast<int>(((days % 7) + 7 + 3) % 7);
    }

    int DaysInMonth(int year, int month)
    {
        static constexpr int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        if (month == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) return 29;
        return days[(month - 1) % 12];
    }

    int64_t Zone::ToUtc(int64_t wall) const
    {
        // The offsets either side of a change near this time: one of them
        // makes the wall time real; both do where the clocks went back (the
        // earlier moment wins); neither where they skipped it.
        int before = OffsetAt(wall - 86400);
        int after = OffsetAt(wall + 86400);
        std::optional<int64_t> best;
        for (int offset : { before, after })
        {
            int64_t utc = wall - offset;
            if (OffsetAt(utc) == offset && (!best || utc < *best)) best = utc;
        }
        return best ? *best : wall - before;
    }

    namespace
    {
        /// A zone Windows keeps, by its registry name: the rules as they
        /// changed over the years too.
        class WindowsZone : public Zone
        {
        public:
            explicit WindowsZone(DYNAMIC_TIME_ZONE_INFORMATION const& info) : m_info(info) {}

            int OffsetAt(int64_t utc) const override
            {
                // FILETIME counts 100 ns from 1601.
                ULARGE_INTEGER ticks;
                ticks.QuadPart = static_cast<ULONGLONG>((utc + 11644473600LL) * 10000000LL);
                FILETIME file{ ticks.LowPart, ticks.HighPart };
                SYSTEMTIME universal{}, local{};
                if (!FileTimeToSystemTime(&file, &universal) ||
                    !SystemTimeToTzSpecificLocalTimeEx(&m_info, &universal, &local))
                    return -static_cast<int>(m_info.Bias) * 60;
                FILETIME localFile{};
                SystemTimeToFileTime(&local, &localFile);
                ULARGE_INTEGER localTicks{ { localFile.dwLowDateTime, localFile.dwHighDateTime } };
                return static_cast<int>((static_cast<long long>(localTicks.QuadPart) - static_cast<long long>(ticks.QuadPart)) /
                                        10000000LL);
            }

        private:
            DYNAMIC_TIME_ZONE_INFORMATION m_info;
        };

        /// A zone by IANA name, from the C++ library's time zone database -
        /// Windows' ICU underneath.
        class IanaZone : public Zone
        {
        public:
            explicit IanaZone(std::chrono::time_zone const* zone) : m_zone(zone) {}

            int OffsetAt(int64_t utc) const override
            {
                auto info = m_zone->get_info(std::chrono::sys_seconds{ std::chrono::seconds{ utc } });
                return static_cast<int>(info.offset.count());
            }

        private:
            std::chrono::time_zone const* m_zone;
        };

        std::wstring Widen(std::string_view text)
        {
            return std::wstring(text.begin(), text.end());
        }
    }

    std::shared_ptr<Zone const> Utc()
    {
        static auto const utc = std::make_shared<FixedZone>(0);
        return utc;
    }

    std::shared_ptr<Zone const> NamedZone(std::string_view name)
    {
        if (name.empty()) return nullptr;
        static std::mutex lock;
        static std::map<std::string, std::shared_ptr<Zone const>> known;
        std::lock_guard guard(lock);
        if (auto found = known.find(std::string(name)); found != known.end()) return found->second;

        std::shared_ptr<Zone const> zone;
        if (name == "UTC" || name == "Etc/UTC" || name == "GMT" || name == "Z") zone = Utc();
        // Windows' own name, as Outlook writes it.
        if (!zone)
        {
            auto wanted = Widen(name);
            DYNAMIC_TIME_ZONE_INFORMATION info{};
            for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &info) == ERROR_SUCCESS; ++i)
                if (_wcsicmp(info.TimeZoneKeyName, wanted.c_str()) == 0)
                {
                    zone = std::make_shared<WindowsZone>(info);
                    break;
                }
        }
        if (!zone)
        {
            try
            {
                zone = std::make_shared<IanaZone>(std::chrono::locate_zone(name));
            }
            catch (...)
            {
                // Not a name the database knows - or no database (Windows
                // before 1903 has no ICU).
            }
        }
        known.emplace(std::string(name), zone);
        return zone;
    }

    std::shared_ptr<Zone const> LocalZone()
    {
        DYNAMIC_TIME_ZONE_INFORMATION info{};
        if (GetDynamicTimeZoneInformation(&info) == TIME_ZONE_ID_INVALID) return Utc();
        return std::make_shared<WindowsZone>(info);
    }

    namespace
    {
        bool Digits(std::string_view text, size_t at, size_t count, int& value)
        {
            if (at + count > text.size()) return false;
            value = 0;
            for (size_t i = at; i < at + count; ++i)
            {
                if (text[i] < '0' || text[i] > '9') return false;
                value = value * 10 + (text[i] - '0');
            }
            return true;
        }
    }

    std::optional<int64_t> ParseIsoDate(std::string_view text)
    {
        int y, m, d;
        if (text.size() < 10 || !Digits(text, 0, 4, y) || text[4] != '-' || !Digits(text, 5, 2, m) || text[7] != '-' ||
            !Digits(text, 8, 2, d) || m < 1 || m > 12 || d < 1 || d > 31)
            return std::nullopt;
        return DaysFromCivil(y, m, d);
    }

    std::optional<int64_t> ParseRfc3339(std::string_view text, Zone const* zone)
    {
        auto day = ParseIsoDate(text);
        int h, mi, s = 0;
        if (!day || text.size() < 16 || (text[10] != 'T' && text[10] != 't' && text[10] != ' ') || !Digits(text, 11, 2, h) ||
            text[13] != ':' || !Digits(text, 14, 2, mi))
            return std::nullopt;
        size_t at = 16;
        if (at < text.size() && text[at] == ':')
        {
            if (!Digits(text, at + 1, 2, s)) return std::nullopt;
            at += 3;
        }
        if (at < text.size() && (text[at] == '.' || text[at] == ','))
            for (++at; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {}
        int64_t wall = *day * 86400 + h * 3600 + mi * 60 + s;
        if (at >= text.size()) return zone ? zone->ToUtc(wall) : wall;
        if (text[at] == 'Z' || text[at] == 'z') return wall;
        if (text[at] == '+' || text[at] == '-')
        {
            int oh, om = 0;
            if (!Digits(text, at + 1, 2, oh)) return std::nullopt;
            size_t next = at + 3;
            if (next < text.size() && text[next] == ':') ++next;
            Digits(text, next, 2, om);
            int offset = (oh * 3600 + om * 60) * (text[at] == '-' ? -1 : 1);
            return wall - offset;
        }
        return std::nullopt;
    }
}
