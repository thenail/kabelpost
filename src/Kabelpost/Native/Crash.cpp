#include "pch.h"
#include "Native/Crash.h"
#include "Trace.h"

#include <csignal>
#include <exception>

namespace Kabelpost::Native::Crash
{
    namespace
    {
        // Set up ahead, so that a crash - perhaps with the heap broken - needs
        // no allocation to be written down.
        wchar_t TracePath[MAX_PATH]{};
        wchar_t Role[16]{};
        LPTOP_LEVEL_EXCEPTION_FILTER Previous = nullptr;
        bool Installed = false;
        /// Written once, whichever way it came.
        LONG Ended = 0;
        constexpr int MaxFrames = 48;

        /// Straight to the file: not through Trace::Log, whose lock the
        /// crashing thread may hold.
        void Write(wchar_t const* text)
        {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            wchar_t line[512]{};
            swprintf_s(line, L"%02d:%02d:%02d.%03d  crash (%s): %s\r\n", now.wHour, now.wMinute, now.wSecond,
                       now.wMilliseconds, Role, text);
            char utf8[1024]{};
            int bytes = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
            if (bytes <= 1) return;
            HANDLE file = CreateFileW(TracePath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return;
            DWORD written = 0;
            WriteFile(file, utf8, static_cast<DWORD>(bytes - 1), &written, nullptr);
            CloseHandle(file);
        }

        /// "Kabelpost.exe+0xfc3699".
        void Where(DWORD64 address, wchar_t* out, size_t size)
        {
            HMODULE module = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                    reinterpret_cast<LPCWSTR>(address), &module) ||
                !module)
            {
                swprintf_s(out, size, L"0x%llx", address);
                return;
            }
            wchar_t path[MAX_PATH]{};
            GetModuleFileNameW(module, path, MAX_PATH);
            auto name = wcsrchr(path, L'\\');
            swprintf_s(out, size, L"%s+0x%llx", name ? name + 1 : path, address - reinterpret_cast<DWORD64>(module));
        }

        /// The return addresses from a context up, by the unwind data
        /// x64 and ARM64 code carry. Stops at what it cannot read.
        int Walk(CONTEXT context, DWORD64* frames, int max)
        {
#if defined(_M_ARM64)
            auto& pc = context.Pc;
#else
            auto& pc = context.Rip;
#endif
            int count = 0;
            __try
            {
                while (count < max && pc)
                {
                    frames[count++] = pc;
                    DWORD64 image = 0;
                    auto function = RtlLookupFunctionEntry(pc, &image, nullptr);
                    if (!function)
                    {
#if defined(_M_ARM64)
                        // A leaf: its return address is in the link register.
                        if (context.Lr == pc) break;
                        pc = context.Lr;
#else
                        // A leaf: its return address is where the stack points.
                        context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                        context.Rsp += 8;
#endif
                    }
                    else
                    {
                        PVOID handlerData = nullptr;
                        DWORD64 establisher = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, pc, function, &context, &handlerData, &establisher,
                                         nullptr);
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return count;
        }

        void WriteStack(CONTEXT const& context)
        {
            DWORD64 frames[MaxFrames]{};
            int count = Walk(context, frames, MaxFrames);
            for (int i = 0; i < count; ++i)
            {
                wchar_t where[300]{}, line[340]{};
                Where(frames[i], where, 300);
                swprintf_s(line, L"  #%d %s", i, where);
                Write(line);
            }
        }

        /// "0xC0000005 reading 0x10 at Kabelpost.exe+0xfc3699, thread 1234",
        /// and the stack under it.
        void WriteException(EXCEPTION_POINTERS const& info)
        {
            auto const& record = *info.ExceptionRecord;
            wchar_t where[300]{}, line[420]{};
            Where(reinterpret_cast<DWORD64>(record.ExceptionAddress), where, 300);
            if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
            {
                auto kind = record.ExceptionInformation[0] == 0 ? L"reading" : record.ExceptionInformation[0] == 1 ? L"writing" : L"running";
                swprintf_s(line, L"0x%08X %s 0x%llx at %s, thread %lu", record.ExceptionCode, kind,
                           static_cast<unsigned long long>(record.ExceptionInformation[1]), where, GetCurrentThreadId());
            }
            else
                swprintf_s(line, L"0x%08X at %s, thread %lu", record.ExceptionCode, where, GetCurrentThreadId());
            Write(line);
            WriteStack(*info.ContextRecord);
        }

        LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* info)
        {
            if (info && info->ExceptionRecord && info->ContextRecord && InterlockedExchange(&Ended, 1) == 0)
                WriteException(*info);
            // Windows' own report still follows.
            return Previous ? Previous(info) : EXCEPTION_CONTINUE_SEARCH;
        }

        /// Kabelpost.exe's own code, in memory.
        bool Ours(DWORD64 address)
        {
            static auto const base = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
            static auto const size = [] {
                auto dos = reinterpret_cast<IMAGE_DOS_HEADER const*>(base);
                auto nt = reinterpret_cast<IMAGE_NT_HEADERS const*>(base + dos->e_lfanew);
                return static_cast<DWORD64>(nt->OptionalHeader.SizeOfImage);
            }();
            return address >= base && address < base + size;
        }

        thread_local bool Looking = false;

        /// Every exception, as it happens - before the window's framework,
        /// which catches what its callbacks throw and ends the process with
        /// a fail-fast no unhandled-exception filter sees. Only a fault -
        /// memory, an instruction - with Kabelpost's own code near the top
        /// of the stack: never a bug of ours to survive, while the faults
        /// other code takes and handles itself are left alone.
        LONG CALLBACK OnException(EXCEPTION_POINTERS* info)
        {
            if (!info || !info->ExceptionRecord || !info->ContextRecord || Looking) return EXCEPTION_CONTINUE_SEARCH;
            switch (info->ExceptionRecord->ExceptionCode)
            {
            case EXCEPTION_ACCESS_VIOLATION:
            case EXCEPTION_ILLEGAL_INSTRUCTION:
            case EXCEPTION_PRIV_INSTRUCTION:
            case EXCEPTION_INT_DIVIDE_BY_ZERO:
            case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            case EXCEPTION_DATATYPE_MISALIGNMENT:
            case EXCEPTION_IN_PAGE_ERROR:
                break;
            default:
                return EXCEPTION_CONTINUE_SEARCH;
            }
            Looking = true;
            DWORD64 frames[8]{};
            int count = Walk(*info->ContextRecord, frames, 8);
            bool ours = false;
            for (int i = 0; i < count && !ours; ++i) ours = Ours(frames[i]);
            if (ours && InterlockedExchange(&Ended, 1) == 0) WriteException(*info);
            Looking = false;
            return EXCEPTION_CONTINUE_SEARCH;
        }

        void WriteHere(wchar_t const* what)
        {
            if (InterlockedExchange(&Ended, 1) != 0) return;
            wchar_t line[200]{};
            swprintf_s(line, L"%s, thread %lu", what, GetCurrentThreadId());
            Write(line);
            CONTEXT context{};
            RtlCaptureContext(&context);
            WriteStack(context);
        }

        [[noreturn]] void OnTerminate()
        {
            WriteHere(L"std::terminate - an exception not caught, or a noexcept broken");
            abort();
        }

        /// Any thread's abort - a terminate on a thread with no handler of
        /// ours (C++/WinRT's coroutines end there), a failed assertion.
        void OnAbort(int)
        {
            WriteHere(L"abort");
        }
    }

    void Install(wchar_t const* role)
    {
        if (!Installed)
        {
            Installed = true;
            wcsncpy_s(Role, role, _TRUNCATE);
            wcsncpy_s(TracePath, Trace::Path().c_str(), _TRUNCATE);
            Previous = SetUnhandledExceptionFilter(OnUnhandled);
            // The process's, not a thread's: the default goes on after it.
            signal(SIGABRT, OnAbort);
            // First, ahead of every handler: see OnException.
            AddVectoredExceptionHandler(1, OnException);
        }
        else if (auto other = SetUnhandledExceptionFilter(OnUnhandled); other != OnUnhandled)
        {
            // Someone else's put in place since: theirs runs after ours.
            Previous = other;
        }
        // Each thread has its own; this is the main one, where the windows
        // and the host's work run.
        std::set_terminate(OnTerminate);
    }
}
