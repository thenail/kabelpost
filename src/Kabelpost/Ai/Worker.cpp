#include "pch.h"
#include "Ai/Worker.h"
#include "Json.h"
#include "Trace.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>

#pragma warning(push, 0)
#include "llama.h"
#pragma warning(pop)

namespace Kabelpost::Ai
{
    namespace
    {
        using Core::Json::Value;

        void Emit(Value const& message)
        {
            static std::mutex lock;
            std::lock_guard guard(lock);
            auto line = Core::Json::ToUtf8(Core::Json::WriteCompact(message)) + "\n";
            DWORD written = 0;
            HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
            WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        }

        /// How much of the bytes so far is whole UTF-8: a token may end
        /// inside a character, which the next one finishes.
        size_t CompleteUtf8(std::string const& bytes)
        {
            size_t end = bytes.size();
            size_t back = 0;
            while (back < 4 && back < end && (static_cast<unsigned char>(bytes[end - 1 - back]) & 0xC0) == 0x80) ++back;
            if (back < end)
            {
                unsigned char lead = static_cast<unsigned char>(bytes[end - 1 - back]);
                size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
                if (need > back + 1) return end - 1 - back;
            }
            return end;
        }

        struct Shared
        {
            std::mutex Lock;
            std::condition_variable Arrived;
            std::deque<Value> Requests;
            bool Closed{ false };
            std::atomic<int64_t> Cancelled{ -1 };
        };

        void Log(ggml_log_level level, char const* text, void*)
        {
            if (level >= GGML_LOG_LEVEL_WARN && text) Trace::Log(L"ai: " + Core::Json::FromUtf8(text));
        }
    }

    int RunWorker()
    {
        llama_log_set(Log, nullptr);
        llama_backend_init();

        // stdin on a thread of its own, so a cancel is seen mid-answer.
        Shared shared;
        std::thread reader([&shared]
        {
            HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
            std::string pending;
            char buffer[65536];
            DWORD read = 0;
            while (ReadFile(in, buffer, sizeof(buffer), &read, nullptr) && read > 0)
            {
                pending.append(buffer, read);
                size_t end;
                while ((end = pending.find('\n')) != std::string::npos)
                {
                    auto parsed = Core::Json::Parse(Core::Json::FromUtf8(std::string_view(pending).substr(0, end)));
                    pending.erase(0, end + 1);
                    if (!parsed) continue;
                    auto type = parsed->Find(L"type");
                    if (type && type->AsString().value_or(L"") == L"cancel")
                    {
                        auto id = parsed->Find(L"id");
                        shared.Cancelled = static_cast<int64_t>(id ? id->AsNumber().value_or(0) : 0);
                        continue;
                    }
                    std::lock_guard guard(shared.Lock);
                    shared.Requests.push_back(std::move(*parsed));
                    shared.Arrived.notify_all();
                }
            }
            std::lock_guard guard(shared.Lock);
            shared.Closed = true;
            shared.Arrived.notify_all();
        });
        reader.detach();

        llama_model* model = nullptr;
        llama_context* context = nullptr;
        llama_vocab const* vocab = nullptr;
        /// What the context holds now: the last prompt and its answer.
        std::vector<llama_token> held;

        for (;;)
        {
            Value request;
            {
                std::unique_lock lock(shared.Lock);
                shared.Arrived.wait(lock, [&] { return shared.Closed || !shared.Requests.empty(); });
                if (shared.Requests.empty()) break;
                request = std::move(shared.Requests.front());
                shared.Requests.pop_front();
            }
            auto text = [&](wchar_t const* name) { auto v = request.Find(name); return v ? v->AsString().value_or(L"") : L""; };
            auto number = [&](wchar_t const* name, double fallback) { auto v = request.Find(name); return v ? v->AsNumber().value_or(fallback) : fallback; };
            auto type = text(L"type");

            if (type == L"load")
            {
                auto started = GetTickCount64();
                if (context) llama_free(context);
                if (model) llama_model_free(model);
                context = nullptr;
                model = nullptr;

                // Half the logical processors: about one a core, which is
                // where generation stops getting faster.
                int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency() / 2), 1, 8);
                auto modelParams = llama_model_default_params();
                modelParams.n_gpu_layers = 0;
                model = llama_model_load_from_file(Core::Json::ToUtf8(text(L"path")).c_str(), modelParams);
                if (model)
                {
                    auto contextParams = llama_context_default_params();
                    contextParams.n_ctx = static_cast<uint32_t>(number(L"context", 8192));
                    contextParams.n_batch = 512;
                    contextParams.n_threads = threads;
                    contextParams.n_threads_batch = threads;
                    context = llama_init_from_model(model, contextParams);
                }
                auto answer = Value::MakeObject();
                answer.Set(L"type", L"loaded");
                answer.Set(L"ok", context != nullptr);
                if (!context) answer.Set(L"error", model ? L"The model could not be started." : L"The model could not be loaded.");
                answer.Set(L"ms", static_cast<double>(GetTickCount64() - started));
                answer.Set(L"threads", threads);
                Emit(answer);
                if (context) vocab = llama_model_get_vocab(model);
                held.clear();
                continue;
            }

            if (type != L"generate") continue;
            auto id = static_cast<int64_t>(number(L"id", 0));
            auto started = GetTickCount64();
            auto done = [&](wchar_t const* reason, int tokens, std::wstring const& error = {})
            {
                auto answer = Value::MakeObject();
                answer.Set(L"type", L"done");
                answer.Set(L"id", static_cast<double>(id));
                answer.Set(L"reason", reason);
                answer.Set(L"tokens", tokens);
                answer.Set(L"ms", static_cast<double>(GetTickCount64() - started));
                if (!error.empty()) answer.Set(L"error", error);
                Emit(answer);
            };
            if (!context)
            {
                done(L"error", 0, L"No model is loaded.");
                continue;
            }

            auto prompt = Core::Json::ToUtf8(text(L"prompt"));
            int maxTokens = static_cast<int>(number(L"maxTokens", 1024));
            int count = -llama_tokenize(vocab, prompt.c_str(), static_cast<int32_t>(prompt.size()), nullptr, 0, false, true);
            std::vector<llama_token> tokens(static_cast<size_t>(std::max(count, 0)));
            llama_tokenize(vocab, prompt.c_str(), static_cast<int32_t>(prompt.size()), tokens.data(), count, false, true);
            int contextSize = static_cast<int>(llama_n_ctx(context));
            if (count + maxTokens > contextSize)
            {
                done(L"error", 0, L"The question and what it brings along are too long for the model.");
                continue;
            }

            // The UI sends the whole conversation each time; what it shares
            // with what the context holds - a tool round's earlier turns - is
            // kept, where the model's memory can be cut back (a recurrent
            // model's cannot, and starts afresh).
            size_t common = 0;
            while (common < held.size() && common < tokens.size() && held[common] == tokens[common]) ++common;
            if (common == tokens.size() && common > 0) --common; // at least one token decoded, for its logits
            auto memory = llama_get_memory(context);
            if (common == 0 || !llama_memory_seq_rm(memory, 0, static_cast<llama_pos>(common), -1))
            {
                llama_memory_clear(memory, true);
                common = 0;
            }
            held.assign(tokens.begin(), tokens.end());
            bool failed = false;
            for (int at = static_cast<int>(common); at < count && !failed; at += 512)
            {
                int n = std::min(512, count - at);
                failed = llama_decode(context, llama_batch_get_one(tokens.data() + at, n)) != 0;
                if (shared.Cancelled == id) break;
            }
            if (failed)
            {
                done(L"error", 0, L"The model could not read the question.");
                continue;
            }

            // Qwen3.5's suggested sampling for answers without thinking.
            auto sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
            llama_sampler_chain_add(sampler, llama_sampler_init_penalties(llama_vocab_n_tokens(vocab), 64, 1.05f, 0.0f, 0.0f));
            llama_sampler_chain_add(sampler, llama_sampler_init_top_k(20));
            llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.8f, 1));
            llama_sampler_chain_add(sampler, llama_sampler_init_temp(static_cast<float>(number(L"temperature", 0.7))));
            llama_sampler_chain_add(sampler, llama_sampler_init_dist(static_cast<uint32_t>(GetTickCount64())));

            std::string pending;
            int generated = 0;
            wchar_t const* reason = L"length";
            auto flush = [&](bool all)
            {
                size_t whole = all ? pending.size() : CompleteUtf8(pending);
                if (whole == 0) return;
                auto piece = Value::MakeObject();
                piece.Set(L"type", L"token");
                piece.Set(L"id", static_cast<double>(id));
                piece.Set(L"text", Core::Json::FromUtf8(std::string_view(pending).substr(0, whole)));
                Emit(piece);
                pending.erase(0, whole);
            };
            while (generated < maxTokens)
            {
                if (shared.Cancelled == id)
                {
                    reason = L"cancel";
                    break;
                }
                llama_token token = llama_sampler_sample(sampler, context, -1);
                if (llama_vocab_is_eog(vocab, token))
                {
                    reason = L"stop";
                    break;
                }
                char piece[256];
                int length = llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, false);
                if (length > 0) pending.append(piece, static_cast<size_t>(length));
                ++generated;
                held.push_back(token);
                flush(false);
                if (llama_decode(context, llama_batch_get_one(&token, 1)) != 0)
                {
                    reason = L"error";
                    break;
                }
            }
            flush(true);
            llama_sampler_free(sampler);
            if (std::wstring(reason) != L"stop") held.clear(); // cut short: not to be built on
            done(reason, generated);
        }

        if (context) llama_free(context);
        if (model) llama_model_free(model);
        llama_backend_free();
        return 0;
    }
}
