#include "pch.h"
#include "Mail/SyncService.h"
#include "Mail/ImapConnection.h"
#include "Settings.h"
#include "Store/MailStore.h"
#include "Sync/Sync.h"
#include "Trace.h"

using namespace std::chrono_literals;

namespace Kabelpost::Mail
{
    namespace
    {
        /// Without IDLE, how often the server is asked.
        constexpr auto SyncInterval = 2min;

        /// IDLE is renewed before servers end it (RFC 2177: 29 minutes), and
        /// a sync then catches anything a quiet server never reported.
        constexpr auto IdleRenewal = 25min;

        /// IDLE watches the Inbox only; the other folders are synced this
        /// often, and whenever a connection is made.
        constexpr auto OtherFolders = 5min;

        /// A connection that lasted this long before failing was working:
        /// it is remade at once, not after a back-off - Microsoft's tokens
        /// expire hourly, and servers drop long sessions.
        constexpr auto LongLived = 2min;

        /// Thrown inside the worker to drop its connection and make a new
        /// one, on request rather than by failure.
        struct ReconnectNow {};

        /// After a failure, longer waits - a server that is down, or a
        /// password that is wrong, should not be hammered.
        std::chrono::seconds Backoff(int failures)
        {
            static constexpr int Steps[] = { 30, 60, 120, 300, 600, 900 };
            return std::chrono::seconds(Steps[std::min(failures, 5)]);
        }

        std::wstring Describe(std::exception_ptr error)
        {
            try { std::rethrow_exception(error); }
            catch (Core::TransportError const& e) { return e.Message; }
            catch (Core::Imap::ImapError const& e) { return e.Message; }
            catch (Core::Store::StoreError const& e) { return e.Message; }
            catch (winrt::hresult_error const& e) { return std::wstring(e.message()); }
            catch (std::exception const& e) { return Core::Json::FromUtf8(e.what()); }
            catch (...) { return L"unknown error"; }
        }
    }

    SyncService::SyncService(winrt::Windows::System::DispatcherQueue const& host, Callbacks callbacks)
        : m_shared(std::make_shared<Shared>())
    {
        m_shared->Host = host;
        m_shared->Callbacks = std::move(callbacks);
    }

    SyncService::~SyncService()
    {
        m_shared->Alive = false;
        std::lock_guard guard(m_lock);
        for (auto& [id, worker] : m_workers)
        {
            // A worker may be mid-way through a server's reply; it stops at
            // its next wait. It is not waited for - the process is ending -
            // so it is detached first, and frees itself once it sees Stop.
            {
                std::lock_guard workerGuard(worker->Lock);
                worker->Thread.detach();
                worker->Stop = true;
            }
            worker->Wake.notify_all();
        }
    }

    void SyncService::Shared::Post(std::function<void(Mail::SyncService::Callbacks const&)> work)
    {
        if (!Alive) return;
        Host.TryEnqueue([self = shared_from_this(), work = std::move(work)]
        {
            if (self->Alive) work(self->Callbacks);
        });
    }

    void SyncService::Reload()
    {
        std::vector<Core::Store::AccountRecord> accounts;
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
            accounts = store.Accounts();
        }
        catch (Core::Store::StoreError const& e)
        {
            Trace::Log(L"sync: store unavailable: " + e.Message);
            return;
        }

        std::lock_guard guard(m_lock);
        for (auto const& account : accounts)
        {
            if (m_workers.contains(account.Id)) continue;
            // Owned by its thread from here: see ~SyncService.
            auto worker = new Worker();
            worker->Service = m_shared;
            worker->AccountId = account.Id;
            worker->Thread = std::thread([worker] { Run(*worker); });
            m_workers.emplace(account.Id, worker);
            Trace::Log(L"sync: started for account " + std::to_wstring(account.Id));
        }
    }

    void SyncService::SyncNow()
    {
        std::lock_guard guard(m_lock);
        for (auto& [id, worker] : m_workers)
        {
            {
                std::lock_guard workerGuard(worker->Lock);
                worker->SyncRequested = true;
            }
            worker->Wake.notify_all();
        }
    }

    int64_t SyncService::AccountOf(int64_t messageId)
    {
        try
        {
            Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
            if (auto message = store.Message(messageId))
                if (auto folder = store.Folder(message->FolderId))
                    return folder->AccountId;
        }
        catch (Core::Store::StoreError const&)
        {
        }
        return 0;
    }

    void SyncService::SyncAccountOf(int64_t messageId)
    {
        SyncAccount(AccountOf(messageId));
    }

    void SyncService::SyncAccount(int64_t accountId, bool allFolders)
    {
        std::lock_guard guard(m_lock);
        auto found = m_workers.find(accountId);
        if (found == m_workers.end()) return;
        {
            std::lock_guard workerGuard(found->second->Lock);
            found->second->SyncRequested = true;
            if (allFolders) found->second->AllFoldersRequested = true;
        }
        found->second->Wake.notify_all();
    }

    void SyncService::Reconnect()
    {
        std::lock_guard guard(m_lock);
        for (auto& [id, worker] : m_workers)
        {
            {
                std::lock_guard workerGuard(worker->Lock);
                worker->ReconnectRequested = true;
            }
            worker->Wake.notify_all();
        }
    }

    void SyncService::Remove(int64_t accountId)
    {
        std::lock_guard guard(m_lock);
        auto found = m_workers.find(accountId);
        if (found == m_workers.end()) return;
        auto worker = found->second;
        {
            // As in ~SyncService: detached first, then told to stop; it frees
            // itself when it sees that.
            std::lock_guard workerGuard(worker->Lock);
            worker->Thread.detach();
            worker->Stop = true;
        }
        worker->Wake.notify_all();
        m_workers.erase(found);
    }

    void SyncService::Retry(int64_t accountId)
    {
        std::lock_guard guard(m_lock);
        auto found = m_workers.find(accountId);
        if (found == m_workers.end()) return;
        {
            std::lock_guard workerGuard(found->second->Lock);
            found->second->ReconnectRequested = true;
        }
        found->second->Wake.notify_all();
    }

    void SyncService::SetKeepMonths(int months)
    {
        m_shared->KeepMonths = months;
    }

    void SyncService::SetReadPromotions(std::set<std::wstring> addresses)
    {
        std::lock_guard lock(m_shared->MovingLock);
        m_shared->ReadPromotions = std::move(addresses);
    }

    void SyncService::SetReadSpam(std::set<std::wstring> addresses)
    {
        std::lock_guard lock(m_shared->MovingLock);
        m_shared->ReadSpam = std::move(addresses);
    }

    void SyncService::SetMovePromotions(std::set<std::wstring> addresses)
    {
        std::lock_guard lock(m_shared->MovingLock);
        m_shared->MovePromotions = std::move(addresses);
    }

    int SyncService::SearchServer(std::wstring const& query)
    {
        std::lock_guard guard(m_lock);
        for (auto& [id, worker] : m_workers)
        {
            {
                std::lock_guard workerGuard(worker->Lock);
                worker->ServerSearch = query;
            }
            worker->Wake.notify_all();
        }
        return static_cast<int>(m_workers.size());
    }

    void SyncService::FetchBody(int64_t messageId)
    {
        // Which account the message belongs to decides the worker.
        int64_t accountId = AccountOf(messageId);

        std::lock_guard guard(m_lock);
        auto found = m_workers.find(accountId);
        if (found == m_workers.end())
        {
            m_shared->Post([messageId](Callbacks const& c) { if (c.BodyReady) c.BodyReady(messageId, false); });
            return;
        }
        {
            std::lock_guard workerGuard(found->second->Lock);
            found->second->Bodies.push_back(messageId);
        }
        found->second->Wake.notify_all();
    }

    void SyncService::Run(Worker& worker)
    {
        // WAM is WinRT: the thread needs an apartment.
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto& service = *worker.Service;

        int failures = 0;
        std::wstring lastProblem;
        bool stopping = false;
        bool waitForUser = false;

        auto report = [&](std::wstring const& problem, bool needsUser)
        {
            if (problem == lastProblem) return;
            lastProblem = problem;
            auto accountId = worker.AccountId;
            service.Post([accountId, problem, needsUser](Callbacks const& c)
            {
                if (c.Status) c.Status(accountId, problem, needsUser);
            });
        };

        while (!stopping)
        {
            // Between connections: at once the first time and after a
            // working connection ended; after a failure, a growing wait.
            if (failures > 0)
            {
                // A rejected password is not tried again and again - servers
                // lock accounts for that - but waits for a new one.
                std::unique_lock lock(worker.Lock);
                auto ready = [&] { return worker.Stop || worker.ReconnectRequested; };
                if (waitForUser) worker.Wake.wait(lock, ready);
                else worker.Wake.wait_for(lock, Backoff(failures), ready);
                if (worker.Stop) break;
                worker.ReconnectRequested = false;
                waitForUser = false;
            }

            auto connectedAt = std::chrono::steady_clock::time_point{};
            std::deque<int64_t> bodies;
            std::wstring serverSearch;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);
                auto account = store.Account(worker.AccountId);
                if (!account)
                {
                    // Removed: idle until the service stops (M3 stops it then).
                    std::unique_lock lock(worker.Lock);
                    worker.Wake.wait(lock, [&] { return worker.Stop; });
                    break;
                }

                auto secret = SecretFor(*account);
                if (!secret.Value)
                {
                    // Microsoft wants the user to sign in again, or the saved
                    // password has gone from Credential Manager.
                    waitForUser = true;
                    throw Core::TransportError{ secret.Error };
                }
                auto connection = Connect(*account, *secret.Value);
                auto& session = *connection.Session;
                connectedAt = std::chrono::steady_clock::now();
                bool sync = true;
                bool idleLogged = false;
                auto allFoldersAt = std::chrono::steady_clock::now(); // due at once

                for (;;)
                {
                    // What the window or the host asked for meanwhile.
                    {
                        std::lock_guard lock(worker.Lock);
                        if (worker.Stop)
                        {
                            stopping = true;
                            break;
                        }
                        if (worker.ReconnectRequested)
                        {
                            worker.ReconnectRequested = false;
                            throw ReconnectNow{};
                        }
                        sync = sync || worker.SyncRequested;
                        worker.SyncRequested = false;
                        // Every folder, asked for: due now.
                        if (std::exchange(worker.AllFoldersRequested, false)) allFoldersAt = std::chrono::steady_clock::now();
                        for (auto id : worker.Bodies) bodies.push_back(id);
                        worker.Bodies.clear();
                        serverSearch = std::exchange(worker.ServerSearch, {});
                    }

                    // The mail kept here, as the settings have it now.
                    Core::AppSettings keep;
                    keep.KeepMonths = service.KeepMonths;
                    long long keepSince = keep.KeepSince(static_cast<long long>(time(nullptr)));

                    if (!serverSearch.empty())
                    {
                        int found = Core::Sync::SearchServer(session, store, account->Id,
                                                             Core::Search::Parse(serverSearch), keepSince);
                        Trace::Log(L"sync: " + account->Address + L": server search found " + std::to_wstring(found));
                        serverSearch.clear();
                        service.Post([found](Callbacks const& c)
                        {
                            if (found && c.Changed) c.Changed();
                            if (c.ServerSearchDone) c.ServerSearchDone(found);
                        });
                    }

                    if (sync)
                    {
                        sync = false;
                        auto started = Trace::NowMs();
                        Core::Sync::Options options;
                        options.KeepSince = keepSince;
                        options.AllFolders = std::chrono::steady_clock::now() >= allFoldersAt;
                        if (options.AllFolders) allFoldersAt = std::chrono::steady_clock::now() + OtherFolders;
                        {
                            std::lock_guard lock(service.MovingLock);
                            options.MovePromotions = service.MovePromotions.contains(account->Address);
                            options.ReadPromotions = service.ReadPromotions.contains(account->Address);
                            options.ReadSpam = service.ReadSpam.contains(account->Address);
                        }
                        auto result = Core::Sync::SyncAccount(session, store, account->Id, options);
                        Trace::Log(L"sync: " + account->Address + L": " + std::to_wstring(result.NewMessages) + L" new, " +
                                   std::to_wstring(result.Bodies) + L" bodies, " + std::to_wstring(result.Applied) +
                                   L" sent, " + std::to_wstring(result.FlagChanges) + L" flags and " +
                                   std::to_wstring(result.Removed) + L" removed elsewhere, " +
                                   std::to_wstring(result.Backfilled) + L" older fetched, " +
                                   std::to_wstring(result.Pruned) + L" let go, " +
                                   std::to_wstring(result.Addressed) + L" addressed, " +
                                   std::to_wstring(std::lround(Trace::NowMs() - started)) + L" ms");
                        if (result.Changed() || result.Backfilled || result.Pruned || result.Addressed || failures)
                            service.Post([](Callbacks const& c) { if (c.Changed) c.Changed(); });
                        // Older mail still coming: the next batch right away,
                        // all folders, rather than at the next IDLE news.
                        if (result.Backfilled > 0 || result.Addressed > 0 || result.Classified > 0 ||
                            result.PromotionsMoved >= options.PromotionMoves)
                        {
                            sync = true;
                            allFoldersAt = std::chrono::steady_clock::now();
                        }
                    }

                    std::string selected;
                    while (!bodies.empty())
                    {
                        auto id = bodies.front();
                        bodies.pop_front();
                        bool ok = false;
                        if (auto message = store.Message(id); message && !message->HasBody)
                        {
                            if (auto folder = store.Folder(message->FolderId))
                            {
                                if (selected != folder->RawName)
                                {
                                    session.Select(folder->RawName);
                                    selected = folder->RawName;
                                }
                                ok = Core::Sync::FetchBody(session, store, *message);
                            }
                        }
                        else if (message)
                        {
                            ok = true; // fetched by the sync meanwhile
                        }
                        service.Post([id, ok](Callbacks const& c) { if (c.BodyReady) c.BodyReady(id, ok); });
                    }

                    // Working: whatever was wrong is not any more.
                    failures = 0;
                    report({}, false);

                    // Then wait for the server's news: IDLE on the Inbox, or
                    // without IDLE, a sync every couple of minutes.
                    std::optional<Core::Store::FolderRecord> inbox;
                    for (auto const& folder : store.Folders(account->Id))
                        if (folder.Role == "inbox") inbox = folder;

                    if (!inbox || !session.Has("IDLE"))
                    {
                        std::unique_lock lock(worker.Lock);
                        if (!worker.Wake.wait_for(lock, SyncInterval, [&] { return worker.Pending(); }))
                            sync = true;
                        continue;
                    }

                    session.Select(inbox->RawName);
                    session.IdleStart();
                    if (!idleLogged)
                    {
                        idleLogged = true;
                        Trace::Log(L"sync: " + account->Address + L": idling on the Inbox");
                    }
                    // Out of IDLE when it must be renewed, or when the other
                    // folders are due, whichever comes first.
                    auto renewAt = std::min(std::chrono::steady_clock::now() + IdleRenewal, allFoldersAt);
                    bool news = false;
                    while (std::chrono::steady_clock::now() < renewAt)
                    {
                        {
                            std::lock_guard lock(worker.Lock);
                            if (worker.Pending()) break;
                        }
                        if (session.IdleWait(1000))
                        {
                            news = true;
                            break;
                        }
                    }
                    session.IdleDone();
                    if (news) Trace::Log(L"sync: " + account->Address + L": the server reported a change");
                    if (news || std::chrono::steady_clock::now() >= renewAt) sync = true;
                }

                if (stopping) session.Logout();
            }
            catch (ReconnectNow const&)
            {
                Trace::Log(L"sync: account " + std::to_wstring(worker.AccountId) + L" reconnecting");
            }
            catch (Core::Imap::ImapError const& e)
            {
                // Signing in was refused: wait for the user.
                if (e.AuthenticationFailed) waitForUser = true;
                ++failures;
                Trace::Log(L"sync: account " + std::to_wstring(worker.AccountId) + L" failed (" +
                           std::to_wstring(failures) + L"): " + e.Message);
                report(e.Message, waitForUser);
            }
            catch (...)
            {
                auto problem = Describe(std::current_exception());
                bool wasWorking = connectedAt != std::chrono::steady_clock::time_point{} &&
                                  std::chrono::steady_clock::now() - connectedAt > LongLived;
                failures = wasWorking ? 0 : failures + 1;
                Trace::Log(L"sync: account " + std::to_wstring(worker.AccountId) +
                           (wasWorking ? L" connection ended: " : L" failed (" + std::to_wstring(failures) + L"): ") + problem);
                // A working connection that ended is no problem to show.
                if (failures > 0) report(problem, waitForUser);
            }

            for (auto id : bodies)
                service.Post([id](Callbacks const& c) { if (c.BodyReady) c.BodyReady(id, false); });
            if (!serverSearch.empty())
                service.Post([](Callbacks const& c) { if (c.ServerSearchDone) c.ServerSearchDone(0); });
        }

        // Stopped, and detached by ~SyncService: nothing refers to this worker
        // any more but its own thread.
        delete &worker;
    }
}
