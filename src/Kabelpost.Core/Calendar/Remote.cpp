#include "pch.h"
#include "Calendar/Remote.h"
#include "Calendar/Time.h"
#include "Json.h"

namespace Kabelpost::Core::Calendar
{
    namespace
    {
        constexpr int64_t Day = 86400;

        std::wstring Str(Json::Value const* object, std::wstring_view name)
        {
            if (!object) return {};
            auto member = object->Find(name);
            if (!member) return {};
            return member->AsString().value_or(L"");
        }

        bool Flag(Json::Value const* object, std::wstring_view name)
        {
            if (!object) return false;
            auto member = object->Find(name);
            return member && member->AsBool().value_or(false);
        }

        std::optional<Json::Value> ParseJson(std::string_view json)
        {
            return Json::Parse(Json::FromUtf8(json));
        }

        std::wstring Encode(std::string_view text)
        {
            std::wstring out;
            static constexpr char hex[] = "0123456789ABCDEF";
            for (unsigned char c : text)
            {
                if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                    c == '.' || c == '~')
                    out += static_cast<wchar_t>(c);
                else
                {
                    out += L'%';
                    out += static_cast<wchar_t>(hex[c >> 4]);
                    out += static_cast<wchar_t>(hex[c & 15]);
                }
            }
            return out;
        }

        std::wstring Wide(std::string const& text)
        {
            return Json::FromUtf8(text);
        }

        /// The midnight nearest a moment, as an all-day event's day: Graph
        /// gives an all-day event's dates as midnights in the zone it is
        /// asked for, so in UTC they may sit hours either side.
        int64_t NearestMidnight(int64_t utc)
        {
            return DayOf(utc + Day / 2) * Day;
        }

        /// "2026-11-19": an all-day event's day, as Google writes dates.
        std::wstring DateOf(int64_t utc)
        {
            auto date = CivilFromDays(DayOf(utc));
            wchar_t text[16];
            swprintf(text, std::size(text), L"%04d-%02d-%02d", date.Year, date.Month, date.Day);
            return text;
        }

        bool TimesDiffer(Event const& after, Event const* before)
        {
            return !before || after.Start != before->Start || after.End != before->End || after.AllDay != before->AllDay;
        }

        std::wstring TrimEnd(std::wstring text)
        {
            while (!text.empty() && iswspace(text.back())) text.pop_back();
            return text;
        }

        std::optional<Event> ReadOne(std::string_view json, std::optional<Event> (*read)(Json::Value const&))
        {
            auto root = ParseJson(json);
            if (!root || root->GetKind() != Json::Value::Kind::Object) return std::nullopt;
            return read(*root);
        }
    }

    std::string FormatUtc(int64_t utc)
    {
        auto date = CivilFromDays(DayOf(utc));
        int64_t rest = utc - DayOf(utc) * Day;
        char text[32];
        snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02dZ", date.Year, date.Month, date.Day,
                 static_cast<int>(rest / 3600), static_cast<int>(rest / 60 % 60), static_cast<int>(rest % 60));
        return text;
    }

    Json::Value EventToJson(Event const& e)
    {
        auto json = Json::Value::MakeObject();
        json.Set(L"key", Json::FromUtf8(e.Key));
        json.Set(L"start", static_cast<double>(e.Start));
        json.Set(L"end", static_cast<double>(e.End));
        json.Set(L"allDay", e.AllDay);
        json.Set(L"title", e.Title);
        json.Set(L"location", e.Location);
        json.Set(L"notes", e.Notes);
        json.Set(L"organizer", e.Organizer);
        json.Set(L"url", e.Url);
        json.Set(L"tentative", e.Tentative);
        json.Set(L"free", e.Free);
        json.Set(L"own", e.Own);
        json.Set(L"repeats", e.Repeats);
        return json;
    }

    Event EventFromJson(Json::Value const& json)
    {
        auto number = [&](wchar_t const* name)
        {
            auto member = json.Find(name);
            return member ? static_cast<int64_t>(member->AsNumber().value_or(0)) : 0;
        };
        Event e;
        e.Key = Json::ToUtf8(Str(&json, L"key"));
        e.Start = number(L"start");
        e.End = number(L"end");
        e.AllDay = Flag(&json, L"allDay");
        e.Title = Str(&json, L"title");
        e.Location = Str(&json, L"location");
        e.Notes = Str(&json, L"notes");
        e.Organizer = Str(&json, L"organizer");
        e.Url = Str(&json, L"url");
        e.Tentative = Flag(&json, L"tentative");
        e.Free = Flag(&json, L"free");
        e.Own = Flag(&json, L"own");
        e.Repeats = Flag(&json, L"repeats");
        return e;
    }

    // ---------------------------------------------------------------- Graph

    namespace Graph
    {
        namespace
        {
            /// One of the events Graph lists, or answers a write with;
            /// nothing for one that is not on the user's calendar.
            std::optional<Event> ReadEvent(Json::Value const& item)
            {
                if (Flag(&item, L"isCancelled")) return std::nullopt;
                // Turned down: not on the user's calendar any more.
                if (Str(item.Find(L"responseStatus"), L"response") == L"declined") return std::nullopt;
                // Times come in UTC unless asked otherwise.
                auto start = ParseRfc3339(Json::ToUtf8(Str(item.Find(L"start"), L"dateTime")), Utc().get());
                auto end = ParseRfc3339(Json::ToUtf8(Str(item.Find(L"end"), L"dateTime")), Utc().get());
                if (!start || !end) return std::nullopt;
                Event event;
                event.Key = Json::ToUtf8(Str(&item, L"id"));
                event.AllDay = Flag(&item, L"isAllDay");
                event.Start = event.AllDay ? NearestMidnight(*start) : *start;
                event.End = event.AllDay ? std::max(event.Start + Day, NearestMidnight(*end)) : std::max(*start, *end);
                event.Title = Str(&item, L"subject");
                event.Location = Str(item.Find(L"location"), L"displayName");
                // The whole body when it came as text (asked for with
                // TextBodies); otherwise the preview, its first 255 characters.
                auto body = item.Find(L"body");
                if (body && Str(body, L"contentType") == L"text")
                    event.Notes = TrimEnd(Str(body, L"content"));
                else
                    event.Notes = Str(&item, L"bodyPreview");
                if (auto organizer = item.Find(L"organizer"))
                {
                    auto address = organizer->Find(L"emailAddress");
                    event.Organizer = Str(address, L"name");
                    if (event.Organizer.empty()) event.Organizer = Str(address, L"address");
                }
                event.Url = Str(item.Find(L"onlineMeeting"), L"joinUrl");
                if (event.Url.empty()) event.Url = Str(&item, L"webLink");
                auto showAs = Str(&item, L"showAs");
                event.Free = showAs == L"free";
                event.Tentative = showAs == L"tentative";
                event.Own = Flag(&item, L"isOrganizer");
                auto type = Str(&item, L"type");
                event.Repeats = type == L"occurrence" || type == L"exception";
                return event;
            }

            /// A moment as Graph takes it: a wall time and its zone - UTC.
            Json::Value Moment(int64_t utc)
            {
                auto text = Wide(FormatUtc(utc));
                text.pop_back(); // the Z: the zone is said apart
                auto moment = Json::Value::MakeObject();
                moment.Set(L"dateTime", text);
                moment.Set(L"timeZone", L"UTC");
                return moment;
            }
        }

        std::wstring CalendarsUrl()
        {
            return L"https://graph.microsoft.com/v1.0/me/calendars?$select=id,name,hexColor,isDefaultCalendar,canEdit&$top=100";
        }

        Page<RemoteCalendar> ParseCalendars(std::string_view json)
        {
            Page<RemoteCalendar> page;
            auto root = ParseJson(json);
            auto value = root ? root->Find(L"value") : nullptr;
            if (!value)
            {
                page.Ok = false;
                return page;
            }
            for (auto const& item : value->Items())
            {
                RemoteCalendar calendar;
                calendar.Id = Json::ToUtf8(Str(&item, L"id"));
                if (calendar.Id.empty()) continue;
                calendar.Name = Str(&item, L"name");
                calendar.Colour = Str(&item, L"hexColor");
                calendar.Primary = Flag(&item, L"isDefaultCalendar");
                calendar.Writable = Flag(&item, L"canEdit");
                page.Items.push_back(std::move(calendar));
            }
            page.Next = Str(&*root, L"@odata.nextLink");
            return page;
        }

        std::wstring EventsUrl(std::string const& calendarId, int64_t from, int64_t to)
        {
            return L"https://graph.microsoft.com/v1.0/me/calendars/" + Encode(calendarId) +
                   L"/calendarView?startDateTime=" + Wide(FormatUtc(from)) + L"&endDateTime=" + Wide(FormatUtc(to)) +
                   L"&$top=250&$select=id,subject,start,end,isAllDay,location,body,bodyPreview,organizer,onlineMeeting,"
                   L"webLink,showAs,isCancelled,responseStatus,isOrganizer,type";
        }

        Page<Event> ParseEvents(std::string_view json)
        {
            Page<Event> page;
            auto root = ParseJson(json);
            auto value = root ? root->Find(L"value") : nullptr;
            if (!value)
            {
                page.Ok = false;
                return page;
            }
            for (auto const& item : value->Items())
                if (auto event = ReadEvent(item)) page.Items.push_back(std::move(*event));
            page.Next = Str(&*root, L"@odata.nextLink");
            return page;
        }

        std::wstring NewEventUrl(std::string const& calendarId)
        {
            return L"https://graph.microsoft.com/v1.0/me/calendars/" + Encode(calendarId) + L"/events";
        }

        std::wstring EventUrl(std::string const& eventId)
        {
            return L"https://graph.microsoft.com/v1.0/me/events/" + Encode(eventId);
        }

        std::wstring DeclineUrl(std::string const& eventId)
        {
            return EventUrl(eventId) + L"/decline";
        }

        std::string DeclineJson()
        {
            return "{\"sendResponse\":true}";
        }

        std::string EventJson(Event const& after, Event const* before)
        {
            auto body = Json::Value::MakeObject();
            if (!before || after.Title != before->Title) body.Set(L"subject", after.Title);
            if (TimesDiffer(after, before))
            {
                // All day: midnights, in the zone said with them.
                body.Set(L"isAllDay", after.AllDay);
                body.Set(L"start", Moment(after.Start));
                body.Set(L"end", Moment(after.End));
            }
            if (!before || after.Location != before->Location)
            {
                auto location = Json::Value::MakeObject();
                location.Set(L"displayName", after.Location);
                body.Set(L"location", location);
            }
            if (!before || after.Notes != before->Notes)
            {
                auto notes = Json::Value::MakeObject();
                notes.Set(L"contentType", L"text");
                notes.Set(L"content", after.Notes);
                body.Set(L"body", notes);
            }
            if (!before || after.Free != before->Free) body.Set(L"showAs", after.Free ? L"free" : L"busy");
            return Json::ToUtf8(Json::WriteCompact(body));
        }

        std::optional<Event> ParseEvent(std::string_view json)
        {
            return ReadOne(json, ReadEvent);
        }
    }

    // --------------------------------------------------------------- Google

    namespace Google
    {
        namespace
        {
            /// One of the events Google lists, or answers a write with;
            /// nothing for one that is not on the user's calendar.
            std::optional<Event> ReadEvent(Json::Value const& item)
            {
                if (Str(&item, L"status") == L"cancelled") return std::nullopt;
                bool declined = false;
                if (auto attendees = item.Find(L"attendees"))
                    for (auto const& attendee : attendees->Items())
                        if (Flag(&attendee, L"self") && Str(&attendee, L"responseStatus") == L"declined") declined = true;
                if (declined) return std::nullopt;

                Event event;
                event.Key = Json::ToUtf8(Str(&item, L"id"));
                auto start = item.Find(L"start");
                auto end = item.Find(L"end");
                auto startDate = ParseIsoDate(Json::ToUtf8(Str(start, L"date")));
                if (startDate)
                {
                    // An all-day event: dates, the end the day after.
                    auto endDate = ParseIsoDate(Json::ToUtf8(Str(end, L"date")));
                    event.AllDay = true;
                    event.Start = *startDate * Day;
                    event.End = std::max(event.Start + Day, endDate ? *endDate * Day : 0);
                }
                else
                {
                    auto s = ParseRfc3339(Json::ToUtf8(Str(start, L"dateTime")));
                    auto e = ParseRfc3339(Json::ToUtf8(Str(end, L"dateTime")));
                    if (!s) return std::nullopt;
                    event.Start = *s;
                    event.End = e ? std::max(*s, *e) : *s;
                }
                event.Title = Str(&item, L"summary");
                event.Location = Str(&item, L"location");
                event.Notes = Str(&item, L"description");
                auto organizer = item.Find(L"organizer");
                if (organizer)
                {
                    event.Organizer = Str(organizer, L"displayName");
                    if (event.Organizer.empty()) event.Organizer = Str(organizer, L"email");
                }
                event.Url = Str(&item, L"hangoutLink");
                if (event.Url.empty())
                    if (auto conference = item.Find(L"conferenceData"))
                        if (auto points = conference->Find(L"entryPoints"))
                            for (auto const& point : points->Items())
                                if (Str(&point, L"entryPointType") == L"video" && event.Url.empty())
                                    event.Url = Str(&point, L"uri");
                if (event.Url.empty()) event.Url = Str(&item, L"htmlLink");
                event.Free = Str(&item, L"transparency") == L"transparent";
                event.Tentative = Str(&item, L"status") == L"tentative";
                // The organizer is the calendar it is on: an event of the
                // user's own, not an invitation.
                event.Own = !organizer || Flag(organizer, L"self");
                event.Repeats = !Str(&item, L"recurringEventId").empty();
                return event;
            }

            /// When an event starts or ends, as Google takes it: a date all
            /// day, a moment otherwise - and, changing one that was the
            /// other kind, the other set to nothing.
            Json::Value When(int64_t utc, bool allDay, bool clearOther)
            {
                auto when = Json::Value::MakeObject();
                if (allDay)
                {
                    when.Set(L"date", DateOf(utc));
                    if (clearOther) when.Set(L"dateTime", Json::Value());
                }
                else
                {
                    when.Set(L"dateTime", Wide(FormatUtc(utc)));
                    if (clearOther) when.Set(L"date", Json::Value());
                }
                return when;
            }
        }

        std::wstring CalendarsUrl(std::wstring const& pageToken)
        {
            std::wstring url = L"https://www.googleapis.com/calendar/v3/users/me/calendarList?maxResults=250";
            if (!pageToken.empty()) url += L"&pageToken=" + Encode(Json::ToUtf8(pageToken));
            return url;
        }

        Page<RemoteCalendar> ParseCalendars(std::string_view json)
        {
            Page<RemoteCalendar> page;
            auto root = ParseJson(json);
            auto items = root ? root->Find(L"items") : nullptr;
            if (!root || (!items && !root->Find(L"kind")))
            {
                page.Ok = false;
                return page;
            }
            if (items)
                for (auto const& item : items->Items())
                {
                    RemoteCalendar calendar;
                    calendar.Id = Json::ToUtf8(Str(&item, L"id"));
                    if (calendar.Id.empty() || Flag(&item, L"deleted")) continue;
                    calendar.Name = Str(&item, L"summaryOverride");
                    if (calendar.Name.empty()) calendar.Name = Str(&item, L"summary");
                    calendar.Colour = Str(&item, L"backgroundColor");
                    calendar.Primary = Flag(&item, L"primary");
                    calendar.Shown = !Flag(&item, L"hidden") && (calendar.Primary || Flag(&item, L"selected"));
                    auto role = Str(&item, L"accessRole");
                    calendar.Writable = role == L"owner" || role == L"writer";
                    page.Items.push_back(std::move(calendar));
                }
            page.Next = Str(&*root, L"nextPageToken");
            return page;
        }

        std::wstring EventsUrl(std::string const& calendarId, int64_t from, int64_t to, std::wstring const& pageToken)
        {
            std::wstring url = L"https://www.googleapis.com/calendar/v3/calendars/" + Encode(calendarId) +
                               L"/events?singleEvents=true&orderBy=startTime&maxResults=2500&timeMin=" +
                               Encode(FormatUtc(from)) + L"&timeMax=" + Encode(FormatUtc(to));
            if (!pageToken.empty()) url += L"&pageToken=" + Encode(Json::ToUtf8(pageToken));
            return url;
        }

        Page<Event> ParseEvents(std::string_view json)
        {
            Page<Event> page;
            auto root = ParseJson(json);
            auto items = root ? root->Find(L"items") : nullptr;
            if (!root || (!items && !root->Find(L"kind")))
            {
                page.Ok = false;
                return page;
            }
            if (items)
                for (auto const& item : items->Items())
                    if (auto event = ReadEvent(item)) page.Items.push_back(std::move(*event));
            page.Next = Str(&*root, L"nextPageToken");
            return page;
        }

        std::wstring NewEventUrl(std::string const& calendarId)
        {
            return L"https://www.googleapis.com/calendar/v3/calendars/" + Encode(calendarId) + L"/events";
        }

        std::wstring EventUrl(std::string const& calendarId, std::string const& eventId)
        {
            return L"https://www.googleapis.com/calendar/v3/calendars/" + Encode(calendarId) + L"/events/" + Encode(eventId);
        }

        std::wstring DeclineUrl(std::string const& calendarId, std::string const& eventId)
        {
            // The organizer told, as Google's own Decline does.
            return EventUrl(calendarId, eventId) + L"?sendUpdates=all";
        }

        std::optional<std::string> DeclineJson(std::string_view event)
        {
            auto json = Json::Parse(Json::FromUtf8(event));
            auto attendees = json ? json->Find(L"attendees") : nullptr;
            if (!attendees) return std::nullopt;
            auto guests = Json::Value::MakeArray();
            bool self = false;
            for (auto const& attendee : attendees->Items())
            {
                auto guest = attendee;
                if (Flag(&attendee, L"self"))
                {
                    guest.Set(L"responseStatus", std::wstring(L"declined"));
                    self = true;
                }
                guests.Append(std::move(guest));
            }
            if (!self) return std::nullopt;
            auto body = Json::Value::MakeObject();
            body.Set(L"attendees", std::move(guests));
            return Json::ToUtf8(Json::WriteCompact(body));
        }

        std::string EventJson(Event const& after, Event const* before)
        {
            auto body = Json::Value::MakeObject();
            if (!before || after.Title != before->Title) body.Set(L"summary", after.Title);
            if (TimesDiffer(after, before))
            {
                bool clear = before && before->AllDay != after.AllDay;
                body.Set(L"start", When(after.Start, after.AllDay, clear));
                body.Set(L"end", When(after.End, after.AllDay, clear));
            }
            if (!before || after.Location != before->Location) body.Set(L"location", after.Location);
            if (!before || after.Notes != before->Notes) body.Set(L"description", after.Notes);
            if (!before || after.Free != before->Free) body.Set(L"transparency", after.Free ? L"transparent" : L"opaque");
            return Json::ToUtf8(Json::WriteCompact(body));
        }

        std::optional<Event> ParseEvent(std::string_view json)
        {
            return ReadOne(json, ReadEvent);
        }
    }
}
