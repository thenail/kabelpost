#include "pch.h"
#include "Ai/Engine.h"
#include "Ai/ModelFiles.h"
#include "Assistant/Models.h"
#include "Json.h"
#include "Native/Shell.h"
#include "Strings.h"
#include "Trace.h"

namespace Kabelpost::Ai
{
    using Core::Json::Value;
    namespace Assistant = Core::Assistant;

    namespace
    {
        /// How long the worker stays once the windows were left.
        constexpr auto Grace = std::chrono::minutes(2);

        /// Tool rounds before the model must answer.
        constexpr int MaxRounds = 4;
    }

    struct Engine::Impl
    {
        winrt::Microsoft::UI::Dispatching::DispatcherQueue Ui{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer GraceTimer{ nullptr };

        // the worker
        HANDLE Process{};
        HANDLE Job{};
        HANDLE Input{};
        std::shared_ptr<std::atomic<bool>> ReaderAlive;
        std::wstring LoadedModel;
        bool Loaded{ false };

        // the request on its way
        struct Active
        {
            int64_t Id{ 0 };
            Request Request;
            Progress Progress;
            Finished Finished;
            std::wstring Raw;
            int Rounds{ 0 };
        };
        std::optional<Active> Current;
        int64_t NextId{ 1 };
        std::string PendingPrompt;

        void Send(Value const& message)
        {
            if (!Input) return;
            auto line = Core::Json::ToUtf8(Core::Json::WriteCompact(message)) + "\n";
            DWORD written = 0;
            WriteFile(Input, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        }

        bool Start(Assistant::ModelInfo const& model)
        {
            if (Process && LoadedModel == model.Id) return true;
            Stop();

            SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
            HANDLE childIn = nullptr, ourIn = nullptr, ourOut = nullptr, childOut = nullptr;
            if (!CreatePipe(&childIn, &ourIn, &inherit, 0) || !CreatePipe(&ourOut, &childOut, &inherit, 0)) return false;
            SetHandleInformation(ourIn, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(ourOut, HANDLE_FLAG_INHERIT, 0);

            auto exe = Native::Shell::ExecutablePath();
            std::wstring command = L"\"" + exe + L"\" --ai";
            STARTUPINFOW startup{ sizeof(startup) };
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdInput = childIn;
            startup.hStdOutput = childOut;
            startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
            PROCESS_INFORMATION process{};
            // Below normal: the window stays responsive while it thinks.
            bool started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                          CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED, nullptr,
                                          nullptr, &startup, &process);
            CloseHandle(childIn);
            CloseHandle(childOut);
            if (!started)
            {
                CloseHandle(ourIn);
                CloseHandle(ourOut);
                return false;
            }

            // In a job that ends it with this process, however this one ends.
            Job = CreateJobObjectW(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
            AssignProcessToJobObject(Job, process.hProcess);
            ResumeThread(process.hThread);
            CloseHandle(process.hThread);
            Process = process.hProcess;
            Input = ourIn;
            Loaded = false;
            LoadedModel = model.Id;

            // Its answers, a line at a time, handed to the UI thread.
            auto alive = std::make_shared<std::atomic<bool>>(true);
            ReaderAlive = alive;
            auto ui = Ui;
            std::thread([this, ourOut, alive, ui]
            {
                std::string pending;
                char buffer[16384];
                DWORD read = 0;
                while (ReadFile(ourOut, buffer, sizeof(buffer), &read, nullptr) && read > 0)
                {
                    pending.append(buffer, read);
                    size_t end;
                    while ((end = pending.find('\n')) != std::string::npos)
                    {
                        auto line = pending.substr(0, end);
                        pending.erase(0, end + 1);
                        ui.TryEnqueue([this, line, alive]
                        {
                            if (!*alive) return;
                            if (auto parsed = Core::Json::Parse(Core::Json::FromUtf8(line))) OnMessage(*parsed);
                        });
                    }
                }
                CloseHandle(ourOut);
                ui.TryEnqueue([this, alive]
                {
                    if (*alive) OnExit();
                });
            }).detach();

            auto load = Value::MakeObject();
            load.Set(L"type", L"load");
            load.Set(L"path", ModelFiles::PathOf(model));
            load.Set(L"context", model.Context);
            Send(load);
            Trace::Log(L"ai: worker started with " + model.Name);
            return true;
        }

        void Stop()
        {
            if (ReaderAlive) *ReaderAlive = false;
            ReaderAlive.reset();
            if (Input) CloseHandle(Input);
            Input = nullptr;
            if (Job) CloseHandle(Job); // ends the worker
            Job = nullptr;
            if (Process) CloseHandle(Process);
            Process = nullptr;
            Loaded = false;
            LoadedModel.clear();
        }

        void Fail(std::wstring const& error)
        {
            if (!Current) return;
            auto finished = Current->Finished;
            Current.reset();
            if (finished) finished(false, L"", error);
        }

        void Generate()
        {
            if (!Current) return;
            auto message = Value::MakeObject();
            message.Set(L"type", L"generate");
            message.Set(L"id", static_cast<double>(Current->Id));
            message.Set(L"prompt", Core::Json::FromUtf8(Assistant::BuildPrompt(Current->Request.Turns, Current->Request.Tools)));
            message.Set(L"maxTokens", Current->Request.MaxTokens);
            message.Set(L"temperature", Current->Request.Temperature);
            Current->Raw.clear();
            Send(message);
        }

        void OnMessage(Value const& message)
        {
            auto type = message.Find(L"type");
            auto kind = type ? type->AsString().value_or(L"") : L"";
            auto id = message.Find(L"id");
            int64_t forId = id ? static_cast<int64_t>(id->AsNumber().value_or(0)) : 0;

            if (kind == L"loaded")
            {
                auto ok = message.Find(L"ok");
                Loaded = ok && ok->AsBool().value_or(false);
                auto ms = message.Find(L"ms");
                Trace::Log(L"ai: model " + std::wstring(Loaded ? L"loaded in " : L"failed after ") +
                           std::to_wstring(static_cast<int>(ms ? ms->AsNumber().value_or(0) : 0)) + L" ms");
                if (!Loaded)
                {
                    Stop();
                    Fail(Strings::Get(L"AiLoadFailed"));
                    return;
                }
                if (Current) Generate();
                return;
            }
            if (!Current || forId != Current->Id) return;

            if (kind == L"token")
            {
                auto text = message.Find(L"text");
                Current->Raw += text ? text->AsString().value_or(L"") : L"";
                if (Current->Progress) Current->Progress(Assistant::VisibleText(Current->Raw));
                return;
            }
            if (kind != L"done") return;
            {
                auto tokens = message.Find(L"tokens");
                auto ms = message.Find(L"ms");
                auto r = message.Find(L"reason");
                Trace::Log(L"ai: round done, " + (r ? r->AsString().value_or(L"") : L"") + L", " +
                           std::to_wstring(static_cast<int>(tokens ? tokens->AsNumber().value_or(0) : 0)) + L" tokens in " +
                           std::to_wstring(static_cast<int>(ms ? ms->AsNumber().value_or(0) : 0)) + L" ms");
            }

            auto reason = message.Find(L"reason");
            auto why = reason ? reason->AsString().value_or(L"") : L"";
            if (why == L"error")
            {
                auto error = message.Find(L"error");
                Fail(error ? error->AsString().value_or(L"") : Strings::Get(L"AiFailed"));
                return;
            }
            auto reply = Assistant::ParseReply(Current->Raw);
            if (why == L"cancel")
            {
                auto finished = Current->Finished;
                Current.reset();
                if (finished) finished(false, reply.Text, L"");
                return;
            }

            // Tools first, then the model again with their answers.
            if (!reply.Calls.empty() && Current->Request.RunTool && Current->Rounds < MaxRounds)
            {
                ++Current->Rounds;
                Current->Request.Turns.push_back({ Assistant::Turn::Role::Assistant, reply.Text, reply.Calls });
                for (auto const& call : reply.Calls)
                {
                    Trace::Log(L"ai: tool " + call.Name);
                    Current->Request.Turns.push_back({ Assistant::Turn::Role::Tool, Current->Request.RunTool(call) });
                }
                Current->Id = NextId++;
                Generate();
                return;
            }
            auto finished = Current->Finished;
            Current.reset();
            if (finished) finished(true, reply.Text, L"");
        }

        void OnExit()
        {
            bool wasRunning = Process != nullptr;
            Stop();
            if (wasRunning && Current) Fail(Strings::Get(L"AiStopped"));
        }
    };

    Engine& Engine::Get()
    {
        static Engine engine;
        return engine;
    }

    Engine::Engine() : m_impl(std::make_unique<Impl>())
    {
        m_impl->Ui = winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        m_impl->GraceTimer = m_impl->Ui.CreateTimer();
        m_impl->GraceTimer.Interval(Grace);
        m_impl->GraceTimer.IsRepeating(false);
        m_impl->GraceTimer.Tick([this](auto&&, auto&&)
        {
            // Still answering: it may finish what it was asked first.
            if (m_impl->Current)
            {
                m_impl->GraceTimer.Start();
                return;
            }
            if (m_impl->Process) Trace::Log(L"ai: windows left for two minutes - worker ended");
            Release();
        });
    }

    Engine::~Engine()
    {
        m_impl->Stop();
    }

    std::wstring Engine::Unavailable()
    {
        auto smallModel = Assistant::FindModel(L"small");
        auto largeModel = Assistant::FindModel(L"large");
        bool smallHere = ModelFiles::IsHere(*smallModel);
        bool largeHere = ModelFiles::IsHere(*largeModel);
        if (!smallHere && !largeHere) return Strings::Get(L"AiNoModel");
        auto memory = ModelFiles::CurrentMemory();
        // A worker already running has its memory already.
        if (m_impl->Process) return {};
        if (!Assistant::ChooseModel(smallHere, largeHere, memory.Available, 0)) return Strings::Get(L"AiNoMemory");
        return {};
    }

    std::wstring Engine::ModelName()
    {
        auto memory = ModelFiles::CurrentMemory();
        auto model = Assistant::ChooseModel(ModelFiles::IsHere(*Assistant::FindModel(L"small")),
                                            ModelFiles::IsHere(*Assistant::FindModel(L"large")), memory.Available, 0);
        return model ? model->Name : L"";
    }

    void Engine::Run(Request request, Progress progress, Finished finished)
    {
        Cancel();
        if (auto why = Unavailable(); !why.empty())
        {
            if (finished) finished(false, L"", why);
            return;
        }
        auto memory = ModelFiles::CurrentMemory();
        auto model = Assistant::ChooseModel(ModelFiles::IsHere(*Assistant::FindModel(L"small")),
                                            ModelFiles::IsHere(*Assistant::FindModel(L"large")), memory.Available, 0);
        // Already running with a model: keep it rather than reload.
        if (m_impl->Process && !m_impl->LoadedModel.empty()) model = Assistant::FindModel(m_impl->LoadedModel);
        if (!model || !m_impl->Start(*model))
        {
            if (finished) finished(false, L"", Strings::Get(L"AiFailed"));
            return;
        }
        m_impl->Current = Impl::Active{ m_impl->NextId++, std::move(request), std::move(progress), std::move(finished) };
        if (m_impl->Loaded) m_impl->Generate();
    }

    void Engine::Cancel()
    {
        if (!m_impl->Current) return;
        auto cancel = Value::MakeObject();
        cancel.Set(L"type", L"cancel");
        cancel.Set(L"id", static_cast<double>(m_impl->Current->Id));
        m_impl->Send(cancel);
        // The answer to it is not waited for: nobody wants it now.
        auto finished = m_impl->Current->Finished;
        m_impl->Current.reset();
        if (finished) finished(false, L"", L"");
    }

    bool Engine::Busy() const
    {
        return m_impl->Current.has_value();
    }

    void Engine::SetInUse(bool inUse)
    {
        if (inUse) m_impl->GraceTimer.Stop();
        else if (m_impl->Process) m_impl->GraceTimer.Start();
    }

    void Engine::Release()
    {
        m_impl->GraceTimer.Stop();
        m_impl->Fail(Strings::Get(L"AiStopped"));
        m_impl->Stop();
    }
}
