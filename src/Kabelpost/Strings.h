#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

/// Translated text for what the code builds itself; what XAML shows as-is
/// comes through x:Uid instead. Both read Strings\<language>\Resources.resw,
/// and Windows picks the language from the user's display-language list,
/// falling back to English.
namespace Kabelpost::Strings
{
    /// Follows the language Windows' own menus are in, or --lang. Both
    /// processes call it first thing: everything after resolves its strings
    /// as it loads.
    void UseDisplayLanguage();

    /// The string for a key; the key itself if there is none, so a missing
    /// translation shows up on screen instead of as a blank.
    std::wstring Get(wchar_t const* key);

    /// Get, with {0}, {1}, ... replaced by the arguments. Placeholders rather
    /// than concatenation, because word order differs between languages.
    std::wstring Format(wchar_t const* key, std::initializer_list<std::wstring_view> args);

    /// A size in bytes, as a list shows it: "812 B", "34 kB", "2.5 MB".
    std::wstring Size(uint64_t bytes);

    /// When a message arrived, as a list shows it: the time for today, the
    /// day's short name in the week before, the date otherwise - in the
    /// user's own formats.
    std::wstring When(long long unixSeconds);

    /// A date and time in full, for a message's header: "måndag 9 november
    /// 2026 12:05" in the user's own long formats.
    std::wstring LongDateTime(long long unixSeconds);

    /// Format, with what goes in known only as it runs.
    std::wstring Format(wchar_t const* key, std::vector<std::wstring> const& args);

    /// A day in full, without the time; the time of day alone - both in the
    /// user's own formats.
    std::wstring LongDate(long long unixSeconds);
    std::wstring TimeOfDay(long long unixSeconds);
    /// Local days from then to today: 0 today, 1 yesterday.
    int DaysAgo(long long unixSeconds);
}
