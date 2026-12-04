#include "Test.h"
#include "Assistant/Prompt.h"
#include "Json.h"

using namespace Kabelpost::Core;
using namespace Kabelpost::Core::Assistant;

TEST(Assistant_PromptIsChatMlWithoutThinking)
{
    auto prompt = BuildPrompt({ { Turn::Role::System, L"Var kort." }, { Turn::Role::User, L"Hej!" } });
    CHECK_EQ(std::string("<|im_start|>system\nVar kort.<|im_end|>\n"
                         "<|im_start|>user\nHej!<|im_end|>\n"
                         "<|im_start|>assistant\n<think>\n\n</think>\n\n"),
             prompt);
}

TEST(Assistant_ToolsAndTheirResults)
{
    ToolSpec search{ L"search", L"Searches mail.", { { L"query", L"string", L"What to look for.", true } } };
    Turn asked{ Turn::Role::Assistant, L"", { { L"search", { { L"query", L"försäkring" } } } } };
    auto prompt = Json::FromUtf8(BuildPrompt({ { Turn::Role::System, L"Du hjälper." },
                                               { Turn::Role::User, L"När förnyas min bilförsäkring?" },
                                               asked,
                                               { Turn::Role::Tool, L"[]" },
                                               { Turn::Role::Tool, L"[1]" } },
                                             { search }));
    CHECK(prompt.find(L"<tools>\n{\"type\":\"function\",\"function\":{\"name\":\"search\"") != std::wstring::npos);
    CHECK(prompt.find(L"<|im_start|>assistant\n<tool_call>\n<function=search>\n<parameter=query>\nförsäkring\n</parameter>\n"
                      L"</function>\n</tool_call><|im_end|>") != std::wstring::npos);
    // Two results in one user turn.
    CHECK(prompt.find(L"<|im_start|>user\n<tool_response>\n[]\n</tool_response>\n<tool_response>\n[1]\n</tool_response><|im_end|>") !=
          std::wstring::npos);
}

TEST(Assistant_ParsesToolCalls)
{
    auto reply = ParseReply(L"Jag letar.\n\n<tool_call>\n<function=search>\n<parameter=query>\nbil försäkring\n</parameter>\n"
                            L"<parameter=after>\n2026-01-01\n</parameter>\n</function>\n</tool_call>");
    CHECK_EQ(std::wstring(L"Jag letar."), reply.Text);
    CHECK_EQ(size_t{ 1 }, reply.Calls.size());
    CHECK_EQ(std::wstring(L"search"), reply.Calls[0].Name);
    CHECK_EQ(std::wstring(L"bil försäkring"), reply.Calls[0].Arguments[L"query"]);
    CHECK_EQ(std::wstring(L"2026-01-01"), reply.Calls[0].Arguments[L"after"]);

    auto plain = ParseReply(L"<think>\nhmm\n</think>\n\nSvaret är 42.");
    CHECK_EQ(std::wstring(L"Svaret är 42."), plain.Text);
    CHECK(plain.Calls.empty());
}

TEST(Assistant_VisibleWhileStreaming)
{
    CHECK_EQ(std::wstring(L"Hej "), VisibleText(L"Hej <tool_c"));
    CHECK_EQ(std::wstring(L"Hej "), VisibleText(L"Hej <tool_call>\n<function=x>"));
    CHECK_EQ(std::wstring(L""), VisibleText(L"<think>\nfunderar"));
    CHECK_EQ(std::wstring(L"Klart."), VisibleText(L"<think>x</think>\n\nKlart."));
    CHECK_EQ(std::wstring(L"a < b"), VisibleText(L"a < b"));
}
