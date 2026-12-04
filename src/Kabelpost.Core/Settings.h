#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "Json.h"

namespace Kabelpost::Core
{
    /// Installed from the Store, the package's own LocalState
    /// (%LOCALAPPDATA%\Packages\<family>\LocalState), where its mail and
    /// settings live; empty when not packaged. Windows would redirect writes
    /// to plain %LOCALAPPDATA% into LocalCache instead - or, on Windows 10
    /// before 1903, not at all - so packaged, the app asks for this.
    std::wstring PackageLocalState();

    /// The folder KABELPOST_DATA names, for the mail and settings both -
    /// --demo's made-up mail (Demo.h) - or empty. Before PackageLocalState.
    std::wstring DataOverride();

    /// Addresses kept together down the left side, set apart from the rest
    /// by some room above and below - no name, nothing to fold.
    struct AddressGroup
    {
        /// Its own, for as long as it lasts: "1", "2", ...
        std::wstring Id;
        /// Its addresses, as the user put them in it.
        std::vector<std::wstring> Members;

        bool operator==(AddressGroup const&) const = default;
    };

    /// Persisted preferences, stored as JSON under %APPDATA%\Kabelpost
    /// (packaged: PackageLocalState).
    ///
    /// Only preferences live here. Accounts, identities and mail live in the
    /// mail store (DESIGN.md section 7), and secrets in Windows Credential
    /// Manager - never in this file.
    ///
    /// Loading is deliberately forgiving: a corrupt or unreadable file yields
    /// defaults rather than an error, because a tray app that refuses to start
    /// over a bad settings file is worse than one that forgets a preference.
    struct AppSettings
    {
        /// Identities (by address) left out of the taskbar panel. They do not
        /// raise the new-mail badge either.
        std::set<std::wstring> PanelHiddenIdentities;
        /// Which of an address's folders the panel lists, by key ("inbox",
        /// "*promotions", a label); an address not named: its Inbox. One
        /// with none is in PanelHiddenIdentities too.
        std::map<std::wstring, std::vector<std::wstring>> PanelFolders;

        /// How many messages the taskbar panel lists.
        int PanelMessageCount{ 10 };

        /// Windows notifications for new mail. Off unless the user asks.
        bool Notifications{ false };

        /// How much mail is kept on this PC, in months; 0 keeps everything
        /// (DESIGN.md section 6). Older mail is still found on the server.
        int KeepMonths{ 0 };

        /// The oldest a message may be and be kept, in Unix seconds; 0 when
        /// everything is kept.
        long long KeepSince(long long now) const;

        /// How long a sent message waits in the outbox, to be taken back
        /// (DESIGN.md section 10), in seconds; 0 sends at once.
        int UndoSendSeconds{ 5 };

        /// The MCP server (DESIGN.md section 12): off until turned on; then
        /// what clients may do, by group, and which addresses they may see.
        bool McpEnabled{ false };
        bool McpRead{ true };
        bool McpDrafts{ true };
        bool McpOrganise{ false };
        bool McpSend{ false };
        /// Each send waits for the user's yes in a Kabelpost dialog.
        bool McpSendConfirm{ true };
        bool McpDelete{ false };
        std::set<std::wstring> McpHiddenIdentities;

        /// What the main window showed when it was last closed: the open
        /// message (its id in the mail store; 0 for none), and the page by
        /// navigation tag - so it opens there again.
        long long LastMessage{ 0 };
        std::wstring LastView;
        /// The calendar's view as the user last chose it: "day", "week",
        /// "month" or "agenda"; empty for the week.
        std::wstring CalendarView;

        /// The main window's columns as the user dragged them, in DIPs: the
        /// addresses down the left, and the message list; the message itself
        /// has the rest.
        int NavPaneWidth{ 300 };
        int ListWidth{ 340 };

        /// The addresses down the left side, in the order the user put them
        /// in; ones not named follow in the accounts' own order.
        std::vector<std::wstring> AddressOrder;
        /// Groups of addresses; each one's place is "group|<id>" in
        /// AddressOrder, its members after it.
        std::vector<AddressGroup> AddressGroups;
        /// Flagged, every account's flagged mail, at the top of the left side.
        bool ShowFlagged{ true };
        /// Promotions - advertising, newsletters - shown under Promotions,
        /// not in the Inbox (only here: the server's Inbox keeps them).
        bool HidePromotions{ false };
        /// Pictures from the internet in a message: 0 never, 1 ask first
        /// (the default), 2 always - but never by themselves in Junk.
        int RemoteImages{ 1 };
        /// Senders, by address, whose pictures are shown without asking.
        std::set<std::wstring> ImageSenders;
        /// Accounts, by address, whose promotions are moved out of the Inbox
        /// on the server, into a Promotions folder.
        std::set<std::wstring> MovePromotions;
        /// Accounts, by address, whose promotions are marked read as they
        /// come - those waiting already too - here and on the server.
        std::set<std::wstring> ReadPromotions;
        /// Accounts, by address, whose Spam is marked read as it comes -
        /// what is there already too - here and on the server.
        std::set<std::wstring> ReadSpam;
        /// Each address's folders in the order the user put them in, by
        /// key - each among the folders beside it; ones not named follow in
        /// the server's order.
        std::map<std::wstring, std::vector<std::wstring>> FolderOrder;

        /// What the message list shows of each message besides its sender
        /// and subject; chosen from the list's right-click menu.
        bool ListPreview{ true };
        bool ListDate{ true };
        bool ListSenderAddress{ false };
        bool ListRecipients{ false };
        bool ListSize{ false };
        bool ListPictures{ true };

        /// When the user last looked at their mail - the main window or the
        /// panel opened - in Unix seconds. Mail newer than this badges the
        /// tray icon. Zero: never.
        long long LastSeen{ 0 };

        static constexpr int MinPanelMessageCount = 3;
        static constexpr int MaxPanelMessageCount = 25;

        static std::wstring DefaultDirectory();
        static std::wstring DefaultPath();

        static AppSettings LoadDefault();
        static AppSettings Load(std::wstring const& path);

        /// Writes via a temporary file, so a crash mid-save cannot truncate
        /// the settings. Returns false if nothing could be written.
        bool Save(std::optional<std::wstring> const& path = std::nullopt) const;

        static AppSettings FromJson(Json::Value const& root);
        Json::Value ToJson() const;
    };
}
