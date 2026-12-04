#include "Test.h"
#include "Ui/MainModel.h"
#include "Imap/Imap.h"
#include "Mime/Draft.h"

using namespace Kabelpost::Core;
using namespace Kabelpost::Core::Ui;

namespace
{
    /// Two accounts and a forwarded address, as the host sends them.
    MailSummary Mail()
    {
        MailSummary mail;
        IdentitySummary gmail;
        gmail.Address = L"a@gmail.example";
        gmail.Folders = { { L"inbox", L"INBOX", 3 }, { L"sent", L"[Gmail]/Sent Mail", 0 } };
        IdentitySummary outlook;
        outlook.Address = L"b@outlook.example";
        outlook.Folders = { { L"inbox", L"INBOX", 1 } };
        IdentitySummary forwarded;
        forwarded.Address = L"c@nagel.example";
        forwarded.Kind = IdentityKind::Forwarded;
        forwarded.Via = L"a@gmail.example";
        forwarded.Folders = { { L"inbox", L"INBOX", 0 } };
        mail.Identities = { gmail, outlook, forwarded };
        return mail;
    }

    std::vector<std::wstring> Shown(Navigation const& nav)
    {
        std::vector<std::wstring> addresses;
        for (auto const& a : nav.Addresses) addresses.push_back(a.Address);
        return addresses;
    }
}

TEST(MainModel_Tags)
{
    CHECK(TagOfAddress(L"a@x.se") == L"id|a@x.se");
    CHECK(TagOfFolder(L"a@x.se", L"inbox") == L"folder|a@x.se|inbox");
    auto folder = FolderOfTag(L"folder|a@x.se|[Gmail]/Sent Mail");
    CHECK(folder && folder->first == L"a@x.se" && folder->second == L"[Gmail]/Sent Mail");
    CHECK(!FolderOfTag(L"id|a@x.se"));
    CHECK(AddressOfTag(L"id|a@x.se") == L"a@x.se");
    CHECK(AddressOfTag(L"folder|a@x.se|inbox") == L"a@x.se");
    CHECK(AddressOfTag(L"settings").empty());
}

TEST(MainModel_NavigationInTheUsersOrderKeepingColours)
{
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Order = { L"c@nagel.example", L"a@gmail.example" };
    auto nav = BuildNavigation(in);
    CHECK((Shown(nav) == std::vector<std::wstring>{ L"c@nagel.example", L"a@gmail.example", L"b@outlook.example" }));
    // Each keeps the colour of its place among the accounts.
    CHECK_EQ(size_t{ 2 }, nav.Addresses[0].Colour);
    CHECK_EQ(size_t{ 0 }, nav.Addresses[1].Colour);
    CHECK(nav.Addresses[0].Forwarded && nav.Addresses[0].Via == L"a@gmail.example");
    CHECK_EQ(3, nav.Addresses[1].Unread);
    CHECK(nav.Addresses[1].Folders[1].Tag == L"folder|a@gmail.example|sent");
}

TEST(MainModel_FirstTimeTheFirstInboxOpens)
{
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::First);
    CHECK(nav.SelectTag == L"folder|a@gmail.example|inbox");
    CHECK(nav.Addresses[0].Expanded);
    CHECK(!nav.Addresses[1].Expanded);
}

TEST(MainModel_NewMailKeepsWhatIsOpenAndSelected)
{
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"b@outlook.example", L"c@nagel.example" };
    in.Selected = L"folder|b@outlook.example|inbox";
    in.Current = in.Selected;
    in.Expanded = { L"id|b@outlook.example", L"id|gone@x.example" };
    auto nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Again);
    CHECK(nav.SelectTag == L"folder|b@outlook.example|inbox");
    CHECK(!nav.Addresses[0].Expanded);
    CHECK(nav.Addresses[1].Expanded);

    // On Settings, History or the Calendar, or with search results, the
    // selection is left alone: new mail does not take the user to an Inbox.
    in.Selected = L"settings";
    CHECK(BuildNavigation(in).Select == Selection::Keep);
    in.Selected = CalendarTag;
    CHECK(BuildNavigation(in).Select == Selection::Keep);
    in.Selected.clear();
    in.Searching = true;
    CHECK(BuildNavigation(in).Select == Selection::Keep);
}

TEST(MainModel_ANewAccountOpensOnItsInbox)
{
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"c@nagel.example" };
    in.Current = L"add";
    auto nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Added);
    CHECK(nav.SelectTag == L"folder|b@outlook.example|inbox");
    CHECK(nav.Addresses[1].Expanded);
    CHECK(nav.Known.contains(L"b@outlook.example"));

    // Added while on Settings itself: Settings stays.
    in.Current = L"settings";
    in.Selected = L"settings";
    CHECK(BuildNavigation(in).Select == Selection::Keep);
}

TEST(MainModel_ANewAccountOpensOnItsInboxWhenItsFoldersCome)
{
    // Added, it appears at once without folders - a spinner - and its
    // Inbox seconds later: it is still new then, and opens.
    auto mail = Mail();
    auto folders = std::move(mail.Identities[1].Folders);
    mail.Identities[1].Folders.clear();
    NavigationInput in;
    in.Mail = &mail;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"c@nagel.example" };
    in.Current = L"add";
    auto nav = BuildNavigation(in);
    CHECK(nav.Addresses[1].Loading);
    CHECK(nav.Select != Selection::Added);
    CHECK(!nav.Known.contains(L"b@outlook.example"));

    mail.Identities[1].Folders = std::move(folders);
    in.Known = nav.Known;
    nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Added);
    CHECK(nav.SelectTag == L"folder|b@outlook.example|inbox");

    // Gone on to other mail meanwhile: it stays there.
    in.Current = L"folder|a@gmail.example|inbox";
    in.Selected = in.Current;
    CHECK(BuildNavigation(in).Select == Selection::Again);
}

TEST(MainModel_AnAddressShownApartDoesNotTakeTheWindowThere)
{
    // "Show it apart" makes a forwarded address appear on the left, Inbox
    // and all, at once: the folder the user is in stays selected.
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"b@outlook.example" };
    in.Selected = L"folder|b@outlook.example|inbox";
    in.Current = in.Selected;
    auto nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Again);
    CHECK(nav.SelectTag == L"folder|b@outlook.example|inbox");
    CHECK(!nav.Addresses[2].Expanded);
    CHECK(nav.Known.contains(L"c@nagel.example"));
}

TEST(MainModel_AnAccountWithoutFoldersIsLoadingUnlessItFailed)
{
    MailSummary mail;
    IdentitySummary fresh;
    fresh.Address = L"new@gmail.example";
    mail.Identities = { fresh };
    NavigationInput in;
    in.Mail = &mail;
    in.Expanded = { L"id|new@gmail.example" };
    auto nav = BuildNavigation(in);
    CHECK(nav.Addresses[0].Loading);
    CHECK(!nav.Addresses[0].Expanded); // nothing to open out
    CHECK(nav.Select == Selection::Welcome);

    in.Problems = { L"new@gmail.example" };
    CHECK(!BuildNavigation(in).Addresses[0].Loading);
}

TEST(MainModel_DraftsCountWhatTheyHold)
{
    // Drafts are read: their badge is how many there are; others, unread.
    MailSummary mail;
    IdentitySummary gmail;
    gmail.Address = L"a@gmail.example";
    gmail.Folders = { { L"inbox", L"INBOX", 3, L"", 40 }, { L"drafts", L"[Gmail]/Drafts", 0, L"", 2 } };
    mail.Identities = { gmail };
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    auto const& folders = nav.Addresses[0].Folders;
    CHECK_EQ(3, folders[0].Count);
    CHECK_EQ(2, folders[1].Count);
    CHECK_EQ(0, folders[1].Unread);
    // And the host sends how many there are.
    CHECK_EQ(2, MailSummary::FromJson(mail.ToJson()).Identities[0].Folders[1].Total);
}

TEST(MainModel_DraftsWrittenHereAsRows)
{
    auto stored = [](int64_t id, std::wstring subject, std::wstring identity, long long updated)
    {
        Drafts::Content c;
        c.Subject = subject;
        c.To = L"anna@example.se";
        c.Html = L"<p>Hej&nbsp;Anna,</p><p>  vi ses.</p>";
        c.Identity = identity;
        Store::DraftRecord d;
        d.Id = id;
        d.Updated = updated;
        d.MessageId = "<" + std::to_string(id) + "@x>";
        d.Content = c.ToText();
        return d;
    };
    std::vector<Store::DraftRecord> drafts{ stored(7, L"Lunch", L"", 500), stored(8, L"Via", L"c@nagel.example", 400) };
    Store::AccountRecord account;
    account.Address = L"a@gmail.example";
    account.DisplayName = L"Alex";
    auto rows = LocalDraftRows(drafts, 42, account);
    CHECK_EQ(size_t{ 2 }, rows.size());
    CHECK(rows[0].Id == -7 && rows[0].FolderId == 42 && rows[0].Seen);
    // From the account, or the forwarded address it is written as.
    CHECK(rows[0].FromName == L"Alex" && rows[0].FromAddress == L"a@gmail.example");
    CHECK(rows[1].FromAddress == L"c@nagel.example");
    CHECK(rows[0].Subject == L"Lunch" && rows[0].To == L"anna@example.se" && rows[0].Received == 500);
    CHECK(rows[0].Preview.starts_with(L"Hej Anna,"));
    // A forwarded address's Drafts: only those written as it.
    auto theirs = LocalDraftRows(drafts, 42, account, L"c@nagel.example");
    CHECK(theirs.size() == 1 && theirs[0].Id == -8);
}

TEST(MainModel_BadgesGoWithTheMessagesAtOnce)
{
    MailSummary mail;
    IdentitySummary gmail;
    gmail.Address = L"a@gmail.example";
    gmail.Folders = { { L"inbox", L"INBOX", 2, L"", 40 }, { L"drafts", L"[Gmail]/Drafts", 0, L"", 1 },
                      { L"trash", L"[Gmail]/Trash", 1, L"", 5 } };
    mail.Identities = { gmail };
    mail.Flagged = 1;
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    CHECK_EQ(3, nav.Addresses[0].Unread);

    Uncount(nav, { { L"folder|a@gmail.example|inbox", true, true },
                   { L"folder|a@gmail.example|drafts", false, false },
                   { L"folder|a@gmail.example|trash", true, false } });
    auto const& folders = nav.Addresses[0].Folders;
    CHECK(folders[0].Unread == 1 && folders[0].Count == 1); // one unread fewer
    CHECK_EQ(0, folders[1].Count);                           // Drafts: one fewer held
    CHECK(folders[2].Unread == 0);                           // Trash's own count only
    CHECK_EQ(2, nav.Addresses[0].Unread);                    // the Inbox's, not Trash's
    CHECK_EQ(0, nav.FlaggedCount);
    // Never below none.
    Uncount(nav, { { L"folder|a@gmail.example|drafts", false, false } });
    CHECK_EQ(0, nav.Addresses[0].Folders[1].Count);
}

TEST(MainModel_MovingAnAddress)
{
    std::vector<std::wstring> order{ L"a", L"b", L"c", L"d" };
    CHECK((MoveAddress(order, L"d", L"a", false) == std::vector<std::wstring>{ L"d", L"a", L"b", L"c" }));
    CHECK((MoveAddress(order, L"a", L"c", true) == std::vector<std::wstring>{ L"b", L"c", L"a", L"d" }));
    CHECK((MoveAddress(order, L"b", L"b", true) == order));
    CHECK((MoveAddress(order, L"b", L"gone", true) == order));

    auto mail = Mail();
    CHECK((AddressesInOrder(mail, { L"b@outlook.example" }) ==
           std::vector<std::wstring>{ L"b@outlook.example", L"a@gmail.example", L"c@nagel.example" }));
}

namespace
{
    std::vector<LeftEntry> Left(std::initializer_list<LeftEntry> entries) { return entries; }
}

TEST(MainModel_GroupsOfAddresses)
{
    // a, b, c as the accounts list them; b and c in a group placed first.
    auto mail = Mail();
    AppSettings settings;
    settings.AddressOrder = { L"group|1", L"c@nagel.example", L"a@gmail.example" };
    settings.AddressGroups = { { L"1", { L"b@outlook.example", L"c@nagel.example" } } };
    auto entries = ArrangeAddresses(mail, settings);
    // In the group, the user's order first, then the ones it does not name.
    CHECK((entries == Left({ { L"1", { L"c@nagel.example", L"b@outlook.example" } }, { L"", { L"a@gmail.example" } } })));

    // The navigation: the group at the top, holding its two.
    NavigationInput in;
    in.Mail = &mail;
    in.Order = settings.AddressOrder;
    in.Groups = settings.AddressGroups;
    auto nav = BuildNavigation(in);
    CHECK((Shown(nav) == std::vector<std::wstring>{ L"c@nagel.example", L"b@outlook.example", L"a@gmail.example" }));
    CHECK_EQ(size_t{ 2 }, nav.Slots.size());
    CHECK(nav.Slots[0].Group && !nav.Slots[1].Group && nav.Slots[1].Index == 2);
    CHECK(nav.Groups[0].Id == L"1");
    CHECK((nav.Groups[0].Members == std::vector<size_t>{ 0, 1 }));
    CHECK(nav.Addresses[0].Group == L"1" && nav.Addresses[2].Group.empty());
    // The first address shown opens first, inside its group.
    CHECK(nav.SelectTag == L"folder|c@nagel.example|inbox");

    // Saved as shown: the group's place, then its addresses.
    SaveArrangement(settings, entries);
    CHECK((settings.AddressOrder ==
           std::vector<std::wstring>{ L"group|1", L"c@nagel.example", L"b@outlook.example", L"a@gmail.example" }));
    CHECK((settings.AddressGroups[0].Members == std::vector<std::wstring>{ L"c@nagel.example", L"b@outlook.example" }));
}

TEST(MainModel_DraggingIntoAndOutOfGroups)
{
    auto entries = Left({ { L"", { L"a" } }, { L"1", { L"b", L"c" } }, { L"", { L"d" } } });
    // Dropped on the group: into it, at the end.
    CHECK((MoveEntry(entries, L"a", L"group|1", Place::Into) ==
           Left({ { L"1", { L"b", L"c", L"a" } }, { L"", { L"d" } } })));
    // Beside an address in it: into it, there.
    CHECK((MoveEntry(entries, L"d", L"b", Place::Before) == Left({ { L"", { L"a" } }, { L"1", { L"d", L"b", L"c" } } })));
    // Beside one on its own: out of the group.
    CHECK((MoveEntry(entries, L"c", L"a", Place::Before) ==
           Left({ { L"", { L"c" } }, { L"", { L"a" } }, { L"1", { L"b" } }, { L"", { L"d" } } })));
    // Beside the group: on its own, before or after it.
    CHECK((MoveEntry(entries, L"d", L"group|1", Place::Before) ==
           Left({ { L"", { L"a" } }, { L"", { L"d" } }, { L"1", { L"b", L"c" } } })));
    // The last one out leaves the group there, empty.
    auto emptied = MoveEntry(MoveEntry(entries, L"b", L"d", Place::After), L"c", L"d", Place::After);
    CHECK((emptied == Left({ { L"", { L"a" } }, { L"1", {} }, { L"", { L"d" } }, { L"", { L"c" } }, { L"", { L"b" } } })));
    // A group moves whole, beside the top-level entry - never into another.
    CHECK((MoveEntry(entries, L"group|1", L"a", Place::Before) ==
           Left({ { L"1", { L"b", L"c" } }, { L"", { L"a" } }, { L"", { L"d" } } })));
    auto two = Left({ { L"1", { L"b" } }, { L"2", { L"c" } } });
    CHECK((MoveEntry(two, L"group|2", L"b", Place::Before) == Left({ { L"2", { L"c" } }, { L"1", { L"b" } } })));
    CHECK((MoveEntry(two, L"group|2", L"group|1", Place::Into) == two));
    // Onto itself or its own address, or something not there: no change.
    CHECK((MoveEntry(entries, L"group|1", L"b", Place::After) == entries));
    CHECK((MoveEntry(entries, L"a", L"gone", Place::After) == entries));

    // What Move up and down go among.
    CHECK((EntriesBeside(entries, L"c") == std::vector<std::wstring>{ L"b", L"c" }));
    CHECK((EntriesBeside(entries, L"a") == std::vector<std::wstring>{ L"a", L"group|1", L"d" }));
    CHECK((EntriesBeside(entries, L"group|1") == std::vector<std::wstring>{ L"a", L"group|1", L"d" }));
    CHECK(GroupOf(entries, L"c") == L"1" && GroupOf(entries, L"a").empty());
}

TEST(MainModel_WhereADropLands)
{
    // On its own: the upper half before it, the lower half after it.
    auto spot = DropOnAddress(L"a", L"", true, true, 5, 40);
    CHECK(spot.Target == L"a" && spot.Where == Place::Before && !spot.Outside);
    CHECK(DropOnAddress(L"a", L"", true, true, 35, 40).Where == Place::After);
    // Opened out: anywhere over its folders is after it.
    CHECK(DropOnAddress(L"a", L"", true, true, 150, 200).Where == Place::After);

    // A group's first: its top edge is just before the group.
    spot = DropOnAddress(L"b", L"1", true, false, 5, 40);
    CHECK(spot.Target == L"group|1" && spot.Where == Place::Before && spot.Outside);
    spot = DropOnAddress(L"b", L"1", true, false, 15, 40);
    CHECK(spot.Target == L"b" && spot.Where == Place::Before && !spot.Outside);
    // Its last: the bottom edge, below its folders too, is just after it.
    spot = DropOnAddress(L"c", L"1", false, true, 195, 200);
    CHECK(spot.Target == L"group|1" && spot.Where == Place::After && spot.Outside);
    CHECK(!DropOnAddress(L"c", L"1", false, true, 150, 200).Outside);
    // One in the middle: never outside.
    CHECK(!DropOnAddress(L"d", L"1", false, false, 2, 40).Outside);
    CHECK(!DropOnAddress(L"d", L"1", false, false, 39, 40).Outside);

    // An address let go just after its own group leaves it.
    auto entries = Left({ { L"1", { L"b", L"c" } }, { L"", { L"d" } } });
    CHECK((MoveEntry(entries, L"c", L"group|1", Place::After) ==
           Left({ { L"1", { L"b" } }, { L"", { L"c" } }, { L"", { L"d" } } })));
}

TEST(MainModel_MakingAndRemovingGroups)
{
    auto mail = Mail();
    AppSettings settings;
    // A new group where the address was, holding it.
    auto id = NewGroup(settings, mail, L"b@outlook.example");
    CHECK(id == L"1");
    CHECK((ArrangeAddresses(mail, settings) == Left({ { L"", { L"a@gmail.example" } }, { L"1", { L"b@outlook.example" } },
                                                     { L"", { L"c@nagel.example" } } })));
    // One made from an address in a group: just after that group.
    settings.AddressGroups[0].Members.push_back(L"c@nagel.example");
    SaveArrangement(settings, ArrangeAddresses(mail, settings));
    CHECK(NewGroup(settings, mail, L"c@nagel.example") == L"2");
    CHECK((ArrangeAddresses(mail, settings) == Left({ { L"", { L"a@gmail.example" } }, { L"1", { L"b@outlook.example" } },
                                                     { L"2", { L"c@nagel.example" } } })));
    // Out of its group: just after it - and the group, empty, is gone.
    LeaveGroup(settings, mail, L"b@outlook.example");
    CHECK((ArrangeAddresses(mail, settings) == Left({ { L"", { L"a@gmail.example" } }, { L"", { L"b@outlook.example" } },
                                                     { L"2", { L"c@nagel.example" } } })));
    CHECK_EQ(size_t{ 1 }, settings.AddressGroups.size());
    // A group removed: its addresses stay where it was.
    RemoveGroup(settings, mail, L"2");
    CHECK(settings.AddressGroups.empty());
    CHECK((ArrangeAddresses(mail, settings) == Left({ { L"", { L"a@gmail.example" } }, { L"", { L"b@outlook.example" } },
                                                     { L"", { L"c@nagel.example" } } })));
    // An address named in two groups is in the first only.
    settings.AddressGroups = { { L"1", { L"a@gmail.example" } }, { L"2", { L"a@gmail.example" } } };
    CHECK((ArrangeAddresses(mail, settings) == Left({ { L"1", { L"a@gmail.example" } }, { L"", { L"b@outlook.example" } },
                                                     { L"", { L"c@nagel.example" } }, { L"2", {} } })));
}

TEST(MainModel_BackGoesToThePageBefore)
{
    ViewState view;
    CHECK(!view.CanGoBack());
    view.Navigate(L"folder|a|inbox");
    view.Open(7);
    view.Navigate(L"folder|a|sent");
    CHECK_EQ(int64_t{ 0 }, view.OpenMessage()); // a new page, no message open
    view.Navigate(L"folder|a|sent");             // the same again: no step back to it
    view.NavigateAway();
    CHECK(view.Current().empty());

    // Back skips a page that has gone.
    auto exists = [](std::wstring const& tag) { return tag != L"folder|a|sent"; };
    CHECK(view.Back(exists) == L"folder|a|inbox");
    CHECK(view.Current() == L"folder|a|inbox");
    CHECK(!view.CanGoBack());
    CHECK(!view.Back(exists));
}

TEST(MainModel_EachListKeepsTheMessageLastOpenInIt)
{
    ViewState view;
    view.Navigate(L"folder|a|inbox");
    view.Open(7, L"inbox of a");
    view.Navigate(L"history"); // away, and the Inbox still knows
    CHECK_EQ(int64_t{ 0 }, view.OpenMessage());
    CHECK_EQ(int64_t{ 7 }, view.LastOpenIn(L"inbox of a"));
    CHECK_EQ(int64_t{ 0 }, view.LastOpenIn(L"sent of a"));

    view.Navigate(L"folder|a|sent");
    view.Open(9, L"sent of a");
    CHECK_EQ(int64_t{ 7 }, view.LastOpenIn(L"inbox of a")); // each list its own
    CHECK_EQ(int64_t{ 9 }, view.LastOpenIn(L"sent of a"));
    view.Open(5); // from a search: no list keeps it
    CHECK_EQ(int64_t{ 9 }, view.LastOpenIn(L"sent of a"));
    CHECK_EQ(int64_t{ 5 }, view.OpenMessage());
}

TEST(MainModel_AddAccountIsUnderSettingsAndNotGoneBackTo)
{
    ViewState view;
    view.Navigate(L"folder|a|inbox");
    view.NavigateToAdd();
    CHECK(view.Current() == L"add");
    view.NavigateToAdd(); // again: Add account is not stacked on itself
    view.NavigateToSettings();
    CHECK(view.Current() == L"settings");
    view.Navigate(L"folder|b|inbox");
    // Back from there: Settings, then the Inbox Add account was opened from
    // - Add account itself is not gone back to.
    auto any = [](auto&&) { return true; };
    CHECK(view.Back(any) == L"settings");
    CHECK(view.Back(any) == L"folder|a|inbox");
    CHECK(!view.CanGoBack());
}

TEST(MainModel_RememberedOnlyOnceRestored)
{
    AppSettings settings;
    settings.LastMessage = 42;
    settings.LastView = L"folder|a|inbox";
    ViewState view;
    view.Navigate(L"folder|b|inbox"); // on its way to where it was
    CHECK(!view.Remember(settings));
    CHECK_EQ(42LL, settings.LastMessage);

    view.Restored();
    view.Navigate(L"folder|a|inbox");
    view.Open(43);
    CHECK(view.Remember(settings));
    CHECK_EQ(43LL, settings.LastMessage);
    CHECK(settings.LastView == L"folder|a|inbox");
    CHECK(!view.Remember(settings)); // nothing new
    view.Navigate(L"settings");
    CHECK(view.Remember(settings));
    CHECK_EQ(0LL, settings.LastMessage);
}

TEST(MainModel_RestoresTheMessageOrElseThePage)
{
    AppSettings settings;
    settings.LastMessage = 42;
    settings.LastView = L"folder|a|inbox";
    auto plan = PlanRestore(settings, [](int64_t id) { return id == 42; });
    CHECK_EQ(int64_t{ 42 }, plan.Message);
    plan = PlanRestore(settings, [](int64_t) { return false; }); // deleted since
    CHECK_EQ(int64_t{ 0 }, plan.Message);
    CHECK(plan.Tag == L"folder|a|inbox");
}

TEST(MainModel_ColumnWidths)
{
    CHECK_EQ(340.0, ListWidth(340, 1600));
    CHECK_EQ(640.0, ListWidth(900, 1000)); // the message keeps 360
    CHECK_EQ(260.0, ListWidth(900, 400));  // a row needs 260 still
    CHECK_EQ(260.0, ListWidth(100, 1600));
    CHECK_EQ(300.0, PaneWidth(300, 0));    // not laid out yet: no room limit
    CHECK_EQ(200.0, PaneWidth(50, 1600));
    CHECK_EQ(600.0, PaneWidth(900, 3000));
    CHECK_EQ(360.0, PaneWidth(500, 1000)); // the mail keeps 640

    auto wide = LayOut(false, true, 340);
    CHECK(wide.ListVisible && wide.ReadingVisible && wide.Splitter && !wide.BackButton);
    CHECK(!wide.List.Star && wide.List.Pixels == 340 && wide.Reading.Star);
    auto narrowList = LayOut(true, false, 340);
    CHECK(narrowList.ListVisible && !narrowList.ReadingVisible && !narrowList.Splitter);
    CHECK(narrowList.List.Star && narrowList.Reading.Pixels == 0);
    auto narrowReading = LayOut(true, true, 340);
    CHECK(!narrowReading.ListVisible && narrowReading.ReadingVisible && narrowReading.BackButton);
}

TEST(MainModel_WhatARowShows)
{
    Store::MessageRecord m;
    m.FromName = L"Anna";
    m.FromAddress = L"anna@example.se";
    m.To = L"you@example.se";
    m.Preview = L"Hej";
    m.Size = 2048;
    AppSettings settings; // preview and date, by default
    auto row = RowOf(m, settings);
    CHECK(row.Sender == L"Anna");
    CHECK(row.SenderAddress.empty() && row.To.empty());
    CHECK(row.Preview && row.Date && !row.Size);

    settings.ListSenderAddress = settings.ListRecipients = settings.ListSize = true;
    settings.ListPreview = settings.ListDate = false;
    row = RowOf(m, settings);
    CHECK(row.SenderAddress == L"anna@example.se" && row.To == L"you@example.se");
    CHECK(!row.Preview && !row.Date && row.Size);

    // No name: the address is the sender, not shown twice.
    m.FromName.clear();
    row = RowOf(m, settings);
    CHECK(row.Sender == L"anna@example.se" && row.SenderAddress.empty());

    // The sender's picture: their initial on their colour, the reading
    // page's - and a brand's logo where the mail passed as it.
    CHECK(row.Picture && row.Initial == L"A" && row.Colour.size() == 7 && row.Brand.empty());
    m.FromName = L"\u00e5sa";
    m.Brand = "example.se";
    row = RowOf(m, settings);
    CHECK(row.Initial == L"\u00c5" && row.Brand == "example.se");
    settings.ListPictures = false;
    CHECK(!RowOf(m, settings).Picture);
}

TEST(MainModel_SuggestedAddressesToLookOver)
{
    auto review = ReviewAddresses({ { L"b@nagel.example", 4 }, { L"a@nagel.example", 9 }, { L"C@nagel.example", 4 } },
                                  { L"z@club.example", L"c@nagel.example", L"m@club.example" });
    // Waiting: most mail first; one said no to is not waiting.
    CHECK_EQ(size_t{ 2 }, review.Waiting.size());
    CHECK(review.Waiting[0].Address == L"a@nagel.example" && review.Waiting[0].Messages == 9);
    CHECK(review.Waiting[1].Address == L"b@nagel.example");
    CHECK(review.Bar && review.Bar->Address == L"a@nagel.example");
    CHECK((review.Dismissed == std::vector<std::wstring>{ L"c@nagel.example", L"m@club.example", L"z@club.example" }));

    auto none = ReviewAddresses({}, {});
    CHECK(none.Empty() && !none.Bar);
    auto onlyDismissed = ReviewAddresses({}, { L"x@y.example" });
    CHECK(!onlyDismissed.Empty() && !onlyDismissed.Bar);
}

TEST(MainModel_AnAnswerShowsAtOnce)
{
    AddressAnswers answers;
    std::vector<std::pair<std::wstring, int>> suggested{ { L"a@nagel.example", 9 }, { L"b@nagel.example", 4 } };
    std::vector<std::wstring> dismissed{ L"z@club.example" };

    // Not mine: out of the waiting, into the dismissed - before the store
    // has it, and while it still does not.
    answers.Give(1, L"A@nagel.example", AddressAnswers::Answer::NotMine);
    auto review = answers.Review(1, suggested, dismissed);
    CHECK_EQ(size_t{ 1 }, review.Waiting.size());
    CHECK(review.Bar && review.Bar->Address == L"b@nagel.example");
    CHECK((review.Dismissed == std::vector<std::wstring>{ L"a@nagel.example", L"z@club.example" }));
    CHECK(answers.Pending());
    // Another account is not touched.
    CHECK_EQ(size_t{ 2 }, answers.Review(2, suggested, dismissed).Waiting.size());

    // The store has taken it: the answer is let go.
    suggested.erase(suggested.begin());
    dismissed.insert(dismissed.begin(), L"a@nagel.example");
    review = answers.Review(1, suggested, dismissed);
    CHECK_EQ(size_t{ 2 }, review.Dismissed.size());
    CHECK(!answers.Pending());

    // Undo: out of the dismissed at once; back among the waiting when the
    // store suggests it again.
    answers.Give(1, L"z@club.example", AddressAnswers::Answer::Undo);
    review = answers.Review(1, suggested, dismissed);
    CHECK((review.Dismissed == std::vector<std::wstring>{ L"a@nagel.example" }));
    dismissed = { L"a@nagel.example" };
    answers.Review(1, suggested, dismissed);
    CHECK(!answers.Pending());

    // Show it apart: gone from the waiting; an identity not saved puts it back.
    answers.Give(1, L"b@nagel.example", AddressAnswers::Answer::ShowApart);
    CHECK(answers.Review(1, suggested, dismissed).Waiting.empty());
    answers.Forget(L"b@nagel.example");
    CHECK_EQ(size_t{ 1 }, answers.Review(1, suggested, dismissed).Waiting.size());
}

TEST(MainModel_WhichFoldersMayBeDeleted)
{
    auto folder = [](int64_t id, std::string raw, std::string role, bool selectable = true, int total = 0)
    {
        Store::FolderRecord f;
        f.Id = id;
        f.RawName = raw;
        f.Name = std::wstring(raw.begin(), raw.end());
        f.Role = role;
        f.Selectable = selectable;
        f.Total = total;
        return f;
    };
    std::vector<Store::FolderRecord> outlook{ folder(1, "INBOX", "inbox"), folder(2, "Sent", "sent"),
                                              folder(3, "Kvitton", "", true, 12), folder(4, "Kvitton/2026", ""),
                                              folder(5, "Resor", "", true, 4) };
    CHECK(!PlanFolderDeletion(L"inbox", outlook));
    CHECK(!PlanFolderDeletion(L"sent", outlook));
    CHECK(!PlanFolderDeletion(L"Kvitton", outlook)); // it holds a folder
    CHECK(!PlanFolderDeletion(L"gone", outlook));
    auto plan = PlanFolderDeletion(L"Resor", outlook);
    CHECK(plan && plan->FolderId == 5 && plan->Name == L"Resor" && plan->Messages == 4 && !plan->KeptInAllMail);
    CHECK(PlanFolderDeletion(L"Kvitton/2026", outlook));

    // Gmail: a label - its mail stays in All Mail; [Gmail] itself is no
    // folder of the user's.
    std::vector<Store::FolderRecord> gmail{ folder(1, "INBOX", "inbox"), folder(2, "[Gmail]", "", false),
                                            folder(3, "[Gmail]/All Mail", "all"), folder(4, "Sent Items", "", true, 22) };
    plan = PlanFolderDeletion(L"Sent Items", gmail);
    CHECK(plan && plan->KeptInAllMail && plan->Messages == 22);
    CHECK(!PlanFolderDeletion(L"[Gmail]", gmail));
}

TEST(MainModel_FolderIcons)
{
    CHECK(std::wstring(FolderGlyph(L"trash")) == L"\uE74D");
    CHECK(std::wstring(FolderGlyph(L"junk")) == L"\uE730");
    CHECK(std::wstring(FolderGlyph(L"inbox")) == L"\uE715");
    // A folder of the user's named Trash is no bin: only the server's own.
    CHECK(std::wstring(FolderGlyph(L"Trash")) == L"\uE8B7");
}

TEST(MainModel_JunkAndNotJunk)
{
    auto folder = [](int64_t id, std::string raw, std::string role)
    {
        Store::FolderRecord f;
        f.Id = id;
        f.AccountId = 1;
        f.RawName = raw;
        f.Role = role;
        return f;
    };
    std::vector<Store::FolderRecord> gmail{ folder(1, "INBOX", "inbox"), folder(2, "[Gmail]/Spam", "junk"),
                                            folder(3, "[Gmail]/Sent Mail", "sent"), folder(4, "Kvitton", ""),
                                            folder(5, "[Gmail]/Trash", "trash") };
    using Kind = JunkAction::Kind;
    auto inInbox = PlanJunk(gmail[0], gmail);
    CHECK(inInbox.What == Kind::MarkJunk && inInbox.TargetFolderId == 2);
    CHECK(PlanJunk(gmail[3], gmail).What == Kind::MarkJunk);
    CHECK(PlanJunk(gmail[4], gmail).What == Kind::MarkJunk);
    auto inSpam = PlanJunk(gmail[1], gmail);
    CHECK(inSpam.What == Kind::NotJunk && inSpam.TargetFolderId == 1);
    // What the user sent is not junk; without a Junk folder there is none.
    CHECK(PlanJunk(gmail[2], gmail).What == Kind::None);
    std::vector<Store::FolderRecord> noJunk{ folder(1, "INBOX", "inbox") };
    CHECK(PlanJunk(noJunk[0], noJunk).What == Kind::None);
}

TEST(MainModel_GmailLabelsLookLikeLabels)
{
    // Not a label: the special folders, Gmail's own, and any folder where
    // the account has none.
    CHECK(std::wstring(FolderGlyph(L"Sent Items", true)) == L"\uE8EC");
    CHECK(std::wstring(FolderGlyph(L"[Mailbox]/To Watch", true)) == L"\uE8EC");
    CHECK(std::wstring(FolderGlyph(L"[Gmail]/Important", true)) == L"\uE8B7");
    CHECK(std::wstring(FolderGlyph(L"[Gmail]", true)) == L"\uE8B7"); // holds Gmail's own
    CHECK(std::wstring(FolderGlyph(L"all", true)) == L"\uE8B7");
    CHECK(std::wstring(FolderGlyph(L"trash", true)) == L"\uE74D");
    CHECK(std::wstring(FolderGlyph(L"Sent Items", false)) == L"\uE8B7");

    // The Gmail account and the address forwarded into it have labels; the
    // Outlook account has folders.
    auto mail = Mail();
    mail.Identities[0].Folders.push_back({ L"all", L"All Mail", 0 });
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    CHECK(nav.Addresses[0].Labels);
    CHECK(!nav.Addresses[1].Labels);
    CHECK(nav.Addresses[2].Labels);

    Store::FolderRecord all;
    all.Role = "all";
    CHECK(UsesLabels({ Store::FolderRecord{}, all }));
    CHECK(!UsesLabels({ Store::FolderRecord{} }));
}

TEST(MainModel_GmailsOwnFoldersAreNotTheUsers)
{
    CHECK(IsGmailOwn(L"[Gmail]"));
    CHECK(IsGmailOwn(L"[Gmail]/Important"));
    CHECK(IsGmailOwn(L"[Google Mail]/Important"));
    CHECK(!IsGmailOwn(L"[Gmail]old"));
    CHECK(!IsGmailOwn(L"[Mailbox]/To Watch"));
    CHECK(std::wstring(FolderGlyph(L"[Google Mail]/Important", true)) == L"\uE8B7");

    auto folder = [](int64_t id, std::string raw, std::string role)
    {
        Store::FolderRecord f;
        f.Id = id;
        f.RawName = raw;
        f.Role = role;
        return f;
    };
    // Important has no role of its own on Gmail - and is still Gmail's.
    std::vector<Store::FolderRecord> gmail{ folder(1, "INBOX", "inbox"), folder(2, "[Gmail]/All Mail", "all"),
                                            folder(3, "[Gmail]/Important", ""), folder(4, "[Google Mail]/Important", ""),
                                            folder(5, "Notes", "") };
    CHECK(!PlanFolderDeletion(L"[Gmail]/Important", gmail));
    CHECK(!PlanFolderDeletion(L"[Google Mail]/Important", gmail));
    CHECK(PlanFolderDeletion(L"Notes", gmail));
}

TEST(MainModel_FoldersInsideFolders)
{
    MailSummary mail;
    IdentitySummary gmail;
    gmail.Address = L"a@gmail.example";
    gmail.Folders = { { L"inbox", L"INBOX", 0 },
                      { L"[Gmail]", L"[Gmail]", 0 },
                      { L"[Gmail]/Important", L"Important", 5, L"[Gmail]" },
                      { L"[Mailbox]", L"[Mailbox]", 0 },
                      { L"[Mailbox]/Later", L"Later", 0, L"[Mailbox]" },
                      { L"[Mailbox]/To Watch", L"To Watch", 1, L"[Mailbox]" },
                      { L"[Mailbox]/To Watch/Films", L"Films", 0, L"[Mailbox]/To Watch" },
                      { L"Orphan/Child", L"Child", 0, L"Orphan" },
                      { L"all", L"All Mail", 0 } };
    mail.Identities = { gmail };
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    auto const& folders = nav.Addresses[0].Folders;
    std::vector<std::wstring> top;
    for (auto const& f : folders) top.push_back(f.Key);
    // Gmail's own stay at the top; the user's go inside their parent; one
    // whose parent is not listed stays at the top.
    CHECK((top == std::vector<std::wstring>{ L"inbox", L"[Gmail]", L"[Gmail]/Important", L"[Mailbox]", L"Orphan/Child", L"all" }));
    auto const& mailbox = folders[3];
    CHECK_EQ(size_t{ 2 }, mailbox.Folders.size());
    CHECK(mailbox.Folders[1].Name == L"To Watch" && mailbox.Folders[1].Unread == 1);
    CHECK(mailbox.Folders[1].Folders[0].Tag == L"folder|a@gmail.example|[Mailbox]/To Watch/Films");
    CHECK(!mailbox.Expanded); // closed until opened

    // Opened out as the user left it - and around what is selected.
    in.Expanded = { L"folder|a@gmail.example|[Mailbox]" };
    CHECK(BuildNavigation(in).Addresses[0].Folders[3].Expanded);
    in.Expanded.clear();
    in.Selected = L"folder|a@gmail.example|[Mailbox]/To Watch/Films";
    nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Again);
    CHECK(nav.Addresses[0].Folders[3].Expanded && nav.Addresses[0].Folders[3].Folders[1].Expanded);
}

TEST(MainModel_MakingAFolder)
{
    auto folder = [](std::string raw, std::string role, bool selectable = true)
    {
        Store::FolderRecord f;
        f.RawName = raw;
        f.Name = Imap::DecodeFolderName(raw);
        f.Role = role;
        f.Selectable = selectable;
        return f;
    };
    using Problem = FolderCreation::Problem;
    std::vector<Store::FolderRecord> gmail{ folder("INBOX", "inbox"), folder("[Gmail]", "", false),
                                            folder("[Gmail]/All Mail", "all"), folder("[Gmail]/Important", ""),
                                            folder("[Mailbox]", ""), folder("Kvitton", "") };

    // Inside a label of the user's, by the server's name for it.
    auto plan = PlanFolderCreation(L"[Mailbox]", L"  Resor  ", gmail);
    CHECK(plan.Why == Problem::None);
    CHECK(plan.RawName == "[Mailbox]/Resor" && plan.Name == L"[Mailbox]/Resor");
    plan = PlanFolderCreation(L"", L"Räkningar", gmail);
    CHECK(plan.RawName == "R&AOQ-kningar" && plan.Name == L"Räkningar");

    CHECK(PlanFolderCreation(L"[Mailbox]", L" ", gmail).Why == Problem::Empty);
    CHECK(PlanFolderCreation(L"[Mailbox]", L"a/b", gmail).Why == Problem::Delimiter);
    CHECK(PlanFolderCreation(L"", L"kvitton", gmail).Why == Problem::Exists);
    // Not inside Gmail's own, nor - on Gmail - the Inbox.
    CHECK(PlanFolderCreation(L"[Gmail]/Important", L"x", gmail).Why == Problem::NotHere);
    CHECK(!CanHoldNewFolder(L"inbox", gmail));
    CHECK(CanHoldNewFolder(L"", gmail) && CanHoldNewFolder(L"Kvitton", gmail));

    // Outlook: folders under the Inbox, with its own separator.
    std::vector<Store::FolderRecord> outlook{ folder("INBOX", "inbox"), folder("Sent", "sent") };
    outlook[0].Delimiter = outlook[1].Delimiter = L'.';
    CHECK(CanHoldNewFolder(L"inbox", outlook));
    plan = PlanFolderCreation(L"inbox", L"Kvitton", outlook);
    CHECK(plan.Why == Problem::None && plan.RawName == "INBOX.Kvitton");
    CHECK(PlanFolderCreation(L"sent", L"x", outlook).Why == Problem::NotHere);
}

TEST(MainModel_FoldersInTheUsersOrder)
{
    MailSummary mail;
    IdentitySummary gmail;
    gmail.Address = L"a@gmail.example";
    gmail.Folders = { { L"inbox", L"INBOX", 0 }, { L"drafts", L"Drafts", 0 }, { L"sent", L"Sent", 0 },
                      { L"junk", L"Spam", 0 }, { L"[Mailbox]", L"[Mailbox]", 0 },
                      { L"[Mailbox]/Later", L"Later", 0, L"[Mailbox]" }, { L"[Mailbox]/To Buy", L"To Buy", 0, L"[Mailbox]" } };
    mail.Identities = { gmail };
    NavigationInput in;
    in.Mail = &mail;
    auto keys = [](std::vector<NavFolder> const& folders)
    {
        std::vector<std::wstring> out;
        for (auto const& f : folders) out.push_back(f.Key);
        return out;
    };

    // Spam up to the top, below the Inbox: one move, each level apart.
    auto address = BuildNavigation(in).Addresses[0];
    auto order = MoveFolder(address, L"junk", L"inbox", true);
    in.FolderOrder[L"a@gmail.example"] = order;
    address = BuildNavigation(in).Addresses[0];
    CHECK((keys(address.Folders) == std::vector<std::wstring>{ L"inbox", L"junk", L"drafts", L"sent", L"[Mailbox]" }));

    // Inside [Mailbox]: To Buy before Later.
    in.FolderOrder[L"a@gmail.example"] = MoveFolder(address, L"[Mailbox]/To Buy", L"[Mailbox]/Later", false);
    address = BuildNavigation(in).Addresses[0];
    CHECK((keys(address.Folders[4].Folders) == std::vector<std::wstring>{ L"[Mailbox]/To Buy", L"[Mailbox]/Later" }));
    CHECK(keys(address.Folders)[1] == L"junk"); // the top level as it was

    // Not across levels; beside is its own level.
    CHECK((MoveFolder(address, L"[Mailbox]/Later", L"inbox", false) == in.FolderOrder[L"a@gmail.example"]));
    CHECK((FoldersBeside(address, L"[Mailbox]/Later") == std::vector<std::wstring>{ L"[Mailbox]/To Buy", L"[Mailbox]/Later" }));

    // A folder new since - or Promotions - right after the one before it in
    // the server's list: here, the Inbox.
    mail.Identities[0].Folders.insert(mail.Identities[0].Folders.begin() + 1, { L"Kvitton", L"Kvitton", 0 });
    mail.Identities[0].Folders.insert(mail.Identities[0].Folders.begin() + 2, { L"*promotions", L"Promotions", 0 });
    auto shown = keys(BuildNavigation(in).Addresses[0].Folders);
    CHECK((std::vector<std::wstring>(shown.begin(), shown.begin() + 4) ==
           std::vector<std::wstring>{ L"inbox", L"Kvitton", L"*promotions", L"junk" }));
}

TEST(MainModel_AFolderBeingMarkedReadShowsIt)
{
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Marking = { L"folder|a@gmail.example|inbox" };
    auto nav = BuildNavigation(in);
    CHECK(nav.Addresses[0].Folders[0].Marking);
    CHECK(!nav.Addresses[0].Folders[1].Marking);
    CHECK(!nav.Addresses[1].Folders[0].Marking);
    in.Marking.clear(); // the host is done
    CHECK(!BuildNavigation(in).Addresses[0].Folders[0].Marking);
}

TEST(MainModel_FlaggedMail)
{
    auto hit = [](std::string id, std::string role, std::wstring address = L"a@gmail.example")
    {
        Store::SearchHit h;
        h.Message.MessageId = id;
        h.FolderRole = role;
        h.Address = address;
        return h;
    };
    // Newest first, as search gives them: the same message under Important
    // and in the Inbox once, as the Inbox's; Spam and Trash left out.
    auto list = FlaggedList({ hit("<a@x>", ""), hit("<b@x>", "junk"), hit("<a@x>", "inbox"), hit("", "sent"),
                              hit("", "sent"), hit("<c@x>", "trash"), hit("<a@x>", "inbox", L"b@outlook.example") });
    CHECK_EQ(size_t{ 4 }, list.size());
    CHECK(list[0].Message.MessageId == "<a@x>" && list[0].FolderRole == "inbox");
    CHECK(list[1].FolderRole == "sent" && list[2].FolderRole == "sent"); // no Message-ID: each its own
    CHECK(list[3].Address == L"b@outlook.example"); // another account's copy is its own

    // Selected, it stays selected as the list is made again.
    auto mail = Mail();
    NavigationInput in;
    in.Mail = &mail;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"b@outlook.example", L"c@nagel.example" };
    in.Selected = L"flagged";
    auto nav = BuildNavigation(in);
    CHECK(nav.Select == Selection::Again && nav.SelectTag == L"flagged");
}

TEST(MainModel_FlaggedCountAndHidden)
{
    auto mail = Mail();
    mail.Flagged = 3;
    NavigationInput in;
    in.Mail = &mail;
    auto nav = BuildNavigation(in);
    CHECK(nav.Flagged && nav.FlaggedCount == 3);

    // Hidden in Settings: not there - and, selected, the first Inbox opens.
    in.ShowFlagged = false;
    in.Known = std::set<std::wstring>{ L"a@gmail.example", L"b@outlook.example", L"c@nagel.example" };
    in.Selected = L"flagged";
    nav = BuildNavigation(in);
    CHECK(!nav.Flagged);
    CHECK(nav.Select == Selection::First);

    // No accounts: nothing to flag.
    MailSummary none;
    in.Mail = &none;
    in.ShowFlagged = true;
    CHECK(!BuildNavigation(in).Flagged);
}

TEST(MainModel_Unsubscribing)
{
    using Kind = Unsubscribe::Kind;
    auto plan = PlanUnsubscribe("<mailto:u@shop.example?subject=unsub>, <https://shop.example/u?id=1>",
                                "List-Unsubscribe=One-Click");
    CHECK(plan.How == Kind::OneClick && plan.Target == L"https://shop.example/u?id=1");
    plan = PlanUnsubscribe("<mailto:u@shop.example?subject=unsub>, <https://shop.example/u?id=1>", "");
    CHECK(plan.How == Kind::Mail && plan.Target == L"mailto:u@shop.example?subject=unsub");
    plan = PlanUnsubscribe("<https://shop.example/u>", "");
    CHECK(plan.How == Kind::Web);
    // Never plain http; nothing to go by: nothing.
    CHECK(PlanUnsubscribe("<http://shop.example/u>", "List-Unsubscribe=One-Click").How == Kind::None);
    CHECK(PlanUnsubscribe("", "").How == Kind::None);
    CHECK(std::wstring(FolderGlyph(L"*promotions", true)) == L"\uE719");
}

TEST(MainModel_TheListIsEditedNotMadeAgain)
{
    // A sender's mail gone, a new message on top: out, then in.
    auto edit = PlanListEdit({ 10, 9, 8, 7, 6 }, { 11, 10, 8, 6 });
    CHECK(edit);
    CHECK((edit->Remove == std::vector<size_t>{ 3, 1 })); // 7, then 9: last first
    CHECK((edit->Insert == std::vector<size_t>{ 0 }));    // 11 on top
    // Applied, it gives the new list.
    std::vector<int64_t> rows{ 10, 9, 8, 7, 6 };
    std::vector<int64_t> wanted{ 11, 10, 8, 6 };
    for (auto at : edit->Remove) rows.erase(rows.begin() + at);
    for (auto at : edit->Insert) rows.insert(rows.begin() + at, wanted[at]);
    CHECK(rows == wanted);

    CHECK(PlanListEdit({ 1, 2 }, { 1, 2 })->Remove.empty());
    // Those that stay in another order: made again.
    CHECK(!PlanListEdit({ 1, 2, 3 }, { 2, 1, 3 }));
}

TEST(MainModel_PicturesFromTheInternet)
{
    AppSettings settings; // ask first
    auto c = ChooseImages(settings, L"news@shop.example", true, false, false);
    CHECK(!c.Show && c.Offer && c.OfferAlways);
    CHECK(ChooseImages(settings, L"news@shop.example", true, false, true).Show); // shown for this one
    CHECK(!ChooseImages(settings, L"news@shop.example", false, false, false).Offer); // none to show

    settings.ImageSenders = { L"news@shop.example" };
    CHECK(ChooseImages(settings, L"News@Shop.example", true, false, false).Show);
    // In Junk never by themselves, and no "always".
    c = ChooseImages(settings, L"news@shop.example", true, true, false);
    CHECK(!c.Show && c.Offer && !c.OfferAlways);

    settings.RemoteImages = 2; // always
    CHECK(ChooseImages(settings, L"x@y.example", true, false, false).Show);
    CHECK(!ChooseImages(settings, L"x@y.example", true, true, false).Show);
    settings.RemoteImages = 0; // never: no bar - except in Junk, which asks
    c = ChooseImages(settings, L"x@y.example", true, false, false);
    CHECK(!c.Show && !c.Offer);
}

TEST(MainModel_MoreAtTheEndOfTheList)
{
    CHECK_EQ(600, ListLimit(300, 300, true));   // a full page, at its end: one more
    CHECK_EQ(600, ListLimit(300, 290, true));   // a few taken out since still count
    CHECK_EQ(300, ListLimit(300, 120, true));   // a short page: that was all
    CHECK_EQ(300, ListLimit(300, 300, false));  // not at the end yet
    CHECK_EQ(900, ListLimit(600, 600, true));
}

TEST(MainModel_CountsGroupedByThrees)
{
    CHECK(GroupDigits(7, L" ") == L"7");
    CHECK(GroupDigits(999, L" ") == L"999");
    CHECK(GroupDigits(7002, L"\u00A0") == L"7\u00A0002");
    CHECK(GroupDigits(104790, L",") == L"104,790");
    CHECK(GroupDigits(1234567, L".") == L"1.234.567");
}

TEST(MainModel_PanelFolders)
{
    AppSettings settings;
    CHECK((PanelFoldersOf(settings, L"a@gmail.example") == std::vector<std::wstring>{ L"inbox" })); // by default
    SetPanelFolder(settings, L"a@gmail.example", L"*promotions", true);
    CHECK((PanelFoldersOf(settings, L"a@gmail.example") == std::vector<std::wstring>{ L"inbox", L"*promotions" }));
    SetPanelFolder(settings, L"a@gmail.example", L"inbox", false);
    SetPanelFolder(settings, L"a@gmail.example", L"*promotions", false);
    // None left: the address is off - in the panel, its badge and notifications.
    CHECK(PanelFoldersOf(settings, L"a@gmail.example").empty());
    CHECK(settings.PanelHiddenIdentities.contains(L"a@gmail.example"));
    SetPanelFolder(settings, L"a@gmail.example", L"Kvitton", true);
    CHECK(!settings.PanelHiddenIdentities.contains(L"a@gmail.example"));
    // Turned off from before folders could be chosen: still off.
    AppSettings old;
    old.PanelHiddenIdentities = { L"b@outlook.example" };
    CHECK(PanelFoldersOf(old, L"b@outlook.example").empty());
    CHECK((AppSettings::FromJson(settings.ToJson()).PanelFolders == settings.PanelFolders));
}
