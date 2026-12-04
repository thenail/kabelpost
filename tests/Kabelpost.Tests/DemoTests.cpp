#include "Test.h"
#include "Demo.h"

using namespace Kabelpost::Core;

TEST(Demo_FillsTwoAccountsAndAForwardedAddress)
{
    Store::MailStore store(L":memory:", false);
    auto open = Demo::Fill(store, 1794229500);
    CHECK(store.Accounts().size() == 2);
    CHECK(store.Identities().size() == 1);

    // The message to have open: unread, flagged, with its attachment and
    // its whole text here.
    auto message = store.Message(open);
    CHECK(message.has_value());
    CHECK(!message->Seen && message->Flagged && message->HasAttachments && message->HasBody);
    CHECK(message->Subject == L"Re: Harbor launch - final timeline");

    auto inbox = store.FolderWithRole(store.Accounts()[0].Id, "inbox");
    CHECK(inbox.has_value());
    auto list = store.Messages(inbox->Id, 100);
    CHECK(list.size() >= 10);
    CHECK(list.front().Id == open);
    for (auto const& m : list) CHECK(m.HasBody && !m.Preview.empty());
}
