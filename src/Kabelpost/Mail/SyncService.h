#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace Kabelpost::Mail
{
    /// Keeps the store in step with the servers: one worker thread per
    /// account, each with its own database connection and, while it works,
    /// its own IMAP connection (DESIGN.md section 6).
    ///
    /// M1 syncs every two minutes and on request; IDLE, for mail the moment
    /// it arrives, comes in M2. Callbacks are raised on the host's thread.
    class SyncService
    {
    public:
        struct Callbacks
        {
            /// The store changed: new mail, or new folders.
            std::function<void()> Changed;
            /// A body asked for with FetchBody is stored, or could not be.
            std::function<void(int64_t messageId, bool ok)> BodyReady;
            /// An account's sync failed, or recovered (empty text). With
            /// needsUser, it waits for the user - a new password, or signing
            /// in to Microsoft again - rather than trying again by itself.
            std::function<void(int64_t accountId, std::wstring const& problem, bool needsUser)> Status;
            /// An account has finished searching its server.
            std::function<void(int found)> ServerSearchDone;
        };

        SyncService(winrt::Windows::System::DispatcherQueue const& host, Callbacks callbacks);
        ~SyncService();

        SyncService(SyncService const&) = delete;
        SyncService& operator=(SyncService const&) = delete;

        /// Starts a worker for every account in the store without one.
        void Reload();

        /// Every account, now rather than at its next turn.
        void SyncNow();

        /// Fetches one message's body ahead of the next sync.
        void FetchBody(int64_t messageId);

        /// Syncs the account a message belongs to now: a change made to it
        /// here is waiting to go to the server.
        void SyncAccountOf(int64_t messageId);

        /// Syncs one account now: something waits to go up to its server -
        /// or, with allFolders, every folder, not only the Inbox (a message
        /// just sent, filed in Sent by the server itself).
        void SyncAccount(int64_t accountId, bool allFolders = false);

        /// Drops every connection and makes new ones: after sleep, or when
        /// the network has changed, an idle connection may be dead without
        /// knowing it.
        void Reconnect();

        /// Stops syncing an account, before it is removed.
        void Remove(int64_t accountId);

        /// Tries an account again at once: its password was changed, or the
        /// user signed in again.
        void Retry(int64_t accountId);

        /// How many months of mail are kept here; 0 for everything.
        void SetKeepMonths(int months);
        /// The accounts, by address, whose promotions move out of the Inbox
        /// on the server.
        void SetMovePromotions(std::set<std::wstring> addresses);
        void SetReadSpam(std::set<std::wstring> addresses);
        /// The accounts, by address, whose promotions are marked read.
        void SetReadPromotions(std::set<std::wstring> addresses);

        /// Searches every account's server for mail older than what is kept
        /// here. Returns how many accounts will report ServerSearchDone.
        int SearchServer(std::wstring const& query);

    private:
        /// What a worker needs from the service, owned jointly: a worker may
        /// still be finishing a server's reply when the service is gone.
        struct Shared : std::enable_shared_from_this<Shared>
        {
            winrt::Windows::System::DispatcherQueue Host{ nullptr };
            Callbacks Callbacks;
            std::atomic<bool> Alive{ true };
            std::atomic<int> KeepMonths{ 0 };
            std::mutex MovingLock;
            std::set<std::wstring> MovePromotions;
            std::set<std::wstring> ReadSpam;
            std::set<std::wstring> ReadPromotions;

            /// Runs work on the host's thread, unless the service has gone.
            void Post(std::function<void(Mail::SyncService::Callbacks const&)> work);
        };

        struct Worker
        {
            std::shared_ptr<Shared> Service;
            int64_t AccountId{ 0 };
            std::thread Thread;
            std::mutex Lock;
            std::condition_variable Wake;
            std::deque<int64_t> Bodies;
            /// A search to run on the server; empty for none.
            std::wstring ServerSearch;
            bool SyncRequested{ true };
            /// Every folder at the next sync, not only the Inbox.
            bool AllFoldersRequested{ false };
            bool ReconnectRequested{ false };
            bool Stop{ false };

            /// Something for the worker to do, or to stop: wakes it from a
            /// wait, and from IDLE within a second.
            bool Pending() const
            {
                return Stop || SyncRequested || ReconnectRequested || !Bodies.empty() || !ServerSearch.empty();
            }
        };

        static void Run(Worker& worker);
        static int64_t AccountOf(int64_t messageId);

        std::shared_ptr<Shared> m_shared;
        std::mutex m_lock;
        std::map<int64_t, Worker*> m_workers;
    };
}
