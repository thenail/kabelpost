#pragma once

#include <functional>
#include <string>
#include <vector>

/// Windows notifications ("toasts") for an app that is not packaged, with
/// Windows' own API rather than the Windows App SDK's - whose registration
/// needs runtime pieces a self-contained app does not carry. Kabelpost is
/// registered under its own app id (HKCU\Software\Classes\AppUserModelId),
/// with its name and icon, and handles clicks while it runs - which is
/// whenever it shows notifications (DESIGN.md section 9).
namespace Kabelpost::Native::Toasts
{
    inline constexpr wchar_t AppId[] = L"nagel.se.Kabelpost";

    /// Registers the app id for this process. False if Windows would not.
    bool Register();

    struct Button
    {
        std::wstring Text;
        /// Handed back to the callback when clicked.
        std::wstring Arguments;
    };

    /// Shows a notification: up to three lines, a smaller line naming where
    /// it is from, and buttons. activated gets the arguments of what was
    /// clicked - launch for the notification itself - on a pool thread.
    void Show(std::vector<std::wstring> const& lines, std::wstring const& attribution, std::wstring const& launch,
              std::vector<Button> const& buttons, std::wstring const& tag,
              std::function<void(std::wstring const& arguments)> const& activated);

    /// Takes a notification away, from the screen and from the list.
    void Remove(std::wstring const& tag);
}
