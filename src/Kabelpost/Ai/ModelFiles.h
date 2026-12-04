#pragma once

#include <atomic>
#include <functional>
#include <string>
#include "Assistant/Models.h"

/// The models on this PC (DESIGN.md section 11): where they live, whether
/// one is here, and getting one - over HTTPS from its pinned address, on to
/// where a broken download stopped, checked against its SHA-256 before it
/// counts. Downloads only when the user asks for one.
namespace Kabelpost::Ai::ModelFiles
{
    /// %LOCALAPPDATA%\Kabelpost\Models (the package's LocalState packaged).
    std::wstring Folder();
    std::wstring PathOf(Core::Assistant::ModelInfo const& model);

    /// Downloaded and whole (by size; the checksum was checked then).
    bool IsHere(Core::Assistant::ModelInfo const& model);
    /// How much of an unfinished download is here, in bytes.
    uint64_t Partial(Core::Assistant::ModelInfo const& model);
    void Remove(Core::Assistant::ModelInfo const& model);

    /// Memory now and in total, in bytes.
    struct Memory
    {
        uint64_t Available{ 0 };
        uint64_t Total{ 0 };
    };
    Memory CurrentMemory();

    /// Blocking: run off the UI thread. progress gets bytes so far; cancel
    /// stops it between chunks, keeping what is here. Empty when the model
    /// is here and checked, else why not.
    std::wstring Download(Core::Assistant::ModelInfo const& model, std::function<void(uint64_t)> const& progress,
                          std::atomic<bool> const& cancel);
}
