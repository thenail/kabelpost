#include "pch.h"
#include "Mail/CalendarService.h"
#include "Calendar/ICalendar.h"
#include "Calendar/Remote.h"
#include "Calendar/Time.h"
#include "Json.h"
#include "Native/BrowserSignIn.h"
#include "Native/Credentials.h"
#include "Native/Net.h"
#include "Store/MailStore.h"
#include "Trace.h"

using namespace std::chrono_literals;

namespace Kabelpost::Mail
{
    namespace
    {
        constexpr auto Interval = 15min;
        constexpr int64_t Day = 86400;
        /// How far back and ahead the calendar is kept.
        constexpr int64_t DaysBack = 62;
        constexpr int64_t DaysAhead = 400;

        namespace Cal = Core::Calendar;

        struct Fetched
        {
            std::optional<std::string> Body;
            /// What went wrong - CalendarService::NeedsAccess when the
            /// service would not let the token in.
            std::wstring Problem;
        };

        /// The error code a refusal gives - Google's "reason", Graph's
        /// "code" - for the log: never the body itself.
        std::wstring ErrorCode(std::string const& body)
        {
            for (auto key : { "\"reason\"", "\"code\"", "\"status\"" })
            {
                auto at = body.find(key);
                if (at == std::string::npos) continue;
                auto open = body.find('"', body.find(':', at) + 1);
                if (open == std::string::npos) continue;
                auto close = body.find('"', open + 1);
                if (close == std::string::npos || close - open > 80) continue;
                return Core::Json::FromUtf8(body.substr(open + 1, close - open - 1));
            }
            return {};
        }

        /// The scopes granted, by their last part: "calendar.events".
        std::wstring ScopeNames(std::string const& granted)
        {
            std::wstring names;
            size_t at = 0;
            while (at < granted.size())
            {
                auto end = granted.find(' ', at);
                if (end == std::string::npos) end = granted.size();
                auto scope = granted.substr(at, end - at);
                auto slash = scope.find_last_of('/');
                if (!scope.empty()) names += (names.empty() ? L"" : L" ") + Core::Json::FromUtf8(slash == std::string::npos ? scope : scope.substr(slash + 1));
                at = end + 1;
            }
            return names;
        }

        Fetched Get(std::wstring const& url, std::string const& token, std::wstring const& headers = {})
        {
            Fetched fetched;
            auto response = Native::Net::HttpsApi(url, token, 30000, headers);
            if (!response)
            {
                fetched.Problem = L"no answer";
                return fetched;
            }
            if (response->Status == 200)
            {
                fetched.Body = std::move(response->Body);
                return fetched;
            }
            Trace::Log(L"calendar: asking answered " + std::to_wstring(response->Status) + L" " + ErrorCode(response->Body));
            // Google's project without the Calendar API switched on is the
            // developer's to put right, not the user's.
            if (response->Body.find("accessNotConfigured") != std::string::npos ||
                response->Body.find("SERVICE_DISABLED") != std::string::npos)
                fetched.Problem = L"the Google Calendar API is not enabled for Kabelpost";
            else if (response->Status == 401 || response->Status == 403)
                fetched.Problem = CalendarService::NeedsAccess;
            else
                fetched.Problem = L"answered " + std::to_wstring(response->Status);
            return fetched;
        }

        /// The token that reads the account's calendar; empty with the
        /// reason when there is none.
        std::string CalendarToken(Core::Store::AccountRecord const& account, std::wstring& problem)
        {
            auto target = Native::Credentials::SignInTarget(account.Auth, account.Address);
            auto refresh = Native::Credentials::Read(target);
            if (!refresh)
            {
                // Signed in by Windows, not the browser: signing in once in
                // the browser lets the calendar be read.
                Trace::Log(L"calendar: account " + std::to_wstring(account.Id) + L": no browser sign-in kept");
                problem = CalendarService::NeedsAccess;
                return {};
            }
            auto tokens = Native::BrowserSignIn::RefreshCalendar(account.Auth, *refresh);
            // Microsoft hands out a new refresh token with each one; the newest
            // is kept, as for the mail.
            if (tokens.Ok && !tokens.RefreshToken.empty() && tokens.RefreshToken != *refresh)
                Native::Credentials::Save(target, Core::Json::FromUtf8(account.UserName), tokens.RefreshToken);
            SecureZeroMemory(refresh->data(), refresh->size());
            SecureZeroMemory(tokens.RefreshToken.data(), tokens.RefreshToken.size());
            if (!tokens.Ok)
            {
                Trace::Log(L"calendar: account " + std::to_wstring(account.Id) + L": no token - " + tokens.Error +
                           L"; granted: " + ScopeNames(tokens.Granted));
                problem = tokens.NoCalendarAccess ? std::wstring(CalendarService::NeedsAccess) : tokens.Error;
                return {};
            }
            return std::move(tokens.AccessToken);
        }

        /// An account whose calendars could not be read: each it has says
        /// so (keeping what was fetched before); with none yet, one in its
        /// name stands for them, for the page to offer the sign-in.
        void MarkAccount(Core::Store::MailStore& store, Core::Store::AccountRecord const& account, std::wstring const& problem)
        {
            bool any = false;
            for (auto const& c : store.Calendars())
                if (c.AccountId == account.Id)
                {
                    store.SetCalendarSynced(c.Id, c.Synced, problem);
                    any = true;
                }
            if (any) return;
            Core::Store::CalendarRecord stand;
            stand.AccountId = account.Id;
            stand.Name = account.Address;
            store.SetCalendarSynced(store.SaveCalendar(stand), 0, problem);
        }

        /// An account's calendars as its service lists them; nothing (and
        /// the problem) when it would not say.
        std::optional<std::vector<Cal::RemoteCalendar>> ListCalendars(Core::Store::AccountRecord const& account,
                                                                      std::string const& token, std::wstring& problem)
        {
            std::vector<Cal::RemoteCalendar> calendars;
            bool graph = account.Auth == "microsoft";
            std::wstring url = graph ? Cal::Graph::CalendarsUrl() : Cal::Google::CalendarsUrl();
            for (int pages = 0; !url.empty() && pages < 20; ++pages)
            {
                auto fetched = Get(url, token);
                if (!fetched.Body)
                {
                    problem = fetched.Problem;
                    return std::nullopt;
                }
                auto page = graph ? Cal::Graph::ParseCalendars(*fetched.Body) : Cal::Google::ParseCalendars(*fetched.Body);
                if (!page.Ok)
                {
                    problem = L"could not read the list of calendars";
                    return std::nullopt;
                }
                calendars.insert(calendars.end(), page.Items.begin(), page.Items.end());
                url = page.Next.empty() ? std::wstring() : graph ? page.Next : Cal::Google::CalendarsUrl(page.Next);
            }
            return calendars;
        }

        std::optional<std::vector<Cal::Event>> ListEvents(Core::Store::AccountRecord const& account, std::string const& token,
                                                          std::string const& calendarId, int64_t from, int64_t to,
                                                          std::wstring& problem)
        {
            std::vector<Cal::Event> events;
            bool graph = account.Auth == "microsoft";
            std::wstring url = graph ? Cal::Graph::EventsUrl(calendarId, from, to) : Cal::Google::EventsUrl(calendarId, from, to);
            for (int pages = 0; !url.empty() && pages < 100; ++pages)
            {
                auto fetched = Get(url, token, graph ? Cal::Graph::TextBodies : L"");
                if (!fetched.Body)
                {
                    problem = fetched.Problem;
                    return std::nullopt;
                }
                auto page = graph ? Cal::Graph::ParseEvents(*fetched.Body) : Cal::Google::ParseEvents(*fetched.Body);
                if (!page.Ok)
                {
                    problem = L"could not read the events";
                    return std::nullopt;
                }
                events.insert(events.end(), page.Items.begin(), page.Items.end());
                url = page.Next.empty() ? std::wstring()
                                        : graph ? page.Next : Cal::Google::EventsUrl(calendarId, from, to, page.Next);
            }
            return events;
        }

        /// A feed's address as fetched: webcal:// is HTTPS by another name.
        std::wstring FeedUrl(std::string const& address)
        {
            auto url = Core::Json::FromUtf8(address);
            if (_wcsnicmp(url.c_str(), L"webcal://", 9) == 0) url = L"https://" + url.substr(9);
            return url;
        }

        /// Returns how many events are kept now.
        size_t SyncAccount(Core::Store::MailStore& store, Core::Store::AccountRecord const& account, int64_t from,
                           int64_t to, int64_t now)
        {
            std::wstring problem;
            auto token = CalendarToken(account, problem);
            if (token.empty())
            {
                MarkAccount(store, account, problem);
                return 0;
            }
            auto remote = ListCalendars(account, token, problem);
            if (!remote)
            {
                SecureZeroMemory(token.data(), token.size());
                MarkAccount(store, account, problem);
                return 0;
            }

            std::vector<std::string> ids;
            std::vector<std::pair<int64_t, std::string>> saved;
            for (auto const& r : *remote)
            {
                Core::Store::CalendarRecord c;
                c.AccountId = account.Id;
                c.RemoteId = r.Id;
                c.Name = r.Name;
                c.Colour = r.Colour;
                c.Shown = r.Shown;
                c.Writable = r.Writable;
                saved.emplace_back(store.SaveCalendar(c), r.Id);
                ids.push_back(r.Id);
            }
            // Gone from the service - and the stand-in, now there are some.
            store.RemoveCalendarsExcept(account.Id, ids);

            size_t count = 0;
            for (auto const& [id, remoteId] : saved)
            {
                std::wstring calendarProblem;
                auto events = ListEvents(account, token, remoteId, from, to, calendarProblem);
                if (!events)
                {
                    store.SetCalendarSynced(id, 0, calendarProblem);
                    continue;
                }
                store.ReplaceEvents(id, *events, from, to);
                store.SetCalendarSynced(id, now, L"");
                count += events->size();
            }
            SecureZeroMemory(token.data(), token.size());
            return count;
        }

        size_t SyncFeed(Core::Store::MailStore& store, Core::Store::CalendarRecord const& calendar, int64_t from, int64_t to,
                        int64_t now)
        {
            auto fetched = Get(FeedUrl(calendar.RemoteId), {});
            if (!fetched.Body)
            {
                // A feed takes no sign-in: refused is refused.
                store.SetCalendarSynced(calendar.Id, calendar.Synced,
                                        fetched.Problem == CalendarService::NeedsAccess ? L"refused" : fetched.Problem);
                return 0;
            }
            auto feed = Cal::ParseICalendar(*fetched.Body, from, to, *Cal::LocalZone());
            if (calendar.Name.empty() && !feed.Name.empty())
            {
                auto named = calendar;
                named.Name = feed.Name;
                store.SaveCalendar(named);
            }
            store.ReplaceEvents(calendar.Id, feed.Events, from, to);
            store.SetCalendarSynced(calendar.Id, now, L"");
            return feed.Events.size();
        }

        /// One event written to its service, and the store brought into
        /// line with what the service answered. Returns the problem; empty
        /// when it went.
        std::wstring WriteEvent(Core::Store::MailStore& store, CalendarService::Write const& write)
        {
            auto calendar = store.Calendar(write.CalendarId);
            if (!calendar || !calendar->AccountId || !calendar->Writable) return L"not a calendar that can be written to";
            std::optional<Core::Store::AccountRecord> account;
            for (auto& a : store.Accounts())
                if (a.Id == calendar->AccountId) account = std::move(a);
            if (!account || (account->Auth != "microsoft" && account->Auth != "google")) return L"no account";

            std::wstring problem;
            auto token = CalendarToken(*account, problem);
            if (token.empty()) return problem;

            bool graph = account->Auth == "microsoft";
            if (write.Decline)
            {
                if (write.Before.Key.empty()) return L"no event";
                std::optional<Native::Net::Response> answer;
                if (graph)
                {
                    answer = Native::Net::HttpsJson(L"POST", Cal::Graph::DeclineUrl(write.Before.Key), token,
                                                    Cal::Graph::DeclineJson());
                }
                else
                {
                    // Google takes the guests whole: as they are now, the
                    // user's answer changed.
                    auto fetched = Get(Cal::Google::EventUrl(calendar->RemoteId, write.Before.Key), token);
                    auto body = fetched.Body ? Cal::Google::DeclineJson(*fetched.Body) : std::nullopt;
                    if (!fetched.Body || !body)
                    {
                        SecureZeroMemory(token.data(), token.size());
                        return fetched.Body ? std::wstring(L"not invited to it") : fetched.Problem;
                    }
                    answer = Native::Net::HttpsJson(L"PATCH", Cal::Google::DeclineUrl(calendar->RemoteId, write.Before.Key),
                                                    token, *body);
                }
                SecureZeroMemory(token.data(), token.size());
                if (!answer) return L"no answer";
                if (answer->Status < 200 || answer->Status >= 300)
                {
                    Trace::Log(L"calendar: declining answered " + std::to_wstring(answer->Status) + L" " + ErrorCode(answer->Body));
                    return answer->Status == 401 ? std::wstring(CalendarService::NeedsAccess)
                                                 : L"answered " + std::to_wstring(answer->Status);
                }
                // Declined: off the calendar, as the next fetch would leave it.
                store.RemoveEvent(calendar->Id, write.Before.Key);
                return {};
            }
            bool added = write.Before.Key.empty();
            std::wstring url;
            wchar_t const* method;
            std::string body;
            if (added)
            {
                method = L"POST";
                url = graph ? Cal::Graph::NewEventUrl(calendar->RemoteId) : Cal::Google::NewEventUrl(calendar->RemoteId);
                body = graph ? Cal::Graph::EventJson(write.After, nullptr) : Cal::Google::EventJson(write.After, nullptr);
            }
            else
            {
                method = write.Remove ? L"DELETE" : L"PATCH";
                url = graph ? Cal::Graph::EventUrl(write.Before.Key) : Cal::Google::EventUrl(calendar->RemoteId, write.Before.Key);
                if (!write.Remove)
                    body = graph ? Cal::Graph::EventJson(write.After, &write.Before)
                                 : Cal::Google::EventJson(write.After, &write.Before);
            }
            auto response = Native::Net::HttpsJson(method, url, token, body);
            SecureZeroMemory(token.data(), token.size());
            if (!response) return L"no answer";
            auto status = response->Status;
            // Deleted already, elsewhere: as good as deleted here.
            bool gone = write.Remove && (status == 404 || status == 410);
            if (status < 200 || status >= 300)
            {
                if (!gone)
                {
                    Trace::Log(L"calendar: writing an event answered " + std::to_wstring(status));
                    return status == 401 ? std::wstring(CalendarService::NeedsAccess) : L"answered " + std::to_wstring(status);
                }
            }

            if (write.Remove)
            {
                store.RemoveEvent(calendar->Id, write.Before.Key);
                return {};
            }
            auto answered = graph ? Cal::Graph::ParseEvent(response->Body) : Cal::Google::ParseEvent(response->Body);
            auto kept = answered ? *answered : write.After;
            if (!answered) kept.Key = write.Before.Key;
            // The notes as written: Graph may answer them as HTML.
            kept.Notes = write.After.Notes;
            if (!kept.Key.empty()) store.SaveEvent(calendar->Id, write.Before.Key, kept);
            return {};
        }
    }

    CalendarService::CalendarService(winrt::Windows::System::DispatcherQueue const& host, std::function<void()> changed,
                                     Written written)
        : m_shared(std::make_shared<Shared>())
    {
        m_shared->Host = host;
        m_shared->Changed = std::move(changed);
        m_shared->Written = std::move(written);
        m_thread = std::thread([this] { Run(); });
    }

    void CalendarService::Save(Write write)
    {
        {
            std::lock_guard lock(m_lock);
            m_writes.push_back(std::move(write));
        }
        m_wake.notify_all();
    }

    CalendarService::~CalendarService()
    {
        m_shared->Alive = false;
        {
            std::lock_guard lock(m_lock);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable()) m_thread.join();
    }

    void CalendarService::SyncNow()
    {
        {
            std::lock_guard lock(m_lock);
            m_requested = true;
        }
        m_wake.notify_all();
    }

    void CalendarService::Run()
    {
        for (;;)
        {
            std::vector<Write> writes;
            bool fetch = false;
            {
                std::unique_lock lock(m_lock);
                bool woken = m_wake.wait_for(lock, Interval, [this] { return m_stop || m_requested || !m_writes.empty(); });
                if (m_stop) return;
                writes.swap(m_writes);
                // Its turn come round, or asked for - not only to write.
                fetch = !woken || m_requested;
                m_requested = false;
            }

            if (!writes.empty())
            {
                auto shared = m_shared;
                bool any = false;
                for (auto const& write : writes)
                {
                    std::wstring problem;
                    try
                    {
                        Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                        problem = WriteEvent(store, write);
                    }
                    catch (Core::Store::StoreError const& e)
                    {
                        problem = e.Message;
                    }
                    Trace::Log(std::wstring(L"calendar: an event ") +
                               (write.Decline  ? L"declined"
                                : write.Remove ? L"deleted"
                                : write.Before.Key.empty() ? L"added"
                                                           : L"changed") +
                               (problem.empty() ? L"" : L" - not: " + problem));
                    any = any || problem.empty();
                    shared->Host.TryEnqueue([shared, request = write.Request, problem]
                    {
                        if (shared->Alive && shared->Written) shared->Written(request, problem);
                    });
                }
                if (any)
                    shared->Host.TryEnqueue([shared]
                    {
                        if (shared->Alive && shared->Changed) shared->Changed();
                    });
            }
            if (!fetch) continue;

            auto started = Trace::NowMs();
            int64_t now = static_cast<int64_t>(time(nullptr));
            int64_t today = Cal::DayOf(now) * Day;
            int64_t from = today - DaysBack * Day, to = today + DaysAhead * Day;
            size_t events = 0, sources = 0;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                for (auto const& account : store.Accounts())
                {
                    if (m_stop) return;
                    if (account.Auth != "microsoft" && account.Auth != "google") continue;
                    events += SyncAccount(store, account, from, to, now);
                    ++sources;
                }
                for (auto const& calendar : store.Calendars())
                {
                    if (m_stop) return;
                    if (calendar.AccountId != 0) continue;
                    events += SyncFeed(store, calendar, from, to, now);
                    ++sources;
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"calendar: " + e.Message);
                continue;
            }
            Trace::Log(L"calendar: " + std::to_wstring(sources) + L" sources, " + std::to_wstring(events) + L" events, " +
                       std::to_wstring(std::lround(Trace::NowMs() - started)) + L" ms");
            auto shared = m_shared;
            if (sources > 0)
                shared->Host.TryEnqueue([shared]
                {
                    if (shared->Alive && shared->Changed) shared->Changed();
                });
        }
    }

    int CalendarService::ProbeWrite(std::function<void(std::wstring const&)> const& say)
    {
        Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
        std::optional<Core::Store::CalendarRecord> calendar;
        std::optional<Core::Store::AccountRecord> account;
        for (auto& a : store.Accounts())
        {
            if (a.Auth != "google") continue;
            for (auto& c : store.Calendars())
                if (c.AccountId == a.Id && c.Writable && !calendar) calendar = c;
            if (calendar)
            {
                account = a;
                break;
            }
        }
        if (!calendar)
        {
            say(L"no Google account with a calendar that can be written to");
            return 1;
        }
        say(L"calendar " + std::to_wstring(calendar->Id) + L" of account " + std::to_wstring(account->Id));

        // What Google holds for the event now: its start, or that it is gone.
        auto check = [&](std::string const& key) -> std::wstring
        {
            std::wstring problem;
            auto token = CalendarToken(*account, problem);
            if (token.empty()) return L"no token: " + problem;
            auto fetched = Get(Cal::Google::EventUrl(calendar->RemoteId, key), token);
            SecureZeroMemory(token.data(), token.size());
            if (!fetched.Body) return L"Google: " + fetched.Problem;
            if (fetched.Body->find("\"cancelled\"") != std::string::npos) return L"Google: cancelled (deleted)";
            auto event = Cal::Google::ParseEvent(*fetched.Body);
            return event ? L"Google: start " + std::to_wstring(event->Start) : L"Google: unreadable";
        };
        // The key Google gave the probe's event, as the store now has it.
        std::wstring title = L"Kabelpost test event (deleted again)";
        auto keyOf = [&]() -> std::optional<Core::Calendar::Event>
        {
            for (auto& e : store.Events(0, INT64_MAX, false))
                if (e.CalendarId == calendar->Id && e.Title == title) return static_cast<Core::Calendar::Event>(e);
            return std::nullopt;
        };

        auto now = static_cast<int64_t>(std::time(nullptr));
        Core::Calendar::Event event;
        event.Title = title;
        event.Start = (now / 3600 + 24) * 3600;
        event.End = event.Start + 1800;
        event.Own = true;

        Write add;
        add.CalendarId = calendar->Id;
        add.After = event;
        auto problem = WriteEvent(store, add);
        say(L"add: " + (problem.empty() ? std::wstring(L"ok") : problem));
        auto added = keyOf();
        if (!problem.empty() || !added)
        {
            if (problem.empty()) say(L"add: not in the store afterwards");
            return 1;
        }
        say(L"  start " + std::to_wstring(added->Start) + L", " + check(added->Key));

        Write change;
        change.CalendarId = calendar->Id;
        change.Before = *added;
        change.After = *added;
        change.After.Start += 3600;
        change.After.End += 3600;
        problem = WriteEvent(store, change);
        say(L"change (an hour later): " + (problem.empty() ? std::wstring(L"ok") : problem));
        auto changed = keyOf();
        say(L"  start " + (changed ? std::to_wstring(changed->Start) : std::wstring(L"?")) + L", " + check(added->Key));

        Write remove;
        remove.CalendarId = calendar->Id;
        remove.Before = changed ? *changed : *added;
        remove.Remove = true;
        problem = WriteEvent(store, remove);
        say(L"delete: " + (problem.empty() ? std::wstring(L"ok") : problem));
        say(L"  in the store: " + std::wstring(keyOf() ? L"still" : L"gone") + L", " + check(added->Key));
        return problem.empty() ? 0 : 1;
    }
}
