#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "Json.h"
#include "Mime/Compose.h"

/// What the compose window holds (DESIGN.md section 10), as the store keeps
/// it between saves and the host turns it into a message to send. The
/// recipients stay as typed until then: a half-written address is part of a
/// draft too.
namespace Kabelpost::Core::Drafts
{
    struct Attachment
    {
        /// A copy of the file in the draft's own folder, so the draft does
        /// not depend on where the original was.
        std::wstring Path;
        std::wstring Name;
    };

    struct Content
    {
        std::wstring To;
        std::wstring Cc;
        std::wstring Bcc;
        std::wstring Subject;
        /// The editor's HTML.
        std::wstring Html;
        std::string InReplyTo;
        std::string References;
        /// A forwarded address to send as; empty for the account's own.
        std::wstring Identity;
        /// The stored message this answers, marked \Answered when sent.
        int64_t Answers{ 0 };
        std::vector<Attachment> Attachments;

        Json::Value ToJson() const;
        static Content FromJson(Json::Value const& value);
        std::string ToText() const;
        static Content FromText(std::string const& utf8);

        /// Nothing written, nobody to send to, nothing attached.
        bool Empty() const;
        /// How its text starts, on one line, as the message list shows it.
        std::wstring Preview(size_t maxLength = 200) const;
    };

    /// The editor's HTML as it is to be read elsewhere: its paragraphs with
    /// no room around them, as the editor shows them, written on each one
    /// (style="margin:0") - mail programs give a paragraph room of their own,
    /// and many drop a style sheet.
    std::wstring ParagraphsAsWritten(std::wstring html);

    /// Where drafts keep their attachments: a folder each, beside the
    /// mail store.
    std::wstring FilesRoot();

    /// A draft's attachment copies, once it is sent or discarded.
    void RemoveFiles(Content const& content);

    struct Built
    {
        Mime::Outgoing Message;
        /// Attachments whose file could not be read.
        std::vector<std::wstring> Missing;
        /// Addresses that are not addresses.
        std::vector<std::wstring> Invalid;
    };

    /// The message for a draft, from this sender. readFile reads an
    /// attachment's bytes; nothing for a file that is gone.
    Built Build(Content const& content, Mime::Address const& from, std::string const& messageId,
                std::function<std::optional<std::string>(std::wstring const&)> const& readFile);
}
