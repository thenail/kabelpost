#include "pch.h"
#include "Settings.h"

#include <ShlObj.h>
#include <appmodel.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace Kabelpost::Core
{
    namespace
    {
        std::wstring RoamingAppData()
        {
            PWSTR path = nullptr;
            std::wstring result;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path)))
                result = path;
            CoTaskMemFree(path);
            return result;
        }

        std::optional<std::string> ReadAllBytes(std::wstring const& path)
        {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return std::nullopt;

            LARGE_INTEGER size{};
            std::optional<std::string> result;

            // A settings file larger than this is not a settings file.
            if (GetFileSizeEx(file, &size) && size.QuadPart < 16 * 1024 * 1024)
            {
                std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
                DWORD read = 0;
                if (::ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr))
                {
                    bytes.resize(read);
                    result = std::move(bytes);
                }
            }

            CloseHandle(file);
            return result;
        }

        int ReadInt(Json::Value const& object, wchar_t const* name, int fallback)
        {
            auto value = object.Find(name);
            return value && value->AsInt() ? *value->AsInt() : fallback;
        }

        bool ReadBool(Json::Value const& object, wchar_t const* name, bool fallback)
        {
            auto value = object.Find(name);
            return value && value->AsBool() ? *value->AsBool() : fallback;
        }
    }

    std::wstring PackageLocalState()
    {
        UINT32 length = 0;
        if (GetCurrentPackageFamilyName(&length, nullptr) != ERROR_INSUFFICIENT_BUFFER) return {};
        std::wstring family(length, L'\0');
        if (GetCurrentPackageFamilyName(&length, family.data()) != ERROR_SUCCESS) return {};
        family.resize(length ? length - 1 : 0);

        PWSTR local = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
            path = std::wstring(local) + L"\\Packages\\" + family + L"\\LocalState";
        CoTaskMemFree(local);
        return path;
    }

    std::wstring DataOverride()
    {
        wchar_t folder[MAX_PATH]{};
        auto length = GetEnvironmentVariableW(L"KABELPOST_DATA", folder, MAX_PATH);
        return length > 0 && length < MAX_PATH ? std::wstring(folder, length) : std::wstring();
    }

    std::wstring AppSettings::DefaultDirectory()
    {
        if (auto data = DataOverride(); !data.empty()) return data;
        if (auto packaged = PackageLocalState(); !packaged.empty()) return packaged;
        return RoamingAppData() + L"\\Kabelpost";
    }

    std::wstring AppSettings::DefaultPath()
    {
        return DefaultDirectory() + L"\\settings.json";
    }

    AppSettings AppSettings::LoadDefault()
    {
        return Load(DefaultPath());
    }

    AppSettings AppSettings::Load(std::wstring const& path)
    {
        auto bytes = ReadAllBytes(path);
        if (!bytes) return {};

        auto root = Json::Parse(Json::FromUtf8(*bytes));
        if (!root || root->GetKind() != Json::Value::Kind::Object) return {};

        return FromJson(*root);
    }

    AppSettings AppSettings::FromJson(Json::Value const& root)
    {
        AppSettings settings;
        if (root.GetKind() != Json::Value::Kind::Object) return settings;

        if (auto panel = root.Find(L"PanelFolders"))
            for (auto const& [address, keys] : panel->Members())
            {
                std::vector<std::wstring> list;
                for (auto const& key : keys.Items())
                    if (auto text = key.AsString(); text && !text->empty()) list.push_back(*text);
                if (!address.empty()) settings.PanelFolders[address] = std::move(list);
            }
        if (auto hidden = root.Find(L"PanelHiddenIdentities"))
            for (auto const& item : hidden->Items())
                if (auto address = item.AsString(); address && !address->empty())
                    settings.PanelHiddenIdentities.insert(*address);

        settings.PanelMessageCount = std::clamp(ReadInt(root, L"PanelMessageCount", settings.PanelMessageCount),
                                                MinPanelMessageCount, MaxPanelMessageCount);
        settings.Notifications = ReadBool(root, L"Notifications", settings.Notifications);
        settings.KeepMonths = std::clamp(ReadInt(root, L"KeepMonths", settings.KeepMonths), 0, 120);
        settings.UndoSendSeconds = std::clamp(ReadInt(root, L"UndoSendSeconds", settings.UndoSendSeconds), 0, 60);
        settings.McpEnabled = ReadBool(root, L"McpEnabled", settings.McpEnabled);
        settings.McpRead = ReadBool(root, L"McpRead", settings.McpRead);
        settings.McpDrafts = ReadBool(root, L"McpDrafts", settings.McpDrafts);
        settings.McpOrganise = ReadBool(root, L"McpOrganise", settings.McpOrganise);
        settings.McpSend = ReadBool(root, L"McpSend", settings.McpSend);
        settings.McpSendConfirm = ReadBool(root, L"McpSendConfirm", settings.McpSendConfirm);
        settings.McpDelete = ReadBool(root, L"McpDelete", settings.McpDelete);
        if (auto mcpHidden = root.Find(L"McpHiddenIdentities"))
            for (auto const& item : mcpHidden->Items())
                if (auto address = item.AsString(); address && !address->empty())
                    settings.McpHiddenIdentities.insert(*address);

        if (auto last = root.Find(L"LastMessage"); last && last->AsNumber() && *last->AsNumber() > 0)
            settings.LastMessage = static_cast<long long>(*last->AsNumber());
        if (auto view = root.Find(L"LastView"); view && view->AsString()) settings.LastView = *view->AsString();
        if (auto view = root.Find(L"CalendarView"); view && view->AsString()) settings.CalendarView = *view->AsString();
        settings.NavPaneWidth = std::clamp(ReadInt(root, L"NavPaneWidth", settings.NavPaneWidth), 200, 600);
        settings.ListWidth = std::clamp(ReadInt(root, L"ListWidth", settings.ListWidth), 260, 1400);
        if (auto order = root.Find(L"AddressOrder"))
            for (auto const& item : order->Items())
                if (auto address = item.AsString(); address && !address->empty())
                    settings.AddressOrder.push_back(*address);
        if (auto groups = root.Find(L"AddressGroups"))
            for (auto const& item : groups->Items())
            {
                AddressGroup group;
                if (auto id = item.Find(L"Id"); id && id->AsString()) group.Id = *id->AsString();
                if (auto members = item.Find(L"Members"))
                    for (auto const& member : members->Items())
                        if (auto address = member.AsString(); address && !address->empty()) group.Members.push_back(*address);
                if (!group.Id.empty()) settings.AddressGroups.push_back(std::move(group));
            }
        if (auto folders = root.Find(L"FolderOrder"))
            for (auto const& [address, keys] : folders->Members())
            {
                std::vector<std::wstring> list;
                for (auto const& key : keys.Items())
                    if (auto text = key.AsString(); text && !text->empty()) list.push_back(*text);
                if (!address.empty() && !list.empty()) settings.FolderOrder[address] = std::move(list);
            }
        settings.ShowFlagged = ReadBool(root, L"ShowFlagged", settings.ShowFlagged);
        settings.HidePromotions = ReadBool(root, L"HidePromotions", settings.HidePromotions);
        settings.RemoteImages = std::clamp(ReadInt(root, L"RemoteImages", settings.RemoteImages), 0, 2);
        if (auto senders = root.Find(L"ImageSenders"))
            for (auto const& item : senders->Items())
                if (auto address = item.AsString(); address && !address->empty()) settings.ImageSenders.insert(*address);
        if (auto spam = root.Find(L"ReadSpam"))
            for (auto const& item : spam->Items())
                if (auto address = item.AsString(); address && !address->empty()) settings.ReadSpam.insert(*address);
        if (auto reading = root.Find(L"ReadPromotions"))
            for (auto const& item : reading->Items())
                if (auto address = item.AsString(); address && !address->empty()) settings.ReadPromotions.insert(*address);
        if (auto moving = root.Find(L"MovePromotions"))
            for (auto const& item : moving->Items())
                if (auto address = item.AsString(); address && !address->empty()) settings.MovePromotions.insert(*address);
        settings.ListPreview = ReadBool(root, L"ListPreview", settings.ListPreview);
        settings.ListDate = ReadBool(root, L"ListDate", settings.ListDate);
        settings.ListSenderAddress = ReadBool(root, L"ListSenderAddress", settings.ListSenderAddress);
        settings.ListRecipients = ReadBool(root, L"ListRecipients", settings.ListRecipients);
        settings.ListSize = ReadBool(root, L"ListSize", settings.ListSize);
        settings.ListPictures = ReadBool(root, L"ListPictures", settings.ListPictures);

        // Seconds since 1970 run past what an int holds in 2038; the JSON
        // number is a double, which holds them exactly.
        if (auto seen = root.Find(L"LastSeen"); seen && seen->AsNumber() && *seen->AsNumber() > 0)
            settings.LastSeen = static_cast<long long>(*seen->AsNumber());

        return settings;
    }

    Json::Value AppSettings::ToJson() const
    {
        auto hidden = Json::Value::MakeArray();
        for (auto const& address : PanelHiddenIdentities)
            hidden.Append(address);

        auto root = Json::Value::MakeObject();
        root.Set(L"PanelHiddenIdentities", std::move(hidden));
        auto panelFolders = Json::Value::MakeObject();
        for (auto const& [address, keys] : PanelFolders)
        {
            auto list = Json::Value::MakeArray();
            for (auto const& key : keys) list.Append(key);
            panelFolders.Set(address, std::move(list));
        }
        root.Set(L"PanelFolders", std::move(panelFolders));
        root.Set(L"PanelMessageCount", PanelMessageCount);
        root.Set(L"Notifications", Notifications);
        root.Set(L"KeepMonths", KeepMonths);
        root.Set(L"UndoSendSeconds", UndoSendSeconds);
        root.Set(L"McpEnabled", McpEnabled);
        root.Set(L"McpRead", McpRead);
        root.Set(L"McpDrafts", McpDrafts);
        root.Set(L"McpOrganise", McpOrganise);
        root.Set(L"McpSend", McpSend);
        root.Set(L"McpSendConfirm", McpSendConfirm);
        root.Set(L"McpDelete", McpDelete);
        auto mcpHidden = Json::Value::MakeArray();
        for (auto const& address : McpHiddenIdentities) mcpHidden.Append(address);
        root.Set(L"McpHiddenIdentities", std::move(mcpHidden));
        root.Set(L"LastMessage", static_cast<double>(LastMessage));
        root.Set(L"LastView", LastView);
        root.Set(L"CalendarView", CalendarView);
        root.Set(L"NavPaneWidth", NavPaneWidth);
        root.Set(L"ListWidth", ListWidth);
        auto order = Json::Value::MakeArray();
        for (auto const& address : AddressOrder) order.Append(address);
        root.Set(L"AddressOrder", std::move(order));
        auto groups = Json::Value::MakeArray();
        for (auto const& group : AddressGroups)
        {
            auto item = Json::Value::MakeObject();
            item.Set(L"Id", group.Id);
            auto members = Json::Value::MakeArray();
            for (auto const& address : group.Members) members.Append(address);
            item.Set(L"Members", std::move(members));
            groups.Append(std::move(item));
        }
        root.Set(L"AddressGroups", std::move(groups));
        auto folderOrder = Json::Value::MakeObject();
        for (auto const& [address, keys] : FolderOrder)
        {
            auto list = Json::Value::MakeArray();
            for (auto const& key : keys) list.Append(key);
            folderOrder.Set(address, std::move(list));
        }
        root.Set(L"FolderOrder", std::move(folderOrder));
        root.Set(L"ShowFlagged", ShowFlagged);
        root.Set(L"HidePromotions", HidePromotions);
        root.Set(L"RemoteImages", RemoteImages);
        auto imageSenders = Json::Value::MakeArray();
        for (auto const& address : ImageSenders) imageSenders.Append(address);
        root.Set(L"ImageSenders", std::move(imageSenders));
        auto moving = Json::Value::MakeArray();
        for (auto const& address : MovePromotions) moving.Append(address);
        root.Set(L"MovePromotions", std::move(moving));
        auto reading = Json::Value::MakeArray();
        for (auto const& address : ReadPromotions) reading.Append(address);
        root.Set(L"ReadPromotions", std::move(reading));
        auto spam = Json::Value::MakeArray();
        for (auto const& address : ReadSpam) spam.Append(address);
        root.Set(L"ReadSpam", std::move(spam));
        root.Set(L"ListPreview", ListPreview);
        root.Set(L"ListDate", ListDate);
        root.Set(L"ListSenderAddress", ListSenderAddress);
        root.Set(L"ListRecipients", ListRecipients);
        root.Set(L"ListSize", ListSize);
        root.Set(L"ListPictures", ListPictures);
        root.Set(L"LastSeen", static_cast<double>(LastSeen));
        return root;
    }

    long long AppSettings::KeepSince(long long now) const
    {
        // A month as the calendar's average, 30.44 days: close enough for
        // what to keep, and no calendar arithmetic to get wrong.
        return KeepMonths > 0 ? now - static_cast<long long>(KeepMonths * 30.44 * 86400) : 0;
    }

    bool AppSettings::Save(std::optional<std::wstring> const& path) const
    {
        auto target = path.value_or(DefaultPath());

        auto directory = target.substr(0, target.find_last_of(L'\\'));
        SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);

        auto temp = target + L".tmp";
        auto bytes = Json::ToUtf8(Json::Write(ToJson()));

        HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;

        DWORD written = 0;
        bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
                  && written == bytes.size();
        CloseHandle(file);

        // Losing a preference is preferable to crashing the tray app.
        if (!ok)
        {
            DeleteFileW(temp.c_str());
            return false;
        }

        return MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
}
