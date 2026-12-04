#include "pch.h"
#include "Controls/RoundedClip.h"
#include "Controls/WebEnvironment.h"
#include "ComposePanel.xaml.h"
#if __has_include("ComposePanel.g.cpp")
#include "ComposePanel.g.cpp"
#endif
#include "Mime/Compose.h"
#include "Ai/Engine.h"
#include "Ai/Features.h"
#include "Render/ReadingHtml.h"
#include "Strings.h"
#include "Suggestions.h"
#include "Trace.h"

#include <ShObjIdl_core.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.Web.WebView2.Core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>

using namespace winrt;
using namespace Microsoft::UI;
using namespace Microsoft::UI::Windowing;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace Core = ::Kabelpost::Core;
namespace Drafts = ::Kabelpost::Core::Drafts;
namespace Mime = ::Kabelpost::Core::Mime;
using ::Kabelpost::Services;
namespace Strings = ::Kabelpost::Strings;

namespace winrt::Kabelpost::implementation
{
    namespace
    {
        using Kind = Services::ComposeStart::Kind;

        /// The page the text is written on. Scripts run here - it is the
        /// editor - but only its own, by nonce: nothing the quoted mail
        /// brings can, and nothing in it loads from the network.
        std::wstring EditorPage(bool dark)
        {
            static constexpr wchar_t Digits[] = L"0123456789abcdef";
            std::wstring nonce;
            for (int i = 0; i < 24; ++i) nonce.push_back(Digits[rand() % 16]);
            return LR"(<!doctype html><html)" + std::wstring(dark ? L" class=\"dark\"" : L"") + LR"(><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'; script-src 'nonce-)" +
                   nonce + LR"('">
<style>
html{color-scheme:light}
body{margin:0;font:14px/1.5 'Segoe UI Variable Text','Segoe UI',sans-serif;color:#1b1b1b;background:#fff}
#e{min-height:100vh;padding:14px 18px;box-sizing:border-box;outline:none;overflow-wrap:anywhere}
#e img{max-width:100%;height:auto}
#e p{margin:0}
blockquote{margin:0 0 0 .8ex;padding-left:1ex;border-left:2px solid #ccc;color:#555}
a{color:#005fb8}
:root.dark{color-scheme:dark}
:root.dark body{color:#fff;background:#2b2b2b}
:root.dark a{color:#60cdff}
:root.dark blockquote{border-left-color:#5d5d5d;color:#c8c8c8}
:root.dark .kp-quote{background:#fff;color:#1b1b1b;border-radius:6px;padding:10px 14px;margin-top:4px}
:root.dark .kp-quote a{color:#005fb8}
:root.dark .kp-quote blockquote{border-left-color:#ccc;color:#555}
:root.dark ::-webkit-scrollbar-thumb{background-color:rgba(255,255,255,.4)}
:root.dark ::-webkit-scrollbar-thumb:hover,:root.dark ::-webkit-scrollbar-thumb:active{background-color:rgba(255,255,255,.55)}
</style></head><body><div id="e" contenteditable="true" spellcheck="true"></div>
<script nonce=")" + nonce + LR"(">
const e = document.getElementById('e');
const post = m => window.chrome.webview.postMessage(m);
document.execCommand('defaultParagraphSeparator', false, 'p');
e.addEventListener('input', () => post('changed'));
document.addEventListener('keydown', ev => {
  if (ev.ctrlKey && ev.key === 'Enter') { ev.preventDefault(); post('send'); }
});
function sendFile(file) {
  const r = new FileReader();
  r.onload = () => post(JSON.stringify({ file: file.name, data: r.result }));
  r.readAsDataURL(file);
}
e.addEventListener('paste', ev => {
  const items = [...((ev.clipboardData || {}).items || [])];
  const image = items.find(i => i.kind === 'file' && i.type.startsWith('image/'));
  if (!image) return;
  ev.preventDefault();
  const r = new FileReader();
  r.onload = () => { document.execCommand('insertImage', false, r.result); post('changed'); };
  r.readAsDataURL(image.getAsFile());
});
document.addEventListener('dragover', ev => {
  if ([...ev.dataTransfer.types].includes('Files')) { ev.preventDefault(); ev.dataTransfer.dropEffect = 'copy'; }
});
document.addEventListener('drop', ev => {
  if (![...ev.dataTransfer.types].includes('Files')) return;
  ev.preventDefault();
  [...ev.dataTransfer.files].forEach(sendFile);
});
// What formatting is on where the caret or selection is, for the toolbar.
let last = '';
function state() {
  const s = getSelection();
  let n = s.anchorNode;
  if (!n || !e.contains(n)) return;
  if (n.nodeType === 3) n = n.parentNode;
  const inside = tag => { for (let x = n; x && x !== e; x = x.parentNode) if (x.nodeName === tag) return true; return false; };
  const now = JSON.stringify({ state: {
    bold: document.queryCommandState('bold'),
    italic: document.queryCommandState('italic'),
    underline: document.queryCommandState('underline'),
    bullets: document.queryCommandState('insertUnorderedList'),
    numbers: document.queryCommandState('insertOrderedList'),
    quote: inside('BLOCKQUOTE') } });
  if (now !== last) { last = now; post(now); }
}
document.addEventListener('selectionchange', state);
window.kp = {
  html: () => e.innerHTML,
  fill: h => { e.innerHTML = h; },
  set: h => {
    e.innerHTML = h;
    e.focus();
    const range = document.createRange();
    range.setStart(e, 0);
    range.collapse(true);
    const s = getSelection(); s.removeAllRanges(); s.addRange(range);
  },
  cmd: (c, v) => { e.focus(); document.execCommand(c, false, v); post('changed'); last = ''; state(); },
  quote: () => { e.focus(); document.execCommand('formatBlock', false, 'blockquote'); post('changed'); last = ''; state(); },
  link: url => {
    e.focus();
    if (getSelection().isCollapsed) document.execCommand('insertHTML', false, '<a href="' + url.replace(/"/g, '&quot;') + '">' + url.replace(/</g, '&lt;') + '</a>');
    else document.execCommand('createLink', false, url);
    post('changed');
  },
  focus: () => e.focus(),
  selection: () => getSelection().toString(),
  replaceSelection: h => { e.focus(); document.execCommand('insertHTML', false, h); post('changed'); },
  own: () => {
    const q = e.querySelector('.kp-quote');
    if (!q) return e.innerText;
    let t = '';
    for (const n of e.childNodes) { if (n === q) break; t += (n.innerText ?? n.textContent) + '\n'; }
    return t;
  },
  setOwn: h => {
    const q = e.querySelector('.kp-quote');
    if (!q) { e.innerHTML = h; post('changed'); return; }
    while (e.firstChild && e.firstChild !== q) e.removeChild(e.firstChild);
    q.insertAdjacentHTML('beforebegin', h + '<p><br></p>');
    post('changed');
  },
  insert: h => { e.focus(); document.execCommand('insertHTML', false, h); post('changed'); },
  theme: dark => document.documentElement.classList.toggle('dark', dark)
};
post('ready');
</script></body></html>)";
        }

        std::wstring Trim(std::wstring_view text)
        {
            auto start = text.find_first_not_of(L" \t\r\n");
            if (start == std::wstring_view::npos) return {};
            auto end = text.find_last_not_of(L" \t\r\n");
            return std::wstring(text.substr(start, end - start + 1));
        }

        /// A JavaScript string literal: JSON's is one.
        std::wstring Literal(std::wstring const& text)
        {
            return Core::Json::Write(Core::Json::Value(text));
        }

        /// The text box inside an AutoSuggestBox, to put the caret at the end
        /// after an address is completed.
        TextBox FindTextBox(DependencyObject const& root)
        {
            int count = Media::VisualTreeHelper::GetChildrenCount(root);
            for (int i = 0; i < count; ++i)
            {
                auto child = Media::VisualTreeHelper::GetChild(root, i);
                if (auto box = child.try_as<TextBox>()) return box;
                if (auto found = FindTextBox(child)) return found;
            }
            return nullptr;
        }

        /// A file name Windows accepts, from whatever the mail called it.
        std::wstring SafeFileName(std::wstring name)
        {
            for (auto& c : name)
                if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) c = L'_';
            while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
            if (name.empty()) name = L"attachment";
            return name;
        }

        Mime::Message Original(int64_t messageId, Core::Store::MessageRecord& record)
        {
            auto store = Services::Get().Store();
            std::optional<std::string> raw;
            if (store)
            {
                if (auto m = store->Message(messageId)) record = *m;
                raw = store->Body(messageId);
            }
            if (raw) return Mime::Parse(*raw);
            // Not fetched yet: what the list knows, the preview as its text.
            std::string headers = "From: " + Core::Json::ToUtf8(record.FromName.empty() ? record.FromAddress
                                                                                        : record.FromName + L" <" + record.FromAddress + L">") +
                                  "\r\nSubject: " + Core::Json::ToUtf8(record.Subject) +
                                  "\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n" + Core::Json::ToUtf8(record.Preview);
            return Mime::Parse(headers);
        }
    }

    ComposePanel::ComposePanel()
    {
        InitializeComponent();

        static constexpr wchar_t Digits[] = L"0123456789abcdef";
        m_requestPrefix = L"c";
        for (int i = 0; i < 12; ++i) m_requestPrefix.push_back(Digits[rand() % 16]);

        SetupFields();
        SetupToolbar();
        PaintEditor();
        // Inside the frame's 1-pixel border, whose radius is 8.
        ::Kabelpost::Clip::Rounded(Editor(), 7);
        // The text follows the window's theme, as the rest of the panel does.
        ActualThemeChanged([this](auto&&, auto&&) { PaintEditor(); });
        Loaded([this](auto&&, auto&&) { PaintEditor(); });
        SetupAttachments();
        SetupAssistant();
        InitEditorAsync();

        m_saveTimer = Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        m_saveTimer.Interval(std::chrono::seconds(2));
        m_saveTimer.IsRepeating(false);
        m_saveTimer.Tick([this](auto&&, auto&&) { if (m_dirty && !m_sending) SaveAsync(false); });

        auto& services = Services::Get();
        m_savedToken = services.DraftSaved.Add([this](Core::Json::Value const& m) { OnDraftSaved(m); });
        m_queuedToken = services.OutgoingQueued.Add([this](Core::Json::Value const& m) { OnQueued(m); });
        m_resultToken = services.OutgoingResult.Add([this](Core::Json::Value const& m) { OnResult(m); });

        // Closing keeps what was written as a draft - or, if nothing was,
        // leaves nothing behind.
        CloseButton().Click([this](auto&&, auto&&) { CloseAsync(); });

        // A narrow pane: "Draft saved" goes first, then Attach and Discard
        // keep only their icons (their names stay as tooltips).
        ActionRow().SizeChanged([this](auto&&, SizeChangedEventArgs const& e)
        {
            double width = e.NewSize().Width;
            auto show = [](FrameworkElement const& element, bool on)
            {
                auto v = on ? Visibility::Visible : Visibility::Collapsed;
                if (element.Visibility() != v) element.Visibility(v);
            };
            show(SaveState(), width >= 480);
            show(AttachLabel(), width >= 380);
            show(DiscardLabel(), width >= 380);
        });

        // Ctrl+Enter sends, from any field; the editor says so itself.
        Microsoft::UI::Xaml::Input::KeyboardAccelerator send;
        send.Key(Windows::System::VirtualKey::Enter);
        send.Modifiers(Windows::System::VirtualKeyModifiers::Control);
        send.Invoked([this](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
        {
            e.Handled(true);
            SaveAsync(true);
        });
        Root().KeyboardAccelerators().Append(send);
    }

    void ComposePanel::Finish()
    {
        if (m_finished) return;
        m_finished = true;
        m_closeNow = true;
        m_saveTimer.Stop();
        auto& s = Services::Get();
        s.DraftSaved.Remove(m_savedToken);
        s.OutgoingQueued.Remove(m_queuedToken);
        s.OutgoingResult.Remove(m_resultToken);
        // Let go of the window's handler: it holds this panel.
        if (auto done = std::exchange(Done, nullptr)) done();
    }

    void ComposePanel::SetupFields()
    {
        if (auto store = Services::Get().Store())
        {
            try
            {
                m_accounts = store->Accounts();
            }
            catch (Core::Store::StoreError const&)
            {
            }
        }
        std::vector<Core::Store::IdentityRecord> identities;
        if (auto store = Services::Get().Store())
        {
            try
            {
                identities = store->Identities();
            }
            catch (Core::Store::StoreError const&)
            {
            }
        }
        for (auto const& a : m_accounts)
        {
            FromBox().Items().Append(box_value(hstring{ a.DisplayName.empty() ? a.Address : a.DisplayName + L" <" + a.Address + L">" }));
            m_senders.push_back({ a.Id, L"" });
            for (auto const& i : identities)
            {
                if (i.AccountId != a.Id) continue;
                // Through the account, the account's address is what shows.
                auto label = i.SendRoute == "relay" ? i.Address : Strings::Format(L"FromVia", { i.Address, a.Address });
                FromBox().Items().Append(box_value(hstring{ label }));
                m_senders.push_back({ a.Id, i.Address });
            }
        }
        if (!m_senders.empty()) FromBox().SelectedIndex(0);
        FromBox().SelectionChanged([this](auto&&, auto&&) { MarkDirty(); });

        for (auto const& box : { ToBox(), CcBox(), BccBox() })
        {
            box.TextChanged([this](AutoSuggestBox const& sender, AutoSuggestBoxTextChangedEventArgs const& args)
            {
                if (args.Reason() != AutoSuggestionBoxTextChangeReason::UserInput) return;
                Suggest(sender);
                MarkDirty();
            });
            box.QuerySubmitted([this](AutoSuggestBox const& sender, AutoSuggestBoxQuerySubmittedEventArgs const& args)
            {
                if (auto chosen = args.ChosenSuggestion())
                    Choose(sender, std::wstring(unbox_value_or<hstring>(chosen, L"")));
            });
        }
        SubjectBox().TextChanged([this](auto&&, auto&&) { MarkDirty(); });
        CcBccButton().Click([this](auto&&, auto&&)
        {
            ShowCcBcc(true);
            CcBox().Focus(FocusState::Programmatic);
        });

        SendButton().Click([this](auto&&, auto&&) { SaveAsync(true); });
        DiscardButton().Click([this](auto&&, auto&&) { DiscardAsync(); });
    }

    void ComposePanel::SetupToolbar()
    {
        // A press does it; the editor then says what is on, and the buttons
        // show that - not the press itself.
        auto command = [this](Primitives::ButtonBase const& button, std::wstring script)
        {
            button.Click([this, script](auto&&, auto&&) { Exec(script); });
        };
        command(BoldButton(), L"kp.cmd('bold')");
        command(ItalicButton(), L"kp.cmd('italic')");
        command(UnderlineButton(), L"kp.cmd('underline')");
        command(BulletsButton(), L"kp.cmd('insertUnorderedList')");
        command(NumbersButton(), L"kp.cmd('insertOrderedList')");
        command(QuoteButton(), L"kp.quote()");
        command(ClearButton(), L"kp.cmd('removeFormat')");

        auto insertLink = [this]
        {
            auto url = Trim(LinkAddress().Text());
            LinkFlyout().Hide();
            if (url.empty()) return;
            // Only links a reader's mail client will open as such.
            if (url.find(L"://") == std::wstring::npos && !url.starts_with(L"mailto:"))
                url = (url.find(L'@') != std::wstring::npos && url.find(L'/') == std::wstring::npos ? L"mailto:" : L"https://") + url;
            Exec(L"kp.link(" + Literal(url) + L")");
        };
        LinkInsert().Click([insertLink](auto&&, auto&&) { insertLink(); });
        LinkAddress().KeyDown([insertLink](auto&&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter)
            {
                e.Handled(true);
                insertLink();
            }
        });
        LinkFlyout().Opened([this](auto&&, auto&&)
        {
            LinkAddress().Text(L"");
            LinkAddress().Focus(FocusState::Programmatic);
        });
    }

    void ComposePanel::SetupAttachments()
    {
        AttachButton().Click([this](auto&&, auto&&) { PickFilesAsync(); });

        // Files dropped anywhere on the window; the editor hands its own
        // drops over itself (OnEditorMessage).
        Root().DragOver([](auto&&, DragEventArgs const& e)
        {
            if (e.DataView().Contains(Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
                e.AcceptedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
        });
        Root().Drop([this](auto&&, DragEventArgs const& e) { OnDropAsync(e); });
    }

    fire_and_forget ComposePanel::OnDropAsync(DragEventArgs args)
    {
        auto strong = get_strong();
        auto view = args.DataView();
        if (!view.Contains(Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems())) co_return;
        auto deferral = args.GetDeferral();
        auto items = co_await view.GetStorageItemsAsync();
        deferral.Complete();
        for (auto const& item : items)
            if (auto file = item.try_as<Windows::Storage::StorageFile>())
                AddFile(std::wstring(file.Path()));
    }

    void ComposePanel::PaintEditor()
    {
        // Light: white, as the mail will look to most who get it. Dark: the
        // card colour, with the mail quoted kept on white - it brings its own
        // colours, made for white. The frame and WebView2's own background
        // match the page, so nothing shows white while it loads.
        bool dark = ActualTheme() == ElementTheme::Dark;
        Windows::UI::Color colour = dark ? Windows::UI::Color{ 255, 0x2b, 0x2b, 0x2b } : Windows::UI::Color{ 255, 255, 255, 255 };
        EditorFrame().Background(Media::SolidColorBrush(colour));
        Editor().DefaultBackgroundColor(colour);
        if (m_editorReady) Exec(std::wstring(L"kp.theme(") + (dark ? L"true" : L"false") + L")");
    }

    fire_and_forget ComposePanel::InitEditorAsync()
    {
        auto strong = get_strong();
        try
        {
            co_await ::Kabelpost::Web::Start(Editor());
        }
        catch (hresult_error const& e)
        {
            ::Kabelpost::Trace::Log(L"compose: WebView2 unavailable: " + std::wstring(e.message()));
            co_return;
        }

        auto core = Editor().CoreWebView2();
        auto settings = core.Settings();
        settings.IsScriptEnabled(true); // the editor's own, by nonce
        settings.IsWebMessageEnabled(true);
        settings.AreHostObjectsAllowed(false);
        settings.AreDevToolsEnabled(false);
        settings.IsStatusBarEnabled(false);
        settings.IsGeneralAutofillEnabled(false);
        settings.IsPasswordAutosaveEnabled(false);
        settings.IsZoomControlEnabled(true);

        using namespace Microsoft::Web::WebView2::Core;
        // The editor's page is the only one: a link in the text is not
        // followed here.
        core.NavigationStarting([](CoreWebView2 const&, CoreWebView2NavigationStartingEventArgs const& args)
        {
            winrt::hstring const uri = args.Uri();   // not a view of the temporary: it would be freed
            std::wstring_view const text{ uri };
            if (text.starts_with(L"data:") || text == L"about:blank") return;
            args.Cancel(true);
        });
        core.NewWindowRequested([](CoreWebView2 const&, CoreWebView2NewWindowRequestedEventArgs const& args)
        {
            args.Handled(true);
        });
        core.WebMessageReceived([this](CoreWebView2 const&, CoreWebView2WebMessageReceivedEventArgs const& args)
        {
            try
            {
                OnEditorMessage(std::wstring(args.TryGetWebMessageAsString()));
            }
            catch (hresult_error const&)
            {
            }
        });
        Editor().NavigateToString(EditorPage(ActualTheme() == ElementTheme::Dark));
    }

    void ComposePanel::OnEditorMessage(std::wstring const& message)
    {
        if (message == L"ready")
        {
            if (!m_editorReady) ::Kabelpost::Trace::Log(L"compose: editor ready");
            m_editorReady = true;
            PaintEditor();
            if (m_pendingHtml)
                Exec((m_takeFocus ? L"kp.set(" : L"kp.fill(") + Literal(*std::exchange(m_pendingHtml, std::nullopt)) + L")");
            return;
        }
        if (message == L"changed")
        {
            MarkDirty();
            return;
        }
        if (message == L"send")
        {
            SaveAsync(true);
            return;
        }
        auto parsed = Core::Json::Parse(message);
        if (!parsed) return;
        // What is on where the caret or selection is: those buttons pressed.
        if (auto state = parsed->Find(L"state"))
        {
            auto on = [&](wchar_t const* name)
            {
                auto v = state->Find(name);
                return v && v->AsBool().value_or(false);
            };
            BoldButton().IsChecked(on(L"bold"));
            ItalicButton().IsChecked(on(L"italic"));
            UnderlineButton().IsChecked(on(L"underline"));
            BulletsButton().IsChecked(on(L"bullets"));
            NumbersButton().IsChecked(on(L"numbers"));
            QuoteButton().IsChecked(on(L"quote"));
            return;
        }
        // A file dropped on the text: {file, data: "data:...;base64,..."}.
        auto file = parsed->Find(L"file");
        auto data = parsed->Find(L"data");
        if (!file || !data) return;
        auto uri = data->AsString().value_or(L"");
        auto comma = uri.find(L',');
        if (comma == std::wstring::npos) return;
        AddFileBytes(file->AsString().value_or(L""), Mime::DecodeBase64(Core::Json::ToUtf8(uri.substr(comma + 1))));
    }

    void ComposePanel::SetEditorHtml(std::wstring const& html)
    {
        if (m_editorReady) Exec((m_takeFocus ? L"kp.set(" : L"kp.fill(") + Literal(html) + L")");
        else m_pendingHtml = html;
    }

    void ComposePanel::AppendEditorHtml(std::wstring const& html)
    {
        // Before the editor is ready, the text waiting for it grows.
        if (!m_editorReady) m_pendingHtml = m_pendingHtml.value_or(L"") + html;
        else Exec(L"kp.set(kp.html() + " + Literal(html) + L")");
    }

    fire_and_forget ComposePanel::Exec(std::wstring script)
    {
        auto strong = get_strong();
        if (!m_editorReady) co_return;
        try
        {
            co_await Editor().ExecuteScriptAsync(script);
        }
        catch (hresult_error const& e)
        {
            ::Kabelpost::Trace::Log(L"compose: script failed: " + std::wstring(e.message()));
        }
    }

    Windows::Foundation::IAsyncOperation<hstring> ComposePanel::EditorHtmlAsync()
    {
        auto strong = get_strong();
        if (!m_editorReady) co_return hstring{ m_pendingHtml.value_or(L"") };
        auto result = co_await Editor().ExecuteScriptAsync(L"kp.html()");
        auto parsed = Core::Json::Parse(result);
        co_return hstring{ parsed ? parsed->AsString().value_or(L"") : L"" };
    }

    // ------------------------------------------------------------ starting

    void ComposePanel::Start(Services::ComposeStart const& start)
    {
        m_filling = true;
        m_prefill = start.Prefill;
        m_takeFocus = start.Focus;
        try
        {
            switch (start.What)
            {
            case Kind::New:
                SelectSender(start.AccountId, start.IdentityAddress);
                if (!start.PrefillTo.empty() || !start.PrefillCc.empty() || !start.PrefillBcc.empty())
                    SetRecipients(start.PrefillTo, start.PrefillCc, start.PrefillBcc);
                if (!start.PrefillSubject.empty()) SubjectBox().Text(start.PrefillSubject);
                SetEditorHtml(start.Prefill.empty() ? L"<p><br></p>" : start.Prefill);
                break;
            case Kind::Reply:
            case Kind::ReplyAll:
                StartReply(start.MessageId, start.What == Kind::ReplyAll);
                break;
            case Kind::Forward:
                StartForward(start.MessageId);
                break;
            case Kind::Draft:
                if (auto store = Services::Get().Store())
                    if (auto draft = store->Draft(start.DraftId))
                        StartDraft(*draft);
                break;
            case Kind::ServerDraft:
                StartServerDraft(start.MessageId);
                break;
            }
        }
        catch (Core::Store::StoreError const& e)
        {
            ShowError(e.Message);
        }
        if (!start.Error.empty()) ShowError(start.Error);
        m_filling = false;

        // A reply or forward is a draft from the start: in Drafts at once,
        // as in Outlook - the text waiting for the editor is what is saved.
        if (start.What == Kind::Reply || start.What == Kind::ReplyAll || start.What == Kind::Forward) SaveAsync(false);

        // Where the writing starts: who to, for a new message or a forward;
        // the text, for a reply - or nowhere, for a draft chosen in the list.
        if (!m_takeFocus) return;
        if (start.What == Kind::New || start.What == Kind::Forward)
            ToBox().Loaded([this](auto&&, auto&&) { ToBox().Focus(FocusState::Programmatic); });
        else
            Editor().Loaded([this](auto&&, auto&&) { Editor().Focus(FocusState::Programmatic); });
    }

    void ComposePanel::SelectAccount(int64_t accountId)
    {
        SelectSender(accountId, L"");
    }

    void ComposePanel::SelectSender(int64_t accountId, std::wstring const& identity)
    {
        for (size_t i = 0; i < m_senders.size(); ++i)
            if (m_senders[i].AccountId == accountId && _wcsicmp(m_senders[i].Identity.c_str(), identity.c_str()) == 0)
                FromBox().SelectedIndex(static_cast<int32_t>(i));
    }

    int64_t ComposePanel::AccountId()
    {
        int index = FromBox().SelectedIndex();
        return index >= 0 && index < static_cast<int>(m_senders.size()) ? m_senders[index].AccountId : 0;
    }

    std::wstring ComposePanel::IdentityAddress()
    {
        int index = FromBox().SelectedIndex();
        return index >= 0 && index < static_cast<int>(m_senders.size()) ? m_senders[index].Identity : L"";
    }

    std::vector<std::wstring> ComposePanel::OwnAddresses()
    {
        std::vector<std::wstring> own;
        for (auto const& a : m_accounts) own.push_back(a.Address);
        for (auto const& sender : m_senders)
            if (!sender.Identity.empty()) own.push_back(sender.Identity);
        return own;
    }

    void ComposePanel::SetRecipients(std::wstring const& to, std::wstring const& cc, std::wstring const& bcc)
    {
        ToBox().Text(to);
        CcBox().Text(cc);
        BccBox().Text(bcc);
        ShowCcBcc(!cc.empty() || !bcc.empty());
    }

    void ComposePanel::StartReply(int64_t messageId, bool all)
    {
        Core::Store::MessageRecord record;
        auto original = Original(messageId, record);
        auto store = Services::Get().Store();
        if (store)
            if (auto folder = store->Folder(record.FolderId)) SelectAccount(folder->AccountId);

        // A reply comes from the address the mail came to.
        if (store)
            if (auto identity = store->IdentityOf(messageId)) SelectSender(identity->AccountId, identity->Address);
        auto recipients = Mime::ReplyRecipients(original, OwnAddresses(), all);
        SetRecipients(Mime::DisplayAddresses(recipients.To), Mime::DisplayAddresses(recipients.Cc), L"");
        SubjectBox().Text(Mime::ReplySubject(original.Subject()));

        if (auto id = original.MessageId(); !id.empty()) m_inReplyTo = "<" + id + ">";
        m_references = Mime::ReplyReferences(original);
        m_answers = messageId;

        auto from = original.From();
        std::wstring who = from.empty() ? L"" : from[0].Name.empty() ? from[0].Address : from[0].Name;
        long long date = original.Date().value_or(record.Date ? record.Date : record.Received);
        auto header = Strings::Format(L"QuoteHeader", { Strings::LongDateTime(date), who });
        SetEditorHtml(m_prefill.empty() ? L"<p><br></p><p><br></p>" : m_prefill + L"<p><br></p>");
        AppendEditorHtml(L"<div class=\"kp-quote\"><p>" + Core::Render::Escape(header) + L"</p><blockquote type=\"cite\">" +
                         Mime::QuotableHtml(original) + L"</blockquote></div>");
    }

    void ComposePanel::StartForward(int64_t messageId)
    {
        Core::Store::MessageRecord record;
        auto original = Original(messageId, record);
        if (auto store = Services::Get().Store())
            if (auto folder = store->Folder(record.FolderId)) SelectAccount(folder->AccountId);

        SubjectBox().Text(Mime::ForwardSubject(original.Subject()));
        m_references = Mime::ReplyReferences(original);

        auto line = [](wchar_t const* key, std::wstring const& value)
        {
            return value.empty() ? std::wstring() : L"<b>" + Strings::Get(key) + L":</b> " + Core::Render::Escape(value) + L"<br>";
        };
        long long date = original.Date().value_or(record.Date ? record.Date : record.Received);
        std::wstring header = L"<p>---------- " + Core::Render::Escape(Strings::Get(L"ForwardHeader")) + L" ----------<br>" +
                              line(L"WordFrom", Mime::DisplayAddresses(original.From())) +
                              line(L"WordDate", Strings::LongDateTime(date)) +
                              line(L"WordSubject", original.Subject()) +
                              line(L"WordTo", Mime::DisplayAddresses(original.To())) +
                              line(L"WordCc", Mime::DisplayAddresses(original.Cc())) + L"</p>";
        SetEditorHtml(L"<p><br></p><p><br></p><div class=\"kp-quote\">" + header + Mime::QuotableHtml(original) + L"</div>");

        // The original's attachments go along.
        for (auto const* part : original.Attachments())
            AddFileBytes(part->FileName(), part->Decoded());
    }

    void ComposePanel::StartDraft(Core::Store::DraftRecord const& draft)
    {
        m_draftId = draft.Id;
        m_messageId = draft.MessageId;
        auto content = Drafts::Content::FromText(draft.Content);
        SelectSender(draft.AccountId, content.Identity);
        SetRecipients(content.To, content.Cc, content.Bcc);
        SubjectBox().Text(content.Subject);
        m_inReplyTo = content.InReplyTo;
        m_references = content.References;
        m_answers = content.Answers;
        m_attachments = content.Attachments;
        if (!m_attachments.empty())
            m_attachmentFolder = m_attachments.front().Path.substr(0, m_attachments.front().Path.find_last_of(L'\\'));
        BuildAttachmentChips();
        SetEditorHtml(content.Html.empty() ? L"<p><br></p>" : content.Html);
    }

    void ComposePanel::StartServerDraft(int64_t messageId)
    {
        Core::Store::MessageRecord record;
        auto original = Original(messageId, record);
        auto store = Services::Get().Store();

        // Written here and still being worked on: the local draft is newer.
        auto id = original.MessageId();
        if (store && !id.empty())
        {
            if (auto local = store->DraftWithMessageId("<" + id + ">"); local && !local->Sending)
            {
                StartDraft(*local);
                return;
            }
        }

        if (store)
            if (auto folder = store->Folder(record.FolderId)) SelectAccount(folder->AccountId);
        if (!id.empty()) m_messageId = "<" + id + ">";
        std::vector<Mime::Address> bcc;
        if (auto header = original.Root.Find("bcc")) bcc = Mime::ParseAddresses(*header);
        SetRecipients(Mime::DisplayAddresses(original.To()), Mime::DisplayAddresses(original.Cc()), Mime::DisplayAddresses(bcc));
        SubjectBox().Text(original.Subject());
        if (auto v = original.Root.Find("in-reply-to")) m_inReplyTo = *v;
        if (auto v = original.Root.Find("references")) m_references = *v;
        SetEditorHtml(Mime::QuotableHtml(original));
        for (auto const* part : original.Attachments())
            AddFileBytes(part->FileName(), part->Decoded());
        // As the server has it: kept here, and up there again, only once
        // something in it changes - looking through Drafts changes nothing.
        m_serverCopy = true;
    }

    // ------------------------------------------------------------ saving

    void ComposePanel::MarkDirty()
    {
        if (m_filling || m_closeNow) return;
        m_dirty = true;
        SaveState().Text(L"");
        m_saveTimer.Stop();
        m_saveTimer.Start();
    }

    Drafts::Content ComposePanel::Gather(std::wstring const& html)
    {
        Drafts::Content c;
        c.To = Trim(ToBox().Text());
        c.Cc = Trim(CcBox().Text());
        c.Bcc = Trim(BccBox().Text());
        // A trailing separator left by completion is no address.
        for (auto* field : { &c.To, &c.Cc, &c.Bcc })
            while (!field->empty() && (field->back() == L',' || field->back() == L';' || field->back() == L' ')) field->pop_back();
        c.Subject = std::wstring(SubjectBox().Text());
        c.Html = html;
        c.InReplyTo = m_inReplyTo;
        c.References = m_references;
        c.Answers = m_answers;
        c.Attachments = m_attachments;
        c.Identity = IdentityAddress();
        return c;
    }

    fire_and_forget ComposePanel::SaveAsync(bool send)
    {
        auto strong = get_strong();
        if (m_closeNow || (send && m_sending)) co_return;
        // The first save not answered yet: another now would make a second
        // draft. Sent once it is; saved again a moment later.
        if (m_awaitingId)
        {
            if (send) m_sendWhenSaved = true;
            else
            {
                m_dirty = true;
                m_saveTimer.Stop();
                m_saveTimer.Start();
            }
            co_return;
        }
        if (send)
        {
            m_sending = true;
            SendButton().IsEnabled(false);
            ErrorBar().IsOpen(false);
        }
        m_saveTimer.Stop();

        auto html = co_await EditorHtmlAsync();
        auto content = Gather(std::wstring(html));
        m_dirty = false;
        m_lastRequest = m_requestPrefix + L"-" + std::to_wstring(++m_requests);
        if (!m_draftId) m_awaitingId = true;
        if (auto& save = Services::Get().SaveDraft)
            save(m_lastRequest, m_draftId, AccountId(), content.ToJson(), m_messageId, send);
    }

    fire_and_forget ComposePanel::DiscardAsync()
    {
        auto strong = get_strong();
        m_saveTimer.Stop();
        if (m_draftId)
        {
            if (auto& discard = Services::Get().DiscardDraft) discard(m_draftId);
        }
        else
        {
            Drafts::Content content;
            content.Attachments = m_attachments;
            Drafts::RemoveFiles(content);
        }
        Finish();
        co_return;
    }

    fire_and_forget ComposePanel::CloseAsync()
    {
        auto strong = get_strong();
        if (m_closing) co_return;
        m_closing = true;
        m_saveTimer.Stop();

        if (!m_sending)
        {
            auto html = co_await EditorHtmlAsync();
            auto content = Gather(std::wstring(html));
            if (content.Empty())
            {
                // Nothing worth keeping.
                if (m_draftId)
                {
                    if (auto& discard = Services::Get().DiscardDraft) discard(m_draftId);
                }
                else
                {
                    Drafts::RemoveFiles(content);
                }
            }
            else if (!m_awaitingId && (m_dirty || (!m_draftId && !m_serverCopy)))
            {
                // The host saves it before this returns: the link waits.
                if (auto& save = Services::Get().SaveDraft)
                    save(m_requestPrefix + L"-close", m_draftId, AccountId(), content.ToJson(), m_messageId, false);
            }
        }
        Finish();
    }

    void ComposePanel::OnDraftSaved(Core::Json::Value const& message)
    {
        auto request = message.Find(L"request");
        auto text = request ? request->AsString().value_or(L"") : L"";
        if (!text.starts_with(m_requestPrefix + L"-")) return;
        auto draft = message.Find(L"draft");
        if (auto id = draft ? static_cast<int64_t>(draft->AsNumber().value_or(0)) : 0) m_draftId = id;
        if (!m_sending && !m_closeNow) SaveState().Text(Strings::Get(L"DraftSaved"));
        m_awaitingId = false;
        if (std::exchange(m_sendWhenSaved, false)) SaveAsync(true);
    }

    void ComposePanel::OnQueued(Core::Json::Value const& message)
    {
        auto request = message.Find(L"request");
        if (!request || request->AsString().value_or(L"") != m_lastRequest) return;
        // On its way: the main window offers Undo while it waits.
        Finish();
    }

    void ComposePanel::OnResult(Core::Json::Value const& message)
    {
        auto request = message.Find(L"request");
        if (!request || request->AsString().value_or(L"") != m_lastRequest) return;
        auto ok = message.Find(L"ok");
        if (ok && ok->AsBool().value_or(false)) return;
        m_awaitingId = false;
        m_sendWhenSaved = false;
        m_sending = false;
        SendButton().IsEnabled(true);
        auto error = message.Find(L"error");
        ShowError(error ? error->AsString().value_or(L"") : L"");
    }

    void ComposePanel::ShowError(std::wstring const& text)
    {
        ErrorBar().Message(text);
        ErrorBar().IsOpen(!text.empty());
    }

    // ------------------------------------------------------------ attachments

    std::wstring ComposePanel::AttachmentFolder()
    {
        if (!m_attachmentFolder.empty()) return m_attachmentFolder;
        GUID guid{};
        CoCreateGuid(&guid);
        wchar_t name[40];
        swprintf_s(name, L"%08lx%04hx%04hx", guid.Data1, guid.Data2, guid.Data3);
        auto root = Drafts::FilesRoot();
        CreateDirectoryW(root.c_str(), nullptr);
        m_attachmentFolder = root + L"\\" + name;
        CreateDirectoryW(m_attachmentFolder.c_str(), nullptr);
        return m_attachmentFolder;
    }

    void ComposePanel::AddFileBytes(std::wstring const& name, std::string const& bytes)
    {
        auto folder = AttachmentFolder();
        auto safe = SafeFileName(name);
        auto target = folder + L"\\" + safe;
        // Two files of the same name: "name (2).ext".
        for (int n = 2; GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
        {
            auto dot = safe.find_last_of(L'.');
            auto stem = dot == std::wstring::npos ? safe : safe.substr(0, dot);
            auto ext = dot == std::wstring::npos ? L"" : safe.substr(dot);
            target = folder + L"\\" + stem + L" (" + std::to_wstring(n) + L")" + ext;
        }
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            ShowError(Strings::Format(L"AttachFailed", { name }));
            return;
        }
        DWORD written = 0;
        bool ok = bytes.empty() || WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(file);
        if (!ok)
        {
            DeleteFileW(target.c_str());
            ShowError(Strings::Format(L"AttachFailed", { name }));
            return;
        }
        m_attachments.push_back({ target, target.substr(folder.size() + 1) });
        BuildAttachmentChips();
        MarkDirty();
    }

    void ComposePanel::AddFile(std::wstring const& path)
    {
        auto name = path.substr(path.find_last_of(L'\\') + 1);
        auto folder = AttachmentFolder();
        auto target = folder + L"\\" + name;
        for (int n = 2; GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
        {
            auto dot = name.find_last_of(L'.');
            auto stem = dot == std::wstring::npos ? name : name.substr(0, dot);
            auto ext = dot == std::wstring::npos ? L"" : name.substr(dot);
            target = folder + L"\\" + stem + L" (" + std::to_wstring(n) + L")" + ext;
        }
        if (!CopyFileW(path.c_str(), target.c_str(), TRUE))
        {
            ShowError(Strings::Format(L"AttachFailed", { name }));
            return;
        }
        m_attachments.push_back({ target, target.substr(folder.size() + 1) });
        BuildAttachmentChips();
        MarkDirty();
    }

    void ComposePanel::BuildAttachmentChips()
    {
        Attachments().Children().Clear();
        for (size_t i = 0; i < m_attachments.size(); ++i)
        {
            auto const& a = m_attachments[i];
            WIN32_FILE_ATTRIBUTE_DATA data{};
            uint64_t size = 0;
            if (GetFileAttributesExW(a.Path.c_str(), GetFileExInfoStandard, &data))
                size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;

            Border chip;
            chip.Background(Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorDefaultBrush")).as<Media::Brush>());
            chip.BorderBrush(Application::Current().Resources().Lookup(box_value(L"CardStrokeColorDefaultBrush")).as<Media::Brush>());
            chip.BorderThickness(ThicknessHelper::FromUniformLength(1));
            chip.CornerRadius(CornerRadiusHelper::FromUniformRadius(4));
            chip.Padding(ThicknessHelper::FromLengths(10, 2, 2, 2));

            StackPanel row;
            row.Orientation(Orientation::Horizontal);
            row.Spacing(8);
            FontIcon icon;
            icon.Glyph(L"");
            icon.FontSize(14);
            icon.VerticalAlignment(VerticalAlignment::Center);
            TextBlock name;
            name.Text(a.Name);
            name.VerticalAlignment(VerticalAlignment::Center);
            name.MaxWidth(260);
            name.TextTrimming(TextTrimming::CharacterEllipsis);
            TextBlock bytes;
            bytes.Text(Strings::Size(size));
            bytes.VerticalAlignment(VerticalAlignment::Center);
            bytes.Style(Application::Current().Resources().Lookup(box_value(L"SecondaryCaption")).as<Microsoft::UI::Xaml::Style>());

            Button remove;
            remove.Style(Application::Current().Resources().Lookup(box_value(L"SubtleButton")).as<Microsoft::UI::Xaml::Style>());
            remove.Width(28);
            remove.Height(28);
            FontIcon x;
            x.Glyph(L"");
            x.FontSize(11);
            remove.Content(x);
            auto label = Strings::Format(L"RemoveAttachment", { a.Name });
            ToolTipService::SetToolTip(remove, box_value(hstring{ label }));
            Automation::AutomationProperties::SetName(remove, hstring{ label });
            remove.Click([this, path = a.Path](auto&&, auto&&)
            {
                DeleteFileW(path.c_str());
                std::erase_if(m_attachments, [&](auto const& item) { return item.Path == path; });
                BuildAttachmentChips();
                MarkDirty();
            });

            row.Children().Append(icon);
            row.Children().Append(name);
            row.Children().Append(bytes);
            row.Children().Append(remove);
            chip.Child(row);
            Attachments().Children().Append(chip);
        }
    }

    fire_and_forget ComposePanel::PickFilesAsync()
    {
        auto strong = get_strong();
        // The shell's own dialog: it works the same packaged or not.
        com_ptr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put()))))
            co_return;
        FILEOPENDIALOGOPTIONS options{};
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
        auto title = Strings::Get(L"AttachTitle");
        dialog->SetTitle(title.c_str());
        if (FAILED(dialog->Show(m_owner))) co_return;

        com_ptr<IShellItemArray> items;
        if (FAILED(dialog->GetResults(items.put()))) co_return;
        DWORD count = 0;
        items->GetCount(&count);
        for (DWORD i = 0; i < count; ++i)
        {
            com_ptr<IShellItem> item;
            if (FAILED(items->GetItemAt(i, item.put()))) continue;
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                AddFile(path);
                CoTaskMemFree(path);
            }
        }
    }

    // ------------------------------------------------------------ addresses

    void ComposePanel::Suggest(AutoSuggestBox const& box)
    {
        std::wstring text{ box.Text() };
        auto cut = text.find_last_of(L",;");
        auto token = Trim(cut == std::wstring::npos ? text : text.substr(cut + 1));
        std::vector<std::wstring> items;
        if (!token.empty())
        {
            if (auto store = Services::Get().Store())
            {
                try
                {
                    for (auto const& c : store->Contacts(token, 8))
                        items.push_back(c.Name.empty() ? c.Address : c.Name + L" <" + c.Address + L">");
                }
                catch (Core::Store::StoreError const&)
                {
                }
            }
        }
        // The same list, changed where it differs: no animation on each key.
        ::Kabelpost::Suggestions::Set(box, items);
    }

    void ComposePanel::Choose(AutoSuggestBox const& box, std::wstring const& chosen)
    {
        std::wstring text{ box.Text() };
        auto cut = text.find_last_of(L",;");
        std::wstring prefix = cut == std::wstring::npos ? L"" : Trim(text.substr(0, cut + 1)) + L" ";
        auto value = prefix + chosen + L", ";
        box.Text(value);
        box.IsSuggestionListOpen(false);
        if (auto inner = FindTextBox(box))
            inner.Select(static_cast<int32_t>(value.size()), 0);
        MarkDirty();
    }

    void ComposePanel::ShowCcBcc(bool show)
    {
        auto visibility = show ? Visibility::Visible : Visibility::Collapsed;
        CcLabel().Visibility(visibility);
        CcBox().Visibility(visibility);
        BccLabel().Visibility(visibility);
        BccBox().Visibility(visibility);
        CcBccButton().Visibility(show ? Visibility::Collapsed : Visibility::Visible);
    }

    void ComposePanel::SetupAssistant()
    {
        if (!::Kabelpost::Ai::Enabled)
        {
            AiSeparator().Visibility(Visibility::Collapsed);
            AiButton().Visibility(Visibility::Collapsed);
            AiStatus().Visibility(Visibility::Collapsed);
            return;
        }
        using Kind = ::Kabelpost::Ai::Features::Rewrite;
        auto item = [this](wchar_t const* key, std::function<void()> action)
        {
            MenuFlyoutItem entry;
            entry.Text(Strings::Get(key));
            entry.Click([action](auto&&, auto&&) { action(); });
            AiMenu().Items().Append(entry);
        };
        item(L"AiShorter", [this] { Rewrite(static_cast<int>(Kind::Shorter)); });
        item(L"AiFriendlier", [this] { Rewrite(static_cast<int>(Kind::Friendlier)); });
        item(L"AiFormal", [this] { Rewrite(static_cast<int>(Kind::Formal)); });
        item(L"AiFix", [this] { Rewrite(static_cast<int>(Kind::Fix)); });
        item(L"AiEnglish", [this] { Rewrite(static_cast<int>(Kind::English)); });
        item(L"AiSwedish", [this] { Rewrite(static_cast<int>(Kind::Swedish)); });
        AiMenu().Items().Append(MenuFlyoutSeparator());

        // Write for me: what it should say, in a box of its own.
        MenuFlyoutItem write;
        write.Text(Strings::Get(L"AiWriteFor"));
        write.Click([this](auto&&, auto&&)
        {
            Flyout flyout;
            StackPanel panel;
            panel.Spacing(8);
            panel.Width(340);
            TextBox box;
            box.Header(box_value(Strings::Get(L"AiWriteForHeader")));
            box.AcceptsReturn(true);
            box.TextWrapping(TextWrapping::Wrap);
            box.MinHeight(80);
            Button go;
            go.Content(box_value(Strings::Get(L"AiWriteForButton")));
            go.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Microsoft::UI::Xaml::Style>());
            go.Click([this, box, flyout](auto&&, auto&&)
            {
                flyout.Hide();
                WriteFor(std::wstring(box.Text()));
            });
            panel.Children().Append(box);
            panel.Children().Append(go);
            flyout.Content(panel);
            flyout.ShowAt(AiButton());
        });
        AiMenu().Items().Append(write);
        AiMenu().Items().Append(MenuFlyoutSeparator());
        item(L"AiStopItem", [] { ::Kabelpost::Ai::Engine::Get().Cancel(); });
        item(L"AiReportLast", [this]
        {
            if (!m_aiLast.empty()) Services::Get().ReportAi(L"Compose", L"", m_aiLast);
        });
    }

    fire_and_forget ComposePanel::Rewrite(int how)
    {
        auto strong = get_strong();
        if (!m_editorReady) co_return;
        // The selection, or else the user's own text above the quote.
        auto selected = Core::Json::Parse(std::wstring(co_await Editor().ExecuteScriptAsync(L"kp.selection()")));
        std::wstring text = selected ? selected->AsString().value_or(L"") : L"";
        bool whole = text.find_first_not_of(L" \t\r\n") == std::wstring::npos;
        if (whole)
        {
            auto own = Core::Json::Parse(std::wstring(co_await Editor().ExecuteScriptAsync(L"kp.own()")));
            text = own ? own->AsString().value_or(L"") : L"";
        }
        if (text.find_first_not_of(L" \t\r\n") == std::wstring::npos)
        {
            AiStatus().Text(Strings::Get(L"AiNothingToRewrite"));
            co_return;
        }
        AiStatus().Text(Strings::Get(L"AiRewriting"));
        AiButton().IsEnabled(false);
        auto weak = get_weak();
        ::Kabelpost::Ai::Engine::Get().Run(
            ::Kabelpost::Ai::Features::RewriteText(text, static_cast<::Kabelpost::Ai::Features::Rewrite>(how)), nullptr,
            [weak, whole](bool ok, std::wstring const& result, std::wstring const& error)
            {
                auto self = weak.get();
                if (!self) return;
                self->AiButton().IsEnabled(true);
                self->AiStatus().Text(ok ? L"" : error);
                if (!ok || result.empty()) return;
                self->m_aiLast = result;
                auto html = ::Kabelpost::Ai::Features::ToHtml(result);
                self->Exec(whole ? L"kp.setOwn(" + Literal(html) + L")" : L"kp.replaceSelection(" + Literal(html) + L")");
            });
    }

    fire_and_forget ComposePanel::WriteFor(std::wstring description)
    {
        auto strong = get_strong();
        if (description.find_first_not_of(L" \t\r\n") == std::wstring::npos) co_return;
        AiStatus().Text(Strings::Get(L"AiWriting"));
        AiButton().IsEnabled(false);
        auto weak = get_weak();
        ::Kabelpost::Ai::Engine::Get().Run(
            ::Kabelpost::Ai::Features::Write(description, std::wstring(SubjectBox().Text())), nullptr,
            [weak](bool ok, std::wstring const& result, std::wstring const& error)
            {
                auto self = weak.get();
                if (!self) return;
                self->AiButton().IsEnabled(true);
                self->AiStatus().Text(ok ? L"" : error);
                if (!ok || result.empty()) return;
                self->m_aiLast = result;
                self->Exec(L"kp.insert(" + Literal(::Kabelpost::Ai::Features::ToHtml(result)) + L")");
            });
        co_return;
    }
}
