#include "pch.h"
#include "Assistant/Models.h"

namespace Kabelpost::Core::Assistant
{
    namespace
    {
        constexpr uint64_t GB = 1024ull * 1024 * 1024;
    }

    std::vector<ModelInfo> const& Models()
    {
        static const std::vector<ModelInfo> models = {
            { L"small", L"Qwen3.5 2B", L"Qwen3.5-2B-Q4_K_M.gguf",
              L"https://huggingface.co/unsloth/Qwen3.5-2B-GGUF/resolve/f6d5376be1edb4d416d56da11e5397a961aca8ae/Qwen3.5-2B-Q4_K_M.gguf",
              1280835840, "aaf42c8b7c3cab2bf3d69c355048d4a0ee9973d48f16c731c0520ee914699223", 8192, 3 * GB,
              L"Apache 2.0" },
            { L"large", L"Qwen3.5 4B", L"Qwen3.5-4B-Q4_K_M.gguf",
              L"https://huggingface.co/unsloth/Qwen3.5-4B-GGUF/resolve/e87f176479d0855a907a41277aca2f8ee7a09523/Qwen3.5-4B-Q4_K_M.gguf",
              2740937888, "00fe7986ff5f6b463e62455821146049db6f9313603938a70800d1fb69ef11a4", 16384, 7 * GB,
              L"Apache 2.0" },
        };
        return models;
    }

    ModelInfo const* FindModel(std::wstring const& id)
    {
        for (auto const& m : Models())
            if (m.Id == id) return &m;
        return nullptr;
    }

    ModelInfo const* ChooseModel(bool smallHere, bool largeHere, uint64_t availableMemory, uint64_t freeVideoMemory)
    {
        auto largeModel = FindModel(L"large");
        auto smallModel = FindModel(L"small");
        if (largeHere && (availableMemory >= largeModel->MinAvailable || freeVideoMemory >= 6 * GB)) return largeModel;
        if (smallHere && availableMemory >= smallModel->MinAvailable) return smallModel;
        // The large one alone, with room only for the small one: it would
        // not fit either.
        return nullptr;
    }

    bool SuitsLarge(uint64_t totalMemory, uint64_t totalVideoMemory)
    {
        return totalMemory >= 12 * GB || totalVideoMemory >= 6 * GB;
    }
}
