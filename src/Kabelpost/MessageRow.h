#pragma once

#include "Store/MailStore.h"

#include <string>

/// A message's row, as the message list shows it (the taskbar panel draws
/// the same, Panel/PanelView.h): the sender's picture, sender and time, subject, preview, a dot
/// and bold sender for unread mail, and what else the user has chosen to
/// show (Settings.h, List...). What changes - read, flagged, the preview -
/// is always there, shown or not, and tagged ("dot", "from", "flag",
/// "preview"), to be set on the row in place.
namespace Kabelpost::Rows
{
    /// location: a last line under it all - the folder and address of a
    /// search's hit, say - beside the glyph (Segoe Fluent Icons).
    winrt::Microsoft::UI::Xaml::Controls::Grid MakeMessageRow(
        ::Kabelpost::Core::Store::MessageRecord const& m, std::wstring const& location = {},
        winrt::Microsoft::UI::Xaml::Media::ImageSource const& logo = nullptr, wchar_t const* locationGlyph = L"\uE8B7");

    /// A row's name, as a screen reader says it.
    std::wstring RowName(::Kabelpost::Core::Store::MessageRecord const& m);
}
