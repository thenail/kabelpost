#pragma once

#include <vector>
#include "Mime/Mime.h"
#include "Store/MailStore.h"

/// Forwarded addresses (DESIGN.md section 5): which addresses a message was
/// delivered to, sent to, or sent from - kept with each message, so that
/// which address it belongs to is a lookup, and an address added later finds
/// the mail it already had.
namespace Kabelpost::Core::Identities
{
    /// The addresses in a message's headers that can tie it to an address
    /// of the user's: where it was delivered (Delivered-To, X-Original-To,
    /// X-Forwarded-To, Envelope-To), who it was written to (To, Cc), who it
    /// is from (From, Reply-To), and a mailing list's own address (List-Post,
    /// kind 'l'). Lower case, each once per kind.
    std::vector<Store::MessageAddress> AddressesOf(Mime::Message const& headers);

    /// Mail from a mailing list or a newsletter service: its To is the
    /// list's, which says nothing about where the user gets mail.
    bool IsList(Mime::Message const& headers);

    /// The headers of a whole stored message, without parsing its body.
    Mime::Message HeadersOf(std::string_view raw);

    /// The header fields that show which addresses a message came in
    /// through, for FETCH BODY.PEEK[HEADER.FIELDS (...)].
    inline constexpr char TraceFields[] = "RECEIVED DELIVERED-TO X-ORIGINAL-TO X-FORWARDED-TO X-FORWARDED-FOR ENVELOPE-TO";

    /// Whether a message came in through an address: a delivery header
    /// names it (Delivered-To, X-Original-To, X-Forwarded-To,
    /// X-Forwarded-For, Envelope-To), or a server on the way took it for it
    /// ("Received: ... for <address>"). Mail sent to an address the user
    /// got by Bcc or as one of a group's members was taken for the user's
    /// own address instead.
    bool CameThrough(Mime::Message const& headers, std::wstring const& address);
}
