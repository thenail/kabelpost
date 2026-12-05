#pragma once

#include <string>

/// Diagnostics run from the command line, then exit - the kind of check a
/// user can be asked to run and send back.
namespace Kabelpost::Probes
{
    /// --probe=host:port: connects to a mail server, upgrades to TLS (at once
    /// on 993 and 465, by STARTTLS on 143, 587 and 25), and reports what was
    /// negotiated and what the server offers. Never logs in: nothing secret
    /// is sent. Written to probe.txt beside the log, and to the console when
    /// started from one. Returns the process exit code.
    int RunMailProbe(std::wstring const& target);

    /// --probe-signin[=consumers|organizations]: asks Windows for a token
    /// for Outlook's IMAP and SMTP - showing Windows' own sign-in window if
    /// consent is needed - and tries it on outlook.office365.com with
    /// XOAUTH2, reading only the Inbox's message counts. The token itself is
    /// never written anywhere.
    int RunSignInProbe(std::wstring const& authority);

    /// --probe-setup=address: which settings account setup finds for an
    /// address, and where from. Looks up only; signs in to nothing.
    int RunSetupProbe(std::wstring const& address);

    /// --probe-toast: registers for notifications, shows a test one, says
    /// whether Windows lets the app's notifications through, and takes the
    /// test one away again after a few seconds.
    int RunToastProbe();

    /// --probe-panel=folder: the taskbar panel drawn into pictures there -
    /// light, dark, high contrast, hovered and scrolled - with how long it
    /// took, for a look at it without opening it. They show the latest mail.
    int RunPanelProbe(std::wstring const& folder);

    /// --probe-panel-window=folder: the panel's window opened twice, as the
    /// tray opens it but without taking the focus, photographed on the
    /// screen, with how long each open took.
    int RunPanelWindowProbe(std::wstring const& folder);

    /// For each account: every server folder's message count beside what
    /// Kabelpost keeps of it. Counts only; no mail is read.
    int RunFoldersProbe();

    /// --probe-headers=<address>: the header names of the mail sent to an
    /// address, with how many messages carry each - names only.
    int RunHeadersProbe(std::wstring const& address);

    /// --probe-groups: what the mail to the user's added addresses, the
    /// suggested ones and those said no to carries - header names and yes/no
    /// traits, the addresses numbered, never named.
    int RunGroupsProbe();

    /// --probe-summary: how long the tray's summary of the mail takes.
    int RunSummaryProbe();

    /// --probe-mentions=<text>: which header names mention a text (a
    /// domain) in the latest mail of each Inbox, Archive and Junk - names and
    /// counts only.
    int RunMentionsProbe(std::wstring const& text);

    /// The Microsoft accounts Windows offers Kabelpost, personal and work:
    /// their names only.
    int RunAccountsProbe();

    /// --probe-calendar-write: a test event added to a Google calendar,
    /// moved, then deleted (Mail::CalendarService::ProbeWrite).
    int RunCalendarWriteProbe();

    /// --probe-ai[=question]: the assistant's whole loop - worker, model,
    /// prompt, tool calls, answer - against made-up mail, so no real mail
    /// is read. Logs each tool call and the answer, with timings.
    int RunAiProbe(std::wstring const& question);
}
