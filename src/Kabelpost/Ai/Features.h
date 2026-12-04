#pragma once

#include <string>
#include <vector>
#include "Ai/Engine.h"

/// What the assistant does (DESIGN.md section 11), as requests for the
/// engine: a prompt, and for questions about mail, the tools that let the
/// model look in it. The tools read the store here; the model sees only what
/// they return, and nothing it writes is sent or saved without the user.
namespace Kabelpost::Ai::Features
{
    /// "When does my car insurance renew?" - with search and read tools.
    Request Ask(std::wstring const& question);

    /// The thread a message is in, summed up.
    Request Summarise(int64_t messageId);

    /// A reply to a message, for the user to go over; instructions may say
    /// what it should say.
    Request Reply(int64_t messageId, std::wstring const& instructions = {});

    enum class Rewrite { Shorter, Friendlier, Formal, Fix, English, Swedish };
    Request RewriteText(std::wstring const& text, Rewrite how);

    /// Text for a message from a description of it.
    Request Write(std::wstring const& description, std::wstring const& subject);

    /// The messages the last Ask read with get_message: its sources, when
    /// the answer does not name them.
    std::vector<int64_t> const& AskRead();

    /// The ids of messages an answer cites as [#123], in order.
    std::vector<int64_t> CitedMessages(std::wstring const& answer);

    /// Plain text as editor HTML: paragraphs at blank lines.
    std::wstring ToHtml(std::wstring const& text);
}
