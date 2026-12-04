#pragma once

#include <optional>
#include <string>

/// Senders' brand logos (Render::Bimi), kept on disk next to the mail - in
/// "Logos", one file per domain: <domain>.svg, or <domain>.none for a
/// domain that has none - so each domain is looked up once, not per
/// message, and again only when what is kept grows old.
namespace Kabelpost::Logos
{
    /// What is kept for a domain: its logo as a data: URI, "" for one known
    /// to have none - or nothing, not looked up (lately). Quick: a file read.
    std::optional<std::wstring> Kept(std::string const& domain);
    /// The same as the SVG document itself, for the message list's pictures.
    std::optional<std::string> KeptSvg(std::string const& domain);

    /// The domain's logo looked up - DNS, then the logo's download - and
    /// kept; "" for none. Blocking: off the window's thread.
    std::wstring LookUp(std::string const& domain);
}
