#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "Calendar/Event.h"
#include "Json.h"

/// The calendars of a Microsoft account (Microsoft Graph) and of a Google
/// account (the Google Calendar API): the addresses to ask, what comes back
/// read into events, and an event written back. Both expand repeating events
/// themselves. The asking is the app's (Native::Net); what is here is tested
/// headless.
///
/// Writing: the editor changes an event's title, times, location, notes and
/// whether it shows as free. A change sends only those of them that changed
/// (a PATCH), so what Kabelpost does not show - attendees, a formatted
/// description, reminders - stays as the service had it. A repeating event's
/// occurrence is changed or deleted alone, by its own id.
namespace Kabelpost::Core::Calendar
{
    /// One of an account's calendars, as its service lists it.
    struct RemoteCalendar
    {
        std::string Id;
        std::wstring Name;
        /// "#rrggbb", or empty for none of its own.
        std::wstring Colour;
        /// The account's own calendar, as opposed to one it subscribes to.
        bool Primary{ false };
        /// Whether the service shows it (a Google calendar unticked there).
        bool Shown{ true };
        /// The user may add events to it and change them.
        bool Writable{ false };
    };

    /// A page of what was asked for, and where the next one is - empty
    /// when this was the last.
    template <typename T>
    struct Page
    {
        std::vector<T> Items;
        std::wstring Next;
        bool Ok{ true };
    };

    /// "2026-11-19T17:00:00Z".
    std::string FormatUtc(int64_t utc);

    /// An event as the page hands it to the host to write (Link's
    /// saveEvent), and back.
    Json::Value EventToJson(Event const& event);
    Event EventFromJson(Json::Value const& json);

    namespace Graph
    {
        /// Calendars.ReadWrite: the scope a token needs, to read and write.
        inline constexpr char Scope[] = "https://graph.microsoft.com/Calendars.ReadWrite";
        /// Asked with the events, so that their notes come whole, as text,
        /// rather than as HTML or the first 255 characters.
        inline constexpr wchar_t TextBodies[] = L"Prefer: outlook.body-content-type=\"text\"\r\n";

        std::wstring CalendarsUrl();
        Page<RemoteCalendar> ParseCalendars(std::string_view json);
        /// One calendar's events between from and to, repeats expanded.
        std::wstring EventsUrl(std::string const& calendarId, int64_t from, int64_t to);
        /// The next page is a whole address ("@odata.nextLink").
        Page<Event> ParseEvents(std::string_view json);

        /// POSTed to, for a new event in the calendar.
        std::wstring NewEventUrl(std::string const& calendarId);
        /// PATCHed or DELETEd: one event, or one occurrence of a repeating one.
        std::wstring EventUrl(std::string const& eventId);
        /// The body to send: all of after's fields for a new event, only
        /// those that differ from before's for a change.
        std::string EventJson(Event const& after, Event const* before);
        /// The event as the service answers a POST or PATCH.
        std::optional<Event> ParseEvent(std::string_view json);

        /// POSTed to, to turn down an invitation (or one occurrence of a
        /// repeating one): the organizer is told.
        std::wstring DeclineUrl(std::string const& eventId);
        std::string DeclineJson();
    }

    namespace Google
    {
        /// calendar.events: the scope a token needs for the events, to read
        /// and write; the list of calendars takes calendar.calendarlist.readonly.
        inline constexpr char Scope[] = "https://www.googleapis.com/auth/calendar.events";

        std::wstring CalendarsUrl(std::wstring const& pageToken = {});
        Page<RemoteCalendar> ParseCalendars(std::string_view json);
        std::wstring EventsUrl(std::string const& calendarId, int64_t from, int64_t to, std::wstring const& pageToken = {});
        /// The next page is a token for EventsUrl.
        Page<Event> ParseEvents(std::string_view json);

        /// POSTed to, for a new event in the calendar.
        std::wstring NewEventUrl(std::string const& calendarId);
        /// PATCHed or DELETEd: one event, or one occurrence of a repeating one.
        std::wstring EventUrl(std::string const& calendarId, std::string const& eventId);
        /// As Graph's.
        std::string EventJson(Event const& after, Event const* before);
        std::optional<Event> ParseEvent(std::string_view json);

        /// An invitation turned down: the event is fetched (EventUrl), and
        /// PATCHed to DeclineUrl with its guests as they were but the user
        /// declined - Google takes the guests whole. Nothing when the user
        /// is not among them.
        std::wstring DeclineUrl(std::string const& calendarId, std::string const& eventId);
        std::optional<std::string> DeclineJson(std::string_view event);
    }
}
