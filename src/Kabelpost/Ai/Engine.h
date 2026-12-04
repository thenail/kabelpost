#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "Assistant/Prompt.h"

/// The local assistant as the windows use it (DESIGN.md section 11): runs
/// the --ai worker, picks the model by the memory rule, sends prompts, lets
/// the model call tools - run here, against the store - and streams what it
/// writes. The worker starts on first use and goes again two minutes after
/// the windows were left, or when they close.
///
/// On the UI thread only. (The interface the design names IAssistantEngine:
/// one engine for now.)
namespace Kabelpost::Ai
{
    /// Whether the windows offer the assistant at all: Ask, Summarise, Help
    /// me reply, compose's rewriting, the models in Settings. Off for now,
    /// the code kept, so that the Store's generative-AI declaration is not
    /// needed. MCP (section 12) is not the assistant and stays.
    constexpr bool Enabled = false;

    struct Request
    {
        std::vector<Core::Assistant::Turn> Turns;
        std::vector<Core::Assistant::ToolSpec> Tools;
        /// Runs a tool the model called; its answer goes back to the model.
        std::function<std::wstring(Core::Assistant::ToolCall const&)> RunTool;
        int MaxTokens{ 1024 };
        double Temperature{ 0.7 };
    };

    class Engine
    {
    public:
        static Engine& Get();

        /// Why nothing can run right now, in the user's words; empty if it can.
        std::wstring Unavailable();

        /// The model the rule picks now, if any.
        std::wstring ModelName();

        /// progress: the visible answer so far. finished: the answer, or why
        /// there is none. Another request first cancels this one.
        using Progress = std::function<void(std::wstring const& text)>;
        using Finished = std::function<void(bool ok, std::wstring const& text, std::wstring const& error)>;
        void Run(Request request, Progress progress, Finished finished);
        void Cancel();
        bool Busy() const;

        /// The windows: one has come to the front, or all have been left.
        void SetInUse(bool inUse);
        /// Ends the worker now: the windows have closed.
        void Release();

        ~Engine();

    private:
        Engine();
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
