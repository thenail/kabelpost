#pragma once

#include <string>

/// Adding an account, M1's way (the real flow, with autoconfig and the setup
/// assistant, is M3): --add-account=address [--imap=host:port[:starttls]].
///
/// The provider's settings come from the built-in table, or --imap. The
/// password is asked for in Windows' own credential window; a Microsoft
/// account signs in through Windows instead. The account is tried before it
/// is saved, its password goes to Credential Manager, and a running
/// Kabelpost is told to start syncing it.
namespace Kabelpost::AddAccount
{
    /// Returns the process exit code: 0 added, 1 failed, 2 cancelled.
    int Run(std::wstring const& address);
}
