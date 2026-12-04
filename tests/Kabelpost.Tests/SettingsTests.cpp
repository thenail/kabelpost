#include "Test.h"
#include "Settings.h"

#include <windows.h>

using namespace Kabelpost::Core;

namespace
{
    std::wstring TempPath(wchar_t const* name)
    {
        wchar_t folder[MAX_PATH]{};
        GetTempPathW(MAX_PATH, folder);
        return std::wstring(folder) + name;
    }
}

TEST(Settings_DefaultsAreQuiet)
{
    AppSettings settings;
    CHECK(!settings.Notifications);
    CHECK(settings.PanelHiddenIdentities.empty());
    CHECK_EQ(10, settings.PanelMessageCount);
}

TEST(Settings_AddressOrderRoundTrip)
{
    AppSettings settings;
    CHECK(settings.AddressOrder.empty());
    settings.AddressOrder = { L"b@example.com", L"a@example.com" };
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK(loaded.AddressOrder == settings.AddressOrder);
}

TEST(Settings_ColumnWidthsRoundTripWithinLimits)
{
    AppSettings settings;
    CHECK_EQ(300, settings.NavPaneWidth);
    CHECK_EQ(340, settings.ListWidth);
    settings.NavPaneWidth = 420;
    settings.ListWidth = 500;
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK_EQ(420, loaded.NavPaneWidth);
    CHECK_EQ(500, loaded.ListWidth);

    // A width from a hand-edited file stays usable.
    settings.NavPaneWidth = 5;
    settings.ListWidth = 99999;
    loaded = AppSettings::FromJson(settings.ToJson());
    CHECK_EQ(200, loaded.NavPaneWidth);
    CHECK_EQ(1400, loaded.ListWidth);
}

TEST(Settings_LastViewRoundTrip)
{
    AppSettings settings;
    CHECK_EQ(0LL, settings.LastMessage);
    CHECK(settings.LastView.empty());
    settings.LastMessage = 123456;
    settings.LastView = L"folder:a@example.se|inbox";
    CHECK(settings.CalendarView.empty());
    settings.CalendarView = L"month";
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK_EQ(123456LL, loaded.LastMessage);
    CHECK(loaded.LastView == L"folder:a@example.se|inbox");
    CHECK(loaded.CalendarView == L"month");
}

TEST(Settings_ListFieldsRoundTrip)
{
    AppSettings defaults;
    CHECK(defaults.ListPreview && defaults.ListDate);
    CHECK(!defaults.ListSenderAddress && !defaults.ListRecipients && !defaults.ListSize);

    AppSettings settings;
    settings.ListPreview = false;
    settings.ListSize = true;
    settings.ListRecipients = true;
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK(!loaded.ListPreview);
    CHECK(loaded.ListDate);
    CHECK(!loaded.ListSenderAddress);
    CHECK(loaded.ListRecipients);
    CHECK(loaded.ListSize);
}

TEST(Settings_RoundTripThroughFile)
{
    AppSettings settings;
    settings.PanelHiddenIdentities = { L"someone@gmail.com", L"wattstrada@nagel.se" };
    settings.PanelMessageCount = 7;
    settings.Notifications = true;
    settings.LastSeen = 4102444800; // 2100-01-01: past the 32-bit limit

    auto path = TempPath(L"kabelpost-settings-test.json");
    CHECK(settings.Save(path));

    auto loaded = AppSettings::Load(path);
    DeleteFileW(path.c_str());

    CHECK(loaded.PanelHiddenIdentities == settings.PanelHiddenIdentities);
    CHECK_EQ(7, loaded.PanelMessageCount);
    CHECK(loaded.Notifications);
    CHECK_EQ(4102444800LL, loaded.LastSeen);
}

TEST(Settings_MissingFileGivesDefaults)
{
    auto loaded = AppSettings::Load(TempPath(L"kabelpost-does-not-exist.json"));
    CHECK(!loaded.Notifications);
    CHECK_EQ(10, loaded.PanelMessageCount);
}

TEST(Settings_CorruptFileGivesDefaults)
{
    auto path = TempPath(L"kabelpost-settings-corrupt.json");
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    char const junk[] = "{ \"Notifications\": tru";
    DWORD written = 0;
    WriteFile(file, junk, sizeof(junk) - 1, &written, nullptr);
    CloseHandle(file);

    auto loaded = AppSettings::Load(path);
    DeleteFileW(path.c_str());
    CHECK(!loaded.Notifications);
}

TEST(Settings_PanelCountIsClamped)
{
    auto root = Json::Parse(L"{ \"PanelMessageCount\": 500 }");
    CHECK_EQ(AppSettings::MaxPanelMessageCount, AppSettings::FromJson(*root).PanelMessageCount);

    root = Json::Parse(L"{ \"PanelMessageCount\": 0 }");
    CHECK_EQ(AppSettings::MinPanelMessageCount, AppSettings::FromJson(*root).PanelMessageCount);
}

TEST(Settings_KeepMonths)
{
    AppSettings settings;
    CHECK_EQ(0LL, settings.KeepSince(1'000'000'000));
    settings.KeepMonths = 12;
    CHECK_RANGE(1'000'000'000.0 - 366 * 86400, 1'000'000'000.0 - 364 * 86400, static_cast<double>(settings.KeepSince(1'000'000'000)));

    auto root = Json::Parse(L"{ \"KeepMonths\": 6 }");
    CHECK_EQ(6, AppSettings::FromJson(*root).KeepMonths);
    root = Json::Parse(L"{ \"KeepMonths\": -3 }");
    CHECK_EQ(0, AppSettings::FromJson(*root).KeepMonths);
}

TEST(Settings_FolderOrderRoundTrip)
{
    AppSettings settings;
    CHECK(settings.FolderOrder.empty());
    settings.FolderOrder[L"a@example.com"] = { L"inbox", L"junk", L"[Mailbox]/To Buy" };
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK(loaded.FolderOrder == settings.FolderOrder);
}

TEST(Settings_ShowFlaggedRoundTrip)
{
    AppSettings settings;
    CHECK(settings.ShowFlagged);
    settings.ShowFlagged = false;
    CHECK(!AppSettings::FromJson(settings.ToJson()).ShowFlagged);
}

TEST(Settings_PromotionsRoundTrip)
{
    AppSettings settings;
    CHECK(!settings.HidePromotions && settings.MovePromotions.empty());
    settings.HidePromotions = true;
    settings.MovePromotions = { L"a@gmail.example" };
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK(loaded.HidePromotions && loaded.MovePromotions == settings.MovePromotions);
}

TEST(Settings_ImagesRoundTrip)
{
    AppSettings settings;
    CHECK_EQ(1, settings.RemoteImages);
    settings.RemoteImages = 2;
    settings.ImageSenders = { L"news@shop.example" };
    auto loaded = AppSettings::FromJson(settings.ToJson());
    CHECK(loaded.RemoteImages == 2 && loaded.ImageSenders == settings.ImageSenders);
}

TEST(Settings_ReadPromotionsRoundTrip)
{
    AppSettings settings;
    settings.ReadPromotions = { L"a@gmail.example" };
    CHECK(AppSettings::FromJson(settings.ToJson()).ReadPromotions == settings.ReadPromotions);
}

TEST(Settings_ReadSpamRoundTrip)
{
    AppSettings settings;
    settings.ReadSpam = { L"a@gmail.example", L"b@outlook.example" };
    CHECK(AppSettings::FromJson(settings.ToJson()).ReadSpam == settings.ReadSpam);
    CHECK(AppSettings{}.ReadSpam.empty());
}

TEST(Settings_AddressGroupsRoundTrip)
{
    AppSettings settings;
    settings.AddressOrder = { L"group|1", L"a@gmail.example", L"b@outlook.example" };
    settings.AddressGroups = { { L"1", { L"a@gmail.example" } }, { L"2", { L"b@outlook.example" } } };
    auto back = AppSettings::FromJson(settings.ToJson());
    CHECK(back.AddressOrder == settings.AddressOrder);
    CHECK(back.AddressGroups == settings.AddressGroups);
}
