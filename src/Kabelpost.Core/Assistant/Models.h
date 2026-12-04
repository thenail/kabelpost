#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/// The models Kabelpost runs (DESIGN.md section 11) and the rule that picks
/// one. Chosen in November 2026: Qwen3.5 2B and 4B - Apache 2.0, 201
/// languages Swedish among them, trained for tool calls, non-thinking by
/// default - as unsloth's Q4_K_M GGUF builds, each pinned to a revision and
/// checked against its SHA-256 after download.
namespace Kabelpost::Core::Assistant
{
    struct ModelInfo
    {
        /// "small" or "large".
        std::wstring Id;
        std::wstring Name;
        std::wstring File;
        std::wstring Url;
        uint64_t Size{ 0 };
        std::string Sha256;
        /// Context, in tokens.
        int Context{ 8192 };
        /// Free memory it needs, in bytes: the model, its context, and room
        /// to spare.
        uint64_t MinAvailable{ 0 };
        std::wstring Licence;
    };

    std::vector<ModelInfo> const& Models();
    ModelInfo const* FindModel(std::wstring const& id);

    /// Which model to run: the large one where it is here and the PC has
    /// room for it, the small one where it has room for that; none when too
    /// little memory is free right now.
    ModelInfo const* ChooseModel(bool smallHere, bool largeHere, uint64_t availableMemory, uint64_t freeVideoMemory);

    /// Whether the PC is one for the large model at all, as Settings offers
    /// it: enough memory in total, free or not.
    bool SuitsLarge(uint64_t totalMemory, uint64_t totalVideoMemory);
}
