#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "MailSummary.h"
#include "Settings.h"
#include "Store/MailStore.h"

/// What the main window shows and why, without the window (DESIGN.md
/// section 8): the addresses down the left, which page and message are on
/// show, where Back goes, where the window opens next time, how wide the
/// columns are and what a row of the list shows. MainWindow draws what this
/// says; the tests check it without a window on the screen.
namespace Kabelpost::Core::Ui
{
    // ------------------------------------------------------------- tags

    /// A page's name on the left, as the navigation items carry it:
    /// "id|<address>", "folder|<address>|<key>", "settings", "history", "add".
    inline constexpr wchar_t IdentityTag[] = L"id|";
    inline constexpr wchar_t FolderTag[] = L"folder|";
    inline constexpr wchar_t SettingsTag[] = L"settings";
    /// What was done, with Undo: above Settings.
    inline constexpr wchar_t HistoryTag[] = L"history";
    /// The Calendar page (DESIGN.md section 18), first on the left.
    inline constexpr wchar_t CalendarTag[] = L"calendar";
    inline constexpr wchar_t AddTag[] = L"add";
    /// Every account's flagged mail, in one list.
    inline constexpr wchar_t FlaggedTag[] = L"flagged";
    /// A group of addresses: "group|<id>" - its tag, and its place in
    /// AppSettings::AddressOrder.
    inline constexpr wchar_t GroupTag[] = L"group|";

    std::wstring TagOfAddress(std::wstring const& address);
    std::wstring TagOfFolder(std::wstring const& address, std::wstring const& key);
    /// A folder's address and key; nullopt for any other tag.
    std::optional<std::pair<std::wstring, std::wstring>> FolderOfTag(std::wstring const& tag);
    /// The address an address's or folder's tag is about; empty otherwise.
    std::wstring AddressOfTag(std::wstring const& tag);
    std::wstring TagOfGroup(std::wstring const& id);
    /// The group a group's tag names; empty for any other tag.
    std::wstring GroupOfTag(std::wstring const& tag);

    // ------------------------------------------------------- navigation

    struct NavFolder
    {
        std::wstring Tag;
        /// "inbox", "sent", ... for the folders every account has; the
        /// server's name otherwise. The window names and draws them.
        std::wstring Key;
        std::wstring Name;
        int Unread{ 0 };
        /// Its badge: the unread mail - but Drafts, read as drafts are, shows
        /// how many it holds.
        int Count{ 0 };
        /// The user's own folders inside it - not Gmail's, which stay at
        /// the top as Gmail shows them.
        std::vector<NavFolder> Folders;
        /// Opened out: as the user left it, or to show what is selected.
        bool Expanded{ false };
        /// Being marked read all through: a spinner where its count is.
        bool Marking{ false };
    };

    struct NavAddress
    {
        std::wstring Tag;
        std::wstring Address;
        bool Forwarded{ false };
        /// Where a forwarded address's mail lands.
        std::wstring Via;
        /// Its colour: its place among the accounts, wherever it is moved.
        size_t Colour{ 0 };
        int Unread{ 0 };
        /// Just added, its folders not listed yet: a spinner, not opened.
        bool Loading{ false };
        /// Being marked read all through: a spinner where its count is.
        bool Marking{ false };
        bool Expanded{ false };
        /// Its account's folders are Gmail's labels (UsesLabels).
        bool Labels{ false };
        std::vector<NavFolder> Folders;
        /// The group it is in (its id); empty for none.
        std::wstring Group;
    };

    /// A group of addresses down the left: they stand together, with some
    /// room above the first and below the last.
    struct NavGroup
    {
        std::wstring Id;
        /// Its addresses, as indexes into Navigation::Addresses.
        std::vector<size_t> Members;
    };

    /// One thing down the left at the top level: an address, or a group.
    struct NavSlot
    {
        bool Group{ false };
        /// Into Navigation::Groups, or Navigation::Addresses.
        size_t Index{ 0 };
    };

    /// What becomes selected once the list is made again.
    enum class Selection
    {
        /// Leave it: Settings, or search results, are on show.
        Keep,
        /// The same item again, quietly - nothing on show changes.
        Again,
        /// A new account's Inbox; Add account gives way to it.
        Added,
        /// The first address's Inbox, at first.
        First,
        /// Nothing to show: the welcome page.
        Welcome,
    };

    /// The folders of an address as a tree: each into its parent (by key,
    /// parents[i] for flat[i]) where that is listed.
    std::vector<NavFolder> NestFolders(std::vector<NavFolder> flat, std::vector<std::wstring> const& parents,
                                       std::set<std::wstring> const& expanded, std::wstring const& selected);

    struct Navigation
    {
        /// Flagged at the top, and how many it holds.
        bool Flagged{ false };
        int FlaggedCount{ 0 };
        /// Every address, in the order shown - grouped ones in their place.
        std::vector<NavAddress> Addresses;
        std::vector<NavGroup> Groups;
        /// What the top level holds, in order.
        std::vector<NavSlot> Slots;
        Selection Select{ Selection::Welcome };
        /// The item to select, for Again, Added and First.
        std::wstring SelectTag;
        /// The addresses shown, for telling a new one next time.
        std::set<std::wstring> Known;
    };

    struct NavigationInput
    {
        MailSummary const* Mail{ nullptr };
        /// AppSettings::AddressOrder.
        std::vector<std::wstring> Order;
        /// AppSettings::AddressGroups.
        std::vector<AddressGroup> Groups;
        /// AppSettings::FolderOrder.
        std::map<std::wstring, std::vector<std::wstring>> FolderOrder;
        /// Tags of folders being marked read all through, until the host
        /// says it is done.
        std::set<std::wstring> Marking;
        /// AppSettings::ShowFlagged.
        bool ShowFlagged{ true };
        /// Accounts whose last sync failed (Services::Problems), by address.
        std::set<std::wstring> Problems;
        /// Tags of the addresses opened out now.
        std::set<std::wstring> Expanded;
        /// The addresses shown before; none the first time.
        std::optional<std::set<std::wstring>> Known;
        /// The item selected now, and the page on show.
        std::wstring Selected;
        std::wstring Current;
        bool Searching{ false };
    };

    /// The addresses down the left, in the user's order, each with its
    /// folders, and what to select. New mail makes it again, keeping what
    /// is opened out and selected.
    Navigation BuildNavigation(NavigationInput const& in);

    /// An address's folders in the user's order (AppSettings::FolderOrder):
    /// each level among itself, those not named after, in the server's.
    void OrderFolders(std::vector<NavFolder>& folders, std::vector<std::wstring> const& order);
    /// A folder of an address as shown, wherever it sits; null if none.
    NavFolder const* FindFolder(NavAddress const& address, std::wstring const& key);
    /// The folders beside one (its own level, itself included), as shown.
    std::vector<std::wstring> FoldersBeside(NavAddress const& address, std::wstring const& key);
    /// The address's folder order after moving one before or after another
    /// beside it: every key, as shown. Unchanged when they are not beside
    /// each other.
    std::vector<std::wstring> MoveFolder(NavAddress const& address, std::wstring const& key, std::wstring const& target,
                                         bool after);

    /// A message gone from the list that the host's counts still have - its
    /// Undo still open, or the host not done yet: the folder it was in (its
    /// tag), and whether it counted as unread or flagged.
    struct Uncounted
    {
        std::wstring Tag;
        bool Unread{ false };
        bool Flagged{ false };
    };
    /// The badges as they will be once the host has those gone: the folder's
    /// (Drafts by how many it holds), its address's where the folder counts
    /// there, and Flagged's.
    void Uncount(Navigation& nav, std::vector<Uncounted> const& gone);

    /// The order after moving one address before or after another; the
    /// order given is the one on show (all addresses).
    std::vector<std::wstring> MoveAddress(std::vector<std::wstring> order, std::wstring const& address,
                                          std::wstring const& target, bool after);

    /// The addresses as shown, in the user's order.
    std::vector<std::wstring> AddressesInOrder(MailSummary const& mail, std::vector<std::wstring> const& order);

    // ------------------------------------------------- groups of addresses

    /// One thing at the top of the left side: an address on its own, or a
    /// group (by id) with the addresses in it.
    struct LeftEntry
    {
        std::wstring Group;
        std::vector<std::wstring> Addresses;

        bool operator==(LeftEntry const&) const = default;
    };

    /// The addresses as the left side arranges them: in the user's order,
    /// each group where its "group|<id>" is (or its first address, or at
    /// the end), holding its addresses in that order.
    std::vector<LeftEntry> ArrangeAddresses(MailSummary const& mail, std::vector<std::wstring> const& order,
                                            std::vector<AddressGroup> const& groups);
    std::vector<LeftEntry> ArrangeAddresses(MailSummary const& mail, AppSettings const& settings);
    /// Written back: AddressOrder as shown, each group's place before its
    /// addresses, and each group's members. A group with none left is gone.
    void SaveArrangement(AppSettings& settings, std::vector<LeftEntry> const& entries);

    /// Where a dragged address or group goes, beside what it was dropped on
    /// - or into it, for an address dropped on a group.
    enum class Place
    {
        Before,
        After,
        Into,
    };
    /// After moving an address, or a group (by its tag), to another's
    /// place. An address beside one in a group joins the group; beside one
    /// on its own, or beside a group, it is on its own. A group goes beside
    /// the group or address at the top - groups are never inside another.
    /// Unchanged when either is not there.
    std::vector<LeftEntry> MoveEntry(std::vector<LeftEntry> entries, std::wstring const& moving,
                                     std::wstring const& target, Place place);
    /// Where a drop on an address lands, from where on it the pointer is
    /// let go: y from its top, and its height (its folders too, when it is
    /// opened out; its own row is the first 40 at most). Before or after it
    /// - in its group, if it is in one. But the outer edge of a group's
    /// first or last address is outside the group: just before or after it.
    struct DropSpot
    {
        /// The address, or the group's tag when outside it.
        std::wstring Target;
        Place Where{ Place::Before };
        bool Outside{ false };
    };
    DropSpot DropOnAddress(std::wstring const& address, std::wstring const& group, bool first, bool last, double y,
                           double height);
    /// What is beside an address or group (by tag) - itself included, as
    /// keys MoveEntry takes: a group's addresses, or the top level.
    std::vector<std::wstring> EntriesBeside(std::vector<LeftEntry> const& entries, std::wstring const& key);
    /// The group an address is in (its id); empty for none.
    std::wstring GroupOf(std::vector<LeftEntry> const& entries, std::wstring const& address);

    /// A new group where the address is (just after its group, when it is
    /// in one), with it inside; its id.
    std::wstring NewGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& address);
    /// The group gone, its addresses left where it was.
    void RemoveGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& id);
    /// The address out of its group, just after it.
    void LeaveGroup(AppSettings& settings, MailSummary const& mail, std::wstring const& address);

    // ------------------------------------------------------- local drafts

    /// Drafts written here that the server's Drafts does not hold yet, as
    /// rows of that folder's list: their id negative (-draft id), read,
    /// with their subject, recipients and start, at the time last changed,
    /// from the account - or the forwarded address written as - as the
    /// server's copy will be. For a forwarded address, only those written
    /// as it.
    std::vector<Store::MessageRecord> LocalDraftRows(std::vector<Store::DraftRecord> const& drafts, int64_t folderId,
                                                     Store::AccountRecord const& account,
                                                     std::wstring const& forwardedAddress = {});

    // ---------------------------------------------------------- history

    /// A line of the History page: the string that says it, what goes into
    /// it, and its icon.
    struct HistoryLine
    {
        std::wstring Key;
        std::vector<std::wstring> Args;
        std::wstring Glyph;
    };

    /// What an entry says: one message by its subject (noSubject without
    /// one), several by how many; where they went or what was marked read
    /// as folderName names a folder - by its role ("*promotions" for the
    /// Promotions entry) and name.
    HistoryLine DescribeHistory(Store::HistoryRecord const& entry, std::wstring const& noSubject,
                                std::function<std::wstring(std::string const& role, std::wstring const& name)> const& folderName);

    // ------------------------------------------------------- view state

    /// The page on show, the message open on it, and where Back goes.
    class ViewState
    {
    public:
        std::wstring const& Current() const { return m_current; }
        int64_t OpenMessage() const { return m_open; }
        bool CanGoBack() const { return !m_history.empty(); }

        /// The user went to a page (an item on the left). Back returns to
        /// the page before - not to Add account, finished or left.
        void Navigate(std::wstring const& tag);
        /// To Add account, under Settings.
        void NavigateToAdd();
        /// Settings asked for; from Add account it is selected already.
        void NavigateToSettings();
        /// A page with no item on the left: search results, Ask.
        void NavigateAway();

        /// A folder put on show: no message open on it yet.
        void ShowFolder() { m_open = 0; }
        /// A message opened - in a list (its key, as the window names its
        /// lists) when it was one of its rows, kept as the one last open
        /// there; from a search, kept by no list.
        void Open(int64_t messageId, std::wstring const& list = {})
        {
            m_open = messageId;
            if (!list.empty()) m_lastOpen[list] = messageId;
        }
        void Close() { m_open = 0; }
        /// The message last open in a list, to open again when the list is
        /// come back to; 0 for none.
        int64_t LastOpenIn(std::wstring const& list) const
        {
            auto found = m_lastOpen.find(list);
            return found != m_lastOpen.end() ? found->second : 0;
        }

        /// Back: the page before that is still there, taken off the list;
        /// nullopt when there is none.
        std::optional<std::wstring> Back(std::function<bool(std::wstring const&)> const& exists);

        /// Where the window opens next time: written into the settings once
        /// the window has opened where it was last time - what it shows on its
        /// way there is not where the user was. True if they changed.
        bool Remember(AppSettings& settings) const;
        void Restored() { m_restored = true; }
        bool IsRestored() const { return m_restored; }

    private:
        std::wstring m_current;
        int64_t m_open{ 0 };
        std::vector<std::wstring> m_history;
        std::map<std::wstring, int64_t> m_lastOpen;
        bool m_restored{ false };
    };

    /// Where to open: the message open last time if it is still there,
    /// else the page.
    struct RestorePlan
    {
        int64_t Message{ 0 };
        std::wstring Tag;
    };
    RestorePlan PlanRestore(AppSettings const& settings, std::function<bool(int64_t)> const& messageExists);

    // ------------------------------------------------------------ layout

    /// Below this width (DIPs) the list and the message take turns.
    inline constexpr double NarrowBelow = 720;

    /// The list's width as kept, within what the mail area has room for.
    double ListWidth(int kept, double mailWidth);
    /// The address pane's width, within limits and what the window has
    /// room for (rootWidth 0: not laid out yet, no room limit).
    double PaneWidth(double wanted, double rootWidth);

    struct ColumnWidth
    {
        double Pixels{ 0 };
        bool Star{ false };
    };
    struct Columns
    {
        ColumnWidth List;
        ColumnWidth Reading;
        bool ListVisible{ true };
        bool ReadingVisible{ true };
        bool Splitter{ true };
        bool BackButton{ false };
    };
    /// Wide: both side by side, the divider between. Narrow: one or the
    /// other, full width.
    Columns LayOut(bool narrow, bool reading, double listWidth);

    // --------------------------------------------------------- list rows

    /// What a row of the message list shows (AppSettings::List...).
    /// How the message list on show becomes the new one without being made
    /// again - so it keeps where it is scrolled to: the rows to take out (by
    /// their place now, last first), then those to put in (by their place
    /// in the new list, first first). nullopt where the rows that stay are
    /// in another order: the list is made again.
    struct ListEdit
    {
        std::vector<size_t> Remove;
        std::vector<size_t> Insert;
    };
    std::optional<ListEdit> PlanListEdit(std::vector<int64_t> const& shown, std::vector<int64_t> const& wanted);

    /// The message list shows the newest ListPage messages, and a page
    /// more each time it is scrolled near its end - while the last page
    /// came full (a few taken out since, moved or deleted, still count).
    inline constexpr int ListPage = 300;
    int ListLimit(int limit, size_t shown, bool nearEnd);

    /// A count as the left side shows it: digits grouped by threes with the
    /// user's separator ("7 002", "7,002").
    std::wstring GroupDigits(long long count, std::wstring_view separator);

    struct RowParts
    {
        std::wstring Sender;
        /// The address after the name; empty when not shown.
        std::wstring SenderAddress;
        std::wstring To;
        bool Preview{ false };
        bool Date{ false };
        bool Size{ false };
        /// The sender's picture before it all - their initial on a colour of
        /// their own, as on the reading page; and the domain whose logo may
        /// take its place (MessageRecord::Brand), if any.
        bool Picture{ false };
        std::wstring Initial;
        std::wstring Colour;
        std::string Brand;
    };
    RowParts RowOf(Store::MessageRecord const& message, AppSettings const& settings);

    /// A folder's icon on the left (Segoe Fluent Icons), by its key: the
    /// folders every account has their own, the rest a folder - or, where
    /// the account's folders are labels, a tag; Gmail's own ("[Gmail]/...")
    /// stay folders.
    wchar_t const* FolderGlyph(std::wstring const& key, bool labels = false);
    /// One of Gmail's own folders - "[Gmail]" (or "[Google Mail]", as it is
    /// called in some countries) and what is under it: Important, Starred,
    /// All Mail ... Not the user's to delete, and no label of theirs.
    bool IsGmailOwn(std::wstring const& key);
    /// Gmail: what shows as a folder is a label, and every message is in All
    /// Mail. Told by the account having an All Mail.
    bool UsesLabels(std::vector<Store::FolderRecord> const& folders);

    // ------------------------------------------------------ promotions

    /// How to unsubscribe from a message's sender, from its List-
    /// Unsubscribe and List-Unsubscribe-Post headers: one click (RFC 8058,
    /// a POST Kabelpost makes), a mail to send, or the sender's page - in
    /// that order of preference. Only https links, never plain http.
    struct Unsubscribe
    {
        enum class Kind { None, OneClick, Mail, Web };
        Kind How{ Kind::None };
        std::wstring Target;
    };
    Unsubscribe PlanUnsubscribe(std::string const& listUnsubscribe, std::string const& listUnsubscribePost);

    // -------------------------------------------- pictures from the internet

    /// Whether an open message shows its pictures from the internet, and
    /// whether the bar offering them shows: the user's choice in Settings,
    /// senders always shown, the user having said so for this message - and
    /// never by themselves in Junk.
    struct ImageChoice
    {
        bool Show{ false };
        bool Offer{ false };
        /// "Always from this sender" makes sense: not in Junk.
        bool OfferAlways{ false };
    };
    ImageChoice ChooseImages(AppSettings const& settings, std::wstring const& sender, bool hasRemoteImages, bool inJunk,
                             bool shownForThisMessage);

    // ------------------------------------------------- the taskbar panel

    /// The folders of an address whose mail the panel lists: as chosen, or
    /// its Inbox; none for an address turned off.
    std::vector<std::wstring> PanelFoldersOf(AppSettings const& settings, std::wstring const& address);
    /// One of them on or off - an address with none left is off.
    void SetPanelFolder(AppSettings& settings, std::wstring const& address, std::wstring const& key, bool on);

    // ---------------------------------------------------- flagged mail

    /// The flagged list from what search finds flagged: not what waits in
    /// Junk or Trash, and each message once - on Gmail the same one sits
    /// under several labels - its Inbox copy where it has one.
    std::vector<Store::SearchHit> FlaggedList(std::vector<Store::SearchHit> hits);

    // ------------------------------------------------------- junk mail

    /// What the junk button does for a message in a folder: moves it to the
    /// account's Junk (Gmail's Spam), or - in Junk - back to the Inbox. The
    /// server learns from the move: Gmail and Outlook.com both do.
    struct JunkAction
    {
        enum class Kind { None, MarkJunk, NotJunk };
        Kind What{ Kind::None };
        int64_t TargetFolderId{ 0 };
    };
    JunkAction PlanJunk(Store::FolderRecord const& current, std::vector<Store::FolderRecord> const& folders);

    // ---------------------------------------------------- making a folder

    /// A new folder (Gmail: label) the user names, inside another or at the
    /// top: what it is called on the server, or why it can't be.
    struct FolderCreation
    {
        enum class Problem { None, Empty, Delimiter, Exists, NotHere };
        Problem Why{ Problem::None };
        /// The server's name for it (modified UTF-7, the path included), and
        /// what the user sees.
        std::string RawName;
        std::wstring Name;
        wchar_t Delimiter{ L'/' };
    };
    /// Whether a folder can hold a new one: the top (empty key), one of the
    /// user's own - not Gmail's - or, where folders aren't labels, the Inbox.
    bool CanHoldNewFolder(std::wstring const& parentKey, std::vector<Store::FolderRecord> const& folders);
    FolderCreation PlanFolderCreation(std::wstring const& parentKey, std::wstring const& name,
                                      std::vector<Store::FolderRecord> const& folders);

    // ---------------------------------------------------- deleting a folder

    /// What deleting a folder means, for asking first.
    struct FolderDeletion
    {
        int64_t FolderId{ 0 };
        std::wstring Name;
        /// The messages kept of it here.
        int Messages{ 0 };
        /// Gmail: a folder is a label, and its mail stays in All Mail.
        bool KeptInAllMail{ false };
    };
    /// The folder of an account with this key ("folder|<address>|<key>"),
    /// if the user may delete it: one of their own, not one every account
    /// has (Inbox, Sent ...), and holding no folders of its own.
    std::optional<FolderDeletion> PlanFolderDeletion(std::wstring const& key, std::vector<Store::FolderRecord> const& folders);

    // ------------------------------------------- suggested addresses

    struct SuggestedAddress
    {
        std::wstring Address;
        /// How many messages came to it.
        int Messages{ 0 };
    };

    /// An account's suggested addresses, as Settings > Accounts lists them
    /// under it: those waiting for an answer, most mail first, and those
    /// the user said were not theirs, to be taken back.
    struct AddressReview
    {
        std::vector<SuggestedAddress> Waiting;
        std::vector<std::wstring> Dismissed;
        /// The one the bar over the account's mail asks about; nullopt for
        /// none.
        std::optional<SuggestedAddress> Bar;
        bool Empty() const { return Waiting.empty() && Dismissed.empty(); }
    };
    AddressReview ReviewAddresses(std::vector<std::pair<std::wstring, int>> const& suggested,
                                  std::vector<std::wstring> const& dismissed);

    /// The user's answers about suggested addresses, shown at once: the
    /// store takes them in the background, a moment later. Each is laid over
    /// what the store says until the store says the same.
    class AddressAnswers
    {
    public:
        enum class Answer { ShowApart, NotMine, Undo };

        void Give(int64_t accountId, std::wstring const& address, Answer answer);
        /// It did not take (an identity not saved): the store is right.
        void Forget(std::wstring const& address);
        bool Pending() const { return !m_pending.empty(); }

        /// What the store says, with the answers not in it yet laid over;
        /// those it has taken are let go.
        AddressReview Review(int64_t accountId, std::vector<std::pair<std::wstring, int>> const& suggested,
                             std::vector<std::wstring> const& dismissed);

    private:
        std::map<std::pair<int64_t, std::wstring>, Answer> m_pending;
    };
}
