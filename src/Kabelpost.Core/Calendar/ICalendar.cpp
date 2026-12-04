#include "pch.h"
#include "Calendar/ICalendar.h"
#include "Json.h"

#include <mutex>

namespace Kabelpost::Core::Calendar
{
    // ------------------------------------------------------------ the rule

    namespace
    {
        constexpr int64_t Day = 86400;
        /// Periods looked at before a rule is given up: a daily event since
        /// before 1900 still reaches today.
        constexpr int64_t MaxPeriods = 60000;

        int WeekdayCode(std::string_view code)
        {
            static constexpr std::string_view codes[] = { "MO", "TU", "WE", "TH", "FR", "SA", "SU" };
            for (int i = 0; i < 7; ++i)
                if (code == codes[i]) return i;
            return -1;
        }

        std::vector<std::string_view> Split(std::string_view text, char separator)
        {
            std::vector<std::string_view> parts;
            size_t at = 0;
            while (at <= text.size())
            {
                auto next = text.find(separator, at);
                if (next == std::string_view::npos) next = text.size();
                parts.push_back(text.substr(at, next - at));
                at = next + 1;
            }
            return parts;
        }

        std::optional<int> Number(std::string_view text)
        {
            if (text.empty()) return std::nullopt;
            bool negative = text[0] == '-';
            if (text[0] == '-' || text[0] == '+') text.remove_prefix(1);
            if (text.empty() || text.size() > 6) return std::nullopt;
            int value = 0;
            for (char c : text)
            {
                if (c < '0' || c > '9') return std::nullopt;
                value = value * 10 + (c - '0');
            }
            return negative ? -value : value;
        }

        std::vector<int> Numbers(std::string_view text)
        {
            std::vector<int> values;
            for (auto part : Split(text, ','))
                if (auto n = Number(part)) values.push_back(*n);
            return values;
        }

        bool Has(std::vector<int> const& list, int value)
        {
            return std::find(list.begin(), list.end(), value) != list.end();
        }

        /// iCalendar's date or date-time: "20261119", "20261119T170000",
        /// "20261119T170000Z".
        struct Stamp
        {
            int64_t Wall{ 0 };
            bool Utc{ false };
            bool Date{ false };
        };

        std::optional<Stamp> ParseStamp(std::string_view v)
        {
            auto digits = [&](size_t at, size_t count) -> std::optional<int>
            {
                if (at + count > v.size()) return std::nullopt;
                return Number(v.substr(at, count));
            };
            auto y = digits(0, 4), m = digits(4, 2), d = digits(6, 2);
            if (!y || !m || !d || *m < 1 || *m > 12 || *d < 1 || *d > 31) return std::nullopt;
            Stamp stamp;
            if (v.size() < 9 || (v[8] != 'T' && v[8] != 't'))
            {
                stamp.Date = true;
                stamp.Wall = DaysFromCivil(*y, *m, *d) * Day;
                return stamp;
            }
            auto h = digits(9, 2), mi = digits(11, 2), s = digits(13, 2);
            if (!h || !mi) return std::nullopt;
            stamp.Wall = WallSeconds(*y, *m, *d, *h, *mi, s ? *s : 0);
            stamp.Utc = v.size() > 15 && (v[15] == 'Z' || v[15] == 'z');
            return stamp;
        }
    }

    std::optional<Rule> ParseRule(std::string_view text)
    {
        Rule rule;
        bool frequency = false;
        for (auto part : Split(text, ';'))
        {
            auto equals = part.find('=');
            if (equals == std::string_view::npos) continue;
            auto name = part.substr(0, equals);
            auto value = part.substr(equals + 1);
            if (name == "FREQ")
            {
                frequency = true;
                if (value == "DAILY") rule.Freq = Rule::Frequency::Daily;
                else if (value == "WEEKLY") rule.Freq = Rule::Frequency::Weekly;
                else if (value == "MONTHLY") rule.Freq = Rule::Frequency::Monthly;
                else if (value == "YEARLY") rule.Freq = Rule::Frequency::Yearly;
                else return std::nullopt; // repeats within a day: not a calendar's
            }
            else if (name == "INTERVAL")
            {
                if (auto n = Number(value); n && *n > 0) rule.Interval = *n;
            }
            else if (name == "COUNT")
            {
                if (auto n = Number(value); n && *n > 0) rule.Count = *n;
            }
            else if (name == "UNTIL")
            {
                if (auto stamp = ParseStamp(value))
                {
                    rule.Until = stamp->Wall;
                    rule.UntilIsUtc = stamp->Utc;
                    rule.UntilIsDate = stamp->Date;
                }
            }
            else if (name == "BYDAY")
            {
                for (auto day : Split(value, ','))
                {
                    if (day.size() < 2) continue;
                    int weekday = WeekdayCode(day.substr(day.size() - 2));
                    if (weekday < 0) continue;
                    int ordinal = 0;
                    if (day.size() > 2)
                        if (auto n = Number(day.substr(0, day.size() - 2))) ordinal = *n;
                    rule.ByDay.emplace_back(ordinal, weekday);
                }
            }
            else if (name == "BYMONTHDAY") rule.ByMonthDay = Numbers(value);
            else if (name == "BYMONTH") rule.ByMonth = Numbers(value);
            else if (name == "BYYEARDAY") rule.ByYearDay = Numbers(value);
            else if (name == "BYSETPOS") rule.BySetPos = Numbers(value);
            else if (name == "WKST")
            {
                if (int weekday = WeekdayCode(value); weekday >= 0) rule.WeekStart = weekday;
            }
        }
        if (!frequency) return std::nullopt;
        return rule;
    }

    namespace
    {
        /// The days of a month a rule names (BYMONTHDAY, BYDAY - both: those
        /// in both), or the start's own day of the month. Day numbers, in order.
        std::vector<int64_t> MonthDays(Rule const& rule, int year, int month, int startDayOfMonth)
        {
            int length = DaysInMonth(year, month);
            int64_t first = DaysFromCivil(year, month, 1);
            std::set<int64_t> byMonthDay, byDay;
            for (int n : rule.ByMonthDay)
            {
                int d = n > 0 ? n : length + n + 1;
                if (d >= 1 && d <= length) byMonthDay.insert(first + d - 1);
            }
            for (auto [ordinal, weekday] : rule.ByDay)
            {
                std::vector<int64_t> matching;
                for (int d = 0; d < length; ++d)
                    if (Weekday(first + d) == weekday) matching.push_back(first + d);
                if (ordinal == 0) byDay.insert(matching.begin(), matching.end());
                else if (ordinal > 0 && ordinal <= static_cast<int>(matching.size())) byDay.insert(matching[ordinal - 1]);
                else if (ordinal < 0 && -ordinal <= static_cast<int>(matching.size()))
                    byDay.insert(matching[matching.size() + ordinal]);
            }
            std::vector<int64_t> days;
            if (!rule.ByMonthDay.empty() && !rule.ByDay.empty())
            {
                for (auto d : byMonthDay)
                    if (byDay.count(d)) days.push_back(d);
            }
            else if (!rule.ByMonthDay.empty()) days.assign(byMonthDay.begin(), byMonthDay.end());
            else if (!rule.ByDay.empty()) days.assign(byDay.begin(), byDay.end());
            else if (startDayOfMonth <= length) days.push_back(first + startDayOfMonth - 1);
            return days;
        }

        /// The days of a year by weekday, the ordinal counted in the year.
        std::vector<int64_t> YearWeekdays(Rule const& rule, int year)
        {
            int64_t first = DaysFromCivil(year, 1, 1);
            int64_t length = DaysFromCivil(year + 1, 1, 1) - first;
            std::set<int64_t> days;
            for (auto [ordinal, weekday] : rule.ByDay)
            {
                std::vector<int64_t> matching;
                for (int64_t d = 0; d < length; ++d)
                    if (Weekday(first + d) == weekday) matching.push_back(first + d);
                if (ordinal == 0) days.insert(matching.begin(), matching.end());
                else if (ordinal > 0 && ordinal <= static_cast<int>(matching.size())) days.insert(matching[ordinal - 1]);
                else if (ordinal < 0 && -ordinal <= static_cast<int>(matching.size()))
                    days.insert(matching[matching.size() + ordinal]);
            }
            return { days.begin(), days.end() };
        }

        bool WeekdayListed(Rule const& rule, int64_t day)
        {
            int weekday = Weekday(day);
            for (auto [ordinal, listed] : rule.ByDay)
                if (listed == weekday) return true;
            return false;
        }

        std::vector<int64_t> SetPositions(Rule const& rule, std::vector<int64_t> days)
        {
            if (rule.BySetPos.empty() || days.empty()) return days;
            std::set<int64_t> chosen;
            int count = static_cast<int>(days.size());
            for (int position : rule.BySetPos)
            {
                int index = position > 0 ? position - 1 : count + position;
                if (index >= 0 && index < count) chosen.insert(days[index]);
            }
            return { chosen.begin(), chosen.end() };
        }
    }

    void Expand(Rule const& rule, int64_t start, int64_t limit, std::function<bool(int64_t wall)> const& fn)
    {
        int64_t startDay = DayOf(start);
        int64_t timeOfDay = start - startDay * Day;
        Date s = CivilFromDays(startDay);
        int emitted = 0;
        bool stopped = false;
        auto emit = [&](int64_t wall)
        {
            if ((rule.Until && wall > *rule.Until) || wall >= limit || (rule.Count && emitted >= *rule.Count))
            {
                stopped = true;
                return;
            }
            ++emitted;
            if (!fn(wall)) stopped = true;
        };

        // The start is the first, whether or not the rule would name it.
        emit(start);
        int64_t interval = rule.Interval;
        for (int64_t k = 0; k < MaxPeriods && !stopped; ++k)
        {
            std::vector<int64_t> days;
            int64_t periodFirst = 0;
            switch (rule.Freq)
            {
            case Rule::Frequency::Daily:
            {
                int64_t day = startDay + k * interval;
                periodFirst = day;
                Date d = CivilFromDays(day);
                bool ok = (rule.ByMonth.empty() || Has(rule.ByMonth, d.Month)) &&
                          (rule.ByDay.empty() || WeekdayListed(rule, day));
                if (ok && !rule.ByMonthDay.empty())
                {
                    int length = DaysInMonth(d.Year, d.Month);
                    ok = Has(rule.ByMonthDay, d.Day) || Has(rule.ByMonthDay, d.Day - length - 1);
                }
                if (ok) days.push_back(day);
                break;
            }
            case Rule::Frequency::Weekly:
            {
                int64_t weekFirst = startDay - (Weekday(startDay) - rule.WeekStart + 7) % 7 + 7 * k * interval;
                periodFirst = weekFirst;
                std::set<int64_t> week;
                if (rule.ByDay.empty()) week.insert(weekFirst + (Weekday(startDay) - rule.WeekStart + 7) % 7);
                for (auto [ordinal, weekday] : rule.ByDay) week.insert(weekFirst + (weekday - rule.WeekStart + 7) % 7);
                for (auto day : week)
                    if (rule.ByMonth.empty() || Has(rule.ByMonth, CivilFromDays(day).Month)) days.push_back(day);
                break;
            }
            case Rule::Frequency::Monthly:
            {
                int64_t index = static_cast<int64_t>(s.Year) * 12 + (s.Month - 1) + k * interval;
                int year = static_cast<int>(index / 12), month = static_cast<int>(index % 12) + 1;
                periodFirst = DaysFromCivil(year, month, 1);
                if (rule.ByMonth.empty() || Has(rule.ByMonth, month)) days = MonthDays(rule, year, month, s.Day);
                break;
            }
            case Rule::Frequency::Yearly:
            {
                int year = static_cast<int>(s.Year + k * interval);
                periodFirst = DaysFromCivil(year, 1, 1);
                if (!rule.ByYearDay.empty())
                {
                    int64_t length = DaysFromCivil(year + 1, 1, 1) - periodFirst;
                    std::set<int64_t> chosen;
                    for (int n : rule.ByYearDay)
                    {
                        int64_t d = n > 0 ? n - 1 : length + n;
                        if (d >= 0 && d < length && (rule.ByDay.empty() || WeekdayListed(rule, periodFirst + d)))
                            chosen.insert(periodFirst + d);
                    }
                    days.assign(chosen.begin(), chosen.end());
                }
                else if (!rule.ByMonth.empty())
                {
                    std::vector<int> months = rule.ByMonth;
                    std::sort(months.begin(), months.end());
                    for (int month : months)
                        if (month >= 1 && month <= 12)
                            for (auto d : MonthDays(rule, year, month, s.Day)) days.push_back(d);
                }
                else if (!rule.ByDay.empty() && rule.ByMonthDay.empty())
                {
                    days = YearWeekdays(rule, year);
                }
                else if (!rule.ByMonthDay.empty())
                {
                    for (int month = 1; month <= 12; ++month)
                        for (auto d : MonthDays(rule, year, month, s.Day)) days.push_back(d);
                }
                else if (s.Day <= DaysInMonth(year, s.Month))
                {
                    days.push_back(DaysFromCivil(year, s.Month, s.Day));
                }
                break;
            }
            }

            // Past the end before the period starts: no later one can do.
            if (periodFirst * Day >= limit || (rule.Until && periodFirst * Day > *rule.Until)) break;
            for (auto day : SetPositions(rule, std::move(days)))
            {
                int64_t wall = day * Day + timeOfDay;
                if (wall <= start) continue;
                emit(wall);
                if (stopped) break;
            }
        }
    }

    // ------------------------------------------------------- the text

    namespace
    {
        struct Property
        {
            std::string Name;
            std::map<std::string, std::string> Params;
            std::string Value;

            std::string Param(char const* name) const
            {
                auto found = Params.find(name);
                return found != Params.end() ? found->second : std::string();
            }
        };

        struct Component
        {
            std::string Name;
            std::vector<Property> Properties;
            std::vector<Component> Children;

            Property const* Find(std::string_view name) const
            {
                for (auto const& p : Properties)
                    if (p.Name == name) return &p;
                return nullptr;
            }
        };

        std::string Upper(std::string_view text)
        {
            std::string out(text);
            for (auto& c : out)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            return out;
        }

        /// Lines, folded ones joined again (a line starting with a space or
        /// tab goes on from the one before).
        std::vector<std::string> Unfold(std::string_view text)
        {
            std::vector<std::string> lines;
            size_t at = 0;
            while (at < text.size())
            {
                auto end = text.find('\n', at);
                if (end == std::string_view::npos) end = text.size();
                auto line = text.substr(at, end - at);
                if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                if (!line.empty() && (line[0] == ' ' || line[0] == '\t') && !lines.empty()) lines.back() += line.substr(1);
                else if (!line.empty()) lines.emplace_back(line);
                at = end + 1;
            }
            return lines;
        }

        std::optional<Property> ParseLine(std::string const& line)
        {
            // NAME;PARAM=value;PARAM="a:b":VALUE - a colon in quotes is not
            // the value's start.
            Property p;
            size_t at = 0;
            while (at < line.size() && line[at] != ';' && line[at] != ':') ++at;
            if (at >= line.size()) return std::nullopt;
            p.Name = Upper(std::string_view(line).substr(0, at));
            while (at < line.size() && line[at] == ';')
            {
                size_t nameStart = ++at;
                while (at < line.size() && line[at] != '=' && line[at] != ':' && line[at] != ';') ++at;
                auto name = Upper(std::string_view(line).substr(nameStart, at - nameStart));
                std::string value;
                if (at < line.size() && line[at] == '=')
                {
                    ++at;
                    bool quoted = false;
                    while (at < line.size() && (quoted || (line[at] != ';' && line[at] != ':')))
                    {
                        if (line[at] == '"') quoted = !quoted;
                        else value += line[at];
                        ++at;
                    }
                }
                p.Params[name] = value;
            }
            if (at >= line.size() || line[at] != ':') return std::nullopt;
            p.Value = line.substr(at + 1);
            return p;
        }

        Component ParseComponents(std::string_view text)
        {
            Component root;
            std::vector<Component*> stack{ &root };
            for (auto const& line : Unfold(text))
            {
                auto p = ParseLine(line);
                if (!p) continue;
                if (p->Name == "BEGIN")
                {
                    stack.back()->Children.push_back({ Upper(p->Value), {}, {} });
                    stack.push_back(&stack.back()->Children.back());
                }
                else if (p->Name == "END")
                {
                    if (stack.size() > 1) stack.pop_back();
                }
                else
                {
                    stack.back()->Properties.push_back(std::move(*p));
                }
            }
            return root;
        }

        std::wstring Text(std::string_view value)
        {
            std::string out;
            for (size_t i = 0; i < value.size(); ++i)
            {
                if (value[i] == '\\' && i + 1 < value.size())
                {
                    char next = value[++i];
                    out += next == 'n' || next == 'N' ? '\n' : next;
                }
                else out += value[i];
            }
            return Json::FromUtf8(out);
        }

        /// "P1D", "PT1H30M", "-P1W": seconds.
        std::optional<int64_t> ParseDuration(std::string_view v)
        {
            bool negative = false;
            if (!v.empty() && (v[0] == '-' || v[0] == '+'))
            {
                negative = v[0] == '-';
                v.remove_prefix(1);
            }
            if (v.empty() || v[0] != 'P') return std::nullopt;
            int64_t total = 0, number = 0;
            for (size_t i = 1; i < v.size(); ++i)
            {
                char c = v[i];
                if (c >= '0' && c <= '9') number = number * 10 + (c - '0');
                else if (c == 'T') continue;
                else
                {
                    switch (c)
                    {
                    case 'W': total += number * 7 * Day; break;
                    case 'D': total += number * Day; break;
                    case 'H': total += number * 3600; break;
                    case 'M': total += number * 60; break;
                    case 'S': total += number; break;
                    default: return std::nullopt;
                    }
                    number = 0;
                }
            }
            return negative ? -total : total;
        }

        // ------------------------------------------------------ VTIMEZONE

        /// A zone a feed defines itself: its changes from standard time to
        /// daylight saving and back, each from a date on, as a rule.
        class DefinedZone : public Zone
        {
        public:
            struct Observance
            {
                int From{ 0 };
                int To{ 0 };
                int64_t Start{ 0 };
                std::optional<Rule> Repeat;
                std::vector<int64_t> Dates;
            };

            explicit DefinedZone(std::vector<Observance> observances) : m_observances(std::move(observances))
            {
                std::sort(m_observances.begin(), m_observances.end(),
                          [](auto const& a, auto const& b) { return a.Start < b.Start; });
            }

            int OffsetAt(int64_t utc) const override
            {
                if (m_observances.empty()) return 0;
                int year = CivilFromDays(DayOf(utc)).Year;
                std::optional<std::pair<int64_t, int>> latest;
                for (int y : { year - 1, year })
                    for (auto const& change : Changes(y))
                        if (change.first <= utc && (!latest || change.first > latest->first)) latest = change;
                return latest ? latest->second : m_observances.front().From;
            }

        private:
            /// The year's changes: when (UTC), and the offset from then.
            std::vector<std::pair<int64_t, int>> const& Changes(int year) const
            {
                std::lock_guard guard(m_lock);
                auto found = m_years.find(year);
                if (found != m_years.end()) return found->second;
                std::vector<std::pair<int64_t, int>> changes;
                int64_t yearStart = WallSeconds(year, 1, 1), yearEnd = WallSeconds(year + 1, 1, 1);
                for (auto const& o : m_observances)
                {
                    auto add = [&](int64_t wall)
                    {
                        if (wall >= yearStart && wall < yearEnd) changes.emplace_back(wall - o.From, o.To);
                    };
                    if (o.Repeat)
                    {
                        Rule rule = *o.Repeat;
                        if (rule.Until && rule.UntilIsUtc) *rule.Until += o.From;
                        Expand(rule, o.Start, yearEnd, [&](int64_t wall) { add(wall); return true; });
                    }
                    else add(o.Start);
                    for (auto wall : o.Dates) add(wall);
                }
                return m_years.emplace(year, std::move(changes)).first->second;
            }

            std::vector<Observance> m_observances;
            mutable std::mutex m_lock;
            mutable std::map<int, std::vector<std::pair<int64_t, int>>> m_years;
        };

        std::optional<int> ParseOffset(std::string_view v)
        {
            // "+0100", "-0530", "+010000".
            if (v.size() < 5 || (v[0] != '+' && v[0] != '-')) return std::nullopt;
            auto h = Number(v.substr(1, 2)), m = Number(v.substr(3, 2));
            if (!h || !m) return std::nullopt;
            int seconds = *h * 3600 + *m * 60;
            if (v.size() >= 7)
                if (auto s = Number(v.substr(5, 2))) seconds += *s;
            return v[0] == '-' ? -seconds : seconds;
        }

        std::shared_ptr<Zone const> MakeZone(Component const& timezone)
        {
            std::vector<DefinedZone::Observance> observances;
            for (auto const& part : timezone.Children)
            {
                if (part.Name != "STANDARD" && part.Name != "DAYLIGHT") continue;
                DefinedZone::Observance o;
                auto from = part.Find("TZOFFSETFROM");
                auto to = part.Find("TZOFFSETTO");
                auto start = part.Find("DTSTART");
                if (!from || !to || !start) continue;
                auto fromOffset = ParseOffset(from->Value), toOffset = ParseOffset(to->Value);
                auto startStamp = ParseStamp(start->Value);
                if (!fromOffset || !toOffset || !startStamp) continue;
                o.From = *fromOffset;
                o.To = *toOffset;
                o.Start = startStamp->Wall;
                if (auto rrule = part.Find("RRULE")) o.Repeat = ParseRule(rrule->Value);
                for (auto const& p : part.Properties)
                    if (p.Name == "RDATE")
                        for (auto value : Split(p.Value, ','))
                            if (auto stamp = ParseStamp(value)) o.Dates.push_back(stamp->Wall);
                observances.push_back(std::move(o));
            }
            if (observances.empty()) return nullptr;
            return std::make_shared<DefinedZone>(std::move(observances));
        }

        // --------------------------------------------------------- VEVENT

        struct Context
        {
            std::map<std::string, std::shared_ptr<Zone const>> Zones;
            Zone const* Local{ nullptr };
            int64_t From{ 0 };
            int64_t To{ 0 };

            /// The zone a time is on: the feed's own definition of its TZID,
            /// else Windows' zone of that name; else the PC's own.
            Zone const& ZoneFor(Property const& p)
            {
                auto id = p.Param("TZID");
                if (!id.empty())
                {
                    auto found = Zones.find(id);
                    if (found == Zones.end()) found = Zones.emplace(id, NamedZone(id)).first;
                    if (found->second) return *found->second;
                }
                return *Local;
            }

            /// A time as a moment - a date as its UTC midnight.
            std::optional<int64_t> Moment(Property const& p)
            {
                auto stamp = ParseStamp(p.Value);
                if (!stamp) return std::nullopt;
                if (stamp->Date || stamp->Utc) return stamp->Wall;
                return ZoneFor(p).ToUtc(stamp->Wall);
            }
        };

        std::wstring Organizer(Property const* p)
        {
            if (!p) return {};
            auto name = p->Param("CN");
            if (!name.empty()) return Text(name);
            std::string_view address = p->Value;
            if (address.size() > 7 && Upper(address.substr(0, 7)) == "MAILTO:") address.remove_prefix(7);
            return Json::FromUtf8(address);
        }

        /// What a VEVENT says of itself, whenever it is.
        Event Describe(Component const& e)
        {
            Event event;
            if (auto p = e.Find("SUMMARY")) event.Title = Text(p->Value);
            if (auto p = e.Find("LOCATION")) event.Location = Text(p->Value);
            if (auto p = e.Find("DESCRIPTION")) event.Notes = Text(p->Value);
            event.Organizer = Organizer(e.Find("ORGANIZER"));
            if (auto p = e.Find("URL")) event.Url = Text(p->Value);
            else if (auto meeting = e.Find("X-GOOGLE-CONFERENCE")) event.Url = Text(meeting->Value);
            if (auto p = e.Find("STATUS")) event.Tentative = Upper(p->Value) == "TENTATIVE";
            if (auto p = e.Find("TRANSP")) event.Free = Upper(p->Value) == "TRANSPARENT";
            return event;
        }

        bool Cancelled(Component const& e)
        {
            auto p = e.Find("STATUS");
            return p && Upper(p->Value) == "CANCELLED";
        }

        std::string Uid(Component const& e)
        {
            if (auto p = e.Find("UID")) return p->Value;
            // None given: what it is and when, which is what tells it apart.
            std::string made = "nouid";
            if (auto p = e.Find("DTSTART")) made += "|" + p->Value;
            if (auto p = e.Find("SUMMARY")) made += "|" + p->Value;
            return made;
        }

        /// Start and length: a DTEND, or a DURATION, or none - a day for a
        /// date, a moment for a time.
        struct Span
        {
            int64_t Start{ 0 };
            int64_t Length{ 0 };
            bool AllDay{ false };
            int64_t StartWall{ 0 };
            Zone const* On{ nullptr };
        };

        std::optional<Span> SpanOf(Component const& e, Context& context)
        {
            auto start = e.Find("DTSTART");
            if (!start) return std::nullopt;
            auto stamp = ParseStamp(start->Value);
            auto moment = context.Moment(*start);
            if (!stamp || !moment) return std::nullopt;
            Span span;
            span.Start = *moment;
            span.AllDay = stamp->Date;
            span.StartWall = stamp->Wall;
            span.On = stamp->Date || stamp->Utc ? Utc().get() : &context.ZoneFor(*start);
            if (auto end = e.Find("DTEND"))
            {
                if (auto endMoment = context.Moment(*end)) span.Length = std::max<int64_t>(0, *endMoment - span.Start);
            }
            else if (auto duration = e.Find("DURATION"))
            {
                if (auto seconds = ParseDuration(duration->Value)) span.Length = std::max<int64_t>(0, *seconds);
            }
            else if (span.AllDay)
            {
                span.Length = Day;
            }
            // An all-day event is whole days, however its end was written.
            if (span.AllDay) span.Length = std::max<int64_t>(Day, (span.Length + Day - 1) / Day * Day);
            return span;
        }

        bool Overlaps(int64_t start, int64_t length, Context const& context)
        {
            return start < context.To && (length > 0 ? start + length > context.From : start >= context.From);
        }

        std::string KeyOf(std::string const& uid, int64_t originalStart)
        {
            return uid + "|" + std::to_string(originalStart);
        }
    }

    Feed ParseICalendar(std::string_view text, int64_t from, int64_t to, Zone const& local)
    {
        Feed feed;
        auto root = ParseComponents(text);
        Context context;
        context.Local = &local;
        context.From = from;
        context.To = to;

        std::vector<Component const*> events;
        for (auto const& calendar : root.Children)
        {
            if (calendar.Name != "VCALENDAR") continue;
            if (auto p = calendar.Find("X-WR-CALNAME"); p && feed.Name.empty()) feed.Name = Text(p->Value);
            for (auto const& child : calendar.Children)
            {
                if (child.Name == "VTIMEZONE")
                {
                    if (auto id = child.Find("TZID"))
                        if (auto zone = MakeZone(child)) context.Zones[id->Value] = zone;
                }
                else if (child.Name == "VEVENT") events.push_back(&child);
            }
        }

        // Occurrences changed on their own (RECURRENCE-ID), by their event's
        // UID: each in place of the one it was.
        std::map<std::string, std::vector<std::pair<int64_t, Component const*>>> changed;
        for (auto e : events)
            if (auto id = e->Find("RECURRENCE-ID"))
                if (auto original = context.Moment(*id)) changed[Uid(*e)].emplace_back(*original, e);

        for (auto e : events)
        {
            if (e->Find("RECURRENCE-ID")) continue;
            auto uid = Uid(*e);
            auto span = SpanOf(*e, context);
            if (!span || Cancelled(*e)) continue;
            auto described = Describe(*e);
            auto add = [&](std::string key, int64_t start, int64_t length, Event const& about)
            {
                if (!Overlaps(start, length, context)) return;
                Event event = about;
                event.Key = std::move(key);
                event.Start = start;
                event.End = start + length;
                event.AllDay = span->AllDay;
                feed.Events.push_back(std::move(event));
            };

            auto rrule = e->Find("RRULE");
            auto rule = rrule ? ParseRule(rrule->Value) : std::nullopt;
            bool repeats = rule.has_value();
            for (auto const& p : e->Properties)
                if (p.Name == "RDATE") repeats = true;
            if (!repeats)
            {
                add(uid, span->Start, span->Length, described);
                continue;
            }

            // The occurrences: the rule's, the dates added (RDATE), less those
            // taken out (EXDATE) and those changed on their own.
            std::set<int64_t> excluded;
            for (auto const& p : e->Properties)
                if (p.Name == "EXDATE")
                    for (auto value : Split(p.Value, ','))
                    {
                        Property one = p;
                        one.Value = std::string(value);
                        if (auto moment = context.Moment(one)) excluded.insert(*moment);
                    }
            auto own = changed.find(uid);
            if (own != changed.end())
                for (auto [original, component] : own->second) excluded.insert(original);

            std::set<int64_t> starts;
            if (rule)
            {
                Rule bounded = *rule;
                if (bounded.Until)
                {
                    if (bounded.UntilIsUtc) bounded.Until = span->On->ToWall(*bounded.Until);
                    else if (bounded.UntilIsDate && !span->AllDay) *bounded.Until += Day - 1;
                }
                // A wall time two days past the end is past it on any zone.
                int64_t limit = to + 2 * Day;
                Expand(bounded, span->StartWall, limit, [&](int64_t wall)
                {
                    starts.insert(span->AllDay ? wall : span->On->ToUtc(wall));
                    return true;
                });
            }
            else starts.insert(span->Start);
            for (auto const& p : e->Properties)
                if (p.Name == "RDATE")
                    for (auto value : Split(p.Value, ','))
                    {
                        Property one = p;
                        one.Value = std::string(value);
                        if (auto moment = context.Moment(one)) starts.insert(*moment);
                    }

            for (auto start : starts)
            {
                // A date taken out of an event of times: that day's.
                bool out = excluded.count(start) > 0;
                if (!out && !span->AllDay)
                    for (auto x : excluded)
                        if (x % Day == 0 && DayOf(span->On->ToWall(start)) == x / Day) out = true;
                if (!out) add(KeyOf(uid, start), start, span->Length, described);
            }

            // The changed ones, where they are now.
            if (own != changed.end())
                for (auto [original, component] : own->second)
                {
                    if (Cancelled(*component)) continue;
                    auto moved = SpanOf(*component, context);
                    if (!moved) continue;
                    Event about = Describe(*component);
                    if (!Overlaps(moved->Start, moved->Length, context)) continue;
                    about.Key = KeyOf(uid, original);
                    about.Start = moved->Start;
                    about.End = moved->Start + moved->Length;
                    about.AllDay = moved->AllDay;
                    feed.Events.push_back(std::move(about));
                }
        }

        std::sort(feed.Events.begin(), feed.Events.end(),
                  [](Event const& a, Event const& b) { return a.Start != b.Start ? a.Start < b.Start : a.Key < b.Key; });
        return feed;
    }
}
