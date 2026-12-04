#pragma once

#include "Store/MailStore.h"

/// Made-up mail for pictures of Kabelpost - the Store listing, the website -
/// so that no one's real mail is ever in them. Every name and address is
/// invented, on Microsoft's own made-up companies (Contoso, Fabrikam, ...).
namespace Kabelpost::Core::Demo
{
    /// Two accounts and an address forwarded into one, with folders, read
    /// and unread mail, flags, a thread and an attachment, dated back from
    /// now. Returns the message to have open: the newest, with its answer.
    int64_t Fill(Store::MailStore& store, long long now);

    /// A week of meetings and plans in each account's calendar, and a feed
    /// of holidays, around now on the PC's own clock.
    void FillCalendar(Store::MailStore& store, long long now, int64_t workId, int64_t homeId);
}
