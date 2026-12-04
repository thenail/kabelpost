#include "pch.h"
#include "Services.h"
#include "Ai/Engine.h"
#include "Ai/Features.h"
#include "Strings.h"

namespace Kabelpost
{
    namespace
    {
        Services* g_services = nullptr;
    }

    Services& Services::Get()
    {
        return *g_services;
    }

    void Services::Set(Services* services)
    {
        g_services = services;
    }

    Core::Store::MailStore* Services::Store()
    {
        if (!m_store)
        {
            try
            {
                m_store = std::make_unique<Core::Store::MailStore>(Core::Store::MailStore::DefaultPath(), true);
            }
            catch (Core::Store::StoreError const&)
            {
                return nullptr; // not created yet
            }
        }
        return m_store.get();
    }

    void Services::ReportAi(std::wstring const& feature, std::wstring const& question, std::wstring const& answer)
    {
        if (!Compose) return;
        ComposeStart start;
        start.PrefillTo = L"kabelpost@nagel.se";
        start.PrefillSubject = Strings::Get(L"AiReportSubject");
        std::wstring text = Strings::Get(L"AiReportIntro") + L"\n\n" + Strings::Get(L"AiReportWhat") + L"\n\n" +
                            L"Feature: " + feature + L"\nModel: " + Ai::Engine::Get().ModelName() + L"\n\n";
        if (!question.empty()) text += L"Question:\n" + question + L"\n\n";
        text += L"Answer:\n" + answer;
        start.Prefill = Ai::Features::ToHtml(text);
        Compose(start);
    }
}
