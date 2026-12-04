#pragma once

#include <string>
#include <vector>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.Foundation.Collections.h>

/// What an AutoSuggestBox offers as it is typed in, kept still: one list
/// for the box, changed only where it differs, the drop-down opened or
/// closed only when that changes, and its rows not animated in - so typing
/// does not set the list moving on every key.
namespace Kabelpost::Suggestions
{
    namespace Detail
    {
        /// The drop-down's list (SuggestionsPopup > SuggestionsList in the
        /// box's template), its rows to come in without a transition.
        inline void Quiet(winrt::Microsoft::UI::Xaml::DependencyObject const& at)
        {
            using namespace winrt::Microsoft::UI::Xaml;
            int count = Media::VisualTreeHelper::GetChildrenCount(at);
            for (int i = 0; i < count; ++i)
            {
                auto child = Media::VisualTreeHelper::GetChild(at, i);
                if (auto popup = child.try_as<Controls::Primitives::Popup>())
                {
                    auto border = popup.Child().try_as<Controls::Border>();
                    if (auto list = border ? border.Child().try_as<Controls::ListView>() : nullptr)
                        list.ItemContainerTransitions(Media::Animation::TransitionCollection());
                    return;
                }
                Quiet(child);
            }
        }
    }

    inline void Set(winrt::Microsoft::UI::Xaml::Controls::AutoSuggestBox const& box, std::vector<std::wstring> const& wanted)
    {
        using namespace winrt;
        using Windows::Foundation::IInspectable;
        auto items = box.ItemsSource().try_as<Windows::Foundation::Collections::IObservableVector<IInspectable>>();
        if (!items)
        {
            items = single_threaded_observable_vector<IInspectable>();
            box.ItemsSource(items);
            Detail::Quiet(box);
        }
        for (uint32_t i = 0; i < wanted.size(); ++i)
        {
            if (i < items.Size())
            {
                if (unbox_value_or<hstring>(items.GetAt(i), L"") != wanted[i]) items.SetAt(i, box_value(hstring{ wanted[i] }));
            }
            else
            {
                items.Append(box_value(hstring{ wanted[i] }));
            }
        }
        while (items.Size() > wanted.size()) items.RemoveAtEnd();
        bool open = !wanted.empty();
        if (box.IsSuggestionListOpen() != open) box.IsSuggestionListOpen(open);
    }
}
