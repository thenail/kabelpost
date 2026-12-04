#pragma once

#include "Mime/Mime.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// Brand Indicators for Message Identification - the logo Gmail shows
/// beside a verified sender (LinkedIn's "in", a bank's mark). A domain
/// names its logo in DNS (default._bimi.<domain>, "v=BIMI1; l=https://...
/// .svg"); a mail client shows it only for mail that passed DMARC as that
/// domain, so a forged From never wears it. The reading page puts it where
/// the sender's initial would be (Render::Heading::Logo).
///
/// Kabelpost looks once per domain, never per message: the DNS lookup and
/// the logo's download carry nothing of the user or the message.
namespace Kabelpost::Core::Render::Bimi
{
    /// The From address's domain, lower case, when the receiving server's
    /// own verdict - the topmost Authentication-Results header, which the
    /// last server to take the mail in writes - says DMARC passed for that
    /// very domain (header.from). Lower ones may have come with the mail,
    /// forged; so is any when the server writes none. Nothing otherwise.
    std::optional<std::string> VerifiedDomain(std::vector<Mime::Header> const& headers, std::wstring_view fromAddress);

    /// The names to ask DNS for a domain's record, in order: its own
    /// (default._bimi.mail.example.com), then its organisation's
    /// (default._bimi.example.com) - "example.co.uk" kept whole.
    std::vector<std::string> LookupNames(std::string_view domain);

    /// The logo's address in a BIMI record - https only; nothing for a
    /// record without one ("l=" empty: the domain declines) or another
    /// version.
    std::optional<std::wstring> LogoAddress(std::string_view record);

    /// A downloaded logo as a data: URI for the reading page: an SVG
    /// document of reasonable size, or nothing.
    std::wstring LogoData(std::string_view svg);

    /// The reading page's initial swapped for logo (from LogoData), once it
    /// has come - nothing for anything but a data: URI of an SVG.
    std::wstring LogoScript(std::wstring_view logo);
}
