#pragma once

/// --ai: the local model's process (DESIGN.md section 11), started and owned
/// by the UI process. Ending it is the only sure way to give all its memory
/// back, and a crash in it cannot take the window down. It knows nothing of
/// mail: it loads a model and continues prompts, a JSON object a line on
/// stdin and stdout -
///
///   in:  {type:"load", path, context}
///        {type:"generate", id, prompt, maxTokens, temperature}
///        {type:"cancel", id}
///   out: {type:"loaded", ok, error, ms, threads}
///        {type:"token", id, text}
///        {type:"done", id, reason: "stop"|"length"|"cancel"|"error", tokens, ms, error}
///
/// and ends when stdin closes.
namespace Kabelpost::Ai
{
    int RunWorker();
}
