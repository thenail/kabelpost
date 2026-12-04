#include "pch.h"
#include "Mail/OutboxService.h"
#include "Providers/Providers.h"
#include "Json.h"
#include "Mail/ImapConnection.h"
#include "Mime/Draft.h"
#include "Native/Credentials.h"
#include "Native/TlsSocket.h"
#include "Smtp/Smtp.h"
#include "Store/MailStore.h"
#include "Trace.h"

#include <fstream>

namespace Kabelpost::Mail
{
    namespace
    {
        long long Now()
        {
            return static_cast<long long>(time(nullptr));
        }

        /// After a failure that may pass - offline, the server busy - longer
        /// waits, up to a quarter of an hour.
        long long RetryDelay(int attempts)
        {
            static constexpr int Steps[] = { 30, 60, 120, 300, 600, 900 };
            return Steps[std::min(attempts, 5)];
        }

        std::optional<std::string> ReadFile(std::wstring const& path)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file) return std::nullopt;
            return std::string(std::istreambuf_iterator<char>(file), {});
        }

        /// Connects to an SMTP server, secured, signs in, and does the rest.
        void WithSmtp(std::string const& host, int port, std::string const& security,
                      std::function<void(Core::Smtp::Session&)> const& signIn,
                      std::function<void(Core::Smtp::Session&)> const& work)
        {
            Native::TlsSocket socket;
            socket.Connect(host, static_cast<unsigned short>(port));
            bool implicitTls = security != "starttls";
            if (implicitTls) socket.StartTls(host);

            Core::Smtp::Session session(socket);
            session.ReadGreeting();
            session.Hello();
            if (!implicitTls) session.StartTls();
            signIn(session);
            work(session);
            session.Quit();
        }

        /// Hands one message to the account's SMTP server.
        void Send(Core::Store::AccountRecord const& account, Core::Store::OutgoingRecord const& message)
        {
            if (account.SmtpHost.empty())
                throw Core::Smtp::SmtpError{ L"No server to send through is set for " + account.Address, 0 };

            auto secret = SecretFor(account);
            if (!secret.Value)
                throw Core::Smtp::SmtpError{ secret.Error, 0, true };

            WithSmtp(account.SmtpHost, account.SmtpPort, account.SmtpSecurity,
                     [&](Core::Smtp::Session& s)
                     {
                         if (Core::Providers::IsSignIn(account.Auth)) s.LoginXOAuth2(account.UserName, *secret.Value);
                         else s.Login(account.UserName, *secret.Value);
                     },
                     [&](Core::Smtp::Session& s) { s.Send(message.From, message.Recipients, message.Raw); });
        }

        /// Hands one message to a forwarded address's own relay.
        void SendRelay(Core::Store::IdentityRecord const& identity, Core::Store::OutgoingRecord const& message)
        {
            auto password = Native::Credentials::Read(Native::Credentials::RelayTarget(identity.Address));
            if (!password)
                throw Core::Smtp::SmtpError{ L"No saved password for the server " + identity.Address + L" sends through", 0, true };
            WithSmtp(identity.RelayHost, identity.RelayPort, identity.RelaySecurity,
                     [&](Core::Smtp::Session& s) { s.Login(identity.RelayUser, *password); },
                     [&](Core::Smtp::Session& s) { s.Send(message.From, message.Recipients, message.Raw); });
        }

        std::wstring Describe(std::exception_ptr error, bool& permanent)
        {
            permanent = false;
            try { std::rethrow_exception(error); }
            catch (Core::Smtp::SmtpError const& e)
            {
                // A refused recipient or a message too large will be refused
                // again; a refused sign-in waits for a new password.
                permanent = e.Permanent() && !e.AuthenticationFailed;
                return e.Message;
            }
            catch (Core::TransportError const& e) { return e.Message; }
            catch (Core::Store::StoreError const& e) { return e.Message; }
            catch (winrt::hresult_error const& e) { return std::wstring(e.message()); }
            catch (std::exception const& e) { return Core::Json::FromUtf8(e.what()); }
            catch (...) { return L"unknown error"; }
        }
    }

    std::wstring OutboxService::TrySmtp(std::string const& host, int port, std::string const& security,
                                        std::string const& user, std::string const& password)
    {
        try
        {
            WithSmtp(host, port, security, [&](Core::Smtp::Session& s) { s.Login(user, password); }, [](Core::Smtp::Session&) {});
            return {};
        }
        catch (...)
        {
            bool permanent = false;
            auto error = Describe(std::current_exception(), permanent);
            return error.empty() ? L"unknown error" : error;
        }
    }

    OutboxService::OutboxService(winrt::Windows::System::DispatcherQueue const& host, Callbacks callbacks)
        : m_shared(std::make_shared<Shared>())
    {
        m_shared->Host = host;
        m_shared->Callbacks = std::move(callbacks);
        m_thread = std::thread([shared = m_shared] { Run(shared); });
    }

    OutboxService::~OutboxService()
    {
        {
            std::lock_guard guard(m_shared->Lock);
            m_shared->Stop = true;
        }
        m_shared->Changed.notify_all();
        // Mid-send, the thread finishes that message first; the process is
        // ending, so it is not waited for.
        m_thread.detach();
    }

    void OutboxService::Wake()
    {
        {
            std::lock_guard guard(m_shared->Lock);
            m_shared->Woken = true;
        }
        m_shared->Changed.notify_all();
    }

    void OutboxService::Run(std::shared_ptr<Shared> shared)
    {
        // Microsoft's sign-in is WinRT.
        winrt::init_apartment(winrt::apartment_type::multi_threaded);

        auto post = [&](std::function<void(Callbacks const&)> work)
        {
            shared->Host.TryEnqueue([shared, work = std::move(work)]
            {
                bool stopped;
                {
                    std::lock_guard guard(shared->Lock);
                    stopped = shared->Stop;
                }
                if (!stopped) work(shared->Callbacks);
            });
        };

        for (;;)
        {
            long long nextAt = 0;
            std::set<int64_t> waiting;
            try
            {
                Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), false);

                // Drafts left alone for a while: their newest version up to
                // the server's Drafts, replacing the one before.
                for (auto const& draft : store.DraftsToUpload(Now() - QuietSeconds))
                {
                    auto account = store.Account(draft.AccountId);
                    if (!account) continue;
                    auto content = Core::Drafts::Content::FromText(draft.Content);
                    if (content.Empty())
                    {
                        store.SetDraftUploaded(draft.Id, draft.Updated);
                        continue;
                    }
                    auto built = Core::Drafts::Build(content, { account->DisplayName, account->Address }, draft.MessageId, ReadFile);
                    store.QueueUpload({ 0, draft.AccountId, "draft", Core::Mime::Compose(built.Message, true), draft.MessageId });
                    store.SetDraftUploaded(draft.Id, draft.Updated);
                    waiting.insert(draft.AccountId);
                }

                for (auto const& message : store.DueOutgoing(Now()))
                {
                    {
                        std::lock_guard guard(shared->Lock);
                        if (shared->Stop) return;
                    }
                    // Taken back meanwhile, or already on its way.
                    if (!store.ClaimOutgoing(message.Id)) continue;

                    News news;
                    news.OutboxId = message.Id;
                    news.DraftId = message.DraftId;
                    news.AccountId = message.AccountId;
                    news.Subject = message.Subject;
                    auto account = store.Account(message.AccountId);
                    try
                    {
                        if (!account) throw Core::Smtp::SmtpError{ L"The account is gone", 550 };
                        auto started = Trace::NowMs();
                        if (message.IdentityId)
                        {
                            auto identity = store.Identity(message.IdentityId);
                            if (!identity) throw Core::Smtp::SmtpError{ L"The address it was to be sent as is gone", 550 };
                            SendRelay(*identity, message);
                        }
                        else
                        {
                            Send(*account, message);
                        }
                        if (auto draft = message.DraftId ? store.Draft(message.DraftId) : std::nullopt)
                            Core::Drafts::RemoveFiles(Core::Drafts::Content::FromText(draft->Content));
                        store.OutgoingSent(message.Id);
                        news.Ok = true;
                        waiting.insert(message.AccountId);
                        Trace::Log(L"outbox: sent " + std::to_wstring(message.Id) + L" through " +
                                   Core::Json::FromUtf8(account->SmtpHost) + L" in " +
                                   std::to_wstring(std::lround(Trace::NowMs() - started)) + L" ms");
                    }
                    catch (...)
                    {
                        bool permanent = false;
                        news.Error = Describe(std::current_exception(), permanent);
                        news.Permanent = permanent;
                        store.OutgoingFailed(message.Id, news.Error, permanent, Now() + RetryDelay(message.Attempts));
                        Trace::Log(L"outbox: " + std::to_wstring(message.Id) + (permanent ? L" refused: " : L" not sent yet: ") +
                                   news.Error);
                    }
                    post([news](Callbacks const& c) { if (c.Result) c.Result(news); });
                }

                nextAt = store.NextOutgoingAt();
                // A draft still being typed is looked at again shortly.
                if (!store.DraftsToUpload(LLONG_MAX).empty())
                {
                    long long draftCheck = Now() + 5;
                    nextAt = nextAt ? std::min(nextAt, draftCheck) : draftCheck;
                }
            }
            catch (Core::Store::StoreError const& e)
            {
                Trace::Log(L"outbox: store: " + e.Message);
                nextAt = Now() + 60;
            }

            for (auto accountId : waiting)
                post([accountId](Callbacks const& c) { if (c.UploadsWaiting) c.UploadsWaiting(accountId); });

            std::unique_lock lock(shared->Lock);
            auto ready = [&] { return shared->Stop || shared->Woken; };
            if (nextAt > 0)
                shared->Changed.wait_for(lock, std::chrono::seconds(std::max(1LL, nextAt - Now())), ready);
            else
                shared->Changed.wait(lock, ready);
            if (shared->Stop) return;
            shared->Woken = false;
        }
    }
}
