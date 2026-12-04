#include "Test.h"
#include "MailSummary.h"

using namespace Kabelpost::Core;

namespace
{
    MailSummary TwoIdentities()
    {
        MailSummary summary;
        summary.Identities = {
            { L"alex@example.com", L"Alex", IdentityKind::Primary, L"", { { L"inbox", L"", 2 }, { L"sent", L"", 0 } } },
            { L"shop@example.se", L"", IdentityKind::Forwarded, L"alex@example.com", { { L"inbox", L"", 1 } } },
        };
        summary.Latest = {
            { L"shop@example.se", L"Cloudflare", L"Renewal", 1000, true },
            { L"alex@example.com", L"Anna", L"Hej", 900, true },
            { L"alex@example.com", L"GitHub", L"Issue", 800, false },
        };
        return summary;
    }
}

TEST(MailSummary_InOrderPutsNamedAddressesFirst)
{
    MailSummary mail;
    for (auto address : { L"a@x.se", L"b@x.se", L"c@x.se", L"d@x.se" })
    {
        IdentitySummary identity;
        identity.Address = address;
        mail.Identities.push_back(identity);
    }
    CHECK((mail.InOrder({}) == std::vector<size_t>{ 0, 1, 2, 3 }));
    // Named ones first, in that order; one no longer there is skipped; the
    // rest follow as they come.
    CHECK((mail.InOrder({ L"c@x.se", L"gone@x.se", L"a@x.se" }) == std::vector<size_t>{ 2, 0, 1, 3 }));
    CHECK((mail.InOrder({ L"d@x.se", L"c@x.se", L"b@x.se", L"a@x.se" }) == std::vector<size_t>{ 3, 2, 1, 0 }));
}

TEST(MailSummary_UnreadAddsUpFolders)
{
    CHECK_EQ(2, TwoIdentities().Identities[0].Unread());
}

TEST(MailSummary_JsonRoundTrip)
{
    auto original = TwoIdentities();
    auto copy = MailSummary::FromJson(*Json::Parse(Json::Write(original.ToJson())));

    CHECK_EQ(size_t{ 2 }, copy.Identities.size());
    CHECK(copy.Identities[1].Kind == IdentityKind::Forwarded);
    CHECK_EQ(std::wstring(L"alex@example.com"), copy.Identities[1].Via);
    CHECK_EQ(1, copy.Identities[1].Folders[0].Unread);
    CHECK_EQ(size_t{ 3 }, copy.Latest.size());
    CHECK_EQ(1000LL, copy.Latest[0].Received);
    CHECK(copy.Latest[0].Unread);
    CHECK(!copy.Latest[2].Unread);
}

TEST(MailSummary_LatestLeavesOutHiddenIdentities)
{
    auto latest = TwoIdentities().LatestFor({ L"shop@example.se" }, 10);
    CHECK_EQ(size_t{ 2 }, latest.size());
    CHECK_EQ(std::wstring(L"Anna"), latest[0].From);
}

TEST(MailSummary_LatestStopsAtCount)
{
    CHECK_EQ(size_t{ 1 }, TwoIdentities().LatestFor({}, 1).size());
}

TEST(MailSummary_NewMailSinceLastSeen)
{
    auto summary = TwoIdentities();
    CHECK(summary.HasNewSince(950, {}));
    CHECK(!summary.HasNewSince(1000, {}));
}

TEST(MailSummary_HiddenIdentityDoesNotBadge)
{
    // Only the forwarded address has mail newer than 950, and it is hidden.
    CHECK(!TwoIdentities().HasNewSince(950, { L"shop@example.se" }));
}

TEST(MailSummary_SimulatedHasForwardedAddress)
{
    auto summary = MailSummary::Simulated(2, 100000);
    CHECK_EQ(size_t{ 3 }, summary.Identities.size());
    CHECK(summary.Identities[2].Kind == IdentityKind::Forwarded);
    CHECK(!summary.Latest.empty());
    CHECK(summary.Latest.front().Received <= 100000);
}

TEST(MailSummary_SimulatedNoneIsEmpty)
{
    auto summary = MailSummary::Simulated(0, 100000);
    CHECK(summary.Identities.empty());
    CHECK(summary.Latest.empty());
}

TEST(MailSummary_LatestKeepsMessageIds)
{
    MailSummary summary;
    summary.Latest.push_back({ L"alex@example.com", L"Bo", L"Hej", 1794229500, true, 4711 });
    auto back = MailSummary::FromJson(summary.ToJson());
    CHECK_EQ(int64_t{ 4711 }, back.Latest[0].Id);
    CHECK(back.Latest[0].FromAddress.empty() && back.Latest[0].Brand.empty());
}

TEST(MailSummary_LatestKeepsWhatTheSendersPictureNeeds)
{
    MailSummary summary;
    MessageSummary message{ L"alex@example.com", L"LinkedIn", L"Jobs", 1794229500, true, 7, L"jobs@linkedin.com",
                            "linkedin.com" };
    // And the rest of a row: the panel's are the message list's.
    message.Preview = L"Three new jobs";
    message.To = L"Alex";
    message.Flagged = message.HasAttachments = true;
    message.Size = 2048;
    summary.Latest.push_back(message);
    auto back = MailSummary::FromJson(summary.ToJson());
    CHECK(back.Latest[0].FromAddress == L"jobs@linkedin.com");
    CHECK(back.Latest[0].Brand == "linkedin.com");
    CHECK(back.Latest[0].Preview == L"Three new jobs" && back.Latest[0].To == L"Alex");
    CHECK(back.Latest[0].Flagged && back.Latest[0].HasAttachments && back.Latest[0].Size == 2048);
}
