#include "pch.h"
#include "Demo.h"
#include "Calendar/Time.h"
#include "Mime/Mime.h"
#include "Sync/Sync.h"

#include <ctime>
#include <map>

namespace Kabelpost::Core::Demo
{
    namespace
    {
        struct Mail
        {
            std::string Folder;
            /// How long ago it came, in minutes.
            long long Ago{ 0 };
            std::string From;
            std::string To;
            std::string Subject;
            std::string Body;
            bool Seen{ true };
            bool Flagged{ false };
            bool Answered{ false };
            std::string Id;
            std::string InReplyTo;
            /// A PDF attached, by this name.
            std::string Attachment;
            /// Sent through a mailing list (List-Unsubscribe).
            bool List{ false };
            /// Came in through this address, forwarded (Delivered-To).
            std::string DeliveredTo;
            /// The body as HTML, with colours of its own, instead of text.
            std::string Html;
        };

        std::string DateHeader(long long when)
        {
            time_t t = static_cast<time_t>(when);
            tm utc{};
            gmtime_s(&utc, &t);
            char text[64];
            strftime(text, sizeof(text), "%a, %d %b %Y %H:%M:%S +0000", &utc);
            return text;
        }

        std::string Raw(Mail const& m, long long when)
        {
            std::string raw;
            if (!m.DeliveredTo.empty()) raw += "Delivered-To: " + m.DeliveredTo + "\r\n";
            raw += "From: " + m.From + "\r\n";
            raw += "To: " + m.To + "\r\n";
            raw += "Subject: " + m.Subject + "\r\n";
            raw += "Date: " + DateHeader(when) + "\r\n";
            raw += "Message-ID: <" + m.Id + ">\r\n";
            if (!m.InReplyTo.empty()) raw += "In-Reply-To: <" + m.InReplyTo + ">\r\n";
            if (m.List) raw += "List-Unsubscribe: <https://example.com/unsubscribe>\r\n";
            raw += "MIME-Version: 1.0\r\n";

            std::string text = std::string("Content-Type: ") + (m.Html.empty() ? "text/plain" : "text/html") +
                               "; charset=utf-8\r\nContent-Transfer-Encoding: 8bit\r\n\r\n";
            std::string body;
            for (char c : m.Html.empty() ? m.Body : m.Html)
            {
                if (c == '\n') body += "\r\n";
                else body += c;
            }
            if (m.Attachment.empty()) return raw + text + body + "\r\n";

            std::string boundary = "demo-" + m.Id.substr(0, m.Id.find('@'));
            raw += "Content-Type: multipart/mixed; boundary=\"" + boundary + "\"\r\n\r\n";
            raw += "--" + boundary + "\r\n" + text + body + "\r\n";
            raw += "--" + boundary + "\r\n";
            raw += "Content-Type: application/pdf; name=\"" + m.Attachment + "\"\r\n";
            raw += "Content-Disposition: attachment; filename=\"" + m.Attachment + "\"\r\n";
            raw += "Content-Transfer-Encoding: base64\r\n\r\n";
            raw += "JVBERi0xLjQKJSBLYWJlbHBvc3QgZGVtbwo=\r\n";  // "%PDF-1.4\n% Kabelpost demo\n"
            raw += "--" + boundary + "--\r\n";
            return raw;
        }

        Store::FolderRecord Folder(std::string const& raw, std::wstring const& name, std::string const& role)
        {
            Store::FolderRecord f;
            f.RawName = raw;
            f.Name = name;
            f.Role = role;
            return f;
        }

        /// Stores the mail as a sync would: headers, then the whole message.
        std::map<std::string, int64_t> Put(Store::MailStore& store, int64_t accountId, std::vector<Mail> const& mail,
                                           long long now)
        {
            std::map<std::string, int64_t> folders;
            for (auto const& f : store.Folders(accountId)) folders[f.RawName] = f.Id;

            std::map<int64_t, uint32_t> nextUid;
            std::map<std::string, int64_t> ids;
            // Oldest first, so the UIDs go up with time as a server's do.
            std::vector<Mail const*> order;
            for (auto const& m : mail) order.push_back(&m);
            std::stable_sort(order.begin(), order.end(), [](auto a, auto b) { return a->Ago > b->Ago; });
            for (auto const* m : order)
            {
                auto folder = folders.at(m->Folder);
                long long when = now - m->Ago * 60;
                Imap::FetchedMessage fetched;
                fetched.Uid = ++nextUid[folder];
                fetched.InternalDate = when;
                fetched.Content = Raw(*m, when);
                fetched.Size = fetched.Content.size();
                if (m->Seen) fetched.Flags.push_back("\\Seen");
                if (m->Flagged) fetched.Flags.push_back("\\Flagged");
                if (m->Answered) fetched.Flags.push_back("\\Answered");
                store.AddMessages(folder, { Sync::FromHeaders(fetched) });

                for (auto const& stored : store.Messages(folder, 1000))
                    if (stored.Uid == fetched.Uid)
                    {
                        auto parsed = Mime::Parse(fetched.Content);
                        store.SaveBody(stored.Id, fetched.Content, Sync::Preview(parsed), !parsed.Attachments().empty(),
                                       Sync::SearchText(parsed), Sync::AttachmentNames(parsed));
                        ids[m->Id] = stored.Id;
                    }
            }
            for (auto [folder, uid] : nextUid) store.SetFolderState(folder, 1, uid + 1);
            return ids;
        }
    }

    int64_t Fill(Store::MailStore& store, long long now)
    {
        constexpr long long Hour = 60, Day = 24 * Hour;
        std::string const work = "Alex Morgan <alex@contoso.com>";
        std::string const home = "Alex Morgan <alex@proseware.com>";

        // Work: Microsoft 365, signed in through Windows.
        Store::AccountRecord contoso;
        contoso.Address = L"alex@contoso.com";
        contoso.DisplayName = L"Alex Morgan";
        contoso.ImapHost = "outlook.office365.com";
        contoso.UserName = "alex@contoso.com";
        contoso.Auth = "microsoft";
        contoso.SmtpHost = "smtp.office365.com";
        contoso.SmtpPort = 587;
        contoso.SmtpSecurity = "starttls";
        contoso.ServerSavesSent = true;
        auto workId = store.SaveAccount(contoso);
        store.ReplaceFolders(workId, { Folder("INBOX", L"Inbox", "inbox"), Folder("Drafts", L"Drafts", "drafts"),
                                       Folder("Sent Items", L"Sent Items", "sent"), Folder("Archive", L"Archive", "archive"),
                                       Folder("Junk Email", L"Junk Email", "junk"),
                                       Folder("Deleted Items", L"Deleted Items", "trash"),
                                       Folder("Projects", L"Projects", ""), Folder("Receipts", L"Receipts", "") });

        auto ids = Put(store, workId, {
            { "INBOX", 12, "Jamie Chen <jamie.chen@fabrikam.com>", work, "Re: Harbor launch - final timeline",
              "Hi Alex,\n\nThanks for pulling this together so quickly. I've gone through the timeline with the team and we're "
              "happy with it, with one change: could we move the press preview from the 14th to the 12th? The venue can only "
              "do mornings that week.\n\nEverything else stands:\n\n- Final assets to the agency by Friday\n- Dry run on the 10th\n"
              "- Launch on the 18th, 9:00\n\nI've attached the updated plan with the new date marked. If the 12th works for "
              "you, I'll send the invitations tomorrow.\n\nBest,\nJamie\n\nJamie Chen\nMarketing Lead, Fabrikam",
              false, true, false, "harbor-3@fabrikam.com", "harbor-2@contoso.com", "Harbor launch plan.pdf" },
            { "Sent Items", 3 * Hour, work, "Jamie Chen <jamie.chen@fabrikam.com>", "Re: Harbor launch - final timeline",
              "Hi Jamie,\n\nHere is the timeline we talked about. Let me know if anything needs to move.\n\nAlex",
              true, false, false, "harbor-2@contoso.com", "harbor-1@fabrikam.com" },
            { "INBOX", 2 * Day, "Jamie Chen <jamie.chen@fabrikam.com>", work, "Harbor launch - final timeline",
              "Hi Alex,\n\nCould you send over the final timeline for the launch when you have it?\n\nThanks,\nJamie",
              true, false, true, "harbor-1@fabrikam.com" },
            { "INBOX", 47, "Priya Natarajan <priya@northwindtraders.com>", work, "Quarterly numbers are in",
              "Hi Alex,\n\nThe Q3 figures are final. Short version: orders up 12%, returns down, and the new region is ahead "
              "of plan. The full report is on the team site; I'll walk everyone through it on Monday.\n\nPriya",
              false, false, false, "q3@northwindtraders.com" },
            { "INBOX", 2 * Hour + 5, "Sam Rivera <sam.rivera@contoso.com>", work, "Lunch on Thursday?",
              "Want to try the new place by the station on Thursday? 12:00 works for me.\n\nSam",
              true, false, true, "lunch@contoso.com" },
            { "INBOX", 5 * Hour, "Contoso IT <it@contoso.com>", work, "Scheduled maintenance this Saturday: VPN and team sites unavailable 06:00-09:00",
              "The VPN and the team sites will be unavailable on Saturday from 06:00 to 09:00 while we upgrade the servers. "
              "Mail is not affected.\n\nContoso IT",
              true, false, false, "it-maint@contoso.com" },
            { "INBOX", 22 * Hour, "Morgan Lee <morgan.lee@adventure-works.com>", work, "Workshop notes",
              "Hi all,\n\nThanks for a great session yesterday. The notes and the photos of the whiteboard are attached.\n\n"
              "Next steps are on the last page.\n\nMorgan",
              true, false, false, "workshop@adventure-works.com", "", "Workshop notes.pdf" },
            { "INBOX", Day + 3 * Hour, "Litware Travel <bookings@litware.com>", work, "Your trip to Lisbon is confirmed - flight LW 214 and Hotel Ribeira, 3 nights",
              "Your booking is confirmed.\n\nFlight LW 214, Thursday 7 May, 08:40\nHotel Ribeira, 3 nights\n\n"
              "Booking reference: K7Q2PX\n\nHave a good trip!",
              true, true, false, "lisbon@litware.com", "", "", false, "",
              "<!doctype html><html><head><style>body{margin:0;background:#0b1f3a}</style></head><body>"
              "<table width=\"100%\" cellpadding=\"0\" cellspacing=\"0\" style=\"background:#0b1f3a;color:#e8eef7;"
              "font-family:Segoe UI,sans-serif\"><tr><td align=\"center\" style=\"padding:36px 24px\">"
              "<div style=\"font-size:13px;letter-spacing:3px;color:#7fb2ff\">LITWARE TRAVEL</div>"
              "<h1 style=\"font-size:30px;margin:18px 0 6px;color:#ffffff\">Lisbon, here you come</h1>"
              "<p style=\"color:#b8c7dc;margin:0 0 28px\">Your booking is confirmed. Reference <b style=\"color:#ffffff\">K7Q2PX</b></p>"
              "<table cellpadding=\"16\" style=\"background:#13305a;border-radius:12px;color:#e8eef7;text-align:left\">"
              "<tr><td><div style=\"color:#7fb2ff;font-size:12px\">FLIGHT</div>LW 214 &middot; Thursday 7 May, 08:40</td></tr>"
              "<tr><td><div style=\"color:#7fb2ff;font-size:12px\">HOTEL</div>Hotel Ribeira &middot; 3 nights</td></tr></table>"
              "<p style=\"margin:28px 0 0\"><a href=\"https://example.com/\" style=\"background:#ffb000;color:#0b1f3a;"
              "padding:12px 24px;border-radius:24px;text-decoration:none;font-weight:600\">Manage booking</a></p>"
              "<p style=\"color:#6f86a6;font-size:12px;margin-top:36px\">Have a good trip!</p>"
              "</td></tr></table></body></html>" },
            { "INBOX", 2 * Day + 4 * Hour, "Woodgrove Bank <no-reply@woodgrovebank.com>", work, "Your statement is ready",
              "Your monthly statement is ready to view in online banking.\n\nWoodgrove Bank",
              true, false, false, "statement@woodgrovebank.com", "", "", true },
            { "INBOX", 3 * Day, "Fourth Coffee <news@fourthcoffee.com>", work, "Autumn blends are here",
              "Three new roasts for the darker evenings, and 15% off your next order this week.\n\nFourth Coffee",
              false, false, false, "autumn@fourthcoffee.com", "", "", true, "",
              "<table width=\"640\" align=\"center\" cellpadding=\"0\" cellspacing=\"0\" style=\"width:640px;background:#fdf6ec;font-family:Georgia,serif\">"
              "<tr><td style=\"background:#6b3e26;color:#ffffff;padding:24px 32px;font-size:26px\">Fourth Coffee</td></tr>"
              "<tr><td style=\"padding:28px 32px;color:#2d1b12\"><h2 style=\"margin:0 0 12px;color:#6b3e26\">Autumn blends are here</h2>"
              "<p style=\"font-size:16px;line-height:1.5\">Three new roasts for the darker evenings: <b>Ember</b>, smoky and deep; "
              "<b>Harvest</b>, with notes of fig and caramel; and <b>Lantern</b>, a gentle decaf for late nights.</p>"
              "<p style=\"font-size:16px\">This week only, <span style=\"background:#ffe08a;padding:0 4px\">15% off</span> your next order.</p>"
              "<p style=\"margin:24px 0\"><a href=\"https://example.com/\" style=\"background:#e67e22;color:#ffffff;padding:12px 22px;"
              "border-radius:6px;text-decoration:none;font-family:Segoe UI,sans-serif\">Shop the blends</a></p>"
              "<table cellpadding=\"12\" style=\"border:1px solid #e3d5c3;background:#ffffff;width:100%\"><tr>"
              "<td style=\"color:#2d1b12\"><b>Ember</b><br><span style=\"color:#8a6d5a\">Dark roast</span></td>"
              "<td style=\"color:#2d1b12\"><b>Harvest</b><br><span style=\"color:#8a6d5a\">Medium roast</span></td>"
              "<td style=\"color:#2d1b12\"><b>Lantern</b><br><span style=\"color:#8a6d5a\">Decaf</span></td></tr></table>"
              "</td></tr>"
              "<tr><td style=\"padding:16px 32px;color:#777777;font-size:12px;font-family:Segoe UI,sans-serif\">"
              "You get this because you signed up at fourthcoffee.com. "
              "<a href=\"https://example.com/\" style=\"color:#777777\">Unsubscribe</a></td></tr>"
              "</table>" },
            { "INBOX", 3 * Day + 6 * Hour, "Taylor Kim <taylor.kim@contoso.com>", work, "Design review moved to 14:00",
              "The design review is moved to 14:00 tomorrow, same room.\n\nTaylor",
              true, false, false, "review@contoso.com" },
            { "INBOX", 4 * Day, "Chris Okafor <chris@tailspintoys.com>", work, "Contract draft for review",
              "Hi Alex,\n\nAttached is the draft contract. Legal has signed off on everything except section 4.\n\nChris",
              true, false, true, "contract@tailspintoys.com", "", "Contract draft.pdf" },
            { "INBOX", 5 * Day, "Contoso HR <hr@contoso.com>", work, "Reminder: submit your holiday plans",
              "Please add your summer holiday plans to the calendar by the end of the month.\n\nHR",
              true, false, false, "holiday@contoso.com" },
            { "Sent Items", 2 * Hour, work, "Sam Rivera <sam.rivera@contoso.com>", "Re: Lunch on Thursday?",
              "Sounds good - see you there.\n\nAlex", true, false, false, "lunch-2@contoso.com", "lunch@contoso.com" },
            { "Projects", 6 * Day, "Jamie Chen <jamie.chen@fabrikam.com>", work, "Harbor launch - kickoff notes",
              "Notes from the kickoff are attached.\n\nJamie", true, false, false, "kickoff@fabrikam.com", "", "Kickoff.pdf" },
            { "Receipts", 8 * Day, "Wingtip Toys <orders@wingtiptoys.com>", work, "Your order has shipped",
              "Your order #10442 is on its way.", true, false, false, "order@wingtiptoys.com", "", "", true },
            { "Archive", 9 * Day, "Priya Natarajan <priya@northwindtraders.com>", work, "Q2 report",
              "The Q2 report, as promised.\n\nPriya", true, false, false, "q2@northwindtraders.com" },
        }, now);

        // Home: any IMAP account, with a password.
        Store::AccountRecord proseware;
        proseware.Address = L"alex@proseware.com";
        proseware.DisplayName = L"Alex Morgan";
        proseware.ImapHost = "imap.proseware.com";
        proseware.UserName = "alex@proseware.com";
        proseware.SmtpHost = "smtp.proseware.com";
        auto homeId = store.SaveAccount(proseware);
        store.ReplaceFolders(homeId, { Folder("INBOX", L"Inbox", "inbox"), Folder("Drafts", L"Drafts", "drafts"),
                                       Folder("Sent", L"Sent", "sent"), Folder("Archive", L"Archive", "archive"),
                                       Folder("Spam", L"Spam", "junk"), Folder("Trash", L"Trash", "trash") });

        // An address on the user's own domain, forwarded into it.
        Store::IdentityRecord studio;
        studio.AccountId = homeId;
        studio.Address = L"hello@alexmorgan.example";
        studio.DisplayName = L"Alex Morgan";
        store.SaveIdentity(studio);
        std::string const studioTo = "hello@alexmorgan.example";

        Put(store, homeId, {
            { "INBOX", 35, "Robin Berg <robin.berg@proseware.com>", home, "Saturday?",
              "Are we still on for the hike on Saturday? I can drive.\n\nRobin", false, false, false, "hike@proseware.com" },
            { "INBOX", 9 * Hour, "City Library <noreply@library.example>", home, "Your reserved book is ready",
              "\"The Overstory\" is ready for pick-up until Friday.", true, false, false, "book@library.example" },
            { "INBOX", 3 * Day, "Dana Lindqvist <dana@proseware.com>", home, "Photos from the weekend",
              "Here are the best ones!\n\nDana", true, true, false, "photos@proseware.com" },
            { "INBOX", 75, "Elena Rossi <elena@fourthcoffee.com>", studioTo, "Logo for the new shop",
              "Hi Alex,\n\nWe loved your portfolio. Could you design a logo for our new shop? Opening is in March.\n\nElena",
              false, false, false, "logo@fourthcoffee.com", "", "", false, studioTo },
            { "INBOX", Day + 2 * Hour, "Ben Walker <ben@litware.com>", studioTo, "Invoice 2026-031",
              "Thanks for the quick turnaround - payment is on its way.\n\nBen", true, false, false,
              "invoice@litware.com", "", "", false, studioTo },
        }, now);

        // Advertising told from the rest, as a sync does: the Promotions entry.
        if (auto inbox = store.FolderWithRole(workId, "inbox")) store.ClassifyPromotionsByHeaders(inbox->Id);

        // A few things done, for the History page.
        if (auto archive = store.FolderWithRole(workId, "archive"))
            store.NoteHistory("move", { ids.at("lunch@contoso.com") }, archive->Id);
        store.NoteHistory("flag", { ids.at("lisbon@litware.com") });
        store.NoteHistory("seen", { ids.at("it-maint@contoso.com"), ids.at("review@contoso.com") });
        store.NoteHistory("delete", { ids.at("holiday@contoso.com") });

        FillCalendar(store, now, workId, homeId);
        return ids.at("harbor-3@fabrikam.com");
    }

    void FillCalendar(Store::MailStore& store, long long now, int64_t workId, int64_t homeId)
    {
        namespace Cal = Calendar;
        auto local = Cal::LocalZone();
        int64_t today = Cal::DayOf(local->ToWall(now));
        // The week's Monday, and a time on one of its days on the PC's wall.
        int64_t monday = today - Cal::Weekday(today);
        auto at = [&](int day, int hour, int minute = 0) { return local->ToUtc((monday + day) * 86400 + hour * 3600 + minute * 60); };
        auto timed = [&](char const* key, int day, int h, int m, int minutes, wchar_t const* title, wchar_t const* where = L"")
        {
            Cal::Event e;
            e.Key = key;
            e.Start = at(day, h, m);
            e.End = e.Start + minutes * 60;
            e.Title = title;
            e.Location = where;
            e.Own = true;
            return e;
        };
        // Someone else's meeting the user is invited to: theirs to change,
        // the user's to decline.
        auto invited = [](Cal::Event e, wchar_t const* organizer)
        {
            e.Own = false;
            e.Organizer = organizer;
            return e;
        };
        auto allDay = [&](char const* key, int day, int days, wchar_t const* title)
        {
            Cal::Event e;
            e.Key = key;
            e.AllDay = true;
            e.Start = (monday + day) * 86400;
            e.End = e.Start + days * 86400LL;
            e.Title = title;
            e.Own = true;
            return e;
        };
        int64_t from = (monday - 14) * 86400, to = (monday + 42) * 86400;

        Store::CalendarRecord work;
        work.AccountId = workId;
        work.RemoteId = "work-calendar";
        work.Name = L"Calendar";
        work.Colour = L"#3a7bd5";
        work.Writable = true;
        std::vector<Cal::Event> workEvents;
        for (int week = -2; week < 6; ++week)
            for (int day = 0; day < 5; ++day)
            {
                auto e = timed("", week * 7 + day, 9, 0, 15, L"Team stand-up", L"Teams");
                e.Key = "standup-" + std::to_string(week * 7 + day);
                e.Url = L"https://teams.example/standup";
                e.Repeats = true;
                workEvents.push_back(invited(e, L"Jordan Lee"));
            }
        workEvents.push_back(invited(timed("harbor-review", 2, 14, 0, 60, L"Harbor launch review", L"Room 4.12"), L"Priya Patel"));
        workEvents.push_back(timed("design-review", 4, 14, 0, 60, L"Design review", L"Room 2.03"));
        workEvents.push_back(timed("one-on-one", 4, 14, 30, 30, L"1:1 with Priya"));
        workEvents.push_back(timed("vendor-call", 1, 11, 0, 45, L"Call with Fabrikam"));
        workEvents.push_back(invited(timed("press-preview", 10, 10, 0, 90, L"Press preview", L"Harbor Hall"), L"Priya Patel"));
        workEvents.push_back(timed("launch", 15, 9, 0, 120, L"Harbor launch", L"Harbor Hall"));
        workEvents.push_back(allDay("lisbon", 8, 3, L"Lisbon trip"));
        store.ReplaceEvents(store.SaveCalendar(work), workEvents, from, to);

        Store::CalendarRecord home;
        home.AccountId = homeId;
        home.RemoteId = "home-calendar";
        home.Name = L"Personal";
        home.Colour = L"#2e9e6a";
        home.Writable = true;
        store.ReplaceEvents(store.SaveCalendar(home), {
            timed("lunch-sam", 3, 12, 0, 60, L"Lunch with Sam", L"Station Bistro"),
            timed("dentist", 1, 16, 30, 45, L"Dentist"),
            timed("gym-1", 0, 18, 0, 60, L"Climbing"),
            timed("gym-2", 3, 18, 0, 60, L"Climbing"),
            timed("dinner", 5, 19, 0, 150, L"Dinner at Dana's"),
            allDay("dana-birthday", 6, 1, L"Dana's birthday"),
            timed("piano", 9, 17, 0, 60, L"Piano lesson"),
        }, from, to);

        Store::CalendarRecord holidays;
        holidays.RemoteId = "https://calendar.example/holidays.ics";
        holidays.Name = L"Public holidays";
        store.ReplaceEvents(store.SaveCalendar(holidays), {
            allDay("founders", 11, 1, L"Founders' Day"),
            allDay("harvest", 25, 1, L"Harvest Day"),
        }, from, to);
    }
}
