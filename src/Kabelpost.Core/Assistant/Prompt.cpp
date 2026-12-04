#include "pch.h"
#include "Assistant/Prompt.h"
#include "Json.h"

namespace Kabelpost::Core::Assistant
{
    namespace
    {
        std::wstring ToolsSection(std::vector<ToolSpec> const& tools)
        {
            std::wstring out = L"# Tools\n\nYou have access to the following functions:\n\n<tools>";
            for (auto const& tool : tools)
            {
                auto properties = Json::Value::MakeObject();
                auto required = Json::Value::MakeArray();
                for (auto const& p : tool.Params)
                {
                    auto property = Json::Value::MakeObject();
                    property.Set(L"type", p.Type);
                    property.Set(L"description", p.Description);
                    properties.Set(p.Name, property);
                    if (p.Required) required.Append(p.Name);
                }
                auto parameters = Json::Value::MakeObject();
                parameters.Set(L"type", L"object");
                parameters.Set(L"properties", properties);
                parameters.Set(L"required", required);
                auto function = Json::Value::MakeObject();
                function.Set(L"name", tool.Name);
                function.Set(L"description", tool.Description);
                function.Set(L"parameters", parameters);
                auto entry = Json::Value::MakeObject();
                entry.Set(L"type", L"function");
                entry.Set(L"function", function);
                out += L"\n" + Json::WriteCompact(entry);
            }
            out += L"\n</tools>\n\n"
                   L"If you choose to call a function ONLY reply in the following format with NO suffix:\n\n"
                   L"<tool_call>\n<function=example_function_name>\n<parameter=example_parameter_1>\nvalue_1\n</parameter>\n"
                   L"<parameter=example_parameter_2>\nThis is the value for the second parameter\nthat can span\nmultiple lines\n"
                   L"</parameter>\n</function>\n</tool_call>\n\n"
                   L"<IMPORTANT>\nReminder:\n"
                   L"- Function calls MUST follow the specified format: an inner <function=...></function> block must be "
                   L"nested within <tool_call></tool_call> XML tags\n"
                   L"- Required parameters MUST be specified\n"
                   L"- You may provide optional reasoning for your function call in natural language BEFORE the function "
                   L"call, but NOT after\n"
                   L"- If there is no function call available, answer the question like normal with your current knowledge "
                   L"and do not tell the user about function calls\n</IMPORTANT>";
            return out;
        }

        void StripThink(std::wstring& text)
        {
            for (size_t at; (at = text.find(L"<think>")) != std::wstring::npos;)
            {
                auto end = text.find(L"</think>", at);
                text.erase(at, end == std::wstring::npos ? std::wstring::npos : end + 8 - at);
            }
        }

        std::wstring Trim(std::wstring text)
        {
            auto start = text.find_first_not_of(L" \t\r\n");
            if (start == std::wstring::npos) return {};
            auto end = text.find_last_not_of(L" \t\r\n");
            return text.substr(start, end - start + 1);
        }
    }

    std::string BuildPrompt(std::vector<Turn> const& turns, std::vector<ToolSpec> const& tools)
    {
        std::wstring out;
        size_t i = 0;

        // The system turn: the instructions, then the tools.
        std::wstring system;
        if (!turns.empty() && turns[0].Who == Turn::Role::System) system = turns[i++].Text;
        if (!tools.empty()) system += (system.empty() ? L"" : L"\n\n") + ToolsSection(tools);
        if (!system.empty()) out += L"<|im_start|>system\n" + system + L"<|im_end|>\n";

        for (; i < turns.size(); ++i)
        {
            auto const& turn = turns[i];
            switch (turn.Who)
            {
            case Turn::Role::System:
            case Turn::Role::User:
                out += L"<|im_start|>user\n" + turn.Text + L"<|im_end|>\n";
                break;
            case Turn::Role::Assistant:
            {
                out += L"<|im_start|>assistant\n" + turn.Text;
                bool first = true;
                for (auto const& call : turn.Calls)
                {
                    out += first ? (turn.Text.empty() ? L"" : L"\n\n") : L"\n";
                    first = false;
                    out += L"<tool_call>\n<function=" + call.Name + L">\n";
                    for (auto const& [name, value] : call.Arguments)
                        out += L"<parameter=" + name + L">\n" + value + L"\n</parameter>\n";
                    out += L"</function>\n</tool_call>";
                }
                out += L"<|im_end|>\n";
                break;
            }
            case Turn::Role::Tool:
            {
                // Results of one round of calls share one user turn.
                bool opens = i == 0 || turns[i - 1].Who != Turn::Role::Tool;
                bool closes = i + 1 == turns.size() || turns[i + 1].Who != Turn::Role::Tool;
                if (opens) out += L"<|im_start|>user";
                out += L"\n<tool_response>\n" + turn.Text + L"\n</tool_response>";
                if (closes) out += L"<|im_end|>\n";
                break;
            }
            }
        }
        out += L"<|im_start|>assistant\n<think>\n\n</think>\n\n";
        return Json::ToUtf8(out);
    }

    Reply ParseReply(std::wstring const& generated)
    {
        Reply reply;
        std::wstring text = generated;
        StripThink(text);

        std::wstring prose;
        size_t at = 0;
        while (at < text.size())
        {
            auto start = text.find(L"<tool_call>", at);
            prose += text.substr(at, start == std::wstring::npos ? std::wstring::npos : start - at);
            if (start == std::wstring::npos) break;
            auto end = text.find(L"</tool_call>", start);
            auto block = text.substr(start + 11, end == std::wstring::npos ? std::wstring::npos : end - start - 11);
            at = end == std::wstring::npos ? text.size() : end + 12;

            ToolCall call;
            auto fn = block.find(L"<function=");
            if (fn == std::wstring::npos) continue;
            auto close = block.find(L'>', fn);
            if (close == std::wstring::npos) continue;
            call.Name = Trim(block.substr(fn + 10, close - fn - 10));
            for (size_t p = block.find(L"<parameter=", close); p != std::wstring::npos; p = block.find(L"<parameter=", p + 1))
            {
                auto nameEnd = block.find(L'>', p);
                if (nameEnd == std::wstring::npos) break;
                auto valueEnd = block.find(L"</parameter>", nameEnd);
                auto value = block.substr(nameEnd + 1, valueEnd == std::wstring::npos ? std::wstring::npos : valueEnd - nameEnd - 1);
                // The template puts the value between newlines.
                if (value.starts_with(L"\n")) value.erase(0, 1);
                if (value.ends_with(L"\n")) value.pop_back();
                call.Arguments[Trim(block.substr(p + 11, nameEnd - p - 11))] = value;
            }
            if (!call.Name.empty()) reply.Calls.push_back(std::move(call));
        }
        reply.Text = Trim(prose);
        return reply;
    }

    std::wstring VisibleText(std::wstring const& partial)
    {
        std::wstring text = partial;
        // An open think block hides everything after it.
        if (auto think = text.find(L"<think>"); think != std::wstring::npos)
        {
            auto end = text.find(L"</think>", think);
            if (end == std::wstring::npos) text.erase(think);
            else StripThink(text);
        }
        if (auto call = text.find(L"<tool_call>"); call != std::wstring::npos) text.erase(call);
        // A tag being written: "<", "<to", "<tool_c" ...
        if (auto lt = text.rfind(L'<'); lt != std::wstring::npos && text.find(L'>', lt) == std::wstring::npos &&
                                         text.size() - lt < 12 &&
                                         std::all_of(text.begin() + lt + 1, text.end(),
                                                     [](wchar_t c) { return iswalpha(c) || c == L'_' || c == L'/' || c == L'|'; }))
            text.erase(lt);
        auto start = text.find_first_not_of(L" \t\r\n");
        return start == std::wstring::npos ? L"" : text.substr(start);
    }
}
