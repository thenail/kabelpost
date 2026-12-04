#include "Test.h"
#include "Calendar/ICalendar.h"
#include "Calendar/Layout.h"
#include "Calendar/Remote.h"
#include "Calendar/Time.h"
#include "Store/MailStore.h"

using namespace Kabelpost::Core;
using namespace Kabelpost::Core::Calendar;

namespace
{
    constexpr int64_t Day = 86400;

    std::vector<int64_t> Walls(char const* rule, int64_t start, int64_t limit)
    {
        std::vector<int64_t> walls;
        Expand(*ParseRule(rule), start, limit, [&](int64_t wall) { walls.push_back(wall); return true; });
        return walls;
    }

    constexpr char StockholmZone[] =
        "BEGIN:VTIMEZONE\r\n"
        "TZID:Custom/Test\r\n"
        "BEGIN:DAYLIGHT\r\n"
        "TZOFFSETFROM:+0100\r\n"
        "TZOFFSETTO:+0200\r\n"
        "DTSTART:19700329T020000\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU\r\n"
        "END:DAYLIGHT\r\n"
        "BEGIN:STANDARD\r\n"
        "TZOFFSETFROM:+0200\r\n"
        "TZOFFSETTO:+0100\r\n"
        "DTSTART:19701025T030000\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU\r\n"
        "END:STANDARD\r\n"
        "END:VTIMEZONE\r\n";

    Event Timed(int64_t start, int64_t end, char const* key = "e")
    {
        Event e;
        e.Key = key;
        e.Start = start;
        e.End = end;
        return e;
    }

    Event AllDay(int64_t firstDay, int days, char const* key = "a")
    {
        Event e;
        e.Key = key;
        e.AllDay = true;
        e.Start = firstDay * Day;
        e.End = (firstDay + days) * Day;
        return e;
    }
}

TEST(Calendar_DatesAndWeekdays)
{
    CHECK_EQ(int64_t{ 0 }, DaysFromCivil(1970, 1, 1));
    CHECK(CivilFromDays(DaysFromCivil(2028, 2, 29)) == (Date{ 2028, 2, 29 }));
    CHECK(CivilFromDays(DaysFromCivil(1899, 12, 31)) == (Date{ 1899, 12, 31 }));
    CHECK_EQ(4, Weekday(DaysFromCivil(2026, 11, 13))); // a Friday
    CHECK_EQ(29, DaysInMonth(2028, 2));
    CHECK_EQ(28, DaysInMonth(2100, 2));
    CHECK_EQ(int64_t{ -1 }, DayOf(-1));
}

TEST(Calendar_TimesAsServicesWriteThem)
{
    CHECK_EQ(WallSeconds(2026, 11, 19, 16), *ParseRfc3339("2026-11-19T17:00:00+01:00"));
    CHECK_EQ(WallSeconds(2026, 11, 19, 16), *ParseRfc3339("2026-11-19T16:00:00.0000000"));
    CHECK_EQ(WallSeconds(2026, 11, 19, 16), *ParseRfc3339("2026-11-19T16:00:00Z"));
    FixedZone plusTwo(7200);
    CHECK_EQ(WallSeconds(2026, 11, 19, 14), *ParseRfc3339("2026-11-19T16:00:00", &plusTwo));
    CHECK(!ParseRfc3339("tomorrow"));
    CHECK_EQ(DaysFromCivil(2026, 11, 27), *ParseIsoDate("2026-11-27"));
    CHECK(FormatUtc(WallSeconds(2026, 1, 2, 3, 4, 5)) == "2026-01-02T03:04:05Z");
}

TEST(Calendar_WindowsKnowsTheZonesByEitherName)
{
    auto iana = NamedZone("Europe/Stockholm");
    auto windows = NamedZone("W. Europe Standard Time");
    CHECK(iana != nullptr);
    CHECK(windows != nullptr);
    for (auto zone : { iana, windows })
    {
        CHECK_EQ(3600, zone->OffsetAt(WallSeconds(2026, 1, 15, 12)));
        CHECK_EQ(7200, zone->OffsetAt(WallSeconds(2026, 7, 15, 12)));
    }
    CHECK(NamedZone("Nowhere/Atlantis") == nullptr);
}

TEST(Calendar_RulesRepeatAsCalendarsWriteThem)
{
    // Weekly on two days, four times.
    auto walls = Walls("FREQ=WEEKLY;BYDAY=MO,WE;COUNT=4", WallSeconds(2026, 11, 2, 9), WallSeconds(2027, 1, 1));
    CHECK_EQ(size_t{ 4 }, walls.size());
    CHECK_EQ(WallSeconds(2026, 11, 4, 9), walls[1]);
    CHECK_EQ(WallSeconds(2026, 11, 11, 9), walls[3]);

    // The last Friday of each month.
    walls = Walls("FREQ=MONTHLY;BYDAY=-1FR;COUNT=3", WallSeconds(2026, 1, 30, 15), WallSeconds(2027, 1, 1));
    CHECK_EQ(size_t{ 3 }, walls.size());
    CHECK_EQ(WallSeconds(2026, 2, 27, 15), walls[1]);
    CHECK_EQ(WallSeconds(2026, 3, 27, 15), walls[2]);

    // The 31st: months without one are passed over.
    walls = Walls("FREQ=MONTHLY;BYMONTHDAY=31;COUNT=4", WallSeconds(2026, 1, 31), WallSeconds(2027, 1, 1));
    CHECK_EQ(WallSeconds(2026, 3, 31), walls[1]);
    CHECK_EQ(WallSeconds(2026, 7, 31), walls[3]);

    // Every other day until a day, that day included.
    walls = Walls("FREQ=DAILY;INTERVAL=2;UNTIL=20261107T090000", WallSeconds(2026, 11, 1, 9), WallSeconds(2027, 1, 1));
    CHECK_EQ(size_t{ 4 }, walls.size());
    CHECK_EQ(WallSeconds(2026, 11, 7, 9), walls.back());

    // The second Sunday of May, every year: stopped at the limit.
    walls = Walls("FREQ=YEARLY;BYMONTH=5;BYDAY=2SU", WallSeconds(2024, 5, 12), WallSeconds(2027, 1, 1));
    CHECK_EQ(size_t{ 3 }, walls.size());
    CHECK_EQ(WallSeconds(2026, 5, 10), walls[2]);

    // The last weekday of the month (BYSETPOS).
    walls = Walls("FREQ=MONTHLY;BYDAY=MO,TU,WE,TH,FR;BYSETPOS=-1;COUNT=2", WallSeconds(2026, 10, 30), WallSeconds(2027, 1, 1));
    CHECK_EQ(WallSeconds(2026, 11, 30), walls[1]);

    CHECK(!ParseRule("FREQ=HOURLY"));
}

TEST(Calendar_ZoneClocksSkipAndRepeat)
{
    auto feed = ParseICalendar(std::string("BEGIN:VCALENDAR\r\n") + StockholmZone +
                                   "BEGIN:VEVENT\r\nUID:x\r\nDTSTART;TZID=Custom/Test:20260329T023000\r\nEND:VEVENT\r\n"
                                   "BEGIN:VEVENT\r\nUID:y\r\nDTSTART;TZID=Custom/Test:20261025T023000\r\nEND:VEVENT\r\n"
                                   "END:VCALENDAR\r\n",
                               WallSeconds(2026, 1, 1), WallSeconds(2027, 1, 1), *Utc());
    CHECK_EQ(size_t{ 2 }, feed.Events.size());
    // 02:30 the night summer time begins is not on the clock: an hour on.
    CHECK_EQ(WallSeconds(2026, 3, 29, 1, 30), feed.Events[0].Start);
    // 02:30 the night it ends comes twice: the first.
    CHECK_EQ(WallSeconds(2026, 10, 25, 0, 30), feed.Events[1].Start);
}

TEST(Calendar_FeedRepeatsOnItsZonesWallAcrossTheChange)
{
    auto feed = ParseICalendar(std::string("BEGIN:VCALENDAR\r\nX-WR-CALNAME:Team\r\n") + StockholmZone +
                                   "BEGIN:VEVENT\r\nUID:weekly\r\n"
                                   "DTSTART;TZID=Custom/Test:20260323T090000\r\n"
                                   "DTEND;TZID=Custom/Test:20260323T100000\r\n"
                                   "RRULE:FREQ=WEEKLY;COUNT=3\r\n"
                                   "SUMMARY:Planning\\, weekly\r\n"
                                   "LOCATION:Room\r\n  1\r\n"
                                   "END:VEVENT\r\nEND:VCALENDAR\r\n",
                               WallSeconds(2026, 3, 1), WallSeconds(2026, 5, 1), *Utc());
    CHECK(feed.Name == L"Team");
    CHECK_EQ(size_t{ 3 }, feed.Events.size());
    // 09:00 in Stockholm: 08:00 UTC in winter, 07:00 once summer time began.
    CHECK_EQ(WallSeconds(2026, 3, 23, 8), feed.Events[0].Start);
    CHECK_EQ(WallSeconds(2026, 3, 30, 7), feed.Events[1].Start);
    CHECK_EQ(WallSeconds(2026, 4, 6, 7), feed.Events[2].Start);
    CHECK_EQ(int64_t{ 3600 }, feed.Events[2].End - feed.Events[2].Start);
    CHECK(feed.Events[0].Title == L"Planning, weekly");
    CHECK(feed.Events[0].Location == L"Room 1"); // folded line joined, its first space gone
    CHECK(feed.Events[0].Key != feed.Events[1].Key);
}

TEST(Calendar_FeedLeavesOutAndMovesOccurrences)
{
    auto feed = ParseICalendar("BEGIN:VCALENDAR\r\n"
                               "BEGIN:VEVENT\r\nUID:standup\r\n"
                               "DTSTART:20261102T080000Z\r\nDTEND:20261102T081500Z\r\n"
                               "RRULE:FREQ=DAILY;BYDAY=MO,TU,WE,TH,FR;UNTIL=20261106T080000Z\r\n"
                               "EXDATE:20261104T080000Z\r\nSUMMARY:Standup\r\nEND:VEVENT\r\n"
                               "BEGIN:VEVENT\r\nUID:standup\r\nRECURRENCE-ID:20261105T080000Z\r\n"
                               "DTSTART:20261105T100000Z\r\nDTEND:20261105T101500Z\r\nSUMMARY:Standup (moved)\r\n"
                               "END:VEVENT\r\n"
                               "BEGIN:VEVENT\r\nUID:gone\r\nSTATUS:CANCELLED\r\nDTSTART:20261103T120000Z\r\nEND:VEVENT\r\n"
                               "END:VCALENDAR\r\n",
                               WallSeconds(2026, 11, 1), WallSeconds(2026, 11, 30), *Utc());
    CHECK_EQ(size_t{ 4 }, feed.Events.size()); // the 2nd, 3rd, the 5th moved, the 6th
    CHECK_EQ(WallSeconds(2026, 11, 3, 8), feed.Events[1].Start);
    CHECK_EQ(WallSeconds(2026, 11, 5, 10), feed.Events[2].Start);
    CHECK(feed.Events[2].Title == L"Standup (moved)");
    CHECK(feed.Events[2].Key == "standup|" + std::to_string(WallSeconds(2026, 11, 5, 8)));
    CHECK_EQ(WallSeconds(2026, 11, 6, 8), feed.Events[3].Start);
}

TEST(Calendar_FeedAllDayEventsAreDates)
{
    auto feed = ParseICalendar("BEGIN:VCALENDAR\r\n"
                               "BEGIN:VEVENT\r\nUID:leap\r\nDTSTART;VALUE=DATE:19800229\r\nRRULE:FREQ=YEARLY\r\n"
                               "SUMMARY:Leap day\r\nTRANSP:TRANSPARENT\r\nEND:VEVENT\r\n"
                               "BEGIN:VEVENT\r\nUID:trip\r\nDTSTART;VALUE=DATE:20261127\r\nDTEND;VALUE=DATE:20261130\r\n"
                               "END:VEVENT\r\n"
                               "END:VCALENDAR\r\n",
                               WallSeconds(2026, 1, 1), WallSeconds(2029, 1, 1), FixedZone(3600));
    CHECK_EQ(size_t{ 2 }, feed.Events.size());
    CHECK(feed.Events[0].AllDay);
    CHECK_EQ(int64_t{ 3 } * Day, feed.Events[0].End - feed.Events[0].Start); // the trip, three days
    CHECK_EQ(DaysFromCivil(2028, 2, 29) * Day, feed.Events[1].Start);       // only leap years have one
    CHECK(feed.Events[1].Free);
}

TEST(Calendar_GraphEventsRead)
{
    auto page = Graph::ParseEvents(R"({"value":[
        {"id":"AAA","subject":"Planning","isAllDay":false,"isCancelled":false,"showAs":"busy",
         "start":{"dateTime":"2026-11-19T16:00:00.0000000","timeZone":"UTC"},
         "end":{"dateTime":"2026-11-19T17:00:00.0000000","timeZone":"UTC"},
         "location":{"displayName":"Room 1"},
         "organizer":{"emailAddress":{"name":"Sam Rivera","address":"sam@contoso.com"}},
         "onlineMeeting":{"joinUrl":"https://teams.example/join"},"responseStatus":{"response":"accepted"}},
        {"id":"BBB","subject":"Holiday","isAllDay":true,"showAs":"free",
         "start":{"dateTime":"2026-12-23T23:00:00.0000000","timeZone":"UTC"},
         "end":{"dateTime":"2026-12-25T23:00:00.0000000","timeZone":"UTC"}},
        {"id":"CCC","subject":"Turned down","start":{"dateTime":"2026-11-20T08:00:00","timeZone":"UTC"},
         "end":{"dateTime":"2026-11-20T09:00:00","timeZone":"UTC"},"responseStatus":{"response":"declined"}}],
        "@odata.nextLink":"https://graph.microsoft.com/v1.0/next"})");
    CHECK(page.Ok);
    CHECK_EQ(size_t{ 2 }, page.Items.size());
    CHECK(page.Next == L"https://graph.microsoft.com/v1.0/next");
    auto const& planning = page.Items[0];
    CHECK_EQ(WallSeconds(2026, 11, 19, 16), planning.Start);
    CHECK(planning.Location == L"Room 1");
    CHECK(planning.Organizer == L"Sam Rivera");
    CHECK(planning.Url == L"https://teams.example/join");
    // All day: the midnights nearest, whatever zone they were given in.
    auto const& holiday = page.Items[1];
    CHECK(holiday.AllDay);
    CHECK_EQ(DaysFromCivil(2026, 12, 24) * Day, holiday.Start);
    CHECK_EQ(DaysFromCivil(2026, 12, 26) * Day, holiday.End);
    CHECK(holiday.Free);
    CHECK(!Graph::ParseEvents(R"({"error":{"code":"InvalidAuthenticationToken"}})").Ok);
}

TEST(Calendar_GoogleCalendarsAndEventsRead)
{
    auto calendars = Google::ParseCalendars(R"({"kind":"calendar#calendarList","items":[
        {"id":"me@gmail.com","summary":"me@gmail.com","primary":true,"backgroundColor":"#9fe1e7"},
        {"id":"sv.swedish#holiday@group.v.calendar.google.com","summary":"Helgdagar","selected":true},
        {"id":"other","summary":"Not ticked"}]})");
    CHECK_EQ(size_t{ 3 }, calendars.Items.size());
    CHECK(calendars.Items[0].Primary && calendars.Items[0].Shown);
    CHECK(calendars.Items[0].Colour == L"#9fe1e7");
    CHECK(calendars.Items[1].Shown);
    CHECK(!calendars.Items[2].Shown);
    auto url = Google::EventsUrl(calendars.Items[1].Id, WallSeconds(2026, 11, 1), WallSeconds(2026, 12, 1));
    CHECK(url.find(L"/calendars/sv.swedish%23holiday%40group.v.calendar.google.com/events?") != std::wstring::npos);
    CHECK(url.find(L"timeMin=2026-11-01T00%3A00%3A00Z") != std::wstring::npos);

    auto events = Google::ParseEvents(R"({"kind":"calendar#events","items":[
        {"id":"g1","status":"confirmed","summary":"Match","start":{"dateTime":"2026-11-21T14:00:00+01:00"},
         "end":{"dateTime":"2026-11-21T16:00:00+01:00"},"hangoutLink":"https://meet.example/abc",
         "organizer":{"email":"club@example.com"}},
        {"id":"g2","status":"cancelled"},
        {"id":"g3","summary":"Trip","start":{"date":"2026-11-27"},"end":{"date":"2026-11-30"},"transparency":"transparent"},
        {"id":"g4","summary":"Said no","start":{"dateTime":"2026-11-22T10:00:00Z"},"end":{"dateTime":"2026-11-22T11:00:00Z"},
         "attendees":[{"email":"me@gmail.com","self":true,"responseStatus":"declined"}]}],
        "nextPageToken":"tok"})");
    CHECK(events.Ok);
    CHECK(events.Next == L"tok");
    CHECK_EQ(size_t{ 2 }, events.Items.size());
    CHECK_EQ(WallSeconds(2026, 11, 21, 13), events.Items[0].Start);
    CHECK(events.Items[0].Url == L"https://meet.example/abc");
    CHECK(events.Items[0].Organizer == L"club@example.com");
    CHECK(events.Items[1].AllDay && events.Items[1].Free);
    CHECK_EQ(int64_t{ 3 } * Day, events.Items[1].End - events.Items[1].Start);
}

TEST(Calendar_ViewsCoverTheirDays)
{
    int64_t wednesday = DaysFromCivil(2026, 11, 11);
    CHECK_EQ(DaysFromCivil(2026, 11, 9), RangeFor(View::Week, wednesday, 0).First); // Monday first
    CHECK_EQ(DaysFromCivil(2026, 11, 8), RangeFor(View::Week, wednesday, 6).First); // Sunday first
    auto month = RangeFor(View::Month, wednesday, 0);
    CHECK_EQ(DaysFromCivil(2026, 10, 26), month.First); // 1 November is a Sunday
    CHECK_EQ(42, month.Days);
    CHECK_EQ(1, RangeFor(View::Day, wednesday, 0).Days);
    CHECK_EQ(DaysFromCivil(2026, 2, 28), Step(View::Month, DaysFromCivil(2026, 1, 31), 1));
    CHECK_EQ(DaysFromCivil(2026, 11, 4), Step(View::Week, wednesday, -1));
}

TEST(Calendar_OverlappingEventsSitSideBySide)
{
    int64_t monday = DaysFromCivil(2026, 11, 9);
    auto at = [&](int hour) { return monday * Day + hour * 3600; };
    std::vector<Event> events{ Timed(at(9), at(11), "a"), Timed(at(10), at(12), "b"), Timed(at(11), at(12), "c"),
                               Timed(at(13), at(14), "d"), Timed(at(22), at(26), "late") };
    auto blocks = LayOutBlocks(events, RangeFor(View::Week, monday, 0), *Utc());
    auto find = [&](size_t index, int day) -> Block
    {
        for (auto const& b : blocks)
            if (b.Index == index && b.Day == day) return b;
        throw Test::Failure{ "no block" };
    };
    CHECK_EQ(0, find(0, 0).Column);
    CHECK_EQ(1, find(1, 0).Column);
    CHECK_EQ(0, find(2, 0).Column); // where a ended
    CHECK_EQ(2, find(2, 0).Columns);
    CHECK_EQ(1, find(3, 0).Columns); // alone
    // Past midnight: a part on each day.
    CHECK_EQ(22 * 60, find(4, 0).StartMinute);
    CHECK_EQ(1440, find(4, 0).EndMinute);
    CHECK_EQ(0, find(4, 1).StartMinute);
    CHECK_EQ(120, find(4, 1).EndMinute);

    // The PC's own wall: 23:30 UTC is the next day an hour east.
    auto east = LayOutBlocks({ Timed(at(23) + 1800, at(24)) }, RangeFor(View::Week, monday, 0), FixedZone(3600));
    CHECK_EQ(size_t{ 1 }, east.size());
    CHECK_EQ(1, east[0].Day);
    CHECK_EQ(30, east[0].StartMinute);
}

TEST(Calendar_AllDayEventsAreBarsInLanes)
{
    int64_t monday = DaysFromCivil(2026, 11, 9);
    std::vector<Event> events{ AllDay(monday, 3, "mon-wed"), AllDay(monday + 1, 1, "tue"), AllDay(monday + 3, 1, "thu"),
                               AllDay(monday - 2, 3, "weekend-mon"), Timed(monday * Day + 3600, (monday + 2) * Day, "long") };
    auto bars = LayOutBars(events, RangeFor(View::Week, monday, 0), *Utc());
    CHECK_EQ(size_t{ 5 }, bars.size());
    auto lane = [&](size_t index)
    {
        for (auto const& b : bars)
            if (b.Index == index) return b;
        throw Test::Failure{ "no bar" };
    };
    CHECK(lane(3).Before);
    CHECK_EQ(0, lane(3).LastDay);
    CHECK_EQ(lane(0).Lane != lane(1).Lane, true);
    CHECK_EQ(0, lane(2).Lane == lane(0).Lane ? 0 : 1); // Thursday fits under Monday-Wednesday's lane
    // A timed event a day or more long is a bar too - to Tuesday, as it
    // ends at Wednesday's midnight.
    CHECK_EQ(1, lane(4).LastDay);

    auto days = DayLists(events, RangeFor(View::Week, monday, 0), *Utc());
    CHECK_EQ(size_t{ 3 }, days[0].size()); // Monday: two all-day bars and the long one
    CHECK(events[days[0][0]].Key == "weekend-mon" || events[days[0][0]].Key == "mon-wed");
    CHECK_EQ(size_t{ 1 }, days[3].size());
}

TEST(Calendar_StoreKeepsCalendarsAndEvents)
{
    Store::MailStore store(L":memory:", false);
    Store::CalendarRecord feed;
    feed.RemoteId = "https://example.com/holidays.ics";
    feed.Name = L"Holidays";
    auto id = store.SaveCalendar(feed);
    store.SetCalendarShown(id, false);
    feed.Name = L"Helgdagar";
    CHECK_EQ(id, store.SaveCalendar(feed)); // the same feed again
    auto saved = store.Calendar(id);
    CHECK(saved && saved->Name == L"Helgdagar");
    CHECK(!saved->Shown); // the user's choice stays

    int64_t monday = DaysFromCivil(2026, 11, 9);
    store.ReplaceEvents(id, { AllDay(monday, 1, "one"), AllDay(monday + 20, 1, "two") }, monday * Day, (monday + 30) * Day);
    CHECK_EQ(size_t{ 0 }, store.Events(monday * Day, (monday + 30) * Day).size()); // hidden
    CHECK_EQ(size_t{ 2 }, store.Events(monday * Day, (monday + 30) * Day, false).size());

    // Fetched again for the first ten days: the one there replaced, the
    // later one kept.
    auto moved = AllDay(monday + 2, 1, "one");
    moved.Title = L"Moved";
    store.ReplaceEvents(id, { moved }, monday * Day, (monday + 10) * Day);
    auto events = store.Events(monday * Day, (monday + 30) * Day, false);
    CHECK_EQ(size_t{ 2 }, events.size());
    CHECK(events[0].Title == L"Moved");
    CHECK_EQ((monday + 2) * Day, events[0].Start);
    CHECK(events[1].Key == "two");

    store.RemoveCalendar(id);
    CHECK_EQ(size_t{ 0 }, store.Events(monday * Day, (monday + 30) * Day, false).size());
}

namespace
{
    Json::Value Sent(std::string const& body)
    {
        auto json = Json::Parse(Json::FromUtf8(body));
        return json ? *json : Json::Value();
    }

    std::wstring Member(Json::Value const& json, wchar_t const* object, wchar_t const* name)
    {
        auto outer = json.Find(object);
        auto inner = outer ? outer->Find(name) : nullptr;
        return inner ? inner->AsString().value_or(L"") : L"";
    }

    std::wstring Field(Json::Value const& json, wchar_t const* name)
    {
        auto member = json.Find(name);
        return member ? member->AsString().value_or(L"") : L"";
    }

    bool Bool(Json::Value const& json, wchar_t const* name)
    {
        auto member = json.Find(name);
        return member && member->AsBool().value_or(false);
    }
}

TEST(Calendar_ServicesSayWhatMayBeWritten)
{
    auto graph = Graph::ParseCalendars(R"({"value":[{"id":"A","name":"Calendar","canEdit":true,"isDefaultCalendar":true},
        {"id":"B","name":"Birthdays","canEdit":false}]})");
    CHECK(graph.Items[0].Writable);
    CHECK(!graph.Items[1].Writable);
    auto google = Google::ParseCalendars(R"({"kind":"calendar#calendarList","items":[
        {"id":"me@gmail.com","accessRole":"owner","primary":true},{"id":"team","accessRole":"writer"},
        {"id":"holidays","accessRole":"reader"},{"id":"busy","accessRole":"freeBusyReader"}]})");
    CHECK(google.Items[0].Writable && google.Items[1].Writable);
    CHECK(!google.Items[2].Writable && !google.Items[3].Writable);

    // Theirs to change: what the user organizes, not an invitation.
    auto events = Google::ParseEvents(R"({"kind":"calendar#events","items":[
        {"id":"mine","start":{"dateTime":"2026-11-21T14:00:00Z"},"end":{"dateTime":"2026-11-21T15:00:00Z"},
         "organizer":{"email":"me@gmail.com","self":true}},
        {"id":"invite","start":{"dateTime":"2026-11-21T16:00:00Z"},"end":{"dateTime":"2026-11-21T17:00:00Z"},
         "organizer":{"email":"boss@example.com"}},
        {"id":"weekly_20261122T090000Z","recurringEventId":"weekly","start":{"dateTime":"2026-11-22T09:00:00Z"},
         "end":{"dateTime":"2026-11-22T10:00:00Z"},"organizer":{"email":"me@gmail.com","self":true}}]})");
    CHECK_EQ(size_t{ 3 }, events.Items.size());
    CHECK(events.Items[0].Own && !events.Items[0].Repeats);
    CHECK(!events.Items[1].Own);
    CHECK(events.Items[2].Own && events.Items[2].Repeats);

    auto outlook = Graph::ParseEvents(R"({"value":[
        {"id":"X","subject":"Mine","isOrganizer":true,"type":"occurrence",
         "start":{"dateTime":"2026-11-19T16:00:00","timeZone":"UTC"},"end":{"dateTime":"2026-11-19T17:00:00","timeZone":"UTC"},
         "bodyPreview":"Cut sh","body":{"contentType":"text","content":"Cut short in the preview, whole here.\r\n"}},
        {"id":"Y","subject":"Theirs","isOrganizer":false,"type":"singleInstance",
         "start":{"dateTime":"2026-11-19T18:00:00","timeZone":"UTC"},"end":{"dateTime":"2026-11-19T19:00:00","timeZone":"UTC"},
         "bodyPreview":"Preview","body":{"contentType":"html","content":"<p>Preview</p>"}}]})");
    CHECK_EQ(size_t{ 2 }, outlook.Items.size());
    CHECK(outlook.Items[0].Own && outlook.Items[0].Repeats);
    CHECK(outlook.Items[0].Notes == L"Cut short in the preview, whole here.");
    CHECK(!outlook.Items[1].Own && !outlook.Items[1].Repeats);
    CHECK(outlook.Items[1].Notes == L"Preview"); // HTML: the preview rather than the markup
    CHECK(Graph::EventsUrl("A", 0, Day).find(L"isOrganizer") != std::wstring::npos);
}

TEST(Calendar_NewEventsWrittenWhole)
{
    Event e = Timed(WallSeconds(2026, 11, 19, 16), WallSeconds(2026, 11, 19, 17) + 1800);
    e.Title = L"Dentist";
    e.Location = L"Storgatan 1";
    e.Notes = L"Bring the card";

    auto graph = Sent(Graph::EventJson(e, nullptr));
    CHECK(Field(graph, L"subject") == L"Dentist");
    CHECK(Member(graph, L"start", L"dateTime") == L"2026-11-19T16:00:00");
    CHECK(Member(graph, L"start", L"timeZone") == L"UTC");
    CHECK(Member(graph, L"end", L"dateTime") == L"2026-11-19T17:30:00");
    CHECK(Member(graph, L"location", L"displayName") == L"Storgatan 1");
    CHECK(Member(graph, L"body", L"contentType") == L"text");
    CHECK(Member(graph, L"body", L"content") == L"Bring the card");
    CHECK(Field(graph, L"showAs") == L"busy");
    CHECK(graph.Find(L"isAllDay") && !Bool(graph, L"isAllDay"));

    auto google = Sent(Google::EventJson(e, nullptr));
    CHECK(Field(google, L"summary") == L"Dentist");
    CHECK(Member(google, L"start", L"dateTime") == L"2026-11-19T16:00:00Z");
    CHECK(google.Find(L"start")->Find(L"date") == nullptr); // nothing to clear in a new one
    CHECK(Field(google, L"description") == L"Bring the card");
    CHECK(Field(google, L"transparency") == L"opaque");

    // All day: dates for Google, midnights for Graph.
    auto trip = AllDay(DaysFromCivil(2026, 12, 24), 3);
    trip.Free = true;
    auto googleTrip = Sent(Google::EventJson(trip, nullptr));
    CHECK(Member(googleTrip, L"start", L"date") == L"2026-12-24");
    CHECK(Member(googleTrip, L"end", L"date") == L"2026-12-27"); // the day after the last
    CHECK(Field(googleTrip, L"transparency") == L"transparent");
    auto graphTrip = Sent(Graph::EventJson(trip, nullptr));
    CHECK(Bool(graphTrip, L"isAllDay"));
    CHECK(Member(graphTrip, L"start", L"dateTime") == L"2026-12-24T00:00:00");
    CHECK(Member(graphTrip, L"end", L"dateTime") == L"2026-12-27T00:00:00");
    CHECK(Field(graphTrip, L"showAs") == L"free");

    CHECK(Graph::NewEventUrl("AA=") == L"https://graph.microsoft.com/v1.0/me/calendars/AA%3D/events");
    CHECK(Google::NewEventUrl("me@gmail.com") == L"https://www.googleapis.com/calendar/v3/calendars/me%40gmail.com/events");
}

TEST(Calendar_ChangesSendOnlyWhatChanged)
{
    Event before = Timed(WallSeconds(2026, 11, 19, 16), WallSeconds(2026, 11, 19, 17), "abc_20261119T160000Z");
    before.Title = L"Planning";
    before.Notes = L"A description Kabelpost shows as text";
    auto after = before;
    after.Title = L"Planning, moved";

    // The title alone: the times, notes and the rest left as the service has them.
    CHECK_EQ(size_t{ 1 }, Sent(Graph::EventJson(after, &before)).Members().size());
    auto titleOnly = Sent(Google::EventJson(after, &before));
    CHECK_EQ(size_t{ 1 }, titleOnly.Members().size());
    CHECK(Field(titleOnly, L"summary") == L"Planning, moved");

    // Made all day: Google's moment cleared, so the date stands alone.
    auto allDay = before;
    allDay.AllDay = true;
    allDay.Start = DaysFromCivil(2026, 11, 19) * Day;
    allDay.End = allDay.Start + Day;
    auto google = Sent(Google::EventJson(allDay, &before));
    CHECK_EQ(size_t{ 2 }, google.Members().size());
    CHECK(Member(google, L"start", L"date") == L"2026-11-19");
    CHECK(google.Find(L"start")->Find(L"dateTime") && google.Find(L"start")->Find(L"dateTime")->IsNull());
    CHECK(Member(google, L"end", L"date") == L"2026-11-20");
    // And back.
    auto timed = Sent(Google::EventJson(before, &allDay));
    CHECK(timed.Find(L"start")->Find(L"date") && timed.Find(L"start")->Find(L"date")->IsNull());
    CHECK(Member(timed, L"start", L"dateTime") == L"2026-11-19T16:00:00Z");
    auto graph = Sent(Graph::EventJson(allDay, &before));
    CHECK_EQ(size_t{ 3 }, graph.Members().size()); // isAllDay, start, end
    CHECK(Bool(graph, L"isAllDay"));

    // One occurrence of a repeating event, by its own id.
    CHECK(Google::EventUrl("me@gmail.com", before.Key) ==
          L"https://www.googleapis.com/calendar/v3/calendars/me%40gmail.com/events/abc_20261119T160000Z");
    CHECK(Graph::EventUrl("AAMk+/=") == L"https://graph.microsoft.com/v1.0/me/events/AAMk%2B%2F%3D");
}

TEST(Calendar_WrittenEventsReadBack)
{
    auto google = Google::ParseEvent(R"({"kind":"calendar#event","id":"new1","status":"confirmed","summary":"Dentist",
        "start":{"dateTime":"2026-11-19T17:00:00+01:00","timeZone":"UTC"},"end":{"dateTime":"2026-11-19T18:30:00+01:00"},
        "organizer":{"email":"me@gmail.com","self":true},"htmlLink":"https://www.google.com/calendar/event?eid=x"})");
    CHECK(google.has_value());
    CHECK(google->Key == "new1");
    CHECK_EQ(WallSeconds(2026, 11, 19, 16), google->Start);
    CHECK(google->Own);
    auto graph = Graph::ParseEvent(R"({"id":"AAMk","subject":"Dentist","isOrganizer":true,"type":"singleInstance",
        "start":{"dateTime":"2026-11-19T16:00:00.0000000","timeZone":"UTC"},
        "end":{"dateTime":"2026-11-19T17:30:00.0000000","timeZone":"UTC"}})");
    CHECK(graph.has_value() && graph->Key == "AAMk" && graph->Own);
    CHECK(!Graph::ParseEvent("not json").has_value());
    CHECK(!Google::ParseEvent(R"(["an array"])").has_value());

    // Between the processes, as it was.
    auto e = *google;
    e.Notes = L"Two\nlines, \"quoted\" - åäö";
    e.Repeats = true;
    e.Free = true;
    auto back = EventFromJson(*Json::Parse(Json::WriteCompact(EventToJson(e))));
    CHECK(back == e);
}

TEST(Calendar_StoreKeepsWhatWasWritten)
{
    Store::MailStore store(L":memory:", false);
    Store::CalendarRecord calendar;
    calendar.RemoteId = "https://example.com/team.ics";
    calendar.Writable = true;
    auto id = store.SaveCalendar(calendar);
    CHECK(store.Calendar(id)->Writable);
    calendar.Writable = false; // the service says otherwise now
    store.SaveCalendar(calendar);
    CHECK(!store.Calendar(id)->Writable);

    int64_t monday = DaysFromCivil(2026, 11, 9);
    auto first = Timed(monday * Day + 9 * 3600, monday * Day + 10 * 3600, "one");
    first.Own = true;
    first.Repeats = true;
    store.ReplaceEvents(id, { first, Timed(monday * Day + 12 * 3600, monday * Day + 13 * 3600, "two") }, monday * Day,
                        (monday + 7) * Day);
    auto events = store.Events(monday * Day, (monday + 7) * Day, false);
    CHECK_EQ(size_t{ 2 }, events.size());
    CHECK(events[0].Own && events[0].Repeats);
    CHECK(!events[1].Own);

    // Changed: in place of the one with its key.
    auto moved = first;
    moved.Start += 3600;
    moved.End += 3600;
    moved.Title = L"Moved";
    store.SaveEvent(id, "one", moved);
    // New: added.
    store.SaveEvent(id, "", Timed(monday * Day + 15 * 3600, monday * Day + 16 * 3600, "three"));
    events = store.Events(monday * Day, (monday + 7) * Day, false);
    CHECK_EQ(size_t{ 3 }, events.size());
    CHECK(events[0].Title == L"Moved");
    CHECK_EQ(monday * Day + 10 * 3600, events[0].Start);
    CHECK(events[2].Key == "three");

    store.RemoveEvent(id, "two");
    store.RemoveEvent(id, ""); // no key: nothing
    events = store.Events(monday * Day, (monday + 7) * Day, false);
    CHECK_EQ(size_t{ 2 }, events.size());
    CHECK(events[0].Key == "one" && events[1].Key == "three");
}

TEST(Calendar_EditorTimesOnTheWall)
{
    FixedZone stockholm(3600);
    int64_t thursday = DaysFromCivil(2026, 11, 19);

    // Timed: the wall's day and minute, there and back.
    auto e = Timed(WallSeconds(2026, 11, 19, 15), WallSeconds(2026, 11, 19, 16, 30)); // 16:00-17:30 in Stockholm
    auto times = TimesOf(e, stockholm);
    CHECK_EQ(thursday, times.StartDay);
    CHECK_EQ(16 * 60, times.StartMinute);
    CHECK_EQ(thursday, times.EndDay);
    CHECK_EQ(17 * 60 + 30, times.EndMinute);
    CHECK(!times.AllDay);
    Event back;
    SetTimes(back, times, stockholm);
    CHECK_EQ(e.Start, back.Start);
    CHECK_EQ(e.End, back.End);

    // To midnight: ends on the next day's 00:00, not the day's 24:00.
    auto late = Timed(WallSeconds(2026, 11, 19, 21), WallSeconds(2026, 11, 19, 23));
    CHECK_EQ(thursday + 1, TimesOf(late, stockholm).EndDay);
    CHECK_EQ(0, TimesOf(late, stockholm).EndMinute);

    // All day: the first and last days, the end the midnight after.
    auto trip = AllDay(thursday, 3);
    times = TimesOf(trip, stockholm);
    CHECK(times.AllDay);
    CHECK_EQ(thursday, times.StartDay);
    CHECK_EQ(thursday + 2, times.EndDay);
    SetTimes(back, times, stockholm);
    CHECK(back.AllDay);
    CHECK_EQ(trip.Start, back.Start);
    CHECK_EQ(trip.End, back.End);

    // Made timed, and an end put before the start: the start.
    times.AllDay = false;
    times.EndDay = thursday - 1;
    SetTimes(back, times, stockholm);
    CHECK(!back.AllDay);
    CHECK_EQ(WallSeconds(2026, 11, 19, 8), back.Start); // nine in Stockholm
    CHECK_EQ(back.Start, back.End);

    // New: the next whole hour today, nine on another day; an hour long.
    auto now = WallSeconds(2026, 11, 19, 13, 20); // 14:20 in Stockholm
    auto fresh = NewTimes(thursday, now, stockholm);
    CHECK_EQ(thursday, fresh.StartDay);
    CHECK_EQ(15 * 60, fresh.StartMinute);
    CHECK_EQ(16 * 60, fresh.EndMinute);
    fresh = NewTimes(thursday + 1, now, stockholm);
    CHECK_EQ(9 * 60, fresh.StartMinute);
    auto lateNow = WallSeconds(2026, 11, 19, 22, 10); // 23:10 in Stockholm
    fresh = NewTimes(thursday, lateNow, stockholm);
    CHECK_EQ(thursday + 1, fresh.StartDay); // midnight
    CHECK_EQ(0, fresh.StartMinute);
    CHECK_EQ(60, fresh.EndMinute);
}

TEST(Calendar_HoursFavourTheDay)
{
    HourScale scale;
    scale.DayHour = 60;
    scale.NightHour = 20;
    CHECK_EQ(0.0, scale.Y(0));
    CHECK_EQ(7 * 20.0, scale.Y(7 * 60));          // the night before seven, low
    CHECK_EQ(7 * 20.0 + 90.0, scale.Y(8 * 60 + 30)); // the day's hours at full height
    CHECK_EQ(7 * 20.0 + 13 * 60.0, scale.Y(20 * 60));
    CHECK_EQ(7 * 20.0 + 13 * 60.0 + 4 * 20.0, scale.Height());
    CHECK_EQ(scale.Height(), scale.Y(25 * 60));
    // And back: the minute at a height.
    for (int minute : { 0, 3 * 60, 7 * 60, 8 * 60 + 30, 19 * 60 + 59, 22 * 60 })
        CHECK_EQ(minute, scale.MinuteAt(scale.Y(minute) + 0.01));
    CHECK_EQ(0, scale.MinuteAt(-5));
    CHECK_EQ(24 * 60 - 1, scale.MinuteAt(scale.Height() + 5));

    // Seven to eight fills the room; never under the least.
    auto fitted = HourScale::Fitting(13 * 70);
    CHECK_EQ(70.0, fitted.DayHour);
    CHECK_EQ(31.0, fitted.NightHour);
    CHECK_EQ(40.0, HourScale::Fitting(100).DayHour);
    CHECK_EQ(20.0, HourScale::Fitting(100).NightHour);
}

TEST(Calendar_EventsSearched)
{
    Event e;
    e.Title = L"Dance class";
    e.Location = L"Café studio";
    e.Notes = L"Bring shoes";
    CHECK(Matches(e, L"dance"));
    CHECK(Matches(e, L"  CLASS  shoes "));   // every word, anywhere, any case
    CHECK(Matches(e, L"cafe"));              // accents aside
    CHECK(Matches(e, L"family", L"Family")); // the calendar's name
    CHECK(!Matches(e, L"dance football"));
    CHECK(!Matches(e, L"   "));
}

TEST(Calendar_InvitationsDeclined)
{
    // Graph: its own action, the organizer told.
    CHECK(Graph::DeclineUrl("AAMk=").ends_with(L"/me/events/AAMk%3D/decline"));
    CHECK_EQ(std::string("{\"sendResponse\":true}"), Graph::DeclineJson());

    // Google: the guests as they were, the user declined.
    CHECK(Google::DeclineUrl("primary", "ev1").ends_with(L"/calendars/primary/events/ev1?sendUpdates=all"));
    auto body = Google::DeclineJson(R"({"id":"ev1","attendees":[
        {"email":"organizer@example.com","organizer":true,"responseStatus":"accepted"},
        {"email":"me@example.com","self":true,"responseStatus":"needsAction"},
        {"email":"other@example.com","responseStatus":"tentative","optional":true}]})");
    CHECK(body.has_value());
    auto json = Json::Parse(Json::FromUtf8(*body));
    CHECK(json.has_value());
    auto const& guests = json->Find(L"attendees")->Items();
    CHECK_EQ(size_t(3), guests.size());
    CHECK(guests[0].Find(L"responseStatus")->AsString() == std::wstring(L"accepted"));
    CHECK(guests[1].Find(L"responseStatus")->AsString() == std::wstring(L"declined"));
    CHECK(guests[2].Find(L"responseStatus")->AsString() == std::wstring(L"tentative"));
    CHECK(guests[2].Find(L"optional") != nullptr);
    CHECK_EQ(size_t(1), json->Members().size()); // nothing else sent

    // Not a guest, or no guests: nothing to decline.
    CHECK(!Google::DeclineJson(R"({"attendees":[{"email":"a@example.com"}]})"));
    CHECK(!Google::DeclineJson(R"({"id":"ev2"})"));
}
