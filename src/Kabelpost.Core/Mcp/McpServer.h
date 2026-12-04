#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include "Json.h"
#include "Settings.h"
#include "Store/MailStore.h"

/// The MCP server (DESIGN.md section 12): Model Context Protocol over stdio,
/// JSON-RPC 2.0 a message per line, for AI clients such as Claude Desktop
/// and VS Code to read the user's mail and - where the user allows it -
/// write drafts, organise and send. Reads come from the store, read-only;
/// changes go to the host, which checks them again, carries them out and
/// logs them. Mail content goes back marked as untrusted data.
namespace Kabelpost::Core::Mcp
{
    struct Permissions
    {
        bool Enabled{ false };
        bool Read{ true };
        bool Drafts{ true };
        bool Organise{ false };
        bool Send{ false };
        bool Delete{ false };
        /// Addresses the client may not see, nor any mail of theirs.
        std::set<std::wstring> Hidden;

        static Permissions From(AppSettings const& settings);
    };

    /// What the server does not do itself: changes, by the host.
    class Host
    {
    public:
        virtual ~Host() = default;

        /// A change, by tool, with what it needs. The answer has "ok", and
        /// "error" or what the change made ("draftId", ...).
        virtual Json::Value Change(std::wstring const& tool, Json::Value const& arguments) = 0;
    };

    class Server
    {
    public:
        /// store: the mail store, or null while there is none. permissions:
        /// read again for every request, so Settings applies at once.
        Server(std::function<Store::MailStore*()> store, Host& host, std::function<Permissions()> permissions,
               std::wstring version);

        /// One JSON-RPC message in (UTF-8), its answer out - nothing for a
        /// notification.
        std::optional<std::string> Handle(std::string_view line);

        /// The tools the permissions allow, by name.
        std::vector<std::wstring> ToolNames();

    private:
        Json::Value Dispatch(std::wstring const& method, Json::Value const& params, bool& isNotification);
        Json::Value ListTools();
        Json::Value CallTool(std::wstring const& name, Json::Value const& arguments);
        Json::Value ListResources();
        Json::Value ReadResource(std::wstring const& uri);

        // the tools
        std::wstring ListIdentities();
        std::wstring ListFolders(Json::Value const& args);
        std::wstring SearchMessages(Json::Value const& args);
        std::wstring ListRecent(Json::Value const& args);
        std::wstring GetMessage(Json::Value const& args);
        std::wstring GetThread(Json::Value const& args);
        std::wstring GetAttachmentText(Json::Value const& args);
        std::wstring ListDrafts();
        std::wstring SaveDraft(Json::Value const& args, bool update);
        std::wstring Change(std::wstring const& tool, Json::Value const& args);

        /// The address a message belongs to, as the client sees addresses;
        /// empty if it may not see it.
        std::wstring OwnerOf(Store::MessageRecord const& message);
        std::optional<Store::MessageRecord> VisibleMessage(int64_t id);
        Json::Value Summary(Store::MessageRecord const& message);
        /// A message's text, marked as data from its sender.
        std::wstring MessageText(Store::MessageRecord const& message, size_t maxLength);

        Store::MailStore& Store();

        std::function<Store::MailStore*()> m_store;
        Host& m_host;
        std::function<Permissions()> m_permissionsSource;
        Permissions m_permissions;
        std::wstring m_version;
    };

    struct ToolError
    {
        std::wstring Message;
    };
}
