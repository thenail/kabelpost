#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace Kabelpost::Mail
{
    /// Sends what is in the outbox (DESIGN.md section 10) once its undo
    /// delay is over, over SMTP, with the account's own sign-in; tries again
    /// later after a failure that may pass, and gives a message back as a
    /// draft after one that will not. Also puts drafts on the server once
    /// the typing has paused. One thread, with its own store connection.
    ///
    /// Callbacks are raised on the host's thread.
    class OutboxService
    {
    public:
        struct News
        {
            int64_t OutboxId{ 0 };
            int64_t DraftId{ 0 };
            int64_t AccountId{ 0 };
            bool Ok{ false };
            /// Not to be tried again: the draft is editable again.
            bool Permanent{ false };
            std::wstring Subject;
            std::wstring Error;
        };

        struct Callbacks
        {
            /// A message was sent, or could not be.
            std::function<void(News const&)> Result;
            /// Something waits to go up to this account's server: a copy for
            /// Sent, a draft, a draft to remove.
            std::function<void(int64_t accountId)> UploadsWaiting;
        };

        OutboxService(winrt::Windows::System::DispatcherQueue const& host, Callbacks callbacks);
        ~OutboxService();

        OutboxService(OutboxService const&) = delete;
        OutboxService& operator=(OutboxService const&) = delete;

        /// Something new in the outbox, a draft saved, or the network back:
        /// look again now rather than at the next planned time.
        void Wake();

        /// Signs in to an SMTP server and out again: settings for a relay,
        /// tried before they are saved. Empty when it worked, else why not.
        static std::wstring TrySmtp(std::string const& host, int port, std::string const& security,
                                    std::string const& user, std::string const& password);

        /// How long a draft must be left alone before its copy goes to the
        /// server, in seconds.
        static constexpr int QuietSeconds = 20;

    private:
        struct Shared
        {
            winrt::Windows::System::DispatcherQueue Host{ nullptr };
            Callbacks Callbacks;
            std::mutex Lock;
            std::condition_variable Changed;
            bool Woken{ false };
            bool Stop{ false };
        };

        static void Run(std::shared_ptr<Shared> shared);

        std::shared_ptr<Shared> m_shared;
        std::thread m_thread;
    };
}
