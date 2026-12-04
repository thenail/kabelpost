#pragma once

/// What brought a process down, in the trace (Trace.h): the exception and
/// where - each frame of the stack as module+offset, which tools/symbolize.ps1
/// turns into functions and lines with the build's PDB. Codes and addresses
/// only: never what memory held.
///
/// Caught: a fault (a bad pointer, say) in or under Kabelpost's own code, as
/// it happens; any other exception nothing handled; std::terminate and abort.
/// Not caught: a fail-fast - C++/WinRT ends a coroutine's escaped exception
/// so, and the window's framework an error it was handed - which Windows
/// alone records (Event Viewer, Application, Kabelpost.exe).
namespace Kabelpost::Native::Crash
{
    /// Once per process, as early as can be; again once the window's
    /// framework has started, in case it put a handler of its own in place.
    /// role: the process's, for the log ("host", "ui", ...).
    void Install(wchar_t const* role);
}
