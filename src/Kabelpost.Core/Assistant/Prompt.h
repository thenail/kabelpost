#pragma once

#include <map>
#include <string>
#include <vector>

/// What the local model is given and what it answers (DESIGN.md section 11),
/// in the chat format of the Qwen3.5 models Kabelpost uses: ChatML turns,
/// tools described in the system turn, calls and their results as the
/// model was trained to write and read them. Thinking is off: the answer
/// starts after an empty think block.
namespace Kabelpost::Core::Assistant
{
    struct ToolParam
    {
        std::wstring Name;
        /// JSON Schema type: "string", "number", ...
        std::wstring Type{ L"string" };
        std::wstring Description;
        bool Required{ false };
    };

    struct ToolSpec
    {
        std::wstring Name;
        std::wstring Description;
        std::vector<ToolParam> Params;
    };

    struct ToolCall
    {
        std::wstring Name;
        std::map<std::wstring, std::wstring> Arguments;
    };

    struct Turn
    {
        enum class Role { System, User, Assistant, Tool };
        Role Who{ Role::User };
        std::wstring Text;
        /// An assistant turn's tool calls.
        std::vector<ToolCall> Calls;
    };

    /// The whole prompt, UTF-8, ending where the model's answer begins.
    std::string BuildPrompt(std::vector<Turn> const& turns, std::vector<ToolSpec> const& tools = {});

    struct Reply
    {
        /// What the model says, without think blocks or tool calls.
        std::wstring Text;
        std::vector<ToolCall> Calls;
    };

    /// The model's whole output, taken apart.
    Reply ParseReply(std::wstring const& generated);

    /// What of a reply still being written can be shown: no think block,
    /// nothing from a tool call on, and no half-written tag at the end.
    std::wstring VisibleText(std::wstring const& partial);
}
