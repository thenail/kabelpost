#pragma once

#include "MainWindow.g.h"
#include "ComposePanel.xaml.h"
#include "CalendarPane.h"
#include "Services.h"
#include "Render/ReadingHtml.h"
#include "Store/MailStore.h"
#include "Ui/MainModel.h"

namespace winrt::Kabelpost::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();

        void RestoreAndActivate();
        void ShowSettings();

        /// An MCP client would send a message: the user says yes or no.
        void ConfirmSend(::Kabelpost::Core::Json::Value const& request);

        /// Goes to a message: its address and folder, then the message.
        void OpenMessage(int64_t messageId);

        /// Opens where the window was when it was last closed: the message
        /// that was open, or the folder or page (AppSettings::LastView).
        void RestoreLastView();
        /// Notes the open message and page in the settings as they change, so
        /// that however Kabelpost ends - closed, exited from the tray, or
        /// stopped - it opens there next time.
        void RememberView();

        /// A message written in the window, where a message is read: new, a
        /// reply or forward, or a draft. One at a time - the one being
        /// written is kept as a draft first.
        void Compose(::Kabelpost::Services::ComposeStart const& start);
        /// The removal waiting out its Undo: sent now, or taken back.
        void FlushPending();
        void UndoPending();

    private:
        enum class View { Welcome, Mail, AddAccount, Search, Settings, Ask, History, Calendar };
        /// The History page, made again from the store.
        void BuildHistory();

        void SetupTitleBar();
        void SetupSearch();
        void SetupSettings();

        /// The addresses down the left, each with its folders, from the mail
        /// summary; keeps the selection where it can.
        void BuildNavigation();
        /// What the model says is selected next, once the rows are there.
        void SelectAfterBuild(::Kabelpost::Core::Ui::Navigation const& nav);
        /// The rows as last made: what they hold apart from their counts
        /// (BuildNavigation makes them anew only when that changes), each
        /// by its tag, and the count and spinner each shows.
        std::wstring m_navShape;
        std::map<std::wstring, Microsoft::UI::Xaml::Controls::NavigationViewItem> m_navRows;
        std::map<std::wstring, std::pair<int, bool>> m_navCounts;
        /// Addresses no longer shown apart, gone from the left at once: a
        /// summary counted before the host heard would bring them back.
        std::map<std::wstring, uint64_t> m_goneAddresses; // when
        /// Accounts asked to be removed, their mail still going: their
        /// cards in Settings show it (BuildAccountCards).
        std::set<int64_t> m_removingAccounts;
        /// Moving addresses up and down the left side: by right-click, or by
        /// dragging one onto another. The order is kept in the settings.
        void AttachReorder(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, std::wstring const& address);
        /// Every unread message of an address that its count counts.
        void MarkAddressRead(std::wstring const& address);
        void AttachEntryDrag(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, std::wstring const& key);
        /// Where a drag over the left side would land: a line before or
        /// after the item.
        void ShowDropMark(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, ::Kabelpost::Core::Ui::Place place,
                          bool outside = false);
        void HideDropMark();
        /// Each grouped address's group, and whether it is the group's
        /// first and last - for where a drop on it lands.
        struct GroupPlace
        {
            std::wstring Id;
            bool First{ false };
            bool Last{ false };
        };
        std::map<std::wstring, GroupPlace> m_groupPlaces;
        void AddMoveItems(Microsoft::UI::Xaml::Controls::MenuFlyout const& menu, std::wstring const& key);
        void MoveEntry(std::wstring const& key, std::wstring const& target, ::Kabelpost::Core::Ui::Place place);
        /// The item with this tag, wherever it is down the left, with what
        /// holds it opened out; null if there is none.
        Microsoft::UI::Xaml::Controls::NavigationViewItem RevealItem(std::wstring const& tag);
        void ScrollNavTo(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item);
        std::wstring m_dragAddress;
        /// A folder being dragged: its address and key.
        std::pair<std::wstring, std::wstring> m_dragFolder;
        /// The addresses as last drawn, with their folders (the model's).
        std::vector<::Kabelpost::Core::Ui::NavAddress> m_shownAddresses;
        void OnSelectionChanged(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item);
        void ShowFolder(std::wstring const& address, std::wstring const& folderKey);

        /// The open folder's messages, newest first, keeping the selection.
        void LoadMessages();
        void ShowMessage(::Kabelpost::Core::Store::MessageRecord const& message);

        /// Read or flagged, on the open message or any in the list: shown
        /// at once, sent to the host, which queues it for the server.
        /// record: on the History page - not for a message read by opening it.
        void SetFlag(int64_t messageId, std::string const& kind, bool value, bool record = true);
        /// Several at once: one History entry.
        void SetFlags(std::vector<int64_t> const& ids, std::string const& kind, bool value, bool record = true);
        void UpdateActions();
        /// The message's buttons beside its subject: those that do not fit,
        /// from the end (Reply stays), under More instead.
        void FitActions();
        /// "You replied on ... - Show reply" above the open message, when the
        /// user has answered it.
        void UpdateReplied();
        /// The open message's page has the user's answer on it; or its text
        /// is on its way (the message's id), to be put there when it comes.
        bool m_replyShown{ false };
        int64_t m_replyPending{ 0 };
        /// Spam's button is for this message (JunkPlan).
        bool m_junkWanted{ false };
        /// Under More now, by place: 1 Reply all ... 9 the assistant.
        std::vector<size_t> m_overflow;
        /// Rebuilds one row of the list, keeping it selected if it was.
        /// The lines between the list's rows, by where each row is.
        void Divide(Microsoft::UI::Xaml::Controls::Grid const& row, size_t index, size_t count);
        void DrawDividers();
        void RefreshRow(size_t index);
        /// One row as its message is now: read, flagged and its preview set
        /// on the row there - quick, for many at once after a sync - or the
        /// row made again where more changed.
        void UpdateRow(size_t index);
        int IndexOf(int64_t messageId) const;
        void AttachMenu(Microsoft::UI::Xaml::Controls::Grid const& row, int64_t messageId);
        /// What the list shows of each message, as menu toggles: under a
        /// message's right-click menu, or alone on the list's empty space.
        void FillShowMenu(Windows::Foundation::Collections::IVector<Microsoft::UI::Xaml::Controls::MenuFlyoutItemBase> const& items);

        /// Takes messages out of the list at once - archived, deleted or
        /// moved - opens the next, and has the host do the rest: at once,
        /// or, with words for the Undo bar, after a few seconds of Undo.
        void Remove(int64_t messageId, std::function<void()> const& send);
        void Remove(std::vector<int64_t> const& ids, std::function<void()> const& send, std::wstring const& undo);
        void Archive(std::vector<int64_t> const& ids);
        void Delete(std::vector<int64_t> const& ids);
        void MoveTo(std::vector<int64_t> const& ids, int64_t folderId);
        /// Each message to its own folder (archives, Spam, of their accounts).
        void MoveEach(std::vector<std::pair<int64_t, int64_t>> const& moves);
        void FlagAll(std::vector<int64_t> const& ids);
        /// What an action is for: the messages selected, when there are
        /// several; otherwise the open one.
        std::vector<int64_t> Targets();
        /// Several selected: their count and what can be done to them all,
        /// where the message would be.
        void ShowSelection();
        struct PendingRemoval
        {
            std::vector<int64_t> Ids;
            std::function<void()> Send;
            /// The message that was open, to open again on Undo.
            int64_t Open{ 0 };
            /// Where they were counted: the badges go down at once.
            std::vector<::Kabelpost::Core::Ui::Uncounted> Counted;
        };
        /// Sent to the host, which has not sent new counts yet.
        std::vector<::Kabelpost::Core::Ui::Uncounted> m_unconfirmed;
        /// Where a message in the list is counted on the left.
        ::Kabelpost::Core::Ui::Uncounted CountedAt(::Kabelpost::Core::Store::MessageRecord const& m);
        std::optional<PendingRemoval> m_pending;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_undoTimer{ nullptr };

        /// The folders a message here could be moved to, and the archive.
        std::vector<::Kabelpost::Core::Store::FolderRecord> MoveTargets(int64_t messageId);
        std::optional<::Kabelpost::Core::Store::FolderRecord> ArchiveFolder(int64_t messageId);
        void FillMoveMenu(Windows::Foundation::Collections::IVector<Microsoft::UI::Xaml::Controls::MenuFlyoutItemBase> const& items,
                          std::vector<int64_t> const& ids);
        /// A folder's name as the left side shows it.
        std::wstring FolderNameOf(int64_t folderId);

        /// What a row shows, to tell which rows a reload has changed.
        /// What a row shows that can change: read, flagged, attachments, the
        /// preview - and, a draft being written, its subject and time.
        /// ... and the domain whose logo it may wear.
        using RowShows = std::tuple<bool, bool, bool, std::wstring, std::wstring, long long, std::string>;
        static RowShows RowState(::Kabelpost::Core::Store::MessageRecord const& m)
        {
            return { m.Seen, m.Flagged, m.HasAttachments, m.Preview, m.Subject, m.Received, m.Brand.value_or("") };
        }
        /// The body of the open message: from the store, or asked for.
        void ShowBody();
        void ShowBodyStatus(std::wstring const& text);
        void PaintReading();
        /// The search box searching the page open (History, Settings) rather than mail.
        bool PageSearched();
        void FilterPage();
        void FilterSettings();
        void RefilterSettingsSoon();
        /// The reading page: the open message's heading, then mail (a page
        /// of its own) or, while there is none, status in its place.
        void ShowPage(std::wstring const& mail, std::wstring const& status, bool remoteImages);
        /// The mail fitted to the pane's width again, and its frame to its
        /// height.
        fire_and_forget RefitMail();
        fire_and_forget InitBodyViewAsync();

        /// Forwarded addresses: the offer to show one apart, its card in
        /// Settings and the dialog that sets it up.
        void UpdateIdentityBar();
        fire_and_forget EditIdentity(int64_t identityId, int64_t accountId, std::wstring address);
        void OnIdentityResult(::Kabelpost::Core::Json::Value const& message);
        Microsoft::UI::Xaml::Controls::Flyout MakeAddAddressFlyout(int64_t accountId);

        /// Below a width, the list and the reading pane take turns.
        void UpdateLayoutMode();
        /// The dividers between the addresses, the list and the message,
        /// dragged to resize them; the widths are kept in the settings.
        void SetupSplitters();
        void SetPaneWidth(double width);
        /// The list's width as kept, within what the window has room for.
        double ListWidth();
        void SetReading(bool reading);

        /// The New mail button above the addresses, or beside the folder
        /// title while the pane is folded; hidden without accounts.
        void UpdateNewMail();

        /// Compose (DESIGN.md section 10): a new message from the folder's
        /// address, or a reply to or forward of the open message.
        void NewMail();
        /// A reply or forward of a message: the open one, unless another is named.
        void StartCompose(::Kabelpost::Services::ComposeStart::Kind kind, int64_t messageId = 0);
        void OnOutgoingQueued(::Kabelpost::Core::Json::Value const& message);
        void OnOutgoingResult(::Kabelpost::Core::Json::Value const& message);
        void ShowSendingBar(Microsoft::UI::Xaml::Controls::InfoBarSeverity severity, std::wstring const& text,
                            Microsoft::UI::Xaml::Controls::Button const& action, int closeAfterSeconds);

        /// The assistant: Settings > AI (models, downloads), the Ask page,
        /// and what it does for the open message.
        void BuildAiSettings();
        void StartDownload(std::wstring const& modelId);
        void ShowAsk(std::wstring const& question);
        void RunAsk();
        void RunOnMessage(bool reply);
        struct Download
        {
            std::shared_ptr<std::atomic<bool>> Cancel;
            uint64_t Done{ 0 };
            std::wstring Error;
            bool Running{ false };
        };
        std::map<std::wstring, Download> m_downloads;
        std::wstring m_askQuestion;
        std::wstring m_aiAnswer;
        std::wstring m_aiFeature;
        ULONGLONG m_aiCardsBuilt{ 0 };

        /// Settings > MCP: the client config, the permissions, the addresses
        /// clients may see, and what they have done.
        void BuildMcpSettings();
        fire_and_forget NextConfirmation();

        /// Settings > Accounts: each account, its state, and what can be
        /// done about it.
        /// Drawn at once from what was read last, then read again off this
        /// thread - looking for forwarded addresses takes a large account
        /// a second - and drawn again if anything they show has changed.
        void BuildAccountCards();
        struct AccountCardsData
        {
            struct Entry
            {
                ::Kabelpost::Core::Store::AccountRecord Account;
                std::vector<::Kabelpost::Core::Store::IdentityRecord> Identities;
                std::vector<std::pair<std::wstring, int>> Suggested;
                std::vector<std::wstring> Dismissed;
            };
            std::vector<Entry> Accounts;
            bool Read{ false };
        };
        void ShowAccountCards(AccountCardsData const& data);
        void AppendAddressReview(int64_t accountId, std::wstring const& accountAddress,
                                 ::Kabelpost::Core::Ui::AddressReview const& review);
        AccountCardsData m_cardsData;
        /// What the cards show, as drawn last: unchanged, they are left be.
        std::wstring m_cardsShape;
        uint64_t m_cardsGeneration{ 0 };
        void BuildPanelAddresses();
        void UpdatePanelAddresses();
    public:
        void ShowIdentitySuggestion(int64_t accountId, std::wstring const& accountAddress,
                                    std::vector<std::pair<std::wstring, int>> const& suggested,
                                    std::vector<std::wstring> const& dismissed);
    private:
        ::Kabelpost::Core::Ui::JunkAction JunkPlan(int64_t messageId);
        void Junk(int64_t messageId);
        void AttachFolderMenu(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, std::wstring const& address,
                              std::wstring const& key);
        winrt::fire_and_forget ConfirmDeleteFolder(::Kabelpost::Core::Ui::FolderDeletion plan);
        winrt::fire_and_forget PromptNewFolder(int64_t accountId, std::wstring parentKey, std::wstring parentTag);
        winrt::fire_and_forget ConfirmEmptyFolder(int64_t accountId, std::wstring key);
        std::vector<std::wstring> FoldersBeside(std::wstring const& address, std::wstring const& key) const;
        void MarkAllRead(std::wstring const& address, std::wstring const& key);
        void ShowFlagged();
        /// What names the list on show - its folder, Flagged, Promotions, a
        /// search - to tell it from another.
        std::wstring ListKey() const;
        /// The message last open in the list on show, opened again.
        void ReopenLast();
        void UpdatePromoActions();
        void BuildImagesText(bool offerAlways);
        /// A message as listed, or as stored when it isn't.
        std::optional<::Kabelpost::Core::Store::MessageRecord> RecordOf(int64_t messageId);
        void NotPromotion(int64_t messageId);
        winrt::fire_and_forget Unsubscribe();
        void MoveFolder(std::wstring const& address, std::wstring const& key, std::wstring const& target, bool after);
        void AttachFolderDrag(Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, std::wstring const& address,
                              std::wstring const& key);
        void AnswerAddress(int64_t accountId, std::wstring const& address, ::Kabelpost::Core::Ui::AddressAnswers::Answer answer);
        /// A forwarded address off the left side, its mail back among its
        /// account's: the address goes, the mail stays.
        void StopShowingApart(int64_t identityId, int64_t accountId, std::wstring const& address);
        Microsoft::UI::Xaml::Controls::Flyout MakePasswordFlyout(int64_t accountId, std::wstring const& address);
        fire_and_forget ConfirmRemove(int64_t accountId, std::wstring address);
        /// A Microsoft account that wants its user: Windows' sign-in, then
        /// the account tries again.
        /// browser: there even for an account Windows signs in - to let
        /// Kabelpost read its calendar, which only that sign-in can.
        fire_and_forget SignInAgain(int64_t accountId, bool browser = false);
        void OnAccountResult(::Kabelpost::Core::Json::Value const& message);

        /// Back, as in Windows Settings: to the page shown before.
        void GoBack();
        /// The Add account page, under Settings.
        void ShowAddAccount();
        Microsoft::UI::Xaml::Controls::NavigationViewItem FindItem(std::wstring const& tag);
        /// Search results in the list: as typed (local mail only), or on Enter
        /// (the servers asked for older mail too). Only the first adds a step
        /// for Back; the next ones change what is found.
        void ShowSearch(std::wstring const& query, bool servers = true);
        /// Typing in the search box: found as it is typed, a moment after.
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_searchTimer{ nullptr };
        /// The box emptied: back to where the search began.
        void LeaveSearch();
        void Show(View view);

        /// The message being written; null when none is.
        com_ptr<ComposePanel> m_compose;
        /// The draft in the list it is, when one chosen there is written.
        int64_t m_composeMessage{ 0 };
        /// It goes to Drafts and away - another message opened, the window
        /// closing - and the reading pane comes back.
        void LeaveCompose();
        /// The window waits for the draft to be kept before it closes.
        bool m_closeAfterCompose{ false };
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_closeTimer{ nullptr };
        /// The cards beside the message list - the message read, or the one
        /// being written - start level with the list's.
        void AlignCards();
        /// The search box over the message list, as wide as it; centred in
        /// the title bar when no list is on show.
        void AlignSearch();
        /// The keyboard is in something being typed in - a field, or the
        /// message being written: the list's keys (Delete, Backspace...) are
        /// not for it.
        bool Typing();

        fire_and_forget ShowRunAtLoginAsync();
        fire_and_forget SetRunAtLoginAsync(bool wanted);
        void SetToggle(Microsoft::UI::Xaml::Controls::ToggleSwitch const& toggle,
                       Microsoft::UI::Xaml::Controls::TextBlock const& state, bool on);

        bool m_loading{ true };
        HICON m_icon{};
        int m_mailToken{};
        int m_settingsToken{};
        int m_bodyToken{};
        int m_problemsToken{};
        /// The list card's layout watched: let go when the window closes, as
        /// XAML lays it out once more after the window itself is gone.
        winrt::event_token m_listLayoutToken{};

        /// The addresses the navigation last showed: one that appears is a
        /// newly added account, and the window goes to it.
        std::optional<std::set<std::wstring>> m_knownAddresses;

        /// The folder on show and its messages, as listed.
        std::wstring m_address;
        int64_t m_folderId{ 0 };

        /// What was searched for, while the list shows search results; and
        /// for each result, where it is ("Inbox · alex@example.com").
        std::wstring m_search;
        std::vector<std::wstring> m_locations;
        /// The servers are being asked for older matches.
        bool m_searchingServer{ false };
        int m_serverToken{};
        std::vector<::Kabelpost::Core::Store::MessageRecord> m_messages;
        /// The ids in the list as shown, and each row's state when made.
        std::vector<int64_t> m_shown;
        std::vector<RowShows> m_rowState;

        /// The message in the reading pane; 0 for none.
        bool m_bodyRequested{ false };

        /// Set while the list is changed from code, so its selection events
        /// do not open messages.
        bool m_updatingList{ false };
        /// The list's screen scale; 0 until it is on a screen.
        double m_dividerScale{ 0.0 };
        bool m_dividerScaleWatched{ false };

        bool m_webReady{ false };
        std::wstring m_pendingHtml;
        /// The page shown last, for showing again in another theme.
        std::wstring m_shownHtml;
        /// What the search box asks of the History or Settings page, while it is open.
        std::wstring m_pageFilter;
        /// The box's own word for what it searches, put back when History is left.
        hstring m_searchPlaceholder;
        /// The message list's card as wide as it was last shown: the search box's width on other pages.
        double m_listCardWidth{ 0 };
        /// What the search of Settings has hidden, to show again.
        std::vector<winrt::weak_ref<Microsoft::UI::Xaml::UIElement>> m_filteredOut;
        bool m_narrow{ false };
        bool m_reading{ false };

        /// Where Back goes: the pages shown before, by navigation tag.
        int m_accountResultToken{};
        int m_identityToken{};
        int m_markedToken{};
        /// The address the identity bar offers, and its account.
        std::wstring m_suggested;
        int64_t m_suggestedAccount{ 0 };
        /// Accounts whose "Not my addresses" list is opened out in Settings.
        std::set<int64_t> m_dismissedOpen;
        /// Addresses opened out under "Addresses in the panel".
        std::set<std::wstring> m_panelOpen;
        /// "Addresses in the panel" as made: its addresses and folders, and
        /// each row's boxes - to set them rather than make them again.
        struct PanelRow
        {
            std::wstring Address;
            Microsoft::UI::Xaml::Controls::TextBlock Shows{ nullptr };
            std::vector<std::pair<std::wstring, Microsoft::UI::Xaml::Controls::CheckBox>> Boxes;
            std::vector<std::pair<std::wstring, std::wstring>> Names;
        };
        std::vector<PanelRow> m_panelRows;
        std::wstring m_panelStructure;
        bool m_settingPanel{ false };
        /// Folders to open once they hold the folder just made in them.
        std::set<std::wstring> m_openNext;
        /// Folders being marked read all through, by tag: spinners.
        std::set<std::wstring> m_marking;
        /// The flagged list is on show, not a folder.
        bool m_flaggedView{ false };
        /// Which list the message list shows - folder, Promotions, Flagged,
        /// search - so a change to the same one is edited in, not made again.
        std::wstring m_listKey;
        /// How many the list shows: a page, and a page more at its end.
        int m_listLimit{ ::Kabelpost::Core::Ui::ListPage };
        bool m_loadingMore{ false };
        Microsoft::UI::Xaml::Controls::ScrollViewer m_listViewer{ nullptr };
        /// The Promotions entry is on show: its account.
        int64_t m_promotionsAccount{ 0 };
        /// The message whose pictures from the internet the user let show.
        int64_t m_imagesShownFor{ 0 };
        /// What the open message is headed with on the reading page.
        ::Kabelpost::Core::Render::Heading m_heading;
        /// What the reading page was last made of (ShowPage), to make it
        /// again - in another theme.
        std::wstring m_pageMail, m_pageStatus;
        bool m_pageImages{ false };
        /// Senders' domains whose logo is being looked up (Logos).
        std::set<std::string> m_logoLookups;
        /// The open message's sender's logo, if it has one: kept, or looked
        /// up and shown when it comes (Render::Bimi).
        void FindLogo(std::vector<::Kabelpost::Core::Mime::Header> const& headers, std::wstring const& sender);
        /// A domain's logo looked up (Logos::LookUp), once at a time; when it
        /// comes, on the rows of its mail - and on the reading page, if the
        /// open message is of that domain.
        void LookUpLogo(std::string const& domain);
        /// The open message's sender's domain, when its mail may wear its logo.
        std::string m_openBrand;
        /// The message list's picture of a domain's logo: made once, kept for
        /// every row of its mail; null for a domain without one - or not
        /// known yet, then looked up.
        Microsoft::UI::Xaml::Media::ImageSource ListLogo(std::string const& domain);
        std::map<std::string, Microsoft::UI::Xaml::Media::ImageSource> m_listLogos;
        /// The logos drawn in the screen's own pixels, the picture's size.
        void SizeLogos();
        /// The list's row of m_messages[index], with its logo.
        Microsoft::UI::Xaml::Controls::Grid MessageRow(size_t index);
        /// The rows of a domain's mail made again: its logo came, or would not draw.
        void RefreshBrand(std::string const& domain);
        /// The frame the open message's mail is in, on the reading page.
        Microsoft::Web::WebView2::Core::CoreWebView2Frame m_mailFrame{ nullptr };
        /// Counts the mail's frames, each page's: whose events are the current one's.
        uint64_t m_mailFrameNumber{ 0 };
        /// When a message was clicked, and how long the window took over it
        /// itself: logged once its mail is on the page, for the whole wait.
        double m_openStarted{ 0 };
        double m_openPrepared{ 0 };
        /// The message the user just said is no promotion.
        int64_t m_keptMessage{ 0 };
        /// When the wheel last turned over the reading view, and when its
        /// scroll bar was last shown to a pointer while it lacked the focus.
        uint64_t m_bodyWheeled{ 0 };
        uint64_t m_scrollbarShown{ 0 };
        /// The reading view's environment, for the pictures Kabelpost fetches.
        Microsoft::Web::WebView2::Core::CoreWebView2Environment m_webEnvironment{ nullptr };
        /// Picture requests of the reading view waiting for Kabelpost to
        /// fetch them, by number - touched on the window's thread only.
        uint64_t m_nextImage{ 0 };
        std::map<uint64_t, std::pair<Microsoft::Web::WebView2::Core::CoreWebView2WebResourceRequestedEventArgs,
                                     winrt::Windows::Foundation::Deferral>>
            m_pendingImages;
    public:
        /// A fetched picture (or none: stream null) to its waiting request.
        void AnswerImage(uint64_t id, Windows::Storage::Streams::IRandomAccessStream const& stream, std::wstring const& type);
    private:
        /// How to unsubscribe from the open message's sender.
        ::Kabelpost::Core::Ui::Unsubscribe m_unsubscribe;
        /// Answers about suggested addresses the host has not stored yet.
        ::Kabelpost::Core::Ui::AddressAnswers m_answers;
        /// The identity bar's latest question; older answers are dropped.
        uint64_t m_identityGeneration{ 0 };
        /// The identity dialog waiting for the host's answer.
        Microsoft::UI::Xaml::Controls::ContentDialog m_identityDialog{ nullptr };
        Microsoft::UI::Xaml::Controls::TextBlock m_identityStatus{ nullptr };
        std::wstring m_identityPending;
        /// A password being checked from Settings: for whom, and where the
        /// answer goes.
        std::wstring m_passwordFor;
        Microsoft::UI::Xaml::Controls::TextBlock m_passwordStatus{ nullptr };
        Microsoft::UI::Xaml::Controls::Flyout m_passwordFlyout{ nullptr };

        /// The message the sending bar is about, and its draft.
        int64_t m_sendingOutbox{ 0 };
        int64_t m_sendingDraft{ 0 };
        std::wstring m_sendingSubject;
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_sendingTimer{ nullptr };
        std::function<void()> m_sendingTick;
        int m_queuedToken{};
        int m_outgoingToken{};
        int m_cancelledToken{};

        std::deque<::Kabelpost::Core::Json::Value> m_confirmations;
        bool m_confirming{ false };

        /// The page and message on show, and where Back goes (Ui/MainModel.h).
        ::Kabelpost::Core::Ui::ViewState m_view;
        std::unique_ptr<::Kabelpost::CalendarPane> m_calendarPane;
        /// BuildNavigation selecting again what was selected before.
        bool m_rebuildingNavigation{ false };
        /// A selection made in code that is not a page change.
        bool m_quietSelection{ false };
    };
}

namespace winrt::Kabelpost::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
