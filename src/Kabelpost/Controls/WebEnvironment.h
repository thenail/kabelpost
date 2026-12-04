#pragma once

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.Web.WebView2.Core.h>
#include <winrt/Windows.Foundation.h>

namespace Kabelpost::Web
{
    /// Starts a web view (the reading pane, the editor) the way all of
    /// Kabelpost's are: with Fluent overlay scroll bars - thin, floating on the
    /// page, as in Edge - not a classic bar in a strip of its own beside it.
    /// Every web view in the window takes the same options, as WebView2 wants
    /// of views sharing a data folder (WEBVIEW2_USER_DATA_FOLDER, set by App).
    inline winrt::Windows::Foundation::IAsyncAction Start(winrt::Microsoft::UI::Xaml::Controls::WebView2 view)
    {
        using namespace winrt::Microsoft::Web::WebView2::Core;
        CoreWebView2EnvironmentOptions options;
        options.ScrollBarStyle(CoreWebView2ScrollbarStyle::FluentOverlay);
        auto environment = co_await CoreWebView2Environment::CreateWithOptionsAsync(L"", L"", options);
        co_await view.EnsureCoreWebView2Async(environment);
    }
}
