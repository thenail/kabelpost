#pragma once

#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cmath>
#include <functional>
#include <string>

/// The sender's picture beside their mail - in the message list and the
/// taskbar panel - as the reading page has it (Render::ReadingPage): a
/// rounded square, as an app's icon is, with their brand's logo (Logos,
/// Render::Bimi) or their initial on a colour of their own.
namespace Kabelpost::Pictures
{
    /// "#0f6cbd" as a colour.
    inline winrt::Windows::UI::Color HexColour(std::wstring const& hex)
    {
        unsigned value = hex.size() == 7 ? std::wcstoul(hex.c_str() + 1, nullptr, 16) : 0x0f6cbdu;
        return { 255, static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value) };
    }

    /// The picture: logo, if there is one, otherwise the initial on its colour.
    inline winrt::Microsoft::UI::Xaml::Controls::Border Picture(std::wstring const& initial, std::wstring const& colour,
                                                                winrt::Microsoft::UI::Xaml::Media::ImageSource const& logo,
                                                                double size = 32, double radius = 8)
    {
        using namespace winrt::Microsoft::UI::Xaml;
        using namespace winrt::Microsoft::UI::Xaml::Controls;
        Border picture;
        picture.Width(size);
        picture.Height(size);
        picture.CornerRadius(CornerRadiusHelper::FromUniformRadius(radius));
        // Said by the row's name already.
        Automation::AutomationProperties::SetAccessibilityView(picture, Automation::Peers::AccessibilityView::Raw);
        if (logo)
        {
            // A rounded square filled with the logo: its edge drawn smooth, as
            // the reading page's is - a Border's CornerRadius rounds only its
            // own background, and a clip on the image's visual leaves the edge
            // jagged. No outline: the logo's own shape is its edge.
            Grid layers;
            Shapes::Rectangle backing;
            backing.RadiusX(radius);
            backing.RadiusY(radius);
            backing.Fill(Media::SolidColorBrush(winrt::Microsoft::UI::Colors::White()));
            layers.Children().Append(backing);
            Shapes::Rectangle face;
            face.RadiusX(radius);
            face.RadiusY(radius);
            Media::ImageBrush brush;
            brush.ImageSource(logo);
            brush.Stretch(Media::Stretch::UniformToFill);
            face.Fill(brush);
            layers.Children().Append(face);
            picture.Child(layers);
        }
        else
        {
            picture.Background(Media::SolidColorBrush(HexColour(colour)));
            TextBlock letter;
            letter.Text(initial);
            letter.Foreground(Media::SolidColorBrush(winrt::Microsoft::UI::Colors::White()));
            letter.FontSize(size * 14 / 32);
            letter.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
            letter.HorizontalAlignment(HorizontalAlignment::Center);
            letter.VerticalAlignment(VerticalAlignment::Center);
            letter.TextLineBounds(TextLineBounds::Tight);
            picture.Child(letter);
        }
        return picture;
    }

    /// A logo drawn at a picture's size in the screen's own pixels: unsaid,
    /// XAML draws an SVG at a size of its own and stretches it, soft or
    /// blocky. Before the screen is known, for a sharp one.
    inline void SizeLogo(winrt::Microsoft::UI::Xaml::Media::Imaging::SvgImageSource const& source, double scale,
                         double size = 32)
    {
        double pixels = std::ceil(size * std::max(scale > 0 ? scale : 2.0, 1.0));
        if (source.RasterizePixelWidth() != pixels) source.RasterizePixelWidth(pixels);
        if (source.RasterizePixelHeight() != pixels) source.RasterizePixelHeight(pixels);
    }

    /// A logo's SVG document as a picture's source, drawn by XAML itself.
    /// failed, on the calling thread, when XAML cannot draw it - its rows are
    /// then the initial's.
    inline winrt::Microsoft::UI::Xaml::Media::Imaging::SvgImageSource LogoSource(std::string const& svg, double scale,
                                                                                std::function<void()> failed)
    {
        using namespace winrt::Microsoft::UI::Xaml::Media::Imaging;
        using namespace winrt::Windows::Storage::Streams;
        SvgImageSource source;
        SizeLogo(source, scale);
        InMemoryRandomAccessStream stream;
        DataWriter writer(stream);
        auto bytes = reinterpret_cast<uint8_t const*>(svg.data());
        writer.WriteBytes(winrt::array_view<uint8_t const>(bytes, bytes + svg.size()));
        [](SvgImageSource source, DataWriter writer, InMemoryRandomAccessStream stream,
           std::function<void()> failed) -> winrt::fire_and_forget
        {
            auto status = SvgImageSourceLoadStatus::Other;
            try
            {
                co_await writer.StoreAsync();
                writer.DetachStream();
                stream.Seek(0);
                status = co_await source.SetSourceAsync(stream);
            }
            catch (winrt::hresult_error const&)
            {
            }
            if (status != SvgImageSourceLoadStatus::Success && failed) failed();
        }(source, writer, stream, std::move(failed));
        return source;
    }
}
