#pragma once

#include <optional>
#include <string>
#include <string_view>
#include "Providers/Providers.h"

/// Finding an address's settings when the built-in table does not know its
/// domain (DESIGN.md section 13). The network lookups are the app's; what
/// they return is read here, where it can be tested.
namespace Kabelpost::Core::Providers
{
    /// Mozilla Thunderbird's autoconfig format (clientConfig 1.1) - what
    /// autoconfig.<domain>, <domain>/.well-known/autoconfig and Thunderbird's
    /// public database (ISPDB) all serve. The first IMAP server, with the
    /// user name filled in for this address; nothing if there is none.
    std::optional<Provider> ParseAutoconfig(std::string_view xml, std::wstring_view address);

    /// A domain's mail exchanger that says who hosts its mail: Google
    /// (Workspace) or Microsoft (365) - whose settings are known whatever
    /// the domain.
    std::optional<Provider> FromMailExchanger(std::wstring_view mxHost);

    /// "aspmx.l.google.com" -> "google.com": the part Thunderbird's database
    /// is keyed by, to look the host's owner up there.
    std::wstring BaseDomain(std::wstring_view host);

    /// Settings typed by hand: imap.<domain>, 993, TLS - the commonest
    /// arrangement, as a starting point for the manual form.
    Provider Guess(std::wstring_view address);
}
