#pragma once

#include "ComposePanel.g.h"
#include "Mime/Draft.h"
#include "Services.h"

namespace winrt::Kabelpost::implementation
{
    struct ComposePanel : ComposePanelT<ComposePanel>
    {
        ComposePanel();

        /// Fills the panel: a new message, a reply or forward of a stored
        /// message, or a draft - local, or found on the server.
        void Start(::Kabelpost::Services::ComposeStart const& start);

        /// The draft this panel holds, once it has been saved; 0 before.
        int64_t DraftId() const { return m_draftId; }

        /// The window it is in, for the file dialog's owner.
        void SetOwner(HWND owner) { m_owner = owner; }
        /// Done with: sent, discarded or closed - the window takes it away.
        std::function<void()> Done;
        /// Closed from outside - another message opened, the window closing:
        /// what is written is kept as a draft (or, if nothing is, nothing
        /// is left behind), then Done.
        void Leave() { CloseAsync(); }
        /// Deleted while open: away at once, nothing kept.
        void Abandon() { Finish(); }
        /// Level with the message list beside it, both measured from the
        /// panel's top: its buttons with the list's New mail button, its
        /// address card with the list's card - the row above the card grows
        /// by what is missing, whatever lies between (a closed error bar's
        /// margin too). 0, 0 for nothing to be level with.
        void AlignTo(double cardTop, double buttonsTop)
        {
            buttonsTop = std::max(0.0, buttonsTop);
            if (std::abs(ActionButtons().Margin().Top - buttonsTop) > 0.5)
            {
                ActionButtons().Margin(Microsoft::UI::Xaml::ThicknessHelper::FromLengths(0, buttonsTop, 0, 0));
                CloseButton().Margin(Microsoft::UI::Xaml::ThicknessHelper::FromLengths(0, buttonsTop, 0, 0));
            }
            if (cardTop <= 0)
            {
                if (ActionRow().MinHeight() != 0) ActionRow().MinHeight(0);
                return;
            }
            double now = AddressCard().TransformToVisual(*this).TransformPoint({ 0, 0 }).Y;
            double wanted = std::max(0.0, ActionRow().ActualHeight() + cardTop - now);
            if (std::abs(now - cardTop) > 0.5 && std::abs(ActionRow().MinHeight() - wanted) > 0.5) ActionRow().MinHeight(wanted);
        }

    private:
        void SetupFields();
        void SetupToolbar();
        void SetupAttachments();
        void PaintEditor();
        fire_and_forget InitEditorAsync();

        void StartReply(int64_t messageId, bool all);
        void StartForward(int64_t messageId);
        void StartDraft(::Kabelpost::Core::Store::DraftRecord const& draft);
        void StartServerDraft(int64_t messageId);
        void SelectAccount(int64_t accountId);
        int64_t AccountId();
        void SetRecipients(std::wstring const& to, std::wstring const& cc, std::wstring const& bcc);

        /// The editor's text: set once it is ready, read as HTML.
        void SetEditorHtml(std::wstring const& html);
        void AppendEditorHtml(std::wstring const& html);
        Windows::Foundation::IAsyncOperation<hstring> EditorHtmlAsync();
        fire_and_forget Exec(std::wstring script);
        void OnEditorMessage(std::wstring const& message);

        /// Something changed: saved a moment after the typing stops.
        void MarkDirty();
        fire_and_forget SaveAsync(bool send);
        fire_and_forget DiscardAsync();
        fire_and_forget CloseAsync();
        ::Kabelpost::Core::Drafts::Content Gather(std::wstring const& html);

        void OnDraftSaved(::Kabelpost::Core::Json::Value const& message);
        void OnQueued(::Kabelpost::Core::Json::Value const& message);
        void OnResult(::Kabelpost::Core::Json::Value const& message);
        void ShowError(std::wstring const& text);

        /// Attachments are copied into the draft's own folder, so the draft
        /// keeps them whatever happens to the originals.
        std::wstring AttachmentFolder();
        void AddFile(std::wstring const& path);
        void AddFileBytes(std::wstring const& name, std::string const& bytes);
        void BuildAttachmentChips();
        fire_and_forget PickFilesAsync();
        fire_and_forget OnDropAsync(Microsoft::UI::Xaml::DragEventArgs args);

        /// Completing the address being typed, from the contacts.
        void Suggest(Microsoft::UI::Xaml::Controls::AutoSuggestBox const& box);
        void Choose(Microsoft::UI::Xaml::Controls::AutoSuggestBox const& box, std::wstring const& chosen);
        void ShowCcBcc(bool show);
        /// Sent, discarded or closed: no more saving, nothing more heard.
        void Finish();

        /// The assistant in the toolbar (DESIGN.md section 11).
        void SetupAssistant();
        fire_and_forget Rewrite(int how);
        fire_and_forget WriteFor(std::wstring description);
        std::wstring m_aiLast;

        std::vector<::Kabelpost::Core::Store::AccountRecord> m_accounts;
        /// What From offers: each account, and each of its forwarded
        /// addresses (DESIGN.md section 5).
        struct Sender
        {
            int64_t AccountId{ 0 };
            std::wstring Identity;
        };
        std::vector<Sender> m_senders;
        void SelectSender(int64_t accountId, std::wstring const& identity);
        std::wstring IdentityAddress();
        /// Every address of the user's, for leaving them out of Reply all.
        std::vector<std::wstring> OwnAddresses();
        int64_t m_draftId{ 0 };
        std::string m_messageId;
        /// Text the window starts with: a reply the assistant wrote, a report.
        std::wstring m_prefill;
        std::string m_inReplyTo;
        std::string m_references;
        int64_t m_answers{ 0 };
        std::vector<::Kabelpost::Core::Drafts::Attachment> m_attachments;
        std::wstring m_attachmentFolder;

        bool m_editorReady{ false };
        std::optional<std::wstring> m_pendingHtml;
        bool m_filling{ true };
        bool m_dirty{ false };
        bool m_sending{ false };
        bool m_closing{ false };
        bool m_closeNow{ false };

        /// Each save and send is answered by the host under its request.
        std::wstring m_requestPrefix;
        int m_requests{ 0 };
        std::wstring m_lastRequest;

        Microsoft::UI::Dispatching::DispatcherQueueTimer m_saveTimer{ nullptr };
        int m_savedToken{};
        int m_queuedToken{};
        int m_resultToken{};
        bool m_finished{ false };
        /// Opened from the server's Drafts, unchanged so far.
        bool m_serverCopy{ false };
        /// A save is on its way with no draft yet: the next waits for its id,
        /// and Send for it to be saved.
        bool m_awaitingId{ false };
        bool m_sendWhenSaved{ false };
        /// The caret goes into it as it opens (ComposeStart::Focus).
        bool m_takeFocus{ true };
        HWND m_owner{};
    };
}

namespace winrt::Kabelpost::factory_implementation
{
    struct ComposePanel : ComposePanelT<ComposePanel, implementation::ComposePanel>
    {
    };
}
