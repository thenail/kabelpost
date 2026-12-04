#pragma once

#include "App.xaml.g.h"
#include "Link.h"
#include "MainWindow.xaml.h"
#include "Services.h"

namespace winrt::Kabelpost::implementation
{
    /// The UI process: the main window, and nothing that has to keep
    /// running once it is closed. Started by the host (see Link.h); exits
    /// when the window is closed. The taskbar panel is the host's own
    /// (Panel/PanelWindow.h), so a click on the tray starts nothing.
    struct App : AppT<App>
    {
        App();

        void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);

    private:
        enum class Action { Main, Settings };

        void OnMessage(::Kabelpost::Link::Message const& message);
        void OnState(::Kabelpost::Link::Message const& message);
        void Send(::Kabelpost::Link::Message const& message);
        void OpenMain(bool settings);
        void OpenMessage(int64_t messageId);
        void OpenCompose(::Kabelpost::Services::ComposeStart const& start);
        void ExitIfIdle();
        void Quit();

        /// Closes the windows and ends this process; the host carries on.
        void Close();

        std::unique_ptr<::Kabelpost::Services> m_services;
        std::unique_ptr<::Kabelpost::Link::Endpoint> m_link;
        HWND m_host{};

        /// What the host started this process to do, done once the host's
        /// state has arrived: a window built before that would open empty.
        Action m_action{ Action::Main };
        /// The host's state has arrived.
        bool m_ready{ false };

        com_ptr<MainWindow> m_main;

        /// Gives up if the host never answers, rather than lingering unseen.
        Microsoft::UI::Dispatching::DispatcherQueueTimer m_helloTimeout{ nullptr };

        bool m_exiting{ false };
    };
}
