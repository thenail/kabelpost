#pragma once

#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>

namespace Kabelpost::Clip
{
    /// Rounds an element's corners by clipping what it draws, kept to its
    /// size as that changes. For WebView2: a Border's CornerRadius rounds
    /// only the border, and the page drawn inside it stays square, past the
    /// curve. The page is a visual of its own under the element (its child
    /// visual, there once the view has its CoreWebView2), which counts in
    /// screen pixels and is scaled down to the element: its clip is in its
    /// own units. Sized from the element's layout, not the visuals' sizes,
    /// which are set later than the layout and lag behind a resize.
    inline void Rounded(winrt::Microsoft::UI::Xaml::FrameworkElement const& element, float radius)
    {
        using namespace winrt::Microsoft::UI;
        auto apply = [radius](Xaml::FrameworkElement const& e)
        {
            float width = static_cast<float>(e.ActualWidth()), height = static_cast<float>(e.ActualHeight());
            if (width <= 0 || height <= 0) return;
            for (auto visual : { Xaml::Hosting::ElementCompositionPreview::GetElementVisual(e),
                                 Xaml::Hosting::ElementCompositionPreview::GetElementChildVisual(e) })
            {
                if (!visual) continue;
                float scale = visual.Scale().x > 0 ? visual.Scale().x : 1;
                winrt::Windows::Foundation::Numerics::float2 round{ radius / scale, radius / scale };
                auto clip = visual.Clip().try_as<Composition::RectangleClip>();
                if (!clip)
                {
                    clip = visual.Compositor().CreateRectangleClip();
                    visual.Clip(clip);
                }
                if (clip.Right() != width / scale) clip.Right(width / scale);
                if (clip.Bottom() != height / scale) clip.Bottom(height / scale);
                if (clip.TopLeftRadius() != round)
                {
                    clip.TopLeftRadius(round);
                    clip.TopRightRadius(round);
                    clip.BottomRightRadius(round);
                    clip.BottomLeftRadius(round);
                }
            }
        };
        apply(element);
        element.SizeChanged([apply](winrt::Windows::Foundation::IInspectable const& sender, auto&&)
        {
            apply(sender.as<Xaml::FrameworkElement>());
        });
        // The page's visual comes, and is scaled again, without a size change.
        element.LayoutUpdated([apply, weak = winrt::make_weak(element)](auto&&, auto&&)
        {
            if (auto e = weak.get()) apply(e);
        });
    }
}
