#include "pch.h"
#include "Strings.h"
#include "CommandLine.h"
#include "Trace.h"

#include <winrt/Microsoft.Windows.ApplicationModel.Resources.h>
#include <winrt/Microsoft.Windows.Globalization.h>

namespace Kabelpost::Strings
{
    namespace
    {
        using winrt::Microsoft::Windows::ApplicationModel::Resources::ResourceLoader;

        /// One loader for the process. It reads Kabelpost.pri beside the
        /// exe, which the build compiles from the .resw files.
        ResourceLoader const& Loader()
        {
            static ResourceLoader loader = []
            {
                try
                {
                    return ResourceLoader();
                }
                catch (winrt::hresult_error const& e)
                {
                    Trace::Log(L"strings: no resource file (" + std::wstring(e.message()) + L")");
                    return ResourceLoader{ nullptr };
                }
            }();
            return loader;
        }
    }

    namespace
    {
        /// Dates and times as the region settings write them - or, with
        /// --lang, as that language does, so that a look at a language (or a
        /// picture for its Store listing) is in it throughout.
        wchar_t const* DateLocale()
        {
            static std::wstring const language = CommandLine::Value(L"--lang").value_or(L"");
            return language.empty() ? LOCALE_NAME_USER_DEFAULT : language.c_str();
        }
    }

    void UseDisplayLanguage()
    {
        // The language Windows' own menus are in. Left alone, the resources
        // would follow the preferred-language list instead, which can differ
        // (English Windows, Swedish list) and leave the app looking foreign
        // next to everything else. Where there is no translation, the list
        // and then English are still the fallbacks.
        //
        // --lang=de: another language, for checking a translation without
        // switching the whole machine.
        auto language = CommandLine::Value(L"--lang");
        if (!language)
        {
            wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
            if (LCIDToLocaleName(GetUserDefaultUILanguage(), name, LOCALE_NAME_MAX_LENGTH, 0) > 0)
                language = name;
        }
        if (language)
        {
            Trace::Log(L"language: " + *language);
            winrt::Microsoft::Windows::Globalization::ApplicationLanguages::PrimaryLanguageOverride(*language);
        }
    }

    std::wstring Get(wchar_t const* key)
    {
        if (auto const& loader = Loader())
        {
            try
            {
                auto value = loader.GetString(key);
                if (!value.empty())
                    return std::wstring(value);
            }
            catch (winrt::hresult_error const&)
            {
            }
        }

        Trace::Log(std::wstring(L"strings: missing ") + key);
        return key;
    }

    std::wstring Format(wchar_t const* key, std::initializer_list<std::wstring_view> args)
    {
        auto text = Get(key);

        size_t index = 0;
        for (auto arg : args)
        {
            auto token = L"{" + std::to_wstring(index++) + L"}";
            for (size_t at = text.find(token); at != std::wstring::npos; at = text.find(token, at + arg.size()))
                text.replace(at, token.size(), arg);
        }
        return text;
    }

    std::wstring Size(uint64_t bytes)
    {
        if (bytes < 1024) return std::to_wstring(bytes) + L" B";
        if (bytes < 1024 * 1024) return std::to_wstring((bytes + 512) / 1024) + L" kB";
        wchar_t text[32];
        swprintf_s(text, L"%.1f MB", bytes / (1024.0 * 1024.0));
        return text;
    }

    std::wstring When(long long unixSeconds)
    {
        // Unix seconds to a FILETIME, then to local time.
        ULARGE_INTEGER ticks;
        ticks.QuadPart = (static_cast<ULONGLONG>(unixSeconds) + 11'644'473'600ULL) * 10'000'000ULL;
        FILETIME utc{ ticks.LowPart, ticks.HighPart };

        SYSTEMTIME utcTime{}, local{};
        if (!FileTimeToSystemTime(&utc, &utcTime) || !SystemTimeToTzSpecificLocalTime(nullptr, &utcTime, &local))
            return {};

        // Today the time; in the week before, the day's short name ("Tue",
        // "tis"), which says more at a glance than a date; older, the date.
        wchar_t buffer[64]{};
        auto days = DaysAgo(unixSeconds);
        int written = days == 0 ? GetTimeFormatEx(DateLocale(), TIME_NOSECONDS, &local, nullptr, buffer, 64)
                      : days > 0 && days < 7
                          ? GetDateFormatEx(DateLocale(), 0, &local, L"ddd", buffer, 64, nullptr)
                          : GetDateFormatEx(DateLocale(), DATE_SHORTDATE, &local, nullptr, buffer, 64, nullptr);
        return written > 0 ? buffer : L"";
    }

    std::wstring LongDateTime(long long unixSeconds)
    {
        ULARGE_INTEGER ticks;
        ticks.QuadPart = (static_cast<ULONGLONG>(unixSeconds) + 11'644'473'600ULL) * 10'000'000ULL;
        FILETIME utc{ ticks.LowPart, ticks.HighPart };

        SYSTEMTIME utcTime{}, local{};
        if (!FileTimeToSystemTime(&utc, &utcTime) || !SystemTimeToTzSpecificLocalTime(nullptr, &utcTime, &local))
            return {};

        wchar_t date[128]{}, time[64]{};
        GetDateFormatEx(DateLocale(), DATE_LONGDATE, &local, nullptr, date, 128, nullptr);
        GetTimeFormatEx(DateLocale(), TIME_NOSECONDS, &local, nullptr, time, 64);
        return std::wstring(date) + L" " + time;
    }

    std::wstring Format(wchar_t const* key, std::vector<std::wstring> const& args)
    {
        auto text = Get(key);
        for (size_t index = 0; index < args.size(); ++index)
        {
            auto token = L"{" + std::to_wstring(index) + L"}";
            for (size_t at = text.find(token); at != std::wstring::npos; at = text.find(token, at + args[index].size()))
                text.replace(at, token.size(), args[index]);
        }
        return text;
    }

    namespace
    {
        bool LocalTime(long long unixSeconds, SYSTEMTIME& local)
        {
            ULARGE_INTEGER ticks;
            ticks.QuadPart = (static_cast<ULONGLONG>(unixSeconds) + 11'644'473'600ULL) * 10'000'000ULL;
            FILETIME utc{ ticks.LowPart, ticks.HighPart };
            SYSTEMTIME utcTime{};
            return FileTimeToSystemTime(&utc, &utcTime) && SystemTimeToTzSpecificLocalTime(nullptr, &utcTime, &local);
        }
    }

    std::wstring LongDate(long long unixSeconds)
    {
        SYSTEMTIME local{};
        if (!LocalTime(unixSeconds, local)) return {};
        wchar_t date[128]{};
        GetDateFormatEx(DateLocale(), DATE_LONGDATE, &local, nullptr, date, 128, nullptr);
        return date;
    }

    std::wstring TimeOfDay(long long unixSeconds)
    {
        SYSTEMTIME local{};
        if (!LocalTime(unixSeconds, local)) return {};
        wchar_t time[64]{};
        GetTimeFormatEx(DateLocale(), TIME_NOSECONDS, &local, nullptr, time, 64);
        return time;
    }

    int DaysAgo(long long unixSeconds)
    {
        SYSTEMTIME local{}, now{};
        if (!LocalTime(unixSeconds, local)) return 0;
        GetLocalTime(&now);
        // Whole local days apart, by date: midnight to midnight.
        auto day = [](SYSTEMTIME t)
        {
            t.wHour = t.wMinute = t.wSecond = t.wMilliseconds = 0;
            FILETIME f{};
            SystemTimeToFileTime(&t, &f);
            return (static_cast<long long>(f.dwHighDateTime) << 32 | f.dwLowDateTime) / (864'000'000'000LL);
        };
        return static_cast<int>(day(now) - day(local));
    }
}
