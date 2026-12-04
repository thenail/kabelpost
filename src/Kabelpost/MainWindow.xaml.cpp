#include "pch.h"
#include "Controls/RoundedClip.h"
#include "Controls/WebEnvironment.h"
#include "Controls/SenderPicture.h"
#include "MessageRow.h"
#include "Logos.h"
#include "Render/Bimi.h"
#include "Native/Net.h"
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include "Identities/Identities.h"
#include "MainWindow.xaml.h"
#include "AppIcon.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif
#include "Controls/SettingsCard.h"
#include "AddAccountPage.xaml.h"
#include "Render/ReadingHtml.h"
#include "Native/Shell.h"
#include "Native/Credentials.h"
#include "Native/BrowserSignIn.h"
#include "Providers/Providers.h"
#include "Native/MicrosoftSignIn.h"
#include "Ai/Engine.h"
#include "Ai/Features.h"
#include "Ai/ModelFiles.h"
#include "Services.h"
#include "Strings.h"
#include "Suggestions.h"
#include "Trace.h"
#include "CommandLine.h"

#include <winrt/Microsoft.Web.WebView2.Core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>

#include <winrt/Windows.System.h>

using namespace winrt;
using namespace Microsoft::UI;
using namespace Microsoft::UI::Windowing;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
namespace Core = ::Kabelpost::Core;
using ::Kabelpost::Services;
namespace Strings = ::Kabelpost::Strings;

namespace winrt::Kabelpost::implementation
{
    namespace
    {
        /// The panel lists 5 to 25 messages; these are the steps offered.
        constexpr int PanelCounts[] = { 5, 10, 15, 20, 25 };

        /// Navigation tags: what an item stands for, read back on selection.
        using ::Kabelpost::Core::Ui::IdentityTag;
        using ::Kabelpost::Core::Ui::FolderTag;
        /// The Add account page, under Settings: no item of its own.
        using ::Kabelpost::Core::Ui::AddTag;
        using ::Kabelpost::Core::Ui::FlaggedTag;

        std::wstring TagOf(NavigationViewItem const& item)
        {
            auto tag = item.Tag();
            return tag ? std::wstring(unbox_value_or<hstring>(tag, L"")) : L"";
        }

        /// The special-use folders every account has are named in the user's
        /// language; others keep the server's name.
        std::wstring FolderName(Core::FolderSummary const& folder)
        {
            if (folder.Key == L"inbox") return Strings::Get(L"FolderInbox");
            if (folder.Key == L"sent") return Strings::Get(L"FolderSent");
            if (folder.Key == L"drafts") return Strings::Get(L"FolderDrafts");
            if (folder.Key == L"archive") return Strings::Get(L"FolderArchive");
            if (folder.Key == ::Kabelpost::Core::Store::MailStore::PromotionsKey) return Strings::Get(L"PromotionsNav");
            return folder.Name;
        }

        FontIcon Glyph(hstring const& glyph)
        {
            FontIcon icon;
            icon.Glyph(glyph);
            return icon;
        }

        /// Each address gets a colour of its own, as each Settings category
        /// has, so they are told apart at a glance. Fluent's own palette.
        Media::SolidColorBrush AddressColor(size_t index)
        {
            static constexpr Windows::UI::Color Palette[] = {
                { 255, 0x00, 0x67, 0xC0 }, { 255, 0x03, 0x83, 0x87 }, { 255, 0x87, 0x64, 0xB8 },
                { 255, 0xCA, 0x50, 0x10 }, { 255, 0x10, 0x7C, 0x10 }, { 255, 0xE3, 0x00, 0x8C } };
            return Media::SolidColorBrush(Palette[index % std::size(Palette)]);
        }

        /// The unread count beside an item, as Windows Settings shows counts;
        /// nothing when there are none.
        /// The user's digit-group separator, from Windows' region settings.
        std::wstring ThousandsSeparator()
        {
            wchar_t separator[8]{};
            if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_STHOUSAND, separator, static_cast<int>(std::size(separator))) > 1)
                return separator;
            return L",";
        }

        /// A row on the left: its name, and at its end the count (a badge
        /// as Windows draws them, but with the digits grouped - "7 002") or,
        /// busy, a spinner.
        void SetRow(NavigationViewItem const& item, std::wstring const& name, int count, wchar_t const* countKey,
                    bool busy = false, wchar_t const* busyKey = nullptr)
        {
            Grid content;
            content.ColumnDefinitions().Append(ColumnDefinition());
            ColumnDefinition end;
            end.Width(GridLengthHelper::Auto());
            content.ColumnDefinitions().Append(end);
            TextBlock text;
            text.Text(name);
            text.TextTrimming(TextTrimming::CharacterEllipsis);
            text.VerticalAlignment(VerticalAlignment::Center);
            content.Children().Append(text);
            Automation::AutomationProperties::SetName(item, hstring{ name });

            auto resource = [](wchar_t const* key) { return Application::Current().Resources().Lookup(box_value(key)); };
            if (busy)
            {
                ProgressRing ring;
                ring.IsActive(true);
                ring.Width(16);
                ring.Height(16);
                ring.Margin(ThicknessHelper::FromLengths(8, 0, 4, 0));
                if (busyKey) Automation::AutomationProperties::SetName(ring, hstring{ Strings::Get(busyKey) });
                Grid::SetColumn(ring, 1);
                content.Children().Append(ring);
            }
            else if (count > 0)
            {
                static std::wstring const separator = ThousandsSeparator();
                Border badge;
                badge.Background(resource(L"AccentFillColorDefaultBrush").as<Media::Brush>());
                badge.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
                badge.MinWidth(16);
                badge.Height(16);
                badge.Padding(ThicknessHelper::FromLengths(4, 0, 4, 0));
                badge.Margin(ThicknessHelper::FromLengths(8, 0, 4, 0));
                badge.VerticalAlignment(VerticalAlignment::Center);
                TextBlock digits;
                digits.Text(::Kabelpost::Core::Ui::GroupDigits(count, separator));
                digits.FontSize(11);
                digits.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
                digits.Foreground(resource(L"TextOnAccentFillColorPrimaryBrush").as<Media::Brush>());
                digits.HorizontalAlignment(HorizontalAlignment::Center);
                digits.VerticalAlignment(VerticalAlignment::Center);
                badge.Child(digits);
                Automation::AutomationProperties::SetName(badge, hstring{ Strings::Format(countKey, { std::to_wstring(count) }) });
                Grid::SetColumn(badge, 1);
                content.Children().Append(badge);
            }
            item.Content(content);
            item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        }

        /// An address's count is its folders' counts in sum: shown only
        /// while they are folded away under it, gone once it is opened out
        /// to show them. A spinner stays either way.
        void FoldBadge(NavigationViewItem const& row)
        {
            auto content = row.Content().try_as<Grid>();
            if (!content) return;
            for (auto const& child : content.Children())
                if (auto badge = child.try_as<Border>())
                    badge.Visibility(row.IsExpanded() ? Visibility::Collapsed : Visibility::Visible);
        }

        void BadgeWhenFolded(NavigationViewItem const& item)
        {
            FoldBadge(item);
            item.RegisterPropertyChangedCallback(NavigationViewItem::IsExpandedProperty(),
                                                 [](DependencyObject const& sender, DependencyProperty const&)
                                                 { FoldBadge(sender.as<NavigationViewItem>()); });
        }
    }

    MainWindow::MainWindow()
    {
        InitializeComponent();

        SetupTitleBar();
        m_calendarPane = std::make_unique<::Kabelpost::CalendarPane>(CalendarView(), [this](int64_t id) { SignInAgain(id, true); });
        m_calendarPane->SearchLeft = [this]
        {
            m_pageFilter.clear();
            if (!SearchBox().Text().empty()) SearchBox().Text(L"");
        };

        // Sized in DIPs for the monitor it opens on, and centred there.
        auto hwnd = GetWindowFromWindowId(AppWindow().Id());
        double scale = GetDpiForWindow(hwnd) / 96.0;
        auto area = DisplayArea::GetFromWindowId(AppWindow().Id(), DisplayAreaFallback::Primary).WorkArea();
        int width = std::min(static_cast<int>(1100 * scale), area.Width);
        int height = std::min(static_cast<int>(760 * scale), area.Height);
        AppWindow().MoveAndResize({ area.X + (area.Width - width) / 2, area.Y + (area.Height - height) / 2, width, height });

        if (auto presenter = AppWindow().Presenter().try_as<OverlappedPresenter>())
        {
            presenter.PreferredMinimumWidth(static_cast<int>(480 * scale));
            presenter.PreferredMinimumHeight(static_cast<int>(400 * scale));
        }

        // The app's own icon, for the taskbar button and Alt+Tab. Loaded
        // large and left for the shell to scale.
        m_icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               64, 64, LR_DEFAULTCOLOR));
        AppWindow().SetIcon(GetIconIdFromIcon(m_icon));

        SetupSearch();
        SetupSettings();

        Nav().SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const& args)
        {
            if (auto item = args.SelectedItemContainer().try_as<NavigationViewItem>())
            {
                auto tag = TagOf(item);
                // The list rebuilt around the folder already open (a sync
                // changed counts): it stays open, and so does its message.
                if (m_quietSelection || (m_rebuildingNavigation && tag == m_view.Current())) return;
                // Add account, finished or left, is not gone back to.
                m_view.Navigate(tag);
                AppTitleBar().IsBackButtonEnabled(m_view.CanGoBack());
                OnSelectionChanged(item);
            }
        });
        AppTitleBar().BackRequested([this](auto&&, auto&&) { GoBack(); });
        // Settings, already selected under Add account, is still a way back
        // to Settings.
        Nav().ItemInvoked([this](auto&&, NavigationViewItemInvokedEventArgs const& args)
        {
            if (m_view.Current() == AddTag && args.InvokedItemContainer() == NavSettings()) ShowSettings();
        });

        WelcomeAddButton().Click([this](auto&&, auto&&) { ShowAddAccount(); });

        // The message's page rounded as its card: inside the card's 1-pixel
        // border, whose radius is 8.
        ::Kabelpost::Clip::Rounded(BodyView(), 7);

        // The lines between rows are whole screen pixels: drawn again on a
        // screen of another scale.
        MessageList().Loaded([this](auto&&, auto&&)
        {
            if (m_dividerScaleWatched) return;
            m_dividerScaleWatched = true;
            MessageList().XamlRoot().Changed([this](Microsoft::UI::Xaml::XamlRoot const& root, auto&&)
            {
                if (root.RasterizationScale() == m_dividerScale) return;
                m_dividerScale = root.RasterizationScale();
                DrawDividers();
                SizeLogos();
            });
            m_dividerScale = MessageList().XamlRoot().RasterizationScale();
            DrawDividers();
            SizeLogos();
        });

        // Right-click on the list away from a message: what the rows show.
        // A message's own menu has the same, under Show.
        // Shift+F10 on a row starts at its container, past the row's own
        // menu, so that is shown here; a right-click on a row never gets
        // here, the row's menu has handled it.
        MenuFlyout listMenu;
        listMenu.Opening([this, listMenu](auto&&, auto&&)
        {
            listMenu.Items().Clear();
            FillShowMenu(listMenu.Items());
        });
        MessageList().ContextRequested([this, listMenu](auto&&, Microsoft::UI::Xaml::Input::ContextRequestedEventArgs const& args)
        {
            if (args.Handled()) return;
            args.Handled(true);
            auto list = MessageList();
            for (auto at = args.OriginalSource().try_as<DependencyObject>(); at && at != list;
                 at = Media::VisualTreeHelper::GetParent(at))
            {
                if (auto item = at.try_as<ListViewItem>())
                {
                    if (auto row = item.Content().try_as<Grid>(); row && row.ContextFlyout())
                        row.ContextFlyout().ShowAt(row);
                    return;
                }
            }
            Microsoft::UI::Xaml::Controls::Primitives::FlyoutShowOptions options;
            Windows::Foundation::Point point;
            if (args.TryGetPosition(list, point)) options.Position(point);
            listMenu.ShowAt(list, options);
        });

        // Near the end of the list: a page more.
        MessageList().Loaded([this](auto&&, auto&&)
        {
            std::function<ScrollViewer(DependencyObject const&)> find = [&](DependencyObject const& at) -> ScrollViewer
            {
                if (auto viewer = at.try_as<ScrollViewer>()) return viewer;
                for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(at); ++i)
                    if (auto viewer = find(Media::VisualTreeHelper::GetChild(at, i))) return viewer;
                return nullptr;
            };
            auto viewer = find(MessageList());
            if (!viewer || m_listViewer) return;
            m_listViewer = viewer;
            viewer.ViewChanged([this, viewer](auto&&, auto&&)
            {
                if (m_loadingMore) return;
                bool nearEnd = viewer.ScrollableHeight() > 0 &&
                               viewer.VerticalOffset() >= viewer.ScrollableHeight() - viewer.ViewportHeight();
                auto next = ::Kabelpost::Core::Ui::ListLimit(m_listLimit, m_messages.size(), nearEnd);
                if (next == m_listLimit) return;
                m_listLimit = next;
                m_loadingMore = true;
                // After the scroll's own handling: the rows added at the end.
                DispatcherQueue().TryEnqueue([this]
                {
                    LoadMessages();
                    m_loadingMore = false;
                });
            });
        });
        m_listLayoutToken = ListCard().LayoutUpdated([this](auto&&, auto&&) { AlignCards(); });
        MessageList().SelectionChanged([this](auto&&, auto&&)
        {
            if (m_updatingList) return;
            auto count = MessageList().SelectedItems().Size();
            if (count > 0) LeaveCompose();
            if (count > 1)
            {
                ShowSelection();
                return;
            }
            if (count == 0 && SelectionPanel().Visibility() == Visibility::Visible)
            {
                SetReading(false);
                return;
            }
            int index = MessageList().SelectedIndex();
            if (index >= 0 && index < static_cast<int>(m_messages.size()))
                ShowMessage(m_messages[index]);
        });

        // What can be done to several at once.
        auto selectionAction = [this](wchar_t const* key, wchar_t const* glyph) -> Button
        {
            Button button;
            button.Style(Application::Current().Resources().Lookup(box_value(L"SubtleButton")).as<Microsoft::UI::Xaml::Style>());
            // The style is for a lone icon, 36 by 36: a row with words needs
            // the whole width, or each is cut off after its first letter.
            button.Width(std::numeric_limits<double>::quiet_NaN());
            button.Height(std::numeric_limits<double>::quiet_NaN());
            button.MinHeight(36);
            button.Padding(ThicknessHelper::FromLengths(12, 6, 12, 6));
            button.HorizontalAlignment(HorizontalAlignment::Stretch);
            button.HorizontalContentAlignment(HorizontalAlignment::Left);
            StackPanel content;
            content.Orientation(Orientation::Horizontal);
            content.Spacing(12);
            FontIcon icon;
            icon.Glyph(glyph);
            icon.FontSize(16);
            content.Children().Append(icon);
            TextBlock text;
            text.Text(Strings::Get(key));
            content.Children().Append(text);
            button.Content(content);
            SelectionActions().Children().Append(button);
            return button;
        };
        selectionAction(L"MarkRead", L"\uE8C3").Click([this](auto&&, auto&&)
        {
            SetFlags(Targets(), "seen", true);
        });
        selectionAction(L"MarkUnread", L"\uE715").Click([this](auto&&, auto&&)
        {
            SetFlags(Targets(), "seen", false);
        });
        selectionAction(L"FlagMessage", L"\uE7C1").Click([this](auto&&, auto&&) { FlagAll(Targets()); });
        selectionAction(L"Archive", L"\uE7B8").Click([this](auto&&, auto&&) { Archive(Targets()); });
        selectionAction(L"Delete", L"\uE74D").Click([this](auto&&, auto&&) { Delete(Targets()); });
        {
            auto move = selectionAction(L"MoveTo", L"\uE8DE");
            MenuFlyout menu;
            menu.Placement(Microsoft::UI::Xaml::Controls::Primitives::FlyoutPlacementMode::Bottom);
            menu.Opening([this, menu](auto&&, auto&&) { FillMoveMenu(menu.Items(), Targets()); });
            move.Flyout(menu);
        }

        // Deleted, archived or moved: Undo for a few seconds, then it goes
        // to the server - at once if the bar is closed.
        m_undoTimer = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        m_undoTimer.IsRepeating(false);
        m_undoTimer.Interval(std::chrono::seconds(6));
        m_undoTimer.Tick([this](auto&&, auto&&) { FlushPending(); });
        UndoBar().Closed([this](auto&&, auto&&) { FlushPending(); });
        BackButton().Click([this](auto&&, auto&&)
        {
            MessageList().SelectedIndex(-1);
            SetReading(false);
        });
        MailView().SizeChanged([this](auto&&, auto&&)
        {
            UpdateLayoutMode();
            // A window made smaller keeps room for the message.
            if (!m_narrow) ListColumn().Width(GridLength{ ListWidth(), GridUnitType::Pixel });
        });
        SetupSplitters();

        using ComposeKind = Services::ComposeStart::Kind;
        AiSummarise().Click([this](auto&&, auto&&) { RunOnMessage(false); });
        AiHelpReply().Click([this](auto&&, auto&&) { RunOnMessage(true); });
        AiPanelClose().Click([this](auto&&, auto&&)
        {
            ::Kabelpost::Ai::Engine::Get().Cancel();
            AiPanel().Visibility(Visibility::Collapsed);
        });
        AiPanelStop().Click([](auto&&, auto&&) { ::Kabelpost::Ai::Engine::Get().Cancel(); });
        AiPanelReport().Click([this](auto&&, auto&&) { Services::Get().ReportAi(m_aiFeature, L"", m_aiAnswer); });
        AskButton().Click([this](auto&&, auto&&) { RunAsk(); });
        AskBox().KeyDown([this](auto&&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter)
            {
                e.Handled(true);
                RunAsk();
            }
        });
        AskStop().Click([](auto&&, auto&&) { ::Kabelpost::Ai::Engine::Get().Cancel(); });
        AskReport().Click([this](auto&&, auto&&) { Services::Get().ReportAi(L"Ask", m_askQuestion, m_aiAnswer); });
        if (!::Kabelpost::Ai::Enabled)
        {
            // Settings' section on the assistant, with its models, goes too;
            // the toolbar's button is left out by FitActions.
            AiGroup().Visibility(Visibility::Collapsed);
            AiCards().Visibility(Visibility::Collapsed);
        }
        NewMailCompactButton().Click([this](auto&&, auto&&) { NewMail(); });
        ReplyButton().Click([this](auto&&, auto&&) { StartCompose(ComposeKind::Reply); });
        ReplyAllButton().Click([this](auto&&, auto&&) { StartCompose(ComposeKind::ReplyAll); });
        ForwardButton().Click([this](auto&&, auto&&) { StartCompose(ComposeKind::Forward); });
        ReadingHeader().SizeChanged([this](auto&&, SizeChangedEventArgs const& e)
        {
            if (e.PreviousSize().Width != e.NewSize().Width) FitActions();
        });
        MoreMenu().Opening([this](auto&&, auto&&)
        {
            using ComposeKind = Services::ComposeStart::Kind;
            auto items = MoreMenu().Items();
            items.Clear();
            int64_t id = m_view.OpenMessage();
            int index = IndexOf(id);
            if (!id || index < 0) return;
            auto const& m = m_messages[index];
            auto add = [&](std::wstring const& text, wchar_t const* glyph, std::function<void()> action, bool enabled = true)
            {
                MenuFlyoutItem item;
                item.Text(text);
                FontIcon icon;
                icon.Glyph(glyph);
                item.Icon(icon);
                item.IsEnabled(enabled);
                item.Click([action](auto&&, auto&&) { action(); });
                items.Append(item);
            };
            for (size_t at : m_overflow)
            {
                switch (at)
                {
                case 1: add(Strings::Get(L"MenuReplyAll"), L"\uE8C2", [this] { StartCompose(ComposeKind::ReplyAll); }); break;
                case 2: add(Strings::Get(L"MenuForward"), L"\uE89C", [this] { StartCompose(ComposeKind::Forward); }); break;
                case 3: add(Strings::Get(L"Archive"), L"\uE7B8", [this, id] { Archive({ id }); }, ArchiveFolder(id).has_value()); break;
                case 4: add(Strings::Get(L"Delete"), L"\uE74D", [this, id] { Delete({ id }); }); break;
                case 5:
                {
                    bool inJunk = JunkPlan(id).What == ::Kabelpost::Core::Ui::JunkAction::Kind::NotJunk;
                    add(Strings::Get(inJunk ? L"NotJunk" : L"MarkJunk"), inJunk ? L"\uE8FB" : L"\uE730", [this, id] { Junk(id); });
                    break;
                }
                case 6:
                {
                    MenuFlyoutSubItem move;
                    move.Text(Strings::Get(L"MoveTo"));
                    FontIcon icon;
                    icon.Glyph(L"\uE8DE");
                    move.Icon(icon);
                    FillMoveMenu(move.Items(), { id });
                    items.Append(move);
                    break;
                }
                case 7:
                {
                    bool seen = m.Seen;
                    add(Strings::Get(seen ? L"MarkUnread" : L"MarkRead"), seen ? L"\uE715" : L"\uE8C3",
                        [this, id, seen] { SetFlag(id, "seen", !seen); });
                    break;
                }
                case 8:
                {
                    bool flagged = m.Flagged;
                    add(Strings::Get(flagged ? L"UnflagMessage" : L"FlagMessage"), L"\uE7C1",
                        [this, id, flagged] { SetFlag(id, "flagged", !flagged); });
                    break;
                }
                case 9:
                    items.Append(MenuFlyoutSeparator());
                    add(Strings::Get(L"AiSummarise/Text"), L"\uE82F", [this] { RunOnMessage(false); });
                    add(Strings::Get(L"AiHelpReply/Text"), L"\uE82F", [this] { RunOnMessage(true); });
                    break;
                }
            }
        });
        ArchiveButton().Click([this](auto&&, auto&&) { if (m_view.OpenMessage()) Archive({ m_view.OpenMessage() }); });
        DeleteButton().Click([this](auto&&, auto&&) { if (m_view.OpenMessage()) Delete({ m_view.OpenMessage() }); });
        MoveMenu().Opening([this](auto&&, auto&&) { FillMoveMenu(MoveMenu().Items(), { m_view.OpenMessage() }); });
        JunkToggle().Click([this](auto&&, auto&&) { if (m_view.OpenMessage()) Junk(m_view.OpenMessage()); });

        ReadToggle().Click([this](auto&&, auto&&)
        {
            if (int i = IndexOf(m_view.OpenMessage()); i >= 0) SetFlag(m_view.OpenMessage(), "seen", !m_messages[i].Seen);
        });
        FlagToggle().Click([this](auto&&, auto&&)
        {
            if (int i = IndexOf(m_view.OpenMessage()); i >= 0) SetFlag(m_view.OpenMessage(), "flagged", !m_messages[i].Flagged);
        });

        // Outlook's keys: Ctrl+Q read, Ctrl+U unread, Insert to flag.
        auto key = [this](Windows::System::VirtualKey k, Windows::System::VirtualKeyModifiers modifiers, auto action)
        {
            Microsoft::UI::Xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(k);
            accelerator.Modifiers(modifiers);
            accelerator.Invoked([this, action](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
            {
                if (Typing()) return;
                if (int i = IndexOf(m_view.OpenMessage()); i >= 0)
                {
                    action(m_messages[i]);
                    e.Handled(true);
                }
            });
            MailView().KeyboardAccelerators().Append(accelerator);
        };
        using Windows::System::VirtualKey;
        using Windows::System::VirtualKeyModifiers;
        // These act on every message selected, or the open one.
        auto keyMany = [this](VirtualKey k, VirtualKeyModifiers modifiers, std::function<void(std::vector<int64_t> const&)> action)
        {
            Microsoft::UI::Xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(k);
            accelerator.Modifiers(modifiers);
            accelerator.Invoked([this, action](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
            {
                if (Typing()) return;
                auto ids = Targets();
                if (ids.empty()) return;
                action(ids);
                e.Handled(true);
            });
            MailView().KeyboardAccelerators().Append(accelerator);
        };
        keyMany(VirtualKey::Q, VirtualKeyModifiers::Control, [this](auto const& ids) { SetFlags(ids, "seen", true); });
        keyMany(VirtualKey::U, VirtualKeyModifiers::Control, [this](auto const& ids) { SetFlags(ids, "seen", false); });
        keyMany(VirtualKey::Insert, VirtualKeyModifiers::None, [this](auto const& ids) { FlagAll(ids); });
        // Delete deletes; Backspace archives, as in the new Outlook.
        keyMany(VirtualKey::Delete, VirtualKeyModifiers::None, [this](auto const& ids) { Delete(ids); });
        keyMany(VirtualKey::Back, VirtualKeyModifiers::None, [this](auto const& ids) { Archive(ids); });
        // Outlook's again: Ctrl+R reply, Ctrl+Shift+R reply all, Ctrl+Shift+F forward.
        auto shift = static_cast<VirtualKeyModifiers>(static_cast<uint32_t>(VirtualKeyModifiers::Control) |
                                                      static_cast<uint32_t>(VirtualKeyModifiers::Shift));
        key(VirtualKey::R, VirtualKeyModifiers::Control, [this](auto const&) { StartCompose(ComposeKind::Reply); });
        key(VirtualKey::R, shift, [this](auto const&) { StartCompose(ComposeKind::ReplyAll); });
        key(VirtualKey::F, shift, [this](auto const&) { StartCompose(ComposeKind::Forward); });
        {
            // Ctrl+N anywhere: a new message.
            Microsoft::UI::Xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(VirtualKey::N);
            accelerator.Modifiers(VirtualKeyModifiers::Control);
            accelerator.Invoked([this](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
            {
                e.Handled(true);
                NewMail();
            });
            Root().KeyboardAccelerators().Append(accelerator);
        }
        {
            // Ctrl+A with a folder showing: all its messages, wherever the
            // focus is - a folder just chosen on the left keeps the focus
            // there, and the list only took the key when it had it. The
            // focus goes to the list, so Delete and the rest act on them.
            // Text being typed keeps its own Ctrl+A.
            Microsoft::UI::Xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(VirtualKey::A);
            accelerator.Modifiers(VirtualKeyModifiers::Control);
            accelerator.Invoked([this](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
            {
                if (Typing() || MailView().Visibility() != Visibility::Visible || MessageList().Items().Size() == 0) return;
                e.Handled(true);
                MessageList().SelectAll();
                // As if by pointer: no focus frame on the first row - one
                // comes only when Tab or an arrow key moves on from there.
                // Programmatic draws it, the key just pressed being a key.
                MessageList().Focus(FocusState::Pointer);
            });
            Root().KeyboardAccelerators().Append(accelerator);
        }
        InitBodyViewAsync();

        // Looking at the window is looking at the mail: the tray icon's dot
        // goes whenever it comes to the front.
        Activated([](auto&&, WindowActivatedEventArgs const& args)
        {
            ::Kabelpost::Ai::Engine::Get().SetInUse(args.WindowActivationState() != WindowActivationState::Deactivated);
            if (args.WindowActivationState() != WindowActivationState::Deactivated)
                if (auto& seen = Services::Get().MarkSeen)
                    seen();
        });

        // Shortcuts belong to the whole window, not to what the pointer is
        // over: no "Ctrl+F" tooltip floating up wherever it rests.
        Root().KeyboardAcceleratorPlacementMode(Microsoft::UI::Xaml::Input::KeyboardAcceleratorPlacementMode::Hidden);
        MailView().KeyboardAcceleratorPlacementMode(Microsoft::UI::Xaml::Input::KeyboardAcceleratorPlacementMode::Hidden);

        auto& services = Services::Get();
        m_mailToken = services.MailChanged.Add([this]
        {
            // The calendar is in the store too: read again, if on show.
            if (m_calendarPane) m_calendarPane->Refresh();
            // The host's counts have what was sent to it gone by now.
            m_unconfirmed.clear();
            // Each step timed in the log: new mail must not stall the window.
            namespace Trace = ::Kabelpost::Trace;
            auto started = Trace::NowMs();
            BuildNavigation();
            auto built = Trace::NowMs();
            if (!m_view.IsRestored()) RestoreLastView();
            LoadMessages();
            if (m_reading) UpdateReplied();
            auto loaded = Trace::NowMs();
            UpdateIdentityBar();
            if (SettingsView().Visibility() == Visibility::Visible)
            {
                BuildAccountCards();
                BuildPanelAddresses();
            }
            if (HistoryView().Visibility() == Visibility::Visible) BuildHistory();
            auto done = Trace::NowMs();
            Trace::Log(L"ui: mail changed: left side " + std::to_wstring(std::lround(built - started)) + L" ms, list " +
                       std::to_wstring(std::lround(loaded - built)) + L" ms, the rest " +
                       std::to_wstring(std::lround(done - loaded)) + L" ms, " +
                       std::to_wstring(Trace::PrivateMb()) + L" MB");
        });
        m_bodyToken = services.BodyReady.Add([this](int64_t id, bool ok)
        {
            if (id == m_replyPending && ok && m_view.OpenMessage())
            {
                ShowBody();
                return;
            }
            if (id != m_view.OpenMessage()) return;
            if (ok) ShowBody();
            else ShowBodyStatus(Strings::Get(L"MessageLoadFailed"));
        });
        // Sync problems are kept quiet: not something the user did. An
        // account's state is on its card in Settings.
        m_problemsToken = services.ProblemsChanged.Add([this]
        {
            // A new account's spinner stops if its first sync fails.
            BuildNavigation();
            if (SettingsView().Visibility() == Visibility::Visible) BuildAccountCards();
        });
        m_accountResultToken = services.AccountResult.Add([this](::Kabelpost::Core::Json::Value const& m) { OnAccountResult(m); });
        m_identityToken = services.IdentityResult.Add([this](::Kabelpost::Core::Json::Value const& m) { OnIdentityResult(m); });
        m_markedToken = services.MarkAllReadDone.Add([this](std::wstring const& tag)
        {
            if (m_marking.erase(tag)) BuildNavigation();
        });

        // Show it apart, or not: "Not my address" (or the bar closed) is not
        // to be asked again - a group the user is in, say.
        Button apart;
        apart.Content(box_value(Strings::Get(L"IdentityShowApart")));
        apart.Click([this](auto&&, auto&&)
        {
            if (m_suggested.empty()) return;
            AnswerAddress(m_suggestedAccount, m_suggested, ::Kabelpost::Core::Ui::AddressAnswers::Answer::ShowApart);
        });
        Button notMine;
        notMine.Content(box_value(Strings::Get(L"IdentityNotMine")));
        notMine.Click([this](auto&&, auto&&)
        {
            if (m_suggested.empty()) return;
            AnswerAddress(m_suggestedAccount, m_suggested, ::Kabelpost::Core::Ui::AddressAnswers::Answer::NotMine);
        });
        StackPanel answers;
        answers.Orientation(Orientation::Horizontal);
        answers.Spacing(8);
        answers.Margin(ThicknessHelper::FromLengths(0, 0, 0, 12));
        answers.Children().Append(apart);
        answers.Children().Append(notMine);
        // Side by side where they fit, one above the other where the bar is
        // too narrow for both. The bar sizes its content to what it asks for
        // and cuts it off at the close button, so the room is the bar's own
        // width less where the buttons start and the close button's column.
        auto fit = [this, answers]
        {
            if (!IdentityBar().IsOpen() || IdentityBar().ActualWidth() <= 0) return;
            double needed = answers.Spacing() * (answers.Children().Size() - 1);
            for (auto const& child : answers.Children()) needed += child.DesiredSize().Width;
            double left = answers.TransformToVisual(IdentityBar()).TransformPoint({ 0, 0 }).X;
            double room = IdentityBar().ActualWidth() - left - 64;
            auto orientation = needed > room ? Orientation::Vertical : Orientation::Horizontal;
            if (answers.Orientation() != orientation) answers.Orientation(orientation);
        };
        answers.SizeChanged([fit](auto&&, auto&&) { fit(); });
        IdentityBar().SizeChanged([fit](auto&&, auto&&) { fit(); });
        IdentityBar().Content(answers);
        IdentityBar().CloseButtonClick([this](auto&&, auto&&)
        {
            if (m_suggested.empty()) return;
            AnswerAddress(m_suggestedAccount, m_suggested, ::Kabelpost::Core::Ui::AddressAnswers::Answer::NotMine);
        });

        m_queuedToken = services.OutgoingQueued.Add([this](Core::Json::Value const& m) { OnOutgoingQueued(m); });
        m_outgoingToken = services.OutgoingResult.Add([this](Core::Json::Value const& m) { OnOutgoingResult(m); });
        m_cancelledToken = services.OutgoingCancelled.Add([this](Core::Json::Value const& m)
        {
            auto outbox = m.Find(L"outbox");
            if (outbox && static_cast<int64_t>(outbox->AsNumber().value_or(0)) == m_sendingOutbox)
            {
                m_sendingOutbox = 0;
                SendingBar().IsOpen(false);
            }
        });
        m_sendingTimer = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        m_sendingTimer.IsRepeating(false);
        m_sendingTimer.Tick([this](auto const& timer, auto&&)
        {
            timer.Stop();
            if (m_sendingTick) m_sendingTick();
        });
        m_serverToken = services.ServerSearchDone.Add([this](int)
        {
            if (!m_searchingServer) return;
            m_searchingServer = false;
            LoadMessages(); // with what the servers found, and the subtitle without "searching"
        });

        // Where it was, noted once more as the window starts to close -
        // before closing clears the list and the message.
        AppWindow().Closing([this](auto&&, Microsoft::UI::Windowing::AppWindowClosingEventArgs const& args)
        {
            // A message being written is kept as a draft first - and if that
            // takes too long, the window closes anyway: it saves as it goes.
            if (m_compose)
            {
                args.Cancel(true);
                m_closeAfterCompose = true;
                LeaveCompose();
                m_closeTimer = DispatcherQueue().CreateTimer();
                m_closeTimer.Interval(std::chrono::seconds(3));
                m_closeTimer.IsRepeating(false);
                m_closeTimer.Tick([this](auto&&, auto&&) { Close(); });
                m_closeTimer.Start();
                return;
            }
            RememberView();
        });

        Closed([this](auto&&, auto&&)
        {
            // A removal still waiting out its Undo goes now.
            FlushPending();
            // Laid out once more as the window goes, after it is gone: that
            // pass found this window freed, and crashed every quit.
            ListCard().LayoutUpdated(m_listLayoutToken);
            auto& s = Services::Get();
            s.MailChanged.Remove(m_mailToken);
            s.SettingsChanged.Remove(m_settingsToken);
            s.BodyReady.Remove(m_bodyToken);
            s.ProblemsChanged.Remove(m_problemsToken);
            s.ServerSearchDone.Remove(m_serverToken);
            s.AccountResult.Remove(m_accountResultToken);
            s.IdentityResult.Remove(m_identityToken);
            s.MarkAllReadDone.Remove(m_markedToken);
            s.OutgoingQueued.Remove(m_queuedToken);
            s.OutgoingResult.Remove(m_outgoingToken);
            s.OutgoingCancelled.Remove(m_cancelledToken);
            m_sendingTimer.Stop();
            if (m_icon) DestroyIcon(m_icon);
            m_icon = nullptr;
        });

        BuildNavigation();
        m_loading = false;

        // --page=add[:address] opens Add account, and --page=compose a new
        // message, for screenshots and tests; reaching them otherwise takes
        // a click.
        auto page = ::Kabelpost::CommandLine::Value(L"--page");
        if (page && page->starts_with(L"add"))
        {
            ShowAddAccount();
            if (page->size() > 4) AddAccountView().Begin(page->substr(4));
        }
        else if (page && *page == L"compose")
        {
            DispatcherQueue().TryEnqueue([this] { NewMail(); });
        }
        else if (page && page->starts_with(L"ask:") && ::Kabelpost::Ai::Enabled)
        {
            DispatcherQueue().TryEnqueue([this, question = page->substr(4)] { ShowAsk(question); });
        }
        else if (page && *page == L"settings")
        {
            DispatcherQueue().TryEnqueue([this] { ShowSettings(); });
        }
        if (page) m_view.Restored();
        else
        {
            // Here and now, before whoever opened the window asks for a
            // message of its own (a notification), which then wins.
            RestoreLastView();
        }

        // --hover=N: the list's row N looks as it does under the pointer, a
        // few seconds on - for a look at the style without a mouse.
        if (auto hover = ::Kabelpost::CommandLine::Value(L"--hover"))
        {
            auto timer = DispatcherQueue().CreateTimer();
            timer.Interval(std::chrono::seconds(6));
            timer.IsRepeating(false);
            timer.Tick([this, index = _wtoi(hover->c_str()), timer](auto&&, auto&&)
            {
                if (auto item = MessageList().ContainerFromIndex(index).try_as<ListViewItem>())
                    VisualStateManager::GoToState(item, L"PointerOver", false);
            });
            timer.Start();
        }
    }

    void MainWindow::RememberView()
    {
        // Not before the window has opened where it was: what it shows on
        // its way there is not where the user was.
        // Only kept: nothing on show depends on it, so nothing is told -
        // told, the panel and Settings were drawn again at every message
        // opened.
        auto& services = Services::Get();
        if (m_view.Remember(services.Settings) && services.SaveSettings) services.SaveSettings();
    }

    void MainWindow::RestoreLastView()
    {
        // The addresses not here yet (the host's summary comes after the
        // window): again when they come.
        if (Services::Get().Mail.Identities.empty()) return;
        // The message open last time, where it is now; failing that (gone
        // since), the folder or page it was on. Planned from a copy: going
        // there notes where the window is, in the settings themselves.
        auto store = Services::Get().Store();
        auto plan = ::Kabelpost::Core::Ui::PlanRestore(Services::Get().Settings, [&](int64_t id)
        {
            try
            {
                return store && store->Message(id).has_value();
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
                return false;
            }
        });
        m_view.Restored();
        if (plan.Message)
        {
            OpenMessage(plan.Message);
            return;
        }
        auto const& tag = plan.Tag;
        if (tag.empty() || tag == m_view.Current()) return;
        if (tag == L"settings")
        {
            ShowSettings();
            return;
        }
        if (tag == ::Kabelpost::Core::Ui::HistoryTag)
        {
            Nav().SelectedItem(NavHistory());
            return;
        }
        if (tag == ::Kabelpost::Core::Ui::CalendarTag)
        {
            Nav().SelectedItem(NavCalendar());
            return;
        }
        if (auto item = RevealItem(tag)) Nav().SelectedItem(item);
    }

    void MainWindow::UpdateNewMail()
    {
        // Nothing to send from before an account is added.
        bool any = !Services::Get().Mail.Identities.empty();
        NewMailCompactButton().Visibility(any ? Visibility::Visible : Visibility::Collapsed);
    }

    void MainWindow::NewMail()
    {
        Services::ComposeStart start;
        // From the address whose folder is open.
        if (auto store = Services::Get().Store())
        {
            try
            {
                for (auto const& account : store->Accounts())
                    if (_wcsicmp(account.Address.c_str(), m_address.c_str()) == 0) start.AccountId = account.Id;
                if (auto identity = store->IdentityWithAddress(m_address))
                {
                    start.AccountId = identity->AccountId;
                    start.IdentityAddress = identity->Address;
                }
            }
            catch (Core::Store::StoreError const&)
            {
            }
        }
        if (auto& compose = Services::Get().Compose) compose(start);
    }

    void MainWindow::Compose(Services::ComposeStart const& start)
    {
        // A draft already being written stays as it is.
        if (m_compose && start.What == Services::ComposeStart::Kind::Draft && m_compose->DraftId() == start.DraftId) return;
        LeaveCompose();
        // Writing wins over opening where the window was last time, should
        // that come after (the addresses not here yet).
        m_view.Restored();

        auto panel = make_self<ComposePanel>();
        panel->SetOwner(GetWindowFromWindowId(AppWindow().Id()));
        auto element = panel.as<UIElement>();
        panel->Done = [this, element, raw = panel.get()]
        {
            // After the panel's own handlers return.
            DispatcherQueue().TryEnqueue([this, element, raw]
            {
                uint32_t at = 0;
                if (ComposeHost().Children().IndexOf(element, at)) ComposeHost().Children().RemoveAt(at);
                if (m_compose.get() == raw)
                {
                    // Sent, discarded or closed: back to what was being read,
                    // selected in the list again.
                    m_compose = nullptr;
                    m_composeMessage = 0;
                    if (int index = IndexOf(m_view.OpenMessage()); index >= 0)
                    {
                        m_updatingList = true;
                        MessageList().SelectedIndex(index);
                        m_updatingList = false;
                    }
                    SetReading(m_view.OpenMessage() != 0);
                }
                if (m_closeAfterCompose && !m_compose) Close();
            });
        };
        panel->Start(start);
        panel->Loaded([this](auto&&, auto&&) { AlignCards(); });
        m_compose = panel;
        // From the list: its row (a draft written here has a negative id).
        m_composeMessage = start.What == Services::ComposeStart::Kind::ServerDraft ||
                                   start.What == Services::ComposeStart::Kind::Draft
                               ? start.MessageId
                               : 0;
        ComposeHost().Children().Append(element);

        // Nothing selected in the list while writing - choosing a message,
        // the one that was open too, goes back to reading - but a draft
        // from the list, which stays selected while it is finished.
        m_updatingList = true;
        MessageList().SelectedIndex(m_composeMessage ? IndexOf(m_composeMessage) : -1);
        m_updatingList = false;
        if (MailView().Visibility() != Visibility::Visible) Show(View::Mail);
        SetReading(m_reading);
    }

    void MainWindow::LeaveCompose()
    {
        if (!m_compose) return;
        // Kept in the tree, out of sight, until its draft is saved (Done).
        auto panel = std::exchange(m_compose, nullptr);
        m_composeMessage = 0;
        panel->Visibility(Visibility::Collapsed);
        panel->Leave();
        SetReading(m_reading);
    }

    void MainWindow::AlignSearch()
    {
        auto area = SearchArea();
        auto parent = Media::VisualTreeHelper::GetParent(area).try_as<UIElement>();
        if (!parent) return;
        bool listed = MailView().Visibility() == Visibility::Visible && ListPane().Visibility() == Visibility::Visible &&
                      ListCard().ActualWidth() > 0;
        // Over the message list's card, as wide as it - and on every other
        // page where that card would be: in the same place whatever is
        // shown, following the left side when it is made wider or narrower.
        double left = 0, cardWidth = 0;
        if (listed)
        {
            left = ListCard().TransformToVisual(Root()).TransformPoint({ 0, 0 }).X;
            cardWidth = ListCard().ActualWidth();
            m_listCardWidth = cardWidth;
        }
        else
        {
            auto content = Media::VisualTreeHelper::GetParent(MailView()).try_as<UIElement>();
            if (!content) return;
            auto padding = ListPane().Padding();
            left = content.TransformToVisual(Root()).TransformPoint({ 0, 0 }).X + padding.Left;
            // As wide as the card was when last shown; before that, as the
            // list is kept.
            cardWidth = m_listCardWidth > 0 ? m_listCardWidth
                                            : Services::Get().Settings.ListWidth - padding.Left - padding.Right;
        }
        // From where the title bar's middle starts - none of it before that.
        double start = parent.TransformToVisual(Root()).TransformPoint({ 0, 0 }).X;
        double margin = std::max(0.0, left - start);
        double width = std::max(area.MinWidth(), cardWidth - std::max(0.0, start - left));
        if (area.HorizontalAlignment() != HorizontalAlignment::Left) area.HorizontalAlignment(HorizontalAlignment::Left);
        if (area.MaxWidth() != std::numeric_limits<double>::infinity()) area.MaxWidth(std::numeric_limits<double>::infinity());
        if (std::abs(area.Margin().Left - margin) > 0.5) area.Margin(ThicknessHelper::FromLengths(margin, 0, 0, 0));
        if (std::isnan(area.Width()) || std::abs(area.Width() - width) > 0.5) area.Width(width);
    }

    void MainWindow::AlignCards()
    {
        AlignSearch();
        // Beside the list: level with its card. Alone (a narrow window):
        // nothing to be level with.
        bool beside = ListPane().Visibility() == Visibility::Visible && MailView().Visibility() == Visibility::Visible;
        auto top = [this](UIElement const& element) { return element.TransformToVisual(MailView()).TransformPoint({ 0, 0 }).Y; };
        double card = beside ? top(ListCard()) : 0;

        // The message read: its heading as tall as the list's, so the white
        // page starts level - the heading's own margin under it included.
        if (ReadingHeader().Visibility() == Visibility::Visible)
        {
            double wanted = beside ? card - top(ReadingHeader()) - ReadingHeader().Margin().Bottom : 0;
            wanted = std::max(0.0, wanted);
            if (std::abs(ReadingHeader().MinHeight() - wanted) > 0.5) ReadingHeader().MinHeight(wanted);
            // Its buttons level with the list's New mail button, as the
            // message being written has them.
            bool button = beside && NewMailCompactButton().Visibility() == Visibility::Visible;
            double buttons = button ? std::max(0.0, static_cast<double>(top(NewMailCompactButton()) - top(ReadingHeader()))) : 0;
            for (FrameworkElement e : { MessageActions().as<FrameworkElement>(), BackButton().as<FrameworkElement>() })
                if (std::abs(e.Margin().Top - buttons) > 0.5) e.Margin(ThicknessHelper::FromLengths(0, buttons, 0, 0));
        }
        // The message being written: its row of buttons the same.
        if (m_compose)
        {
            bool shown = ComposeHost().Visibility() == Visibility::Visible;
            double panel = top(m_compose.as<UIElement>());
            bool button = NewMailCompactButton().Visibility() == Visibility::Visible;
            if (beside && shown)
                m_compose->AlignTo(card - panel, button ? top(NewMailCompactButton()) - panel : 0);
            else
                m_compose->AlignTo(0, 0);
        }
    }

    bool MainWindow::Typing()
    {
        auto root = Content().XamlRoot();
        if (!root) return false;
        auto focused = Microsoft::UI::Xaml::Input::FocusManager::GetFocusedElement(root).try_as<DependencyObject>();
        if (!focused) return false;
        if (focused.try_as<TextBox>() || focused.try_as<AutoSuggestBox>() || focused.try_as<RichEditBox>() ||
            focused.try_as<PasswordBox>())
            return true;
        for (auto at = focused; at; at = Media::VisualTreeHelper::GetParent(at))
            if (at == ComposeHost()) return true;
        return false;
    }

    void MainWindow::StartCompose(Services::ComposeStart::Kind kind, int64_t messageId)
    {
        if (!messageId) messageId = m_view.OpenMessage();
        if (!messageId) return;
        Services::ComposeStart start;
        start.What = kind;
        start.MessageId = messageId;
        if (auto& compose = Services::Get().Compose) compose(start);
    }

    void MainWindow::ShowSendingBar(InfoBarSeverity severity, std::wstring const& text, Button const& action, int closeAfterSeconds)
    {
        SendingBar().Severity(severity);
        SendingBar().Message(text);
        SendingBar().ActionButton(action);
        SendingBar().IsOpen(true);
        m_sendingTimer.Stop();
        if (closeAfterSeconds > 0)
        {
            m_sendingTimer.Interval(std::chrono::seconds(closeAfterSeconds));
            m_sendingTick = [this] { SendingBar().IsOpen(false); };
            m_sendingTimer.Start();
        }
    }

    void MainWindow::OnOutgoingQueued(Core::Json::Value const& message)
    {
        auto number = [&](wchar_t const* name)
        {
            auto v = message.Find(name);
            return v ? static_cast<int64_t>(v->AsNumber().value_or(0)) : 0;
        };
        m_sendingOutbox = number(L"outbox");
        m_sendingDraft = number(L"draft");
        auto subject = message.Find(L"subject");
        m_sendingSubject = subject ? subject->AsString().value_or(L"") : L"";
        if (m_sendingSubject.empty()) m_sendingSubject = Strings::Get(L"NoSubject");
        int delay = static_cast<int>(number(L"delay"));

        Button undo{ nullptr };
        if (delay > 0)
        {
            undo = Button();
            undo.Content(box_value(Strings::Get(L"UndoButton")));
            undo.Click([this, id = m_sendingOutbox](auto&&, auto&&)
            {
                if (auto& cancel = Services::Get().CancelOutgoing) cancel(id);
            });
        }
        ShowSendingBar(InfoBarSeverity::Informational, Strings::Format(L"SendingMessage", { m_sendingSubject }), undo, 0);

        // Once the wait is over, Undo goes: it is out of the user's hands.
        if (delay > 0)
        {
            m_sendingTimer.Interval(std::chrono::seconds(delay));
            m_sendingTick = [this, id = m_sendingOutbox]
            {
                if (m_sendingOutbox == id && SendingBar().IsOpen()) SendingBar().ActionButton(nullptr);
            };
            m_sendingTimer.Start();
        }
    }

    void MainWindow::OnOutgoingResult(Core::Json::Value const& message)
    {
        auto outbox = message.Find(L"outbox");
        auto id = outbox ? static_cast<int64_t>(outbox->AsNumber().value_or(0)) : 0;
        if (!id) return; // refused before it was queued: the compose window says why
        auto ok = message.Find(L"ok");
        auto permanent = message.Find(L"permanent");
        auto error = message.Find(L"error");
        auto subject = message.Find(L"subject");
        auto draft = message.Find(L"draft");
        std::wstring title = subject ? subject->AsString().value_or(L"") : L"";
        if (title.empty()) title = Strings::Get(L"NoSubject");
        std::wstring why = error ? error->AsString().value_or(L"") : L"";
        m_sendingOutbox = id;

        if (ok && ok->AsBool().value_or(false))
        {
            ShowSendingBar(InfoBarSeverity::Success, Strings::Format(L"SentMessage", { title }), nullptr, 4);
            return;
        }
        if (permanent && permanent->AsBool().value_or(false))
        {
            // Back as a draft: Open shows it, with the reason.
            Button open;
            open.Content(box_value(Strings::Get(L"OpenDraft")));
            open.Click([this, draftId = draft ? static_cast<int64_t>(draft->AsNumber().value_or(0)) : 0, why](auto&&, auto&&)
            {
                SendingBar().IsOpen(false);
                Services::ComposeStart start;
                start.What = Services::ComposeStart::Kind::Draft;
                start.DraftId = draftId;
                start.Error = why;
                if (auto& compose = Services::Get().Compose) compose(start);
            });
            ShowSendingBar(InfoBarSeverity::Error, Strings::Format(L"SendFailed", { title, why }), open, 0);
            return;
        }
        ShowSendingBar(InfoBarSeverity::Warning, Strings::Format(L"NotSentYet", { title, why }), nullptr, 0);
    }

    void MainWindow::BuildAccountCards()
    {
        // What the user just did shows at once, from what was read last;
        // what the store says now follows. Read here, the addresses mail
        // seems forwarded from stood the window still for a second and more
        // at every mail synced while Settings was open.
        if (m_cardsData.Read) ShowAccountCards(m_cardsData);
        auto generation = ++m_cardsGeneration;
        std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), generation]
        {
            namespace Store = ::Kabelpost::Core::Store;
            AccountCardsData data;
            try
            {
                Store::MailStore own(Store::MailStore::DefaultPath(), true);
                for (auto& account : own.Accounts())
                {
                    AccountCardsData::Entry entry;
                    entry.Identities = own.Identities(account.Id);
                    entry.Suggested = own.SuggestedIdentities(account.Id);
                    entry.Dismissed = own.DismissedIdentities(account.Id);
                    entry.Account = std::move(account);
                    data.Accounts.push_back(std::move(entry));
                }
                data.Read = true;
            }
            catch (Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: account cards: " + e.Message);
            }
            if (!data.Read) return;
            dispatcher.TryEnqueue([weak, generation, data = std::move(data)]() mutable
            {
                auto self = weak.get();
                if (!self || generation != self->m_cardsGeneration) return;
                self->m_cardsData = std::move(data);
                if (self->SettingsView().Visibility() == Visibility::Visible) self->ShowAccountCards(self->m_cardsData);
            });
        }).detach();
    }

    void MainWindow::ShowAccountCards(AccountCardsData const& data)
    {
        namespace Ui = ::Kabelpost::Core::Ui;
        // Accounts gone from the store are removed: no longer shown going.
        std::erase_if(m_removingAccounts, [&](int64_t id)
        {
            return std::none_of(data.Accounts.begin(), data.Accounts.end(),
                                [&](auto const& entry) { return entry.Account.Id == id; });
        });

        // Everything the cards show - unchanged, they stay as they are,
        // whatever is open or focused in them.
        auto const& services = Services::Get();
        auto const& problems = services.Problems;
        std::vector<Ui::AddressReview> reviews;
        std::wstring shape;
        for (auto const& entry : data.Accounts)
        {
            auto const& account = entry.Account;
            auto problem = problems.find(account.Address);
            shape += std::to_wstring(account.Id) + L'\x1f' + account.Address + L'\x1f' +
                     Core::Json::FromUtf8(account.ImapHost) + L'\x1f' +
                     (::Kabelpost::Core::Providers::IsSignIn(account.Auth) ? L"s" : L"p") +
                     (m_removingAccounts.contains(account.Id) ? L"R" : L"") +
                     (services.Settings.MovePromotions.contains(account.Address) ? L"m" : L"") +
                     (services.Settings.ReadPromotions.contains(account.Address) ? L"r" : L"") +
                     (services.Settings.ReadSpam.contains(account.Address) ? L"j" : L"") +
                     (m_dismissedOpen.contains(account.Id) ? L"o" : L"") + L'\x1f' +
                     (problem != problems.end() ? problem->second.Text : L"") + L'\n';
            for (auto const& identity : entry.Identities)
                shape += L" " + std::to_wstring(identity.Id) + L'\x1f' + identity.Address + L'\x1f' +
                         Core::Json::FromUtf8(identity.SendRoute) + L'\x1f' + Core::Json::FromUtf8(identity.RelayHost) + L'\n';
            auto review = m_answers.Review(account.Id, entry.Suggested, entry.Dismissed);
            for (auto const& waiting : review.Waiting)
                shape += L" ?" + waiting.Address + L'\x1f' + std::to_wstring(waiting.Messages) + L'\n';
            for (auto const& dismissed : review.Dismissed) shape += L" -" + dismissed + L'\n';
            reviews.push_back(std::move(review));
        }
        if (shape == m_cardsShape && AccountCards().Children().Size() > 0) return;
        m_cardsShape = shape;

        RefilterSettingsSoon();
        AccountCards().Children().Clear();
        size_t index = 0;
        for (size_t at = 0; at < data.Accounts.size(); ++at)
        {
            auto const& account = data.Accounts[at].Account;
            auto card = make<SettingsCard>();
            card.Header(account.Address);
            card.Glyph(L"\uE715");
            // Room between one account, with its addresses under it, and the next.
            if (index > 0) card.Margin(ThicknessHelper::FromLengths(0, 24, 0, 0));

            // Being removed, its mail with it - seconds on a large account:
            // a spinner and what it is doing, in place of what it offers.
            if (m_removingAccounts.contains(account.Id))
            {
                card.Description(Strings::Get(L"RemovingAccount"));
                ProgressRing ring;
                ring.IsActive(true);
                ring.Width(20);
                ring.Height(20);
                Automation::AutomationProperties::SetName(ring, hstring{ Strings::Get(L"RemovingAccount") });
                card.Content(ring);
                AccountCards().Children().Append(card);
                ++index;
                continue;
            }

            auto problem = problems.find(account.Address);
            auto server = ::Kabelpost::Core::Json::FromUtf8(account.ImapHost);
            card.Description(problem != problems.end() ? Strings::Format(L"AccountStatusProblem", { problem->second.Text })
                                                       : Strings::Format(L"AccountStatusOk", { server }));

            StackPanel actions;
            actions.Orientation(Orientation::Horizontal);
            actions.Spacing(8);
            if (::Kabelpost::Core::Providers::IsSignIn(account.Auth))
            {
                Button again;
                again.Content(box_value(Strings::Get(L"SignInAgain")));
                again.Click([this, id = account.Id](auto&&, auto&&) { SignInAgain(id); });
                actions.Children().Append(again);
            }
            else
            {
                Button change;
                change.Content(box_value(Strings::Get(L"ChangePassword")));
                change.Flyout(MakePasswordFlyout(account.Id, account.Address));
                actions.Children().Append(change);
            }
            Button addAddress;
            addAddress.Content(box_value(Strings::Get(L"AddAddress")));
            addAddress.Flyout(MakeAddAddressFlyout(account.Id));
            actions.Children().Append(addAddress);

            Button remove;
            remove.Content(box_value(Strings::Get(L"RemoveAccount")));
            remove.Click([this, id = account.Id, address = account.Address](auto&&, auto&&) { ConfirmRemove(id, address); });
            Automation::AutomationProperties::SetName(remove, hstring{ Strings::Get(L"RemoveAccount") + L" " + account.Address });
            actions.Children().Append(remove);
            card.Content(actions);
            AccountCards().Children().Append(card);
            ++index;

            // Its forwarded addresses, indented under it.
            for (auto const& identity : data.Accounts[at].Identities)
            {
                auto sub = make<SettingsCard>();
                sub.Header(identity.Address);
                sub.Glyph(L"\uE72A");
                sub.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
                sub.Description(identity.SendRoute == "relay"
                                    ? Strings::Format(L"IdentityViaRelay", { account.Address, Core::Json::FromUtf8(identity.RelayHost) })
                                    : Strings::Format(L"IdentityViaHost", { account.Address }));
                StackPanel buttons;
                buttons.Orientation(Orientation::Horizontal);
                buttons.Spacing(8);
                Button change;
                change.Content(box_value(Strings::Get(L"EditIdentity")));
                change.Click([this, id = identity.Id, accountId = account.Id, address = identity.Address](auto&&, auto&&)
                {
                    EditIdentity(id, accountId, address);
                });
                Button drop;
                drop.Content(box_value(Strings::Get(L"RemoveAccount")));
                Automation::AutomationProperties::SetName(drop, hstring{ Strings::Get(L"RemoveAccount") + L" " + identity.Address });
                drop.Click([id = identity.Id](auto&&, auto&&)
                {
                    if (auto& remove = Services::Get().RemoveIdentity) remove(id);
                });
                buttons.Children().Append(change);
                buttons.Children().Append(drop);
                sub.Content(buttons);
                AccountCards().Children().Append(sub);
            }

            // Its promotions moved out of the Inbox on the server.
            {
                auto move = make<SettingsCard>();
                move.Header(Strings::Get(L"MovePromotionsHeader"));
                move.Description(Strings::Get(L"MovePromotionsText"));
                move.Glyph(L"\uE719");
                move.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
                ToggleSwitch toggle;
                toggle.OnContent(box_value(L""));
                toggle.OffContent(box_value(L""));
                toggle.MinWidth(0);
                toggle.IsOn(Services::Get().Settings.MovePromotions.contains(account.Address));
                Automation::AutomationProperties::SetName(toggle, hstring{ Strings::Get(L"MovePromotionsHeader") + L" " + account.Address });
                toggle.Toggled([weak = make_weak(toggle), address = account.Address](auto&&, auto&&)
                {
                    auto toggle = weak.get();
                    if (!toggle) return;
                    auto& services = Services::Get();
                    if (toggle.IsOn()) services.Settings.MovePromotions.insert(address);
                    else services.Settings.MovePromotions.erase(address);
                    services.SaveAndNotify();
                });
                move.Content(toggle);
                AccountCards().Children().Append(move);
            }
            // Its promotions marked read as they come.
            {
                auto read = make<SettingsCard>();
                read.Header(Strings::Get(L"ReadPromotionsHeader"));
                read.Description(Strings::Get(L"ReadPromotionsText"));
                read.Glyph(L"\uE8C3");
                read.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
                ToggleSwitch toggle;
                toggle.OnContent(box_value(L""));
                toggle.OffContent(box_value(L""));
                toggle.MinWidth(0);
                toggle.IsOn(Services::Get().Settings.ReadPromotions.contains(account.Address));
                Automation::AutomationProperties::SetName(toggle, hstring{ Strings::Get(L"ReadPromotionsHeader") + L" " + account.Address });
                toggle.Toggled([weak = make_weak(toggle), address = account.Address](auto&&, auto&&)
                {
                    auto toggle = weak.get();
                    if (!toggle) return;
                    auto& services = Services::Get();
                    if (toggle.IsOn()) services.Settings.ReadPromotions.insert(address);
                    else services.Settings.ReadPromotions.erase(address);
                    services.SaveAndNotify();
                });
                read.Content(toggle);
                AccountCards().Children().Append(read);
            }
            // Its Spam marked read as it comes.
            {
                auto spam = make<SettingsCard>();
                spam.Header(Strings::Get(L"ReadSpamHeader"));
                spam.Description(Strings::Get(L"ReadSpamText"));
                spam.Glyph(L"\uE730");
                spam.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
                ToggleSwitch toggle;
                toggle.OnContent(box_value(L""));
                toggle.OffContent(box_value(L""));
                toggle.MinWidth(0);
                toggle.IsOn(Services::Get().Settings.ReadSpam.contains(account.Address));
                Automation::AutomationProperties::SetName(toggle, hstring{ Strings::Get(L"ReadSpamHeader") + L" " + account.Address });
                toggle.Toggled([weak = make_weak(toggle), address = account.Address](auto&&, auto&&)
                {
                    auto toggle = weak.get();
                    if (!toggle) return;
                    auto& services = Services::Get();
                    if (toggle.IsOn()) services.Settings.ReadSpam.insert(address);
                    else services.Settings.ReadSpam.erase(address);
                    services.SaveAndNotify();
                });
                spam.Content(toggle);
                AccountCards().Children().Append(spam);
            }

            AppendAddressReview(account.Id, account.Address, reviews[at]);
        }

        // Another account: a page of its own under Settings.
        auto add = make<SettingsCard>();
        add.Header(Strings::Get(L"AddAccount"));
        if (index > 0) add.Margin(ThicknessHelper::FromLengths(0, 24, 0, 0));
        add.Glyph(L"");
        Button addButton;
        addButton.Content(box_value(Strings::Get(L"AddButton")));
        Automation::AutomationProperties::SetName(addButton, hstring{ Strings::Get(L"AddAccount") });
        addButton.Click([this](auto&&, auto&&) { ShowAddAccount(); });
        add.Content(addButton);
        AccountCards().Children().Append(add);
    }

    void MainWindow::AnswerAddress(int64_t accountId, std::wstring const& address, ::Kabelpost::Core::Ui::AddressAnswers::Answer answer)
    {
        using Answer = ::Kabelpost::Core::Ui::AddressAnswers::Answer;
        // Shown at once; the host stores it in the background, which may
        // take a moment while it is busy with the mail.
        m_answers.Give(accountId, address, answer);
        auto& services = Services::Get();
        switch (answer)
        {
        case Answer::ShowApart:
        {
            auto identity = Core::Json::Value::MakeObject();
            identity.Set(L"account", static_cast<double>(accountId));
            identity.Set(L"address", address);
            identity.Set(L"hide", true);
            identity.Set(L"route", L"host");
            if (services.SaveIdentity) services.SaveIdentity(identity, L"");
            break;
        }
        case Answer::NotMine:
            if (services.DismissIdentity) services.DismissIdentity(accountId, address);
            break;
        case Answer::Undo:
            if (services.UndismissIdentity) services.UndismissIdentity(accountId, address);
            break;
        }
        UpdateIdentityBar();
        if (SettingsView().Visibility() == Visibility::Visible) BuildAccountCards();
    }

    void MainWindow::StopShowingApart(int64_t identityId, int64_t accountId, std::wstring const& address)
    {
        auto& services = Services::Get();
        // Looking at it: to where its mail goes now, the account's Inbox.
        if (::Kabelpost::Core::Ui::AddressOfTag(m_view.Current()) == address)
        {
            std::wstring account;
            for (auto const& shown : m_shownAddresses)
                if (shown.Address == address) account = shown.Via;
            if (!account.empty())
                if (auto inbox = RevealItem(::Kabelpost::Core::Ui::TagOfFolder(account, L"inbox")))
                    Nav().SelectedItem(inbox);
        }
        if (services.RemoveIdentity) services.RemoveIdentity(identityId);
        // Off the left side now, not once the host has counted the mail
        // again - seconds, on a large store. The account's counts follow
        // with the count.
        m_goneAddresses[address] = GetTickCount64();
        BuildNavigation();
        // Not offered again to be shown apart, which it would be at once;
        // Settings lists it with the rest, to be asked about again there.
        AnswerAddress(accountId, address, ::Kabelpost::Core::Ui::AddressAnswers::Answer::NotMine);
    }

    void MainWindow::BuildPanelAddresses()
    {
        RefilterSettingsSoon();
        // Each address in the taskbar panel, with the folders it lists, in
        // the order of the left side - with one address there is nothing to
        // choose. Made once; a change of settings (a box ticked here, too)
        // only sets the boxes, so nothing opens or closes again.
        auto& services = Services::Get();
        bool several = services.Mail.Identities.size() > 1;
        PanelAddressesCard().Visibility(several ? Visibility::Visible : Visibility::Collapsed);

        std::wstring structure;
        if (several)
            for (size_t at : services.Mail.InOrder(services.Settings.AddressOrder))
            {
                auto const& identity = services.Mail.Identities[at];
                structure += identity.Address + L"\n";
                for (auto const& folder : identity.Folders) structure += L" " + folder.Key + L"=" + FolderName(folder) + L"\n";
            }
        if (structure == m_panelStructure)
        {
            UpdatePanelAddresses();
            return;
        }
        m_panelStructure = structure;
        m_panelRows.clear();
        PanelAddresses().Children().Clear();
        if (!several) return;

        for (size_t at : services.Mail.InOrder(services.Settings.AddressOrder))
        {
            auto const& identity = services.Mail.Identities[at];
            auto address = identity.Address;
            PanelRow row;
            row.Address = address;

            // The address, opened out into its folders and labels to tick.
            Expander expander;
            expander.HorizontalAlignment(HorizontalAlignment::Stretch);
            expander.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            expander.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
            expander.IsExpanded(m_panelOpen.contains(address));
            expander.Expanding([this, address](auto&&, auto&&) { m_panelOpen.insert(address); });
            expander.Collapsed([this, address](auto&&, auto&&) { m_panelOpen.erase(address); });

            Grid header;
            header.ColumnDefinitions().Append(ColumnDefinition());
            ColumnDefinition chosenColumn;
            chosenColumn.Width(GridLengthHelper::Auto());
            header.ColumnDefinitions().Append(chosenColumn);
            TextBlock name;
            name.Text(address);
            name.TextTrimming(TextTrimming::CharacterEllipsis);
            name.VerticalAlignment(VerticalAlignment::Center);
            header.Children().Append(name);
            TextBlock shows;
            shows.Margin(ThicknessHelper::FromLengths(12, 0, 0, 0));
            shows.VerticalAlignment(VerticalAlignment::Center);
            shows.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Media::Brush>());
            Grid::SetColumn(shows, 1);
            header.Children().Append(shows);
            expander.Header(header);
            row.Shows = shows;

            StackPanel boxes;
            for (auto const& folder : identity.Folders)
            {
                if (folder.Key == L"all" || folder.Key == L"flagged") continue;
                CheckBox box;
                box.Content(box_value(hstring{ FolderName(folder) }));
                auto key = folder.Key;
                auto changed = [this, address, key](Windows::Foundation::IInspectable const& sender, RoutedEventArgs const&)
                {
                    if (m_settingPanel) return; // set from the settings, not ticked
                    auto& s = Services::Get();
                    ::Kabelpost::Core::Ui::SetPanelFolder(s.Settings, address, key, sender.as<CheckBox>().IsChecked().Value());
                    s.SaveAndNotify();
                    UpdatePanelAddresses();
                };
                box.Checked(changed);
                box.Unchecked(changed);
                boxes.Children().Append(box);
                row.Boxes.emplace_back(key, box);
                row.Names.emplace_back(key, FolderName(folder));
            }
            expander.Content(boxes);
            PanelAddresses().Children().Append(expander);
            m_panelRows.push_back(std::move(row));
        }
        UpdatePanelAddresses();
    }

    void MainWindow::UpdatePanelAddresses()
    {
        // The boxes as the settings have them, and beside each address what
        // it lists: "Inbox", "Inbox, Promotions" - or Off.
        auto const& settings = Services::Get().Settings;
        m_settingPanel = true;
        for (auto const& row : m_panelRows)
        {
            auto chosen = ::Kabelpost::Core::Ui::PanelFoldersOf(settings, row.Address);
            auto has = [&](std::wstring const& key) { return std::find(chosen.begin(), chosen.end(), key) != chosen.end(); };
            for (auto const& [key, box] : row.Boxes)
                if (box.IsChecked().Value() != has(key)) box.IsChecked(has(key));
            std::wstring summary;
            for (auto const& [key, name] : row.Names)
                if (has(key)) summary += (summary.empty() ? L"" : L", ") + name;
            row.Shows.Text(summary.empty() ? Strings::Get(L"Off") : summary);
        }
        m_settingPanel = false;
    }

    void MainWindow::AppendAddressReview(int64_t accountId, std::wstring const& accountAddress,
                                         ::Kabelpost::Core::Ui::AddressReview const& review)
    {
        // The addresses mail seems forwarded from, all of them - the bar
        // over the mail asks about one at a time - and those said no to, to
        // be taken back.

        for (auto const& suggested : review.Waiting)
        {
            auto card = make<SettingsCard>();
            card.Header(suggested.Address);
            card.Glyph(L"");
            card.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
            card.Description(Strings::Format(L"SuggestedAddressText", { std::to_wstring(suggested.Messages), accountAddress }));
            StackPanel buttons;
            buttons.Orientation(Orientation::Horizontal);
            buttons.Spacing(8);
            Button apart;
            apart.Content(box_value(Strings::Get(L"IdentityShowApart")));
            Automation::AutomationProperties::SetName(apart, hstring{ Strings::Get(L"IdentityShowApart") + L" " + suggested.Address });
            apart.Click([this, accountId, address = suggested.Address](auto&&, auto&&)
            {
                AnswerAddress(accountId, address, ::Kabelpost::Core::Ui::AddressAnswers::Answer::ShowApart);
            });
            Button notMine;
            notMine.Content(box_value(Strings::Get(L"IdentityNotMine")));
            Automation::AutomationProperties::SetName(notMine, hstring{ Strings::Get(L"IdentityNotMine") + L" " + suggested.Address });
            notMine.Click([this, accountId, address = suggested.Address](auto&&, auto&&)
            {
                AnswerAddress(accountId, address, ::Kabelpost::Core::Ui::AddressAnswers::Answer::NotMine);
            });
            buttons.Children().Append(apart);
            buttons.Children().Append(notMine);
            card.Content(buttons);
            AccountCards().Children().Append(card);
        }

        if (review.Dismissed.empty()) return;
        Expander dismissed;
        dismissed.Header(box_value(hstring{ Strings::Format(L"DismissedAddresses", { std::to_wstring(review.Dismissed.size()) }) }));
        dismissed.HorizontalAlignment(HorizontalAlignment::Stretch);
        dismissed.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        dismissed.Margin(ThicknessHelper::FromLengths(32, 0, 0, 0));
        // Opened out again after the list is drawn anew - an Undo redraws it.
        dismissed.IsExpanded(m_dismissedOpen.contains(accountId));
        dismissed.Expanding([this, accountId](auto&&, auto&&) { m_dismissedOpen.insert(accountId); });
        dismissed.Collapsed([this, accountId](auto&&, auto&&) { m_dismissedOpen.erase(accountId); });
        StackPanel list;
        list.Spacing(4);
        for (auto const& address : review.Dismissed)
        {
            Grid row;
            row.ColumnDefinitions().Append(ColumnDefinition());
            ColumnDefinition buttonColumn;
            buttonColumn.Width(GridLengthHelper::Auto());
            row.ColumnDefinitions().Append(buttonColumn);
            TextBlock text;
            text.Text(address);
            text.TextTrimming(TextTrimming::CharacterEllipsis);
            text.VerticalAlignment(VerticalAlignment::Center);
            row.Children().Append(text);
            Button undo;
            undo.Content(box_value(Strings::Get(L"UndoButton")));
            Automation::AutomationProperties::SetName(undo, hstring{ Strings::Get(L"UndoButton") + L" " + address });
            undo.Click([this, accountId, address](auto&&, auto&&)
            {
                AnswerAddress(accountId, address, ::Kabelpost::Core::Ui::AddressAnswers::Answer::Undo);
            });
            Grid::SetColumn(undo, 1);
            row.Children().Append(undo);
            list.Children().Append(row);
        }
        dismissed.Content(list);
        AccountCards().Children().Append(dismissed);
    }

    void MainWindow::ShowAddAccount()
    {
        // Under Settings: Settings stays selected on the left, and Back
        // returns to where it was opened from.
        m_view.NavigateToAdd();
        m_quietSelection = true;
        Nav().SelectedItem(NavSettings());
        m_quietSelection = false;
        AppTitleBar().IsBackButtonEnabled(m_view.CanGoBack());
        AddAccountView().Reset();
        Show(View::AddAccount);
    }

    void MainWindow::UpdateIdentityBar()
    {
        // Offered in an account's own folders only - and asked for off this
        // thread: on a large mailbox the question takes half a second, and
        // the window would stand still meanwhile. The bar stays as it is
        // until the answer comes; an answer overtaken by another is dropped.
        auto generation = ++m_identityGeneration;
        auto store = Services::Get().Store();
        int64_t accountId = 0;
        std::wstring accountAddress;
        if (store && m_search.empty())
        {
            try
            {
                for (auto const& account : store->Accounts())
                    if (_wcsicmp(account.Address.c_str(), m_address.c_str()) == 0)
                    {
                        accountId = account.Id;
                        accountAddress = account.Address;
                    }
            }
            catch (Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: " + e.Message);
            }
        }
        if (!accountId)
        {
            m_suggested.clear();
            m_suggestedAccount = 0;
            IdentityBar().IsOpen(false);
            return;
        }

        std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), generation, accountId, accountAddress]
        {
            std::vector<std::pair<std::wstring, int>> suggested;
            std::vector<std::wstring> dismissed;
            try
            {
                Core::Store::MailStore own(Core::Store::MailStore::DefaultPath(), true);
                suggested = own.SuggestedIdentities(accountId);
                dismissed = own.DismissedIdentities(accountId);
            }
            catch (Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: " + e.Message);
            }
            dispatcher.TryEnqueue([weak, generation, accountId, accountAddress, suggested = std::move(suggested),
                                   dismissed = std::move(dismissed)]
            {
                auto self = weak.get();
                if (!self || generation != self->m_identityGeneration) return;
                self->ShowIdentitySuggestion(accountId, accountAddress, suggested, dismissed);
            });
        }).detach();
    }

    void MainWindow::ShowIdentitySuggestion(int64_t accountId, std::wstring const& accountAddress,
                                            std::vector<std::pair<std::wstring, int>> const& suggested,
                                            std::vector<std::wstring> const& dismissed)
    {
        auto review = m_answers.Review(accountId, suggested, dismissed);
        if (!review.Bar)
        {
            m_suggested.clear();
            m_suggestedAccount = 0;
            IdentityBar().IsOpen(false);
            return;
        }
        m_suggested = review.Bar->Address;
        m_suggestedAccount = accountId;
        IdentityBar().Title(Strings::Format(L"IdentitySuggestTitle", { m_suggested }));
        IdentityBar().Message(Strings::Format(L"IdentitySuggestText",
                                              { std::to_wstring(review.Bar->Messages), m_suggested, accountAddress }));
        IdentityBar().IsOpen(true);
    }

    Flyout MainWindow::MakeAddAddressFlyout(int64_t accountId)
    {
        Flyout flyout;
        StackPanel panel;
        panel.Spacing(8);
        panel.Width(320);
        TextBlock text;
        text.Text(Strings::Get(L"AddAddressText"));
        text.TextWrapping(TextWrapping::Wrap);
        TextBox box;
        box.Header(box_value(Strings::Get(L"AddAddressHeader")));
        Button add;
        add.Content(box_value(Strings::Get(L"AddButton")));
        add.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Microsoft::UI::Xaml::Style>());
        auto submit = [accountId, box, flyout]
        {
            std::wstring address{ box.Text() };
            if (address.empty()) return;
            auto identity = Core::Json::Value::MakeObject();
            identity.Set(L"account", static_cast<double>(accountId));
            identity.Set(L"address", address);
            identity.Set(L"hide", true);
            identity.Set(L"route", L"host");
            if (auto& save = Services::Get().SaveIdentity) save(identity, L"");
            box.Text(L"");
            flyout.Hide();
        };
        add.Click([submit](auto&&, auto&&) { submit(); });
        box.KeyDown([submit](auto&&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter) submit();
        });
        panel.Children().Append(text);
        panel.Children().Append(box);
        panel.Children().Append(add);
        flyout.Content(panel);
        return flyout;
    }

    fire_and_forget MainWindow::EditIdentity(int64_t identityId, int64_t accountId, std::wstring address)
    {
        auto strong = get_strong();
        auto store = Services::Get().Store();
        if (!store) co_return;
        auto identity = store->Identity(identityId);
        auto account = store->Account(accountId);
        if (!identity || !account) co_return;

        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(hstring{ address }));
        StackPanel panel;
        panel.Spacing(12);
        panel.MinWidth(440);

        TextBox name;
        name.Header(box_value(Strings::Get(L"IdentityNameHeader")));
        name.Text(identity->DisplayName);
        name.PlaceholderText(account->DisplayName);

        CheckBox apart;
        apart.Content(box_value(hstring{ Strings::Format(L"IdentityHide", { account->Address }) }));
        apart.IsChecked(identity->HideInPrimary);

        RadioButtons route;
        route.Header(box_value(Strings::Get(L"IdentityRouteHeader")));
        auto option = [](std::wstring const& text)
        {
            TextBlock block;
            block.Text(text);
            block.TextWrapping(TextWrapping::Wrap);
            return block;
        };
        route.Items().Append(option(Strings::Format(L"RouteHost", { account->Address, address })));
        route.Items().Append(option(Strings::Format(L"RouteRelay", { address })));
        route.SelectedIndex(identity->SendRoute == "relay" ? 1 : 0);

        // The relay's settings, and what setting one up takes.
        StackPanel relay;
        relay.Spacing(8);
        TextBlock guide;
        auto at = address.find(L'@');
        guide.Text(Strings::Format(L"RelayGuide", { address, at == std::wstring::npos ? address : address.substr(at + 1) }));
        guide.TextWrapping(TextWrapping::Wrap);
        guide.Style(Application::Current().Resources().Lookup(box_value(L"SecondaryCaption")).as<Microsoft::UI::Xaml::Style>());
        TextBox host;
        host.Header(box_value(Strings::Get(L"RelayHostHeader")));
        host.Text(Core::Json::FromUtf8(identity->RelayHost));
        host.PlaceholderText(L"mail.smtp2go.com");
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        NumberBox port;
        port.Header(box_value(Strings::Get(L"RelayPortHeader")));
        port.Minimum(1);
        port.Maximum(65535);
        port.Value(identity->RelayPort);
        port.Width(120);
        ComboBox security;
        security.Header(box_value(Strings::Get(L"RelaySecurityHeader")));
        security.Items().Append(box_value(L"STARTTLS"));
        security.Items().Append(box_value(L"SSL/TLS"));
        security.SelectedIndex(identity->RelaySecurity == "tls" ? 1 : 0);
        security.MinWidth(140);
        row.Children().Append(port);
        row.Children().Append(security);
        TextBox user;
        user.Header(box_value(Strings::Get(L"RelayUserHeader")));
        user.Text(Core::Json::FromUtf8(identity->RelayUser));
        PasswordBox password;
        password.Header(box_value(Strings::Get(L"RelayPasswordHeader")));
        if (identity->SendRoute == "relay") password.PlaceholderText(Strings::Get(L"RelayPasswordKeep"));
        relay.Children().Append(guide);
        relay.Children().Append(host);
        relay.Children().Append(row);
        relay.Children().Append(user);
        relay.Children().Append(password);
        relay.Visibility(route.SelectedIndex() == 1 ? Visibility::Visible : Visibility::Collapsed);
        route.SelectionChanged([route, relay](auto&&, auto&&)
        {
            relay.Visibility(route.SelectedIndex() == 1 ? Visibility::Visible : Visibility::Collapsed);
        });

        TextBlock status;
        status.TextWrapping(TextWrapping::Wrap);
        panel.Children().Append(name);
        panel.Children().Append(apart);
        panel.Children().Append(route);
        panel.Children().Append(relay);
        panel.Children().Append(status);
        ScrollViewer scroll;
        scroll.Content(panel);
        dialog.Content(scroll);
        dialog.PrimaryButtonText(Strings::Get(L"Save"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);

        // Saved by the host - after trying the relay - and closed when it
        // says so.
        dialog.PrimaryButtonClick([=, this](ContentDialog const&, ContentDialogButtonClickEventArgs const& args)
        {
            args.Cancel(true);
            auto value = Core::Json::Value::MakeObject();
            value.Set(L"id", static_cast<double>(identityId));
            value.Set(L"account", static_cast<double>(accountId));
            value.Set(L"address", address);
            value.Set(L"displayName", std::wstring(name.Text()));
            value.Set(L"hide", apart.IsChecked() && apart.IsChecked().Value());
            value.Set(L"route", route.SelectedIndex() == 1 ? L"relay" : L"host");
            value.Set(L"relayHost", std::wstring(host.Text()));
            value.Set(L"relayPort", static_cast<int>(port.Value()));
            value.Set(L"relaySecurity", security.SelectedIndex() == 1 ? L"tls" : L"starttls");
            value.Set(L"relayUser", std::wstring(user.Text()));
            status.Text(Strings::Get(L"Checking"));
            m_identityDialog = dialog;
            m_identityStatus = status;
            m_identityPending = address;
            if (auto& save = Services::Get().SaveIdentity) save(value, std::wstring(password.Password()));
        });
        co_await dialog.ShowAsync();
        m_identityDialog = nullptr;
        m_identityStatus = nullptr;
        m_identityPending.clear();
    }

    void MainWindow::OnIdentityResult(Core::Json::Value const& message)
    {
        auto address = message.Find(L"address");
        auto ok = message.Find(L"ok");
        // A suggested address shown apart, not saved after all: suggested
        // again, as the store has it.
        if (address && !(ok && ok->AsBool().value_or(false)) && m_answers.Pending())
        {
            m_answers.Forget(address->AsString().value_or(L""));
            UpdateIdentityBar();
            if (SettingsView().Visibility() == Visibility::Visible) BuildAccountCards();
        }
        if (!m_identityDialog || !address || address->AsString().value_or(L"") != m_identityPending) return;
        if (ok && ok->AsBool().value_or(false))
        {
            m_identityDialog.Hide();
            return;
        }
        auto error = message.Find(L"error");
        m_identityStatus.Text(error ? error->AsString().value_or(L"") : L"");
    }

    Flyout MainWindow::MakePasswordFlyout(int64_t accountId, std::wstring const& address)
    {
        Flyout flyout;
        StackPanel panel;
        panel.Spacing(8);
        panel.Width(300);

        PasswordBox box;
        box.Header(box_value(Strings::Get(L"NewPassword")));
        TextBlock status;
        status.TextWrapping(TextWrapping::Wrap);
        status.Visibility(Visibility::Collapsed);
        Button save;
        save.Content(box_value(Strings::Get(L"Save")));
        save.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Microsoft::UI::Xaml::Style>());

        auto submit = [this, accountId, address, box, status, flyout]
        {
            std::wstring password{ box.Password() };
            if (password.empty()) return;
            // Tried on the server before it replaces the saved one.
            m_passwordFor = address;
            m_passwordStatus = status;
            m_passwordFlyout = flyout;
            status.Text(Strings::Get(L"Checking"));
            status.Visibility(Visibility::Visible);
            if (auto& change = Services::Get().ChangePassword) change(accountId, password);
        };
        save.Click([submit](auto&&, auto&&) { submit(); });
        box.KeyDown([submit](auto&&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() == Windows::System::VirtualKey::Enter) submit();
        });

        panel.Children().Append(box);
        panel.Children().Append(status);
        panel.Children().Append(save);
        flyout.Content(panel);
        return flyout;
    }

    void MainWindow::OnAccountResult(::Kabelpost::Core::Json::Value const& message)
    {
        auto address = message.Find(L"address");
        if (!m_passwordStatus || !address || address->AsString().value_or(L"") != m_passwordFor) return;
        auto ok = message.Find(L"ok");
        if (ok && ok->AsBool().value_or(false))
        {
            m_passwordFlyout.Hide();
            m_passwordStatus = nullptr;
            m_passwordFlyout = nullptr;
            m_passwordFor.clear();
            return;
        }
        auto error = message.Find(L"error");
        auto auth = message.Find(L"authFailed");
        m_passwordStatus.Text(Strings::Format(auth && auth->AsBool().value_or(false) ? L"PasswordRejected" : L"CouldNotConnect",
                                              { error ? error->AsString().value_or(L"") : L"" }));
    }

    fire_and_forget MainWindow::ConfirmRemove(int64_t accountId, std::wstring address)
    {
        auto strong = get_strong();
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(hstring{ Strings::Format(L"RemoveTitle", { address }) }));
        TextBlock text;
        text.Text(Strings::Get(L"RemoveText"));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(Strings::Get(L"RemoveAccount"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;
        if (auto& remove = Services::Get().RemoveAccount) remove(accountId);
        // Shown going at once; the card goes once the count is made
        // without it.
        m_removingAccounts.insert(accountId);
        BuildAccountCards();
    }

    fire_and_forget MainWindow::SignInAgain(int64_t accountId, bool browser)
    {
        auto strong = get_strong();
        auto store = Services::Get().Store();
        auto account = store ? store->Account(accountId) : std::nullopt;
        if (!account) co_return;

        // Signed in in the browser before: there again, as the same account.
        namespace Credentials = ::Kabelpost::Native::Credentials;
        auto target = Credentials::SignInTarget(account->Auth, account->Address);
        if (browser || Credentials::Read(target) || account->Auth != "microsoft")
        {
            auto userName = ::Kabelpost::Core::Json::FromUtf8(account->UserName);
            std::string done = "<!doctype html><html><head><meta charset=\"utf-8\"><title>Kabelpost</title></head>"
                               "<body style=\"font-family:'Segoe UI',sans-serif;margin:48px;color:#1b1b1b\"><p>" +
                               ::Kabelpost::Core::Json::ToUtf8(Strings::Get(L"BrowserSignedIn")) + "</p></body></html>";
            std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), accountId, target, userName, done,
                         service = account->Auth]
            {
                std::atomic<bool> cancel{ false };
                auto tokens = ::Kabelpost::Native::BrowserSignIn::SignIn(service, userName, done, cancel);
                bool same = tokens.Ok && _wcsicmp(tokens.UserName.c_str(), userName.c_str()) == 0;
                if (!tokens.Ok) ::Kabelpost::Trace::Log(L"sign-in again: not signed in - " + tokens.Error);
                else if (same) ::Kabelpost::Trace::Log(L"sign-in again: account " + std::to_wstring(accountId) + L" signed in");
                if (same) Credentials::Save(target, userName, tokens.RefreshToken);
                else if (tokens.Ok) ::Kabelpost::Trace::Log(L"sign-in again: a different account signed in; not kept");
                SecureZeroMemory(tokens.RefreshToken.data(), tokens.RefreshToken.size());
                if (!same) return;
                dispatcher.TryEnqueue([weak, accountId]
                {
                    if (weak.get())
                        if (auto& retry = Services::Get().RetryAccount) retry(accountId);
                });
            }).detach();
            co_return;
        }

        namespace SignIn = ::Kabelpost::Native::MicrosoftSignIn;
        SignIn::TokenResult token;
        auto hwnd = GetWindowFromWindowId(AppWindow().Id());
        co_await SignIn::GetMailTokenAsync(SignIn::AuthorityFor(account->Address), hwnd, token,
                                           ::Kabelpost::Core::Json::FromUtf8(account->UserName));
        if (token.Ok)
        {
            if (auto& retry = Services::Get().RetryAccount) retry(accountId);
        }
    }

    NavigationViewItem MainWindow::FindItem(std::wstring const& tag)
    {
        std::function<NavigationViewItem(Windows::Foundation::Collections::IVector<Windows::Foundation::IInspectable> const&)> search;
        search = [&](auto const& items) -> NavigationViewItem
        {
            for (auto const& entry : items)
            {
                auto item = entry.try_as<NavigationViewItem>();
                if (!item) continue;
                if (TagOf(item) == tag) return item;
                if (auto child = search(item.MenuItems())) return child;
            }
            return nullptr;
        };
        if (auto item = search(Nav().MenuItems())) return item;
        return search(Nav().FooterMenuItems());
    }

    void MainWindow::GoBack()
    {
        // A message open on a narrow window closes first, as a page would.
        if (m_narrow && m_reading)
        {
            MessageList().SelectedIndex(-1);
            SetReading(false);
            return;
        }

        // The model says where; the left side follows - its selection raises
        // no new step, the model being there already.
        if (auto tag = m_view.Back([this](std::wstring const& t) { return static_cast<bool>(FindItem(t)); }))
        {
            auto item = FindItem(*tag);
            if (auto parent = FindItem(::Kabelpost::Core::Ui::FolderOfTag(*tag)
                                           ? ::Kabelpost::Core::Ui::TagOfAddress(::Kabelpost::Core::Ui::AddressOfTag(*tag))
                                           : L""))
                parent.IsExpanded(true);
            // Selected already - Settings, under Add account - selecting it
            // changes nothing, so it is shown here.
            if (Nav().SelectedItem() == item) OnSelectionChanged(item);
            else Nav().SelectedItem(item);
        }
        AppTitleBar().IsBackButtonEnabled(m_view.CanGoBack());
    }

    void MainWindow::SetupTitleBar()
    {
        // The title bar is WinUI's control, the caption buttons stay Windows'
        // own, snap layouts and all.
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());
        AppWindow().TitleBar().PreferredHeightOption(TitleBarHeightOption::Tall);

        // The caption buttons are drawn by Windows for the SYSTEM theme; when
        // the window's own theme differs they vanish into the background, so
        // they are recoloured from the window's theme whenever it changes.
        auto paintCaption = [this]
        {
            bool dark = Root().ActualTheme() == ElementTheme::Dark;
            auto titleBar = AppWindow().TitleBar();
            Windows::UI::Color text = dark ? Windows::UI::Color{ 255, 255, 255, 255 } : Windows::UI::Color{ 228, 0, 0, 0 };
            Windows::UI::Color dim = dark ? Windows::UI::Color{ 93, 255, 255, 255 } : Windows::UI::Color{ 92, 0, 0, 0 };
            Windows::UI::Color hover = dark ? Windows::UI::Color{ 15, 255, 255, 255 } : Windows::UI::Color{ 9, 0, 0, 0 };
            Windows::UI::Color press = dark ? Windows::UI::Color{ 10, 255, 255, 255 } : Windows::UI::Color{ 6, 0, 0, 0 };
            titleBar.ButtonForegroundColor(text);
            titleBar.ButtonHoverForegroundColor(text);
            titleBar.ButtonPressedForegroundColor(dim);
            titleBar.ButtonInactiveForegroundColor(dim);
            titleBar.ButtonBackgroundColor(Windows::UI::Colors::Transparent());
            titleBar.ButtonInactiveBackgroundColor(Windows::UI::Colors::Transparent());
            titleBar.ButtonHoverBackgroundColor(hover);
            titleBar.ButtonPressedBackgroundColor(press);
        };
        Root().ActualThemeChanged([this, paintCaption](auto&&, auto&&)
        {
            paintCaption();
            // The message open, shown again in the new theme's colours.
            PaintReading();
            if (m_webReady && !m_shownHtml.empty() && BodyView().Visibility() == Visibility::Visible)
                ShowPage(m_pageMail, m_pageStatus, m_pageImages);
        });
        Root().Loaded([paintCaption](auto&&, auto&&) { paintCaption(); });

        // Too narrow for the list of addresses, the navigation folds away and
        // its button moves into the title bar, as in Windows Settings.
        auto followMode = [this]
        {
            AppTitleBar().IsPaneToggleButtonVisible(Nav().DisplayMode() == NavigationViewDisplayMode::Minimal);
            // Its width can be dragged only while it stands open beside the mail.
            PaneSplitter().Visibility(Nav().DisplayMode() == NavigationViewDisplayMode::Expanded ? Visibility::Visible
                                                                                                 : Visibility::Collapsed);
            UpdateNewMail();
        };
        Nav().DisplayModeChanged([followMode](auto&&, auto&&) { followMode(); });
        Nav().Loaded([followMode](auto&&, auto&&) { followMode(); });
        AppTitleBar().PaneToggleRequested([this](auto&&, auto&&) { Nav().IsPaneOpen(!Nav().IsPaneOpen()); });
    }

    void MainWindow::SetupSearch()
    {
        // Until M2 there is no mail to search; the box already finds the
        // addresses and the app's own pages, as Windows Settings' box finds
        // settings.
        m_searchPlaceholder = SearchBox().PlaceholderText();
        SearchBox().TextChanged([this](AutoSuggestBox const& box, AutoSuggestBoxTextChangedEventArgs const& args)
        {
            if (args.Reason() != AutoSuggestionBoxTextChangeReason::UserInput) return;

            // On the History and Settings pages the box searches the page, as
            // it is typed.
            if (PageSearched())
            {
                ::Kabelpost::Suggestions::Set(box, {});
                m_pageFilter = std::wstring(box.Text());
                FilterPage();
                return;
            }

            std::wstring query{ box.Text() };
            auto lower = [](std::wstring s) { for (auto& c : s) c = static_cast<wchar_t>(towlower(c)); return s; };
            auto needle = lower(query);

            std::vector<std::wstring> suggestions;
            if (!needle.empty())
            {
                for (auto const& identity : Services::Get().Mail.Identities)
                    if (lower(identity.Address).find(needle) != std::wstring::npos)
                        suggestions.push_back(identity.Address);

                // Three words or more could be a question.
                if (::Kabelpost::Ai::Enabled && std::count(query.begin(), query.end(), L' ') >= 2)
                    suggestions.insert(suggestions.begin(), Strings::Get(L"AskSuggestion") + query);

                for (auto key : { L"MenuSettings", L"AddAccount" })
                {
                    auto name = Strings::Get(key);
                    if (lower(name).find(needle) != std::wstring::npos)
                        suggestions.push_back(name);
                }
            }
            // The same list, changed where it differs: no animation on each key.
            ::Kabelpost::Suggestions::Set(box, suggestions);

            // Found as it is typed, a moment after the typing pauses.
            m_searchTimer.Stop();
            m_searchTimer.Start();
        });

        m_searchTimer = DispatcherQueue().CreateTimer();
        m_searchTimer.Interval(std::chrono::milliseconds(300));
        m_searchTimer.IsRepeating(false);
        m_searchTimer.Tick([this](auto&&, auto&&)
        {
            if (PageSearched()) return;
            std::wstring query{ SearchBox().Text() };
            auto start = query.find_first_not_of(L" \t");
            query = start == std::wstring::npos ? L"" : query.substr(start, query.find_last_not_of(L" \t") - start + 1);
            if (query.empty()) LeaveSearch();
            // A question waits for Enter: it is for the assistant.
            else if (!query.ends_with(L"?") && query != m_search) ShowSearch(query, false);
        });
        // Esc empties the box, and goes back to where the search began.
        SearchBox().PreviewKeyDown([this](auto&&, Microsoft::UI::Xaml::Input::KeyRoutedEventArgs const& e)
        {
            if (e.Key() != Windows::System::VirtualKey::Escape || SearchBox().Text().empty()) return;
            e.Handled(true);
            m_searchTimer.Stop();
            SearchBox().Text(L"");
            ::Kabelpost::Suggestions::Set(SearchBox(), {});
            if (PageSearched())
            {
                m_pageFilter.clear();
                FilterPage();
                return;
            }
            LeaveSearch();
        });

        SearchBox().QuerySubmitted([this](AutoSuggestBox const& box, AutoSuggestBoxQuerySubmittedEventArgs const& args)
        {
            std::wstring chosen = args.ChosenSuggestion() ? std::wstring(unbox_value_or<hstring>(args.ChosenSuggestion(), L""))
                                                          : L"";
            std::wstring query{ args.QueryText() };

            // A page is searched as it is typed: Enter has nothing more to do.
            if (PageSearched())
            {
                ::Kabelpost::Suggestions::Set(box, {});
                return;
            }

            if (chosen == Strings::Get(L"MenuSettings"))
            {
                ShowSettings();
            }
            else if (chosen == Strings::Get(L"AddAccount"))
            {
                ShowAddAccount();
            }
            else if (chosen.starts_with(Strings::Get(L"AskSuggestion")))
            {
                ShowAsk(query);
            }
            else if (!chosen.empty())
            {
                // An address: select it in the navigation.
                if (auto item = RevealItem(IdentityTag + chosen)) Nav().SelectedItem(item);
            }
            else if (!query.empty())
            {
                // A question is for the assistant; words are a search.
                bool question = ::Kabelpost::Ai::Enabled && query.ends_with(L"?");
                m_searchTimer.Stop();
                if (question) ShowAsk(query);
                else ShowSearch(query);
            }

            ::Kabelpost::Suggestions::Set(box, {});
        });

        // Ctrl+F and Ctrl+E reach the box from anywhere in the window, as in
        // Outlook and the old Mail app.
        for (auto key : { Windows::System::VirtualKey::F, Windows::System::VirtualKey::E })
        {
            Microsoft::UI::Xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(key);
            accelerator.Modifiers(Windows::System::VirtualKeyModifiers::Control);
            accelerator.Invoked([this](auto&&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& e)
            {
                SearchBox().Focus(FocusState::Keyboard);
                e.Handled(true);
            });
            Root().KeyboardAccelerators().Append(accelerator);
        }
    }

    void MainWindow::SetupSettings()
    {
        auto& services = Services::Get();

        if (auto version = ::Kabelpost::Native::Shell::Version(); !version.empty())
            VersionText().Text(Strings::Format(L"Version", { version }));

        RunAtLogin().Toggled([this](auto&&, auto&&)
        {
            if (m_loading) return;
            SetRunAtLoginAsync(RunAtLogin().IsOn());
        });
        ShowRunAtLoginAsync();

        SetToggle(NotifyToggle(), NotifyState(), services.Settings.Notifications);
        SetToggle(HidePromotionsToggle(), HidePromotionsState(), services.Settings.HidePromotions);
        HidePromotionsToggle().Toggled([this](auto&&, auto&&)
        {
            HidePromotionsState().Text(Strings::Get(HidePromotionsToggle().IsOn() ? L"On" : L"Off"));
            if (m_loading) return;
            auto& s = Services::Get();
            s.Settings.HidePromotions = HidePromotionsToggle().IsOn();
            s.SaveAndNotify();
            LoadMessages();
        });
        SetToggle(FlaggedToggle(), FlaggedState(), services.Settings.ShowFlagged);
        FlaggedToggle().Toggled([this](auto&&, auto&&)
        {
            FlaggedState().Text(Strings::Get(FlaggedToggle().IsOn() ? L"On" : L"Off"));
            if (m_loading) return;
            auto& s = Services::Get();
            s.Settings.ShowFlagged = FlaggedToggle().IsOn();
            s.SaveAndNotify();
            BuildNavigation();
        });
        NotifyToggle().Toggled([this](auto&&, auto&&)
        {
            NotifyState().Text(Strings::Get(NotifyToggle().IsOn() ? L"On" : L"Off"));
            if (m_loading) return;
            auto& s = Services::Get();
            s.Settings.Notifications = NotifyToggle().IsOn();
            s.SaveAndNotify();
        });

        for (int count : PanelCounts)
        {
            PanelCount().Items().Append(box_value(hstring{ std::to_wstring(count) }));
            if (count == services.Settings.PanelMessageCount)
                PanelCount().SelectedIndex(PanelCount().Items().Size() - 1);
        }
        BuildPanelAddresses();
        PanelCount().SelectionChanged([this](auto&&, auto&&)
        {
            int index = PanelCount().SelectedIndex();
            if (m_loading || index < 0) return;
            auto& s = Services::Get();
            s.Settings.PanelMessageCount = PanelCounts[index];
            s.SaveAndNotify();
        });

        QuitButton().Click([](auto&&, auto&&)
        {
            if (auto& quit = Services::Get().Quit)
                quit();
        });

        // Pictures from the internet: never, ask first, always.
        for (auto key : { L"ImagesNever", L"ImagesAsk", L"ImagesAlways" })
            RemoteImages().Items().Append(box_value(hstring{ Strings::Get(key) }));
        RemoteImages().SelectedIndex(std::clamp(services.Settings.RemoteImages, 0, 2));
        RemoteImages().SelectionChanged([this](auto&&, auto&&)
        {
            int index = RemoteImages().SelectedIndex();
            if (m_loading || index < 0) return;
            auto& s = Services::Get();
            s.Settings.RemoteImages = index;
            s.SaveAndNotify();
        });

        // How much mail stays on this PC: everything, or recent months.
        static constexpr std::pair<int, wchar_t const*> KeepChoices[] = {
            { 0, L"KeepEverything" }, { 12, L"KeepYear" }, { 6, L"KeepSixMonths" }, { 3, L"KeepThreeMonths" },
            { 1, L"KeepMonth" } };
        for (auto const& [months, key] : KeepChoices)
        {
            KeepMonths().Items().Append(box_value(hstring{ Strings::Get(key) }));
            if (months == services.Settings.KeepMonths)
                KeepMonths().SelectedIndex(KeepMonths().Items().Size() - 1);
        }
        if (KeepMonths().SelectedIndex() < 0) KeepMonths().SelectedIndex(0);
        KeepMonths().SelectionChanged([this](auto&&, auto&&)
        {
            int index = KeepMonths().SelectedIndex();
            if (m_loading || index < 0) return;
            auto& s = Services::Get();
            s.Settings.KeepMonths = KeepChoices[index].first;
            s.SaveAndNotify();
        });

        // How long a sent message can be taken back.
        static constexpr int UndoChoices[] = { 0, 5, 10, 20, 30 };
        for (int seconds : UndoChoices)
        {
            UndoSend().Items().Append(box_value(hstring{ seconds ? Strings::Format(L"UndoSeconds", { std::to_wstring(seconds) })
                                                                 : Strings::Get(L"Off") }));
            if (seconds == services.Settings.UndoSendSeconds)
                UndoSend().SelectedIndex(UndoSend().Items().Size() - 1);
        }
        if (UndoSend().SelectedIndex() < 0) UndoSend().SelectedIndex(1);
        UndoSend().SelectionChanged([this](auto&&, auto&&)
        {
            int index = UndoSend().SelectedIndex();
            if (m_loading || index < 0) return;
            auto& s = Services::Get();
            s.Settings.UndoSendSeconds = UndoChoices[index];
            s.SaveAndNotify();
        });

        // MCP: off until turned on.
        SetToggle(McpToggle(), McpState(), services.Settings.McpEnabled);
        McpToggle().Toggled([this](auto&&, auto&&)
        {
            McpState().Text(Strings::Get(McpToggle().IsOn() ? L"On" : L"Off"));
            if (m_loading) return;
            auto& s = Services::Get();
            s.Settings.McpEnabled = McpToggle().IsOn();
            s.SaveAndNotify();
            BuildMcpSettings();
        });
        BuildMcpSettings();

        // Changed in the host or the panel meanwhile.
        m_settingsToken = services.SettingsChanged.Add([this]
        {
            m_loading = true;
            SetToggle(NotifyToggle(), NotifyState(), Services::Get().Settings.Notifications);
            SetToggle(McpToggle(), McpState(), Services::Get().Settings.McpEnabled);
            SetToggle(FlaggedToggle(), FlaggedState(), Services::Get().Settings.ShowFlagged);
            SetToggle(HidePromotionsToggle(), HidePromotionsState(), Services::Get().Settings.HidePromotions);
            m_loading = false;
            BuildPanelAddresses();
        });
    }

    // ------------------------------------------------------------ navigation

    void MainWindow::BuildNavigation()
    {
        namespace Ui = ::Kabelpost::Core::Ui;
        auto& services = Services::Get();

        // No longer shown apart: gone at once, and kept gone from a summary
        // the host counted before it heard - until one comes without it.
        for (auto gone = m_goneAddresses.begin(); gone != m_goneAddresses.end();)
        {
            auto& identities = services.Mail.Identities;
            auto found = std::find_if(identities.begin(), identities.end(), [&](auto const& identity)
            { return identity.Kind == ::Kabelpost::Core::IdentityKind::Forwarded && identity.Address == gone->first; });
            // A minute at most: by then the host has counted without it,
            // or did not take it away.
            if (found == identities.end() || GetTickCount64() - gone->second > 60'000)
                gone = m_goneAddresses.erase(gone);
            else
            {
                identities.erase(found);
                ++gone;
            }
        }

        // What the model is told: the mail, the order, which accounts failed,
        // what is opened out and selected now.
        Ui::NavigationInput in;
        in.Mail = &services.Mail;
        in.Order = services.Settings.AddressOrder;
        in.Groups = services.Settings.AddressGroups;
        in.FolderOrder = services.Settings.FolderOrder;
        in.Marking = m_marking;
        in.ShowFlagged = services.Settings.ShowFlagged;
        for (auto const& [address, problem] : services.Problems) in.Problems.insert(address);
        auto items = Nav().MenuItems();
        // What is opened out, folders inside folders too.
        std::function<void(Windows::Foundation::Collections::IVector<Windows::Foundation::IInspectable> const&)> opened =
            [&](auto const& list)
        {
            for (auto const& entry : list)
                if (auto old = entry.try_as<NavigationViewItem>())
                {
                    if (old.IsExpanded()) in.Expanded.insert(TagOf(old));
                    opened(old.MenuItems());
                }
        };
        opened(items);
        for (auto const& tag : m_openNext) in.Expanded.insert(tag);
        if (auto item = Nav().SelectedItem().try_as<NavigationViewItem>()) in.Selected = TagOf(item);
        in.Known = m_knownAddresses;
        in.Current = m_view.Current();
        in.Searching = !m_search.empty();
        auto nav = Ui::BuildNavigation(in);
        // Messages gone from the list, the host's counts not knowing yet.
        {
            auto gone = m_unconfirmed;
            if (m_pending) gone.insert(gone.end(), m_pending->Counted.begin(), m_pending->Counted.end());
            if (!gone.empty()) Ui::Uncount(nav, gone);
        }
        m_knownAddresses = nav.Known;
        m_shownAddresses = nav.Addresses;
        // Asked to open for a folder made in it: done once it holds one.
        std::function<void(std::vector<Ui::NavFolder> const&)> holding = [&](auto const& list)
        {
            for (auto const& f : list)
            {
                if (!f.Folders.empty()) m_openNext.erase(f.Tag);
                holding(f.Folders);
            }
        };
        for (auto const& a : nav.Addresses) holding(a.Folders);

        // The same rows as last time, only their counts or spinners new -
        // nearly every change of mail: those rows set again, the rest left
        // as they are. Made anew, every row of an account opened out cost
        // a second and more at each mail synced.
        std::wstring shape = nav.Flagged ? L"F\n" : L"\n";
        {
            std::function<void(std::vector<Ui::NavFolder> const&, int)> folders = [&](auto const& list, int depth)
            {
                for (auto const& f : list)
                {
                    shape += std::wstring(depth, L' ') + f.Tag + L'\x1f' + f.Key + L'\x1f' + f.Name + L'\x1f' +
                             (f.Expanded ? L"+" : L"-") + L'\n';
                    folders(f.Folders, depth + 1);
                }
            };
            auto address = [&](Ui::NavAddress const& a)
            {
                shape += a.Tag + L'\x1f' + a.Address + L'\x1f' + (a.Forwarded ? L"f" : L"") + a.Via + L'\x1f' +
                         std::to_wstring(a.Colour) + (a.Loading ? L"L" : L"") + (a.Expanded ? L"+" : L"-") +
                         (a.Labels ? L"g" : L"") + L'\n';
                folders(a.Folders, 1);
            };
            for (auto const& slot : nav.Slots)
                if (!slot.Group) address(nav.Addresses[slot.Index]);
                else
                {
                    shape += L"[" + nav.Groups[slot.Index].Id + L"\n";
                    for (size_t member : nav.Groups[slot.Index].Members) address(nav.Addresses[member]);
                    shape += L"]\n";
                }
        }
        if (shape == m_navShape && !m_navRows.empty())
        {
            auto set = [&](std::wstring const& tag, std::wstring const& name, int count, wchar_t const* countKey,
                           bool busy, wchar_t const* busyKey) -> NavigationViewItem
            {
                auto row = m_navRows.find(tag);
                if (row == m_navRows.end()) return nullptr;
                auto& last = m_navCounts[tag];
                if (last == std::pair{ count, busy }) return nullptr;
                last = { count, busy };
                SetRow(row->second, name, count, countKey, busy, busyKey);
                return row->second;
            };
            if (nav.Flagged) set(FlaggedTag, Strings::Get(L"FlaggedNav"), nav.FlaggedCount, L"FlaggedCount", false, nullptr);
            for (auto const& a : nav.Addresses)
            {
                if (auto row = set(a.Tag, a.Address, a.Unread, L"UnreadCount", a.Loading || a.Marking,
                                   a.Loading ? L"LoadingFolders" : L"MarkingAllRead"))
                    if (!a.Folders.empty()) FoldBadge(row);
                std::function<void(std::vector<Ui::NavFolder> const&)> folders = [&](auto const& list)
                {
                    for (auto const& f : list)
                    {
                        set(f.Tag, FolderName({ f.Key, f.Name, f.Unread }), f.Count,
                            f.Key == L"drafts" ? L"DraftCount" : L"UnreadCount", f.Marking, L"MarkingAllRead");
                        folders(f.Folders);
                    }
                };
                folders(a.Folders);
            }
            UpdateNewMail();
            SelectAfterBuild(nav);
            return;
        }
        m_navShape = shape;
        m_navRows.clear();
        m_navCounts.clear();

        // ... and what it says, drawn - under the Calendar, which stays as it
        // is (and selected, if it is).
        while (items.Size() > 0 && items.GetAt(items.Size() - 1) != NavCalendar()) items.RemoveAtEnd();
        if (items.Size() == 0) items.Append(NavCalendar());
        std::map<std::wstring, NavigationViewItem> byTag;
        // Flagged mail, every account's, at the top.
        if (nav.Flagged)
        {
            NavigationViewItem flagged;
            SetRow(flagged, Strings::Get(L"FlaggedNav"), nav.FlaggedCount, L"FlaggedCount");
            m_navCounts[FlaggedTag] = { nav.FlaggedCount, false };
            flagged.Tag(box_value(hstring{ FlaggedTag }));
            flagged.SelectsOnInvoked(true);
            auto icon = Glyph(L"\uE7C1");
            icon.Foreground(Media::SolidColorBrush(Windows::UI::Color{ 255, 0xC4, 0x2B, 0x1C }));
            flagged.Icon(icon);
            items.Append(flagged);
            byTag[FlaggedTag] = flagged;
        }
        auto addAddress = [&](Windows::Foundation::Collections::IVector<Windows::Foundation::IInspectable> const& into,
                              Ui::NavAddress const& address)
        {
            NavigationViewItem item;
            SetRow(item, address.Address, address.Unread, L"UnreadCount", address.Loading || address.Marking,
                   address.Loading ? L"LoadingFolders" : L"MarkingAllRead");
            m_navCounts[address.Tag] = { address.Unread, address.Loading || address.Marking };
            item.Tag(box_value(hstring{ address.Tag }));
            item.SelectsOnInvoked(true);

            auto icon = Glyph(address.Forwarded ? L"\uE72A" : L"\uE715");
            icon.Foreground(AddressColor(address.Colour));
            item.Icon(icon);

            // A forwarded address says where its mail really lands.
            if (address.Forwarded)
                ToolTipService::SetToolTip(item, box_value(hstring{ Strings::Format(L"ForwardedTo", { address.Via }) }));

            // Its folders not listed yet: a spinner where the arrow will be,
            // and nothing to open.
            if (address.Loading)
            {
                item.SelectsOnInvoked(false);
                ToolTipService::SetToolTip(item, box_value(hstring{ Strings::Get(L"LoadingFolders") }));
            }

            AttachReorder(item, address.Address);

            std::function<void(NavigationViewItem const&, Ui::NavFolder const&)> addFolder =
                [&](NavigationViewItem const& parent, Ui::NavFolder const& folder)
            {
                NavigationViewItem child;
                // Being marked read: a spinner where its count was.
                SetRow(child, FolderName({ folder.Key, folder.Name, folder.Unread }), folder.Count,
                       folder.Key == L"drafts" ? L"DraftCount" : L"UnreadCount",
                       folder.Marking, L"MarkingAllRead");
                m_navCounts[folder.Tag] = { folder.Count, folder.Marking };
                child.Tag(box_value(hstring{ folder.Tag }));
                child.Icon(Glyph(::Kabelpost::Core::Ui::FolderGlyph(folder.Key, address.Labels)));
                AttachFolderMenu(child, address.Address, folder.Key);
                AttachFolderDrag(child, address.Address, folder.Key);
                for (auto const& inner : folder.Folders) addFolder(child, inner);
                parent.MenuItems().Append(child);
                if (folder.Expanded) child.IsExpanded(true);
                byTag[folder.Tag] = child;
            };
            for (auto const& folder : address.Folders) addFolder(item, folder);
            byTag[address.Tag] = item;
            into.Append(item);
            if (address.Expanded) item.IsExpanded(true);
            if (!address.Folders.empty()) BadgeWhenFolded(item);
            return item;
        };
        m_groupPlaces.clear();
        for (auto const& slot : nav.Slots)
        {
            if (!slot.Group)
            {
                addAddress(items, nav.Addresses[slot.Index]);
                continue;
            }
            // A group: its addresses among the rest, set apart by some room
            // above the first and below the last.
            auto const& members = nav.Groups[slot.Index].Members;
            for (size_t i = 0; i < members.size(); ++i)
            {
                m_groupPlaces[nav.Addresses[members[i]].Address] = { nav.Groups[slot.Index].Id, i == 0,
                                                                      i + 1 == members.size() };
                auto item = addAddress(items, nav.Addresses[members[i]]);
                item.Margin(ThicknessHelper::FromLengths(0, i == 0 ? 12 : 0, 0, i + 1 == members.size() ? 12 : 0));
            }
        }
        UpdateNewMail();
        m_navRows = byTag;
        SelectAfterBuild(nav);
    }

    void MainWindow::SelectAfterBuild(::Kabelpost::Core::Ui::Navigation const& nav)
    {
        namespace Ui = ::Kabelpost::Core::Ui;
        auto found = m_navRows.find(nav.SelectTag);
        auto target = found != m_navRows.end() ? found->second : NavigationViewItem{ nullptr };
        switch (nav.Select)
        {
        case Ui::Selection::Added:
            Nav().SelectedItem(target);
            // Last on the left, often below what is in view: scrolled to.
            if (target) ScrollNavTo(target);
            AddAccountView().Reset();
            break;
        case Ui::Selection::Keep:
            break;
        case Ui::Selection::Again:
            m_rebuildingNavigation = true;
            Nav().SelectedItem(target);
            m_rebuildingNavigation = false;
            break;
        case Ui::Selection::First:
            Nav().SelectedItem(target);
            break;
        case Ui::Selection::Welcome:
            Nav().SelectedItem(nullptr);
            Show(View::Welcome);
            break;
        }
    }

    void MainWindow::MoveEntry(std::wstring const& key, std::wstring const& target, ::Kabelpost::Core::Ui::Place place)
    {
        namespace Ui = ::Kabelpost::Core::Ui;
        auto& services = Services::Get();
        auto entries = Ui::ArrangeAddresses(services.Mail, services.Settings);
        Ui::SaveArrangement(services.Settings, Ui::MoveEntry(entries, key, target, place));
        services.SaveAndNotify();
        BuildNavigation();
    }

    void MainWindow::AddMoveItems(MenuFlyout const& menu, std::wstring const& key)
    {
        // Up and down among what is beside it: a group's addresses, or the
        // top of the left side.
        namespace Ui = ::Kabelpost::Core::Ui;
        auto const& services = Services::Get();
        auto beside = Ui::EntriesBeside(Ui::ArrangeAddresses(services.Mail, services.Settings), key);
        auto at = std::find(beside.begin(), beside.end(), key);
        if (at == beside.end()) return;
        auto entry = [&](wchar_t const* text, hstring const& glyph, bool enabled, std::wstring const& target, Ui::Place place)
        {
            MenuFlyoutItem move;
            move.Text(Strings::Get(text));
            FontIcon icon;
            icon.Glyph(glyph);
            move.Icon(icon);
            move.IsEnabled(enabled);
            move.Click([this, key, target, place](auto&&, auto&&) { MoveEntry(key, target, place); });
            menu.Items().Append(move);
        };
        bool first = at == beside.begin(), last = at + 1 == beside.end();
        entry(L"NavMoveUp", L"\uE74A", !first, first ? L"" : *(at - 1), Ui::Place::Before);
        entry(L"NavMoveDown", L"\uE74B", !last, last ? L"" : *(at + 1), Ui::Place::After);
    }

    NavigationViewItem MainWindow::RevealItem(std::wstring const& tag)
    {
        std::vector<NavigationViewItem> path;
        std::function<bool(Windows::Foundation::Collections::IVector<Windows::Foundation::IInspectable> const&)> search =
            [&](auto const& list)
        {
            for (auto const& entry : list)
                if (auto item = entry.try_as<NavigationViewItem>())
                {
                    path.push_back(item);
                    if (TagOf(item) == tag || search(item.MenuItems())) return true;
                    path.pop_back();
                }
            return false;
        };
        if (!search(Nav().MenuItems())) return nullptr;
        for (size_t i = 0; i + 1 < path.size(); ++i) path[i].IsExpanded(true);
        return path.back();
    }

    void MainWindow::ScrollNavTo(NavigationViewItem const& item)
    {
        // Selecting a folder on the left does not scroll to it: a message
        // opened from the panel or a notification would be in a folder the
        // user cannot see. After the layout of the parents just expanded -
        // or, in a window just opened, once the item is on screen at all.
        // Held weakly: the window may be gone by then.
        DispatcherQueue().TryEnqueue(Microsoft::UI::Dispatching::DispatcherQueuePriority::Low, [weak = make_weak(item)]
        {
            auto bring = [](NavigationViewItem const& at)
            {
                BringIntoViewOptions options;
                options.AnimationDesired(false);
                at.StartBringIntoView(options);
            };
            auto item = weak.get();
            if (!item) return;
            if (item.IsLoaded())
            {
                bring(item);
                return;
            }
            auto token = std::make_shared<event_token>();
            *token = item.Loaded([weak, token, bring](auto&&, auto&&)
            {
                if (auto at = weak.get())
                {
                    at.Loaded(*token);
                    bring(at);
                }
            });
        });
    }

    void MainWindow::AttachFolderMenu(NavigationViewItem const& item, std::wstring const& address, std::wstring const& key)
    {
        // Right-click or Shift+F10 on one of the user's own folders: delete
        // it. An account's own address only - a forwarded address's
        // folders are views over the account's.
        //
        // The item holds its handlers, so they hold it only weakly here and
        // in the other Attach helpers: held strongly, each would keep the
        // other alive, and every row the left side ever drew stayed in
        // memory - gigabytes in a few days, and each new rebuild slower.
        item.ContextRequested([this, weak = make_weak(item), address, key](auto&&, Microsoft::UI::Xaml::Input::ContextRequestedEventArgs const& args)
        {
            auto item = weak.get();
            if (!item) return;
            args.Handled(true);
            auto store = Services::Get().Store();
            if (!store) return;
            std::optional<::Kabelpost::Core::Ui::FolderDeletion> plan;
            int64_t accountId = 0;
            bool canHold = false, labels = false;
            try
            {
                for (auto const& account : store->Accounts())
                    if (_wcsicmp(account.Address.c_str(), address.c_str()) == 0)
                    {
                        auto folders = store->Folders(account.Id, false);
                        accountId = account.Id;
                        plan = ::Kabelpost::Core::Ui::PlanFolderDeletion(key, folders);
                        canHold = ::Kabelpost::Core::Ui::CanHoldNewFolder(key, folders);
                        labels = ::Kabelpost::Core::Ui::UsesLabels(folders);
                    }
            }
            catch (Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: " + e.Message);
            }
            MenuFlyout menu;
            // Mark all as read, where there is unread mail.
            for (auto const& shown : m_shownAddresses)
                if (shown.Address == address)
                    if (auto folder = ::Kabelpost::Core::Ui::FindFolder(shown, key); folder && folder->Unread > 0)
                    {
                        MenuFlyoutItem read;
                        read.Text(Strings::Get(L"MarkAllRead"));
                        FontIcon readIcon;
                        readIcon.Glyph(L"\uE8C3");
                        read.Icon(readIcon);
                        read.Click([this, address, key](auto&&, auto&&) { MarkAllRead(address, key); });
                        menu.Items().Append(read);
                        menu.Items().Append(MenuFlyoutSeparator());
                    }
            // Spam and Trash: emptied, for good - an account's own only.
            if ((key == L"junk" || key == L"trash") && accountId)
            {
                MenuFlyoutItem empty;
                empty.Text(Strings::Get(key == L"junk" ? L"EmptySpam" : L"EmptyTrash"));
                FontIcon emptyIcon;
                emptyIcon.Glyph(L"\uE74D");
                empty.Icon(emptyIcon);
                empty.Click([this, accountId, key](auto&&, auto&&) { ConfirmEmptyFolder(accountId, key); });
                menu.Items().Append(empty);
                menu.Items().Append(MenuFlyoutSeparator());
            }
            // Promotions: its folder back into the Inbox, and moving no more.
            if (key == ::Kabelpost::Core::Store::MailStore::PromotionsKey && accountId)
            {
                bool moved = false;
                try
                {
                    for (auto const& f : store->Folders(accountId, false))
                        if (f.RawName == ::Kabelpost::Core::Store::MailStore::PromotionsFolder)
                            if (auto counted = store->Folder(f.Id, true)) moved = counted->Total > 0;
                }
                catch (Core::Store::StoreError const&)
                {
                }
                if (moved)
                {
                    MenuFlyoutItem back;
                    back.Text(Strings::Get(L"PromotionsBack"));
                    FontIcon backIcon;
                    backIcon.Glyph(L"\uE715");
                    back.Icon(backIcon);
                    back.Click([this, accountId, address](auto&&, auto&&)
                    {
                        auto& services = Services::Get();
                        services.Settings.MovePromotions.erase(address);
                        services.SaveAndNotify();
                        if (services.PromotionsBack) services.PromotionsBack(accountId);
                    });
                    menu.Items().Append(back);
                    menu.Items().Append(MenuFlyoutSeparator());
                }
            }
            auto beside = FoldersBeside(address, key);
            auto at = std::find(beside.begin(), beside.end(), key);
            if (at != beside.end())
            {
                auto entry = [&](wchar_t const* text, hstring const& glyph, bool enabled, std::wstring const& target, bool after)
                {
                    MenuFlyoutItem move;
                    move.Text(Strings::Get(text));
                    FontIcon glyphIcon;
                    glyphIcon.Glyph(glyph);
                    move.Icon(glyphIcon);
                    move.IsEnabled(enabled);
                    move.Click([this, address, key, target, after](auto&&, auto&&) { MoveFolder(address, key, target, after); });
                    menu.Items().Append(move);
                };
                bool first = at == beside.begin(), last = at + 1 == beside.end();
                entry(L"NavMoveUp", L"\uE74A", !first, first ? L"" : *(at - 1), false);
                entry(L"NavMoveDown", L"\uE74B", !last, last ? L"" : *(at + 1), true);
                if (canHold || plan) menu.Items().Append(MenuFlyoutSeparator());
            }
            // Which folder the menu is for and what it offers - its key and
            // counts only - to tell why an entry is or isn't there.
            ::Kabelpost::Trace::Log(L"ui: folder menu for \"" + key + L"\", account " + (accountId ? L"found" : L"not found") +
                                    L", " + std::to_wstring(menu.Items().Size()) + L" items before New/Delete");
            if (menu.Items().Size() == 0 && !plan && !canHold) return; // (Spam and Trash have Empty above)
            if (canHold)
            {
                MenuFlyoutItem add;
                add.Text(Strings::Get(labels ? L"NewLabel" : L"NewFolder"));
                FontIcon addIcon;
                addIcon.Glyph(L"\uE8F4");
                add.Icon(addIcon);
                add.Click([this, accountId, key, address](auto&&, auto&&)
                {
                    PromptNewFolder(accountId, key, ::Kabelpost::Core::Ui::TagOfFolder(address, key));
                });
                menu.Items().Append(add);
            }
            if (plan)
            {
                MenuFlyoutItem remove;
                remove.Text(Strings::Get(plan->KeptInAllMail ? L"DeleteLabel" : L"DeleteFolder"));
                FontIcon icon;
                icon.Glyph(L"\uE74D");
                remove.Icon(icon);
                remove.Click([this, plan = *plan](auto&&, auto&&) { ConfirmDeleteFolder(plan); });
                menu.Items().Append(remove);
            }
            Microsoft::UI::Xaml::Controls::Primitives::FlyoutShowOptions options;
            Windows::Foundation::Point point;
            if (args.TryGetPosition(item, point)) options.Position(point);
            menu.ShowAt(item, options);
        });
    }

    void MainWindow::MarkAllRead(std::wstring const& address, std::wstring const& key)
    {
        // A forwarded address's folders are its account's.
        std::wstring accountAddress = address;
        for (auto const& identity : Services::Get().Mail.Identities)
            if (identity.Address == address && identity.Kind == Core::IdentityKind::Forwarded) accountAddress = identity.Via;
        auto store = Services::Get().Store();
        if (!store) return;
        try
        {
            // Promotions: the account's Inbox promotions and Promotions folder.
            if (key == ::Kabelpost::Core::Store::MailStore::PromotionsKey)
            {
                int64_t accountId = 0;
                for (auto const& account : store->Accounts())
                    if (account.Address == accountAddress) accountId = account.Id;
                if (!accountId) return;
                if (m_promotionsAccount == accountId)
                    for (size_t i = 0; i < m_messages.size(); ++i)
                        if (!m_messages[i].Seen)
                        {
                            m_messages[i].Seen = true;
                            UpdateRow(i);
                        }
                auto tag = ::Kabelpost::Core::Ui::TagOfFolder(address, key);
                m_marking.insert(tag);
                BuildNavigation();
                if (auto& mark = Services::Get().MarkPromotionsRead) mark(accountId, address, tag);
                return;
            }
            if (auto folder = store->FindFolder(accountAddress, ::Kabelpost::Core::Json::ToUtf8(key)))
            {
                // The list on show reads as read at once; the host does the rest.
                if (folder->Id == m_folderId)
                    for (size_t i = 0; i < m_messages.size(); ++i)
                        if (!m_messages[i].Seen)
                        {
                            m_messages[i].Seen = true;
                            UpdateRow(i);
                        }
                // A spinner on it until the host is done.
                auto tag = ::Kabelpost::Core::Ui::TagOfFolder(address, key);
                m_marking.insert(tag);
                BuildNavigation();
                if (auto& mark = Services::Get().MarkAllRead) mark(folder->Id, address, tag);
            }
        }
        catch (Core::Store::StoreError const& e)
        {
            ::Kabelpost::Trace::Log(L"ui: " + e.Message);
        }
    }

    std::vector<std::wstring> MainWindow::FoldersBeside(std::wstring const& address, std::wstring const& key) const
    {
        for (auto const& shown : m_shownAddresses)
            if (shown.Address == address) return ::Kabelpost::Core::Ui::FoldersBeside(shown, key);
        return {};
    }

    void MainWindow::MoveFolder(std::wstring const& address, std::wstring const& key, std::wstring const& target, bool after)
    {
        for (auto const& shown : m_shownAddresses)
            if (shown.Address == address)
            {
                auto& services = Services::Get();
                services.Settings.FolderOrder[address] = ::Kabelpost::Core::Ui::MoveFolder(shown, key, target, after);
                services.SaveAndNotify();
                BuildNavigation();
                return;
            }
    }

    void MainWindow::AttachFolderDrag(NavigationViewItem const& item, std::wstring const& address, std::wstring const& key)
    {
        // Dragged onto a folder beside it: before it, or after it from the
        // lower half of its row on - as the addresses are.
        item.CanDrag(true);
        item.AllowDrop(true);
        auto pressed = std::make_shared<std::optional<Windows::Foundation::Point>>();
        item.AddHandler(UIElement::PointerPressedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [weak = make_weak(item), pressed](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
                            {
                                auto item = weak.get();
                                if (!item) return;
                                auto point = args.GetCurrentPoint(item);
                                // Its own row, not the folders inside it.
                                if (point.Properties().IsLeftButtonPressed() && point.Position().Y < 40)
                                    *pressed = point.Position();
                            })),
                        true);
        item.AddHandler(UIElement::PointerMovedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [weak = make_weak(item), pressed](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
                            {
                                auto item = weak.get();
                                if (!*pressed || !item) return;
                                auto point = args.GetCurrentPoint(item);
                                if (!point.Properties().IsLeftButtonPressed())
                                {
                                    pressed->reset();
                                    return;
                                }
                                auto dx = point.Position().X - (*pressed)->X, dy = point.Position().Y - (*pressed)->Y;
                                if (dx * dx + dy * dy < 36) return;
                                pressed->reset();
                                item.StartDragAsync(point);
                            })),
                        true);
        item.AddHandler(UIElement::PointerReleasedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [pressed](auto&&, auto&&) { pressed->reset(); })),
                        true);
        item.DragStarting([this, address, key](auto&&, DragStartingEventArgs const& args)
        {
            m_dragFolder = { address, key };
            args.Data().SetText(key);
            args.Data().RequestedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
        });
        item.DropCompleted([this](auto&&, auto&&)
        {
            m_dragFolder = {};
            HideDropMark();
        });
        auto beside = [this, address, key]
        {
            if (m_dragFolder.first != address || m_dragFolder.second == key) return false;
            auto keys = FoldersBeside(address, key);
            return std::find(keys.begin(), keys.end(), m_dragFolder.second) != keys.end();
        };
        item.DragOver([this, weak = make_weak(item), beside](auto&&, DragEventArgs const& args)
        {
            auto item = weak.get();
            if (!item || !beside()) return;
            args.AcceptedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
            args.DragUIOverride().IsCaptionVisible(false);
            args.DragUIOverride().IsGlyphVisible(false);
            args.Handled(true);
            double row = std::min(item.ActualHeight(), 40.0);
            ShowDropMark(item, args.GetPosition(item).Y > row / 2 ? ::Kabelpost::Core::Ui::Place::After
                                                                    : ::Kabelpost::Core::Ui::Place::Before);
        });
        item.DragLeave([this](auto&&, auto&&) { HideDropMark(); });
        item.Drop([this, weak = make_weak(item), address, key, beside](auto&&, DragEventArgs const& args)
        {
            HideDropMark();
            auto item = weak.get();
            if (!item || !beside()) return;
            args.Handled(true);
            auto moving = std::exchange(m_dragFolder, {}).second;
            double row = std::min(item.ActualHeight(), 40.0);
            bool after = args.GetPosition(item).Y > row / 2;
            // After the item's own handlers return: the list is rebuilt.
            DispatcherQueue().TryEnqueue([this, address, moving, key, after] { MoveFolder(address, moving, key, after); });
        });
    }

    fire_and_forget MainWindow::ConfirmEmptyFolder(int64_t accountId, std::wstring key)
    {
        auto strong = get_strong();
        auto store = Services::Get().Store();
        if (!store) co_return;
        std::optional<::Kabelpost::Core::Store::FolderRecord> folder;
        try
        {
            if (auto account = store->Account(accountId))
                if (auto found = store->FindFolder(account->Address, ::Kabelpost::Core::Json::ToUtf8(key)))
                    folder = store->Folder(found->Id, true);
        }
        catch (Core::Store::StoreError const&)
        {
        }
        if (!folder) co_return;

        auto name = FolderName({ key, folder->Leaf(), 0 });
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(hstring{ Strings::Format(L"EmptyTitle", { name }) }));
        TextBlock text;
        text.Text(Strings::Format(L"EmptyText", { std::to_wstring(folder->Total) }));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(Strings::Get(L"Delete"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;

        // The list on show, if it is this one, empty at once.
        if (folder->Id == m_folderId)
        {
            std::vector<int64_t> all;
            for (auto const& m : m_messages) all.push_back(m.Id);
            for (auto id : all) Remove(id, [] {});
        }
        if (auto& empty = Services::Get().EmptyFolder) empty(folder->Id);
    }

    fire_and_forget MainWindow::ConfirmDeleteFolder(::Kabelpost::Core::Ui::FolderDeletion plan)
    {
        auto strong = get_strong();
        // Planned from the uncounted list: its messages counted now, alone.
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (auto folder = store->Folder(plan.FolderId, true)) plan.Messages = folder->Total;
            }
            catch (Core::Store::StoreError const&)
            {
            }
        }
        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(hstring{ Strings::Format(L"DeleteFolderTitle", { plan.Name }) }));
        TextBlock text;
        text.Text(Strings::Format(plan.KeptInAllMail ? L"DeleteLabelText" : L"DeleteFolderText",
                                  { std::to_wstring(plan.Messages) }));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(Strings::Get(L"Delete"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Close);
        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;
        if (auto& remove = Services::Get().DeleteFolder) remove(plan.FolderId);
    }

    fire_and_forget MainWindow::PromptNewFolder(int64_t accountId, std::wstring parentKey, std::wstring parentTag)
    {
        namespace Ui = ::Kabelpost::Core::Ui;
        auto strong = get_strong();
        auto store = Services::Get().Store();
        if (!store) co_return;
        std::vector<::Kabelpost::Core::Store::FolderRecord> folders;
        try
        {
            folders = store->Folders(accountId);
        }
        catch (Core::Store::StoreError const&)
        {
            co_return;
        }
        bool labels = Ui::UsesLabels(folders);

        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(Strings::Get(labels ? L"NewLabelTitle" : L"NewFolderTitle")));
        StackPanel panel;
        panel.Spacing(8);
        panel.MinWidth(320);
        if (!parentKey.empty())
        {
            std::wstring parentName = parentKey;
            for (auto const& f : folders)
                if (::Kabelpost::Core::Json::FromUtf8(f.Key()) == parentKey) parentName = f.Leaf();
            TextBlock inside;
            inside.Text(Strings::Format(L"NewFolderInside", { parentName }));
            inside.TextWrapping(TextWrapping::Wrap);
            panel.Children().Append(inside);
        }
        TextBox box;
        box.Header(box_value(Strings::Get(L"FolderNameHeader")));
        panel.Children().Append(box);
        TextBlock problem;
        problem.TextWrapping(TextWrapping::Wrap);
        problem.Foreground(Application::Current().Resources().Lookup(box_value(L"SystemFillColorCriticalBrush")).as<Media::Brush>());
        problem.Visibility(Visibility::Collapsed);
        panel.Children().Append(problem);
        dialog.Content(panel);
        dialog.PrimaryButtonText(Strings::Get(L"CreateButton"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);
        dialog.IsPrimaryButtonEnabled(false);

        // Checked as it is typed: what the model says of the name.
        auto check = [=]() mutable
        {
            using Problem = Ui::FolderCreation::Problem;
            auto plan = Ui::PlanFolderCreation(parentKey, std::wstring(box.Text()), folders);
            dialog.IsPrimaryButtonEnabled(plan.Why == Problem::None);
            std::wstring text;
            if (plan.Why == Problem::Exists) text = Strings::Format(L"FolderNameExists", { std::wstring(box.Text()) });
            else if (plan.Why == Problem::Delimiter) text = Strings::Format(L"FolderNameDelimiter", { std::wstring(1, plan.Delimiter) });
            problem.Text(text);
            problem.Visibility(text.empty() ? Visibility::Collapsed : Visibility::Visible);
        };
        box.TextChanged([check](auto&&, auto&&) mutable { check(); });
        box.Loaded([box](auto&&, auto&&) { box.Focus(FocusState::Programmatic); });

        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;
        auto plan = Ui::PlanFolderCreation(parentKey, std::wstring(box.Text()), folders);
        if (plan.Why != Ui::FolderCreation::Problem::None) co_return;
        // Its parent opens to show it.
        if (!parentTag.empty()) m_openNext.insert(parentTag);
        if (auto& create = Services::Get().CreateFolder) create(accountId, plan.RawName, plan.Name, plan.Delimiter);
    }

    void MainWindow::MarkAddressRead(std::wstring const& address)
    {
        // Its account: its own, or the one its mail comes through.
        auto& services = Services::Get();
        std::wstring accountAddress = address;
        for (auto const& identity : services.Mail.Identities)
            if (identity.Address == address && identity.Kind == Core::IdentityKind::Forwarded) accountAddress = identity.Via;
        auto store = services.Store();
        if (!store) return;
        int64_t accountId = 0;
        bool listCounts = false;
        try
        {
            for (auto const& account : store->Accounts())
                if (account.Address == accountAddress) accountId = account.Id;
            if (m_address == address && m_folderId)
                if (auto folder = store->Folder(m_folderId, false))
                    listCounts = ::Kabelpost::Core::Store::MailStore::CountsAsUnread(*folder);
        }
        catch (::Kabelpost::Core::Store::StoreError const& e)
        {
            ::Kabelpost::Trace::Log(L"ui: " + e.Message);
        }
        if (!accountId) return;
        // The list on show, if it is one of its folders, reads as read at
        // once; a spinner on the address until the host is done.
        if (listCounts)
            for (size_t i = 0; i < m_messages.size(); ++i)
                if (!m_messages[i].Seen)
                {
                    m_messages[i].Seen = true;
                    UpdateRow(i);
                }
        auto tag = ::Kabelpost::Core::Ui::TagOfAddress(address);
        m_marking.insert(tag);
        BuildNavigation();
        if (auto& mark = services.MarkAddressRead) mark(accountId, address, tag);
    }

    void MainWindow::AttachReorder(NavigationViewItem const& item, std::wstring const& address)
    {
        // Right-click or Shift+F10 on the address - not on one of its
        // folders - moves it up or down.
        item.ContextRequested([this, weak = make_weak(item), address](auto&&, Microsoft::UI::Xaml::Input::ContextRequestedEventArgs const& args)
        {
            auto item = weak.get();
            if (!item) return;
            for (auto at = args.OriginalSource().try_as<DependencyObject>(); at; at = Media::VisualTreeHelper::GetParent(at))
                if (auto hit = at.try_as<NavigationViewItem>())
                {
                    if (hit != item) return;
                    break;
                }
            args.Handled(true);

            MenuFlyout menu;

            // Mark all as read: all its mail its count counts.
            for (auto const& shown : m_shownAddresses)
                if (shown.Address == address && shown.Unread > 0 && !shown.Marking)
                {
                    MenuFlyoutItem read;
                    read.Text(Strings::Get(L"MarkAllRead"));
                    FontIcon readIcon;
                    readIcon.Glyph(L"\uE8C3");
                    read.Icon(readIcon);
                    read.Click([this, address](auto&&, auto&&) { MarkAddressRead(address); });
                    menu.Items().Append(read);
                    menu.Items().Append(MenuFlyoutSeparator());
                }

            AddMoveItems(menu, address);
            menu.Items().Append(MenuFlyoutSeparator());

            // A group around it - unless it is one alone already - or out
            // of the one it is in.
            auto const& services = Services::Get();
            auto entries = ::Kabelpost::Core::Ui::ArrangeAddresses(services.Mail, services.Settings);
            auto groupId = ::Kabelpost::Core::Ui::GroupOf(entries, address);
            auto beside = ::Kabelpost::Core::Ui::EntriesBeside(entries, address);
            MenuFlyoutItem group;
            group.Text(Strings::Get(L"NewGroup"));
            FontIcon groupIcon;
            groupIcon.Glyph(L"\uE902");
            group.Icon(groupIcon);
            group.Click([this, address](auto&&, auto&&)
            {
                auto& s = Services::Get();
                ::Kabelpost::Core::Ui::NewGroup(s.Settings, s.Mail, address);
                s.SaveAndNotify();
                BuildNavigation();
            });
            if (groupId.empty() || beside.size() > 1) menu.Items().Append(group);
            {
                if (auto id = groupId; !id.empty())
                {
                    MenuFlyoutItem leave;
                    leave.Text(Strings::Get(L"LeaveGroup"));
                    FontIcon leaveIcon;
                    leaveIcon.Glyph(L"\uE89F");
                    leave.Icon(leaveIcon);
                    leave.Click([this, address](auto&&, auto&&)
                    {
                        auto& s = Services::Get();
                        ::Kabelpost::Core::Ui::LeaveGroup(s.Settings, s.Mail, address);
                        s.SaveAndNotify();
                        BuildNavigation();
                    });
                    menu.Items().Append(leave);
                    MenuFlyoutItem ungroup;
                    ungroup.Text(Strings::Get(L"RemoveGroup"));
                    FontIcon ungroupIcon;
                    ungroupIcon.Glyph(L"\uE738");
                    ungroup.Icon(ungroupIcon);
                    ungroup.Click([this, id](auto&&, auto&&)
                    {
                        auto& s = Services::Get();
                        ::Kabelpost::Core::Ui::RemoveGroup(s.Settings, s.Mail, id);
                        s.SaveAndNotify();
                        BuildNavigation();
                    });
                    menu.Items().Append(ungroup);
                }
            }

            // A forwarded address shown apart: back among its account's mail.
            // Only the address goes - its mail is the account's, and stays.
            if (auto store = Services::Get().Store())
            {
                std::optional<Core::Store::IdentityRecord> identity;
                try
                {
                    identity = store->IdentityWithAddress(address);
                }
                catch (Core::Store::StoreError const&)
                {
                }
                if (identity)
                {
                    menu.Items().Append(MenuFlyoutSeparator());
                    MenuFlyoutItem together;
                    together.Text(Strings::Get(L"IdentityStopApart"));
                    FontIcon togetherIcon;
                    togetherIcon.Glyph(L"");
                    together.Icon(togetherIcon);
                    together.Click([this, id = identity->Id, accountId = identity->AccountId, address](auto&&, auto&&)
                    {
                        StopShowingApart(id, accountId, address);
                    });
                    menu.Items().Append(together);
                }
            }

            // Its folders back in the server's order, once moved.
            if (Services::Get().Settings.FolderOrder.contains(address))
            {
                menu.Items().Append(MenuFlyoutSeparator());
                MenuFlyoutItem reset;
                reset.Text(Strings::Get(L"FolderOrderReset"));
                FontIcon resetIcon;
                resetIcon.Glyph(L"\uE8CB");
                reset.Icon(resetIcon);
                reset.Click([this, address](auto&&, auto&&)
                {
                    auto& services = Services::Get();
                    services.Settings.FolderOrder.erase(address);
                    services.SaveAndNotify();
                    BuildNavigation();
                });
                menu.Items().Append(reset);
            }

            // An account's own address: a new folder at the top of it.
            if (auto store = Services::Get().Store())
            {
                try
                {
                    for (auto const& account : store->Accounts())
                        if (_wcsicmp(account.Address.c_str(), address.c_str()) == 0)
                        {
                            bool labels = ::Kabelpost::Core::Ui::UsesLabels(store->Folders(account.Id, false));
                            menu.Items().Append(MenuFlyoutSeparator());
                            MenuFlyoutItem add;
                            add.Text(Strings::Get(labels ? L"NewLabel" : L"NewFolder"));
                            FontIcon icon;
                            icon.Glyph(L"\uE8F4");
                            add.Icon(icon);
                            add.Click([this, id = account.Id](auto&&, auto&&) { PromptNewFolder(id, L"", L""); });
                            menu.Items().Append(add);
                        }
                }
                catch (Core::Store::StoreError const&)
                {
                }
            }

            Microsoft::UI::Xaml::Controls::Primitives::FlyoutShowOptions options;
            Windows::Foundation::Point point;
            if (args.TryGetPosition(item, point)) options.Position(point);
            menu.ShowAt(item, options);
        });

        AttachEntryDrag(item, address);
    }

    void MainWindow::AttachEntryDrag(NavigationViewItem const& item, std::wstring const& key)
    {
        // An address dragged onto another: before it, or after it from the
        // lower half of its row (or its folders) on - into that one's group,
        // or out of its own. The item keeps the pointer for itself when
        // pressed, so the drag is started here once the pressed pointer has
        // moved a little.
        namespace Ui = ::Kabelpost::Core::Ui;
        item.CanDrag(true);
        item.AllowDrop(true);
        auto pressed = std::make_shared<std::optional<Windows::Foundation::Point>>();
        item.AddHandler(UIElement::PointerPressedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [weak = make_weak(item), pressed](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
                            {
                                auto item = weak.get();
                                if (!item) return;
                                auto point = args.GetCurrentPoint(item);
                                // Only the address's own row, not its folders.
                                if (point.Properties().IsLeftButtonPressed() && point.Position().Y < 40)
                                    *pressed = point.Position();
                            })),
                        true);
        item.AddHandler(UIElement::PointerMovedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [weak = make_weak(item), pressed](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
                            {
                                auto item = weak.get();
                                if (!*pressed || !item) return;
                                auto point = args.GetCurrentPoint(item);
                                if (!point.Properties().IsLeftButtonPressed())
                                {
                                    pressed->reset();
                                    return;
                                }
                                auto dx = point.Position().X - (*pressed)->X, dy = point.Position().Y - (*pressed)->Y;
                                if (dx * dx + dy * dy < 36) return;
                                pressed->reset();
                                item.StartDragAsync(point);
                            })),
                        true);
        item.AddHandler(UIElement::PointerReleasedEvent(),
                        box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                            [pressed](auto&&, auto&&) { pressed->reset(); })),
                        true);
        item.DragStarting([this, key](auto&&, DragStartingEventArgs const& args)
        {
            m_dragAddress = key;
            args.Data().SetText(key);
            args.Data().RequestedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
        });
        item.DropCompleted([this](auto&&, auto&&)
        {
            m_dragAddress.clear();
            HideDropMark();
        });
        // Where a drop here lands - nowhere, on itself, unless that is
        // just outside its own group.
        auto spotOf = [this, weak = make_weak(item), key](DragEventArgs const& args) -> std::optional<Ui::DropSpot>
        {
            auto item = weak.get();
            if (m_dragAddress.empty() || !item) return std::nullopt;
            GroupPlace group;
            if (auto at = m_groupPlaces.find(key); at != m_groupPlaces.end()) group = at->second;
            auto spot = Ui::DropOnAddress(key, group.Id, group.First, group.Last, args.GetPosition(item).Y,
                                          item.ActualHeight());
            if (m_dragAddress == key && !spot.Outside) return std::nullopt;
            return spot;
        };
        item.DragOver([this, weak = make_weak(item), spotOf](auto&&, DragEventArgs const& args)
        {
            auto item = weak.get();
            auto spot = spotOf(args);
            if (!spot)
            {
                if (!m_dragAddress.empty()) HideDropMark();
                return;
            }
            args.Handled(true);
            args.AcceptedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Move);
            args.DragUIOverride().IsCaptionVisible(false);
            args.DragUIOverride().IsGlyphVisible(false);
            ShowDropMark(item, spot->Where, spot->Outside);
        });
        item.DragLeave([this](auto&&, auto&&) { HideDropMark(); });
        item.Drop([this, spotOf](auto&&, DragEventArgs const& args)
        {
            HideDropMark();
            auto spot = spotOf(args);
            if (!spot) return;
            args.Handled(true);
            auto moving = std::exchange(m_dragAddress, {});
            // After the item's own handlers return: the list is rebuilt.
            DispatcherQueue().TryEnqueue([this, moving, spot = *spot] { MoveEntry(moving, spot.Target, spot.Where); });
        });
    }

    void MainWindow::ShowDropMark(NavigationViewItem const& item, ::Kabelpost::Core::Ui::Place place, bool outside)
    {
        // The item's place over the window: the line along its top, or its
        // bottom - below its folders, when it is opened out. Outside its
        // group: in the room around the group, apart from it.
        auto origin = item.TransformToVisual(DropLayer()).TransformPoint({ 0, 0 });
        double width = item.ActualWidth(), height = item.ActualHeight();
        double y = place == ::Kabelpost::Core::Ui::Place::Before ? origin.Y : origin.Y + height;
        if (outside) y += place == ::Kabelpost::Core::Ui::Place::Before ? -6 : 6;
        Canvas::SetLeft(DropLine(), origin.X + 8);
        Canvas::SetTop(DropLine(), y - 1.5);
        DropLine().Width(std::max(0.0, width - 16));
        DropLine().Visibility(Visibility::Visible);
    }

    void MainWindow::HideDropMark()
    {
        DropLine().Visibility(Visibility::Collapsed);
    }

    void MainWindow::OnSelectionChanged(NavigationViewItem const& item)
    {
        auto tag = TagOf(item);

        if (tag == L"settings")
        {
            Show(View::Settings);
        }
        else if (tag == ::Kabelpost::Core::Ui::HistoryTag)
        {
            Show(View::History);
        }
        else if (tag == ::Kabelpost::Core::Ui::CalendarTag)
        {
            Show(View::Calendar);
        }
        else if (tag == FlaggedTag)
        {
            ShowFlagged();
        }
        else if (tag.starts_with(IdentityTag))
        {
            item.IsExpanded(true);
            ShowFolder(tag.substr(wcslen(IdentityTag)), L"inbox");
        }
        else if (tag.starts_with(FolderTag))
        {
            auto rest = tag.substr(wcslen(FolderTag));
            auto bar = rest.rfind(L'|');
            ShowFolder(rest.substr(0, bar), rest.substr(bar + 1));
        }
        // Noted once the folder or page is on show, with no message open.
        RememberView();
    }

    void MainWindow::ShowFolder(std::wstring const& address, std::wstring const& folderKey)
    {
        std::wstring title = folderKey;
        for (auto const& identity : Services::Get().Mail.Identities)
            if (identity.Address == address)
                for (auto const& folder : identity.Folders)
                    if (folder.Key == folderKey)
                        title = FolderName(folder);

        FolderTitle().Text(title);
        FolderSubtitle().Text(address);
        MailEmptyText().Text(Strings::Get(L"MailEmptyText/Text"));

        // Out of a search: its words go from the box.
        if (!m_search.empty() && !SearchBox().Text().empty())
        {
            m_searchTimer.Stop();
            SearchBox().Text(L"");
        }
        m_search.clear();
        m_flaggedView = false;
        m_promotionsAccount = 0;
        m_address = address;
        m_folderId = 0;
        // A forwarded address's folders are its account's, seen through
        // a filter (LoadMessages).
        std::wstring accountAddress = address;
        for (auto const& identity : Services::Get().Mail.Identities)
            if (identity.Address == address && identity.Kind == Core::IdentityKind::Forwarded) accountAddress = identity.Via;
        if (accountAddress != address) FolderSubtitle().Text(Strings::Format(L"ForwardedTo", { accountAddress }));
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (folderKey == ::Kabelpost::Core::Store::MailStore::PromotionsKey)
                {
                    for (auto const& account : store->Accounts())
                        if (account.Address == accountAddress) m_promotionsAccount = account.Id;
                }
                else if (auto folder = store->FindFolder(accountAddress, ::Kabelpost::Core::Json::ToUtf8(folderKey)))
                {
                    m_folderId = folder->Id;
                }
            }
            catch (::Kabelpost::Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: " + e.Message);
            }
        }

        m_view.Close();
        LoadMessages();
        // No message open, so none marked in the list either - a list kept as
        // it was (the same folder again) would still mark the last one, and
        // clicking it would then open nothing.
        m_updatingList = true;
        MessageList().SelectedIndex(-1);
        m_updatingList = false;
        UpdateIdentityBar();
        SetReading(false);
        Show(View::Mail);
        ReopenLast();
    }

    void MainWindow::ShowFlagged()
    {
        FolderTitle().Text(Strings::Get(L"FlaggedNav"));
        MailEmptyText().Text(Strings::Get(L"FlaggedEmpty"));
        m_search.clear();
        m_address.clear();
        m_folderId = 0;
        m_promotionsAccount = 0;
        m_flaggedView = true;
        m_view.Close();
        LoadMessages();
        m_updatingList = true;
        MessageList().SelectedIndex(-1);
        m_updatingList = false;
        UpdateIdentityBar();
        SetReading(false);
        Show(View::Mail);
        ReopenLast();
    }

    std::wstring MainWindow::ListKey() const
    {
        return std::to_wstring(m_folderId) + L"|" + std::to_wstring(m_promotionsAccount) + L"|" + (m_flaggedView ? L"f" : L"") +
               L"|" + m_address + L"|" + m_search;
    }

    void MainWindow::ReopenLast()
    {
        // The message last open in this list open again, where it is in it
        // now - not in the narrow layout, where it would take the list's
        // place.
        if (m_narrow) return;
        int index = IndexOf(m_view.LastOpenIn(ListKey()));
        if (index < 0) return;
        MessageList().SelectedIndex(index);
        MessageList().ScrollIntoView(MessageList().Items().GetAt(static_cast<uint32_t>(index)));
    }

    namespace
    {
        using ::Kabelpost::Rows::MakeMessageRow;
        using ::Kabelpost::Rows::RowName;

        /// The part of a row named so (MakeMessageRow); null if none.
        FrameworkElement FindTagged(Panel const& panel, std::wstring_view tag)
        {
            for (auto const& child : panel.Children())
            {
                auto element = child.try_as<FrameworkElement>();
                if (!element) continue;
                if (unbox_value_or<hstring>(element.Tag(), L"") == tag) return element;
                if (auto inner = child.try_as<Panel>())
                    if (auto found = FindTagged(inner, tag)) return found;
            }
            return nullptr;
        }
    }

    void MainWindow::LoadMessages()
    {
        // Another list than before starts at its newest page again.
        if (m_listKey != ListKey())
            m_listLimit = ::Kabelpost::Core::Ui::ListPage;
        m_messages.clear();
        m_locations.clear();
        if (auto store = Services::Get().Store(); store && (m_folderId || !m_search.empty() || m_flaggedView || m_promotionsAccount))
        {
            try
            {
                if (m_promotionsAccount && m_search.empty())
                {
                    // The address's own: the account's without its forwarded
                    // addresses' mail, a forwarded address's only its.
                    std::optional<Core::Store::IdentityFilter> filter;
                    if (auto inbox = store->FolderWithRole(m_promotionsAccount, "inbox"))
                        filter = store->FilterFor(m_address, *inbox);
                    m_messages = store->Promotions(m_promotionsAccount, m_listLimit,
                                                   filter && !filter->Empty() ? &*filter : nullptr);
                }
                else if (m_flaggedView && m_search.empty())
                {
                    // Flagged in any account, each with where it is.
                    ::Kabelpost::Core::Search::Query query;
                    query.Flagged = true;
                    for (auto& hit : ::Kabelpost::Core::Ui::FlaggedList(store->Search(query, m_listLimit)))
                    {
                        auto folder = hit.FolderRole.empty()
                                          ? hit.FolderName
                                          : FolderName({ ::Kabelpost::Core::Json::FromUtf8(hit.FolderRole), hit.FolderName, 0 });
                        m_locations.push_back(folder + L"  ·  " + hit.Address);
                        m_messages.push_back(std::move(hit.Message));
                    }
                    FolderSubtitle().Text(Strings::Format(L"SearchCount", { std::to_wstring(m_messages.size()) }));
                }
                else if (m_search.empty())
                {
                    // Only this address's mail, or the account's without
                    // that of the addresses kept apart.
                    std::optional<Core::Store::IdentityFilter> filter;
                    bool withoutPromotions = false;
                    if (auto folder = store->Folder(m_folderId))
                    {
                        filter = store->FilterFor(m_address, *folder);
                        // Shown apart: the Inbox without its promotions.
                        withoutPromotions = folder->Role == "inbox" && Services::Get().Settings.HidePromotions;
                    }
                    m_messages = store->Messages(m_folderId, m_listLimit, 0, filter && !filter->Empty() ? &*filter : nullptr,
                                                 withoutPromotions);
                    // Drafts: those written here and not on the server yet
                    // too, in their place by time.
                    if (auto folder = store->Folder(m_folderId, false); folder && folder->Role == "drafts")
                    {
                        std::wstring forwarded;
                        for (auto const& identity : Services::Get().Mail.Identities)
                            if (identity.Address == m_address && identity.Kind == Core::IdentityKind::Forwarded)
                                forwarded = m_address;
                        auto account = store->Account(folder->AccountId);
                        auto local = account ? ::Kabelpost::Core::Ui::LocalDraftRows(store->DraftsNotOnServer(folder->AccountId),
                                                                                      m_folderId, *account, forwarded)
                                             : std::vector<::Kabelpost::Core::Store::MessageRecord>{};
                        if (!local.empty())
                        {
                            m_messages.insert(m_messages.end(), local.begin(), local.end());
                            std::stable_sort(m_messages.begin(), m_messages.end(),
                                             [](auto const& a, auto const& b) { return a.Received > b.Received; });
                        }
                    }
                }
                else
                {
                    for (auto& hit : store->Search(::Kabelpost::Core::Search::Parse(m_search), m_listLimit))
                    {
                        auto folder = hit.FolderRole.empty()
                                          ? hit.FolderName
                                          : FolderName({ ::Kabelpost::Core::Json::FromUtf8(hit.FolderRole), hit.FolderName, 0 });
                        m_locations.push_back(folder + L"  ·  " + hit.Address);
                        m_messages.push_back(std::move(hit.Message));
                    }
                    auto count = Strings::Format(L"SearchCount", { std::to_wstring(m_messages.size()) });
                    FolderSubtitle().Text(m_searchingServer ? count + L"  ·  " + Strings::Get(L"SearchingServer") : count);
                }
            }
            catch (::Kabelpost::Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: " + e.Message);
            }
        }
        // Those waiting out their Undo are gone already, as far as the
        // user is concerned.
        if (m_pending)
            for (size_t i = m_messages.size(); i-- > 0;)
                if (std::find(m_pending->Ids.begin(), m_pending->Ids.end(), m_messages[i].Id) != m_pending->Ids.end())
                {
                    m_messages.erase(m_messages.begin() + i);
                    if (i < m_locations.size()) m_locations.erase(m_locations.begin() + i);
                }

        auto list = MessageList();

        // The same messages as listed already - a flag changed, a body came -
        // update the rows that differ, so nothing jumps or scrolls.
        auto previous = std::move(m_shown);
        m_shown.clear();
        for (auto const& m : m_messages) m_shown.push_back(m.Id);
        if (previous == m_shown && list.Items().Size() == m_messages.size())
        {
            for (size_t i = 0; i < m_messages.size(); ++i)
                if (m_rowState[i] != RowState(m_messages[i])) UpdateRow(i);
            UpdateActions();
            return;
        }

        // Messages gone or come, the rest as they were: those rows out and
        // in, the list where it is scrolled to.
        // Only the same list come again: another folder starts at its top.
        auto listKey = ListKey();
        bool sameList = std::exchange(m_listKey, listKey) == listKey;
        if (sameList && list.Items().Size() == previous.size())
            if (auto edit = ::Kabelpost::Core::Ui::PlanListEdit(previous, m_shown))
            {
                std::map<int64_t, decltype(m_rowState)::value_type> states;
                for (size_t i = 0; i < previous.size() && i < m_rowState.size(); ++i) states.emplace(previous[i], m_rowState[i]);
                m_updatingList = true;
                for (auto at : edit->Remove) list.Items().RemoveAt(static_cast<uint32_t>(at));
                m_rowState.clear();
                for (size_t i = 0; i < m_messages.size(); ++i)
                {
                    auto found = states.find(m_messages[i].Id);
                    m_rowState.push_back(found != states.end() ? found->second : RowState(m_messages[i]));
                }
                for (auto at : edit->Insert)
                {
                    auto row = MessageRow(at);
                    AttachMenu(row, m_messages[at].Id);
                    list.Items().InsertAt(static_cast<uint32_t>(at), row);
                }
                m_updatingList = false;
                // Rows that changed, the new ones (their line under them), and
                // the last two (the last has none).
                std::set<size_t> refresh(edit->Insert.begin(), edit->Insert.end());
                for (size_t i = 0; i < m_messages.size(); ++i)
                    if (m_rowState[i] != RowState(m_messages[i])) refresh.insert(i);
                if (!m_messages.empty()) refresh.insert(m_messages.size() - 1);
                if (m_messages.size() > 1) refresh.insert(m_messages.size() - 2);
                for (auto i : refresh) UpdateRow(i);
                DrawDividers();
                // The open message stays marked.
                m_updatingList = true;
                int selected = IndexOf(m_view.OpenMessage());
                if (list.SelectedIndex() != selected) list.SelectedIndex(selected);
                m_updatingList = false;
                UpdateActions();
                MailEmptyText().Visibility(m_messages.empty() ? Visibility::Visible : Visibility::Collapsed);
                return;
            }

        // Otherwise rebuilt whole: a few hundred rows, the selection carried over.
        m_updatingList = true;
        list.Items().Clear();
        m_rowState.clear();
        int selected = -1;
        for (size_t i = 0; i < m_messages.size(); ++i)
        {
            auto row = MessageRow(i);
            AttachMenu(row, m_messages[i].Id);
            list.Items().Append(row);
            m_rowState.push_back(RowState(m_messages[i]));
            if (m_messages[i].Id == m_view.OpenMessage() || (m_compose && m_messages[i].Id == m_composeMessage))
                selected = static_cast<int>(i);
        }
        if (selected >= 0) list.SelectedIndex(selected);
        m_updatingList = false;
        DrawDividers();
        UpdateActions();

        MailEmptyText().Visibility(m_messages.empty() ? Visibility::Visible : Visibility::Collapsed);
    }

    void MainWindow::AttachMenu(Grid const& row, int64_t messageId)
    {
        // Right-click, or Shift+F10: built when opened, from the message's
        // state at that moment.
        MenuFlyout menu;
        menu.Opening([this, weak = make_weak(menu), messageId](auto&&, auto&&)
        {
            auto menu = weak.get();
            if (!menu) return;
            // How long the menu takes to make, in the log: it must open at once.
            struct Timed
            {
                double Started{ ::Kabelpost::Trace::NowMs() };
                ~Timed() { ::Kabelpost::Trace::Log(L"ui: message menu in " + std::to_wstring(std::lround(::Kabelpost::Trace::NowMs() - Started)) + L" ms"); }
            } timed;
            menu.Items().Clear();
            int index = IndexOf(messageId);
            if (index < 0) return;
            auto const& m = m_messages[index];

            // One of several selected: what can be done to them all.
            if (auto ids = Targets(); ids.size() > 1 && std::find(ids.begin(), ids.end(), messageId) != ids.end())
            {
                auto many = [&](wchar_t const* key, hstring const& glyph, std::function<void()> action)
                {
                    MenuFlyoutItem entry;
                    entry.Text(Strings::Get(key));
                    FontIcon icon;
                    icon.Glyph(glyph);
                    entry.Icon(icon);
                    entry.Click([action](auto&&, auto&&) { action(); });
                    menu.Items().Append(entry);
                };
                many(L"MarkRead", L"\uE8C3", [this, ids] { SetFlags(ids, "seen", true); });
                many(L"MarkUnread", L"\uE715", [this, ids] { SetFlags(ids, "seen", false); });
                many(L"FlagMessage", L"\uE7C1", [this, ids] { FlagAll(ids); });
                menu.Items().Append(MenuFlyoutSeparator());
                many(L"Archive", L"\uE7B8", [this, ids] { Archive(ids); });
                many(L"Delete", L"\uE74D", [this, ids] { Delete(ids); });
                MenuFlyoutSubItem moveMany;
                moveMany.Text(Strings::Get(L"MoveTo"));
                FontIcon moveManyIcon;
                moveManyIcon.Glyph(L"\uE8DE");
                moveMany.Icon(moveManyIcon);
                FillMoveMenu(moveMany.Items(), ids);
                menu.Items().Append(moveMany);
                return;
            }

            auto item = [&](wchar_t const* key, hstring const& glyph, auto action)
            {
                MenuFlyoutItem entry;
                entry.Text(Strings::Get(key));
                FontIcon icon;
                icon.Glyph(glyph);
                entry.Icon(icon);
                entry.Click([action](auto&&, auto&&) { action(); });
                menu.Items().Append(entry);
            };
            // Answered from the list, without opening it first.
            using ComposeKind = Services::ComposeStart::Kind;
            item(L"MenuReply", L"", [this, messageId] { StartCompose(ComposeKind::Reply, messageId); });
            item(L"MenuReplyAll", L"", [this, messageId] { StartCompose(ComposeKind::ReplyAll, messageId); });
            item(L"MenuForward", L"", [this, messageId] { StartCompose(ComposeKind::Forward, messageId); });
            // Their keys, at the right as Windows menus show them - named as
            // the user's language names them ("Strg+R").
            for (auto [at, keys] : { std::pair{ 0u, L"KeysReply" }, { 1u, L"KeysReplyAll" }, { 2u, L"KeysForward" } })
                if (auto entry = menu.Items().GetAt(at).try_as<MenuFlyoutItem>())
                    entry.KeyboardAcceleratorTextOverride(Strings::Get(keys));
            menu.Items().Append(MenuFlyoutSeparator());
            bool seen = m.Seen, flagged = m.Flagged;
            item(seen ? L"MarkUnread" : L"MarkRead", seen ? L"\uE715" : L"\uE8C3",
                 [this, messageId, seen] { SetFlag(messageId, "seen", !seen); });
            item(flagged ? L"UnflagMessage" : L"FlagMessage", L"\uE7C1",
                 [this, messageId, flagged] { SetFlag(messageId, "flagged", !flagged); });
            menu.Items().Append(MenuFlyoutSeparator());
            if (ArchiveFolder(messageId))
                item(L"Archive", L"\uE7B8", [this, messageId] { Archive({ messageId }); });
            item(L"Delete", L"\uE74D", [this, messageId] { Delete({ messageId }); });
            bool promotion = false;
            if (auto store = Services::Get().Store())
            {
                try
                {
                    promotion = store->IsPromotion(messageId);
                }
                catch (::Kabelpost::Core::Store::StoreError const&)
                {
                }
            }
            if (promotion) item(L"NotPromotion", L"\uE8FB", [this, messageId] { NotPromotion(messageId); });
            switch (JunkPlan(messageId).What)
            {
            case ::Kabelpost::Core::Ui::JunkAction::Kind::MarkJunk:
                item(L"MarkJunk", L"\uE730", [this, messageId] { Junk(messageId); });
                break;
            case ::Kabelpost::Core::Ui::JunkAction::Kind::NotJunk:
                item(L"NotJunk", L"\uE8FB", [this, messageId] { Junk(messageId); });
                break;
            default:
                break;
            }
            MenuFlyoutSubItem move;
            move.Text(Strings::Get(L"MoveTo"));
            FontIcon moveIcon;
            moveIcon.Glyph(L"\uE8DE");
            move.Icon(moveIcon);
            FillMoveMenu(move.Items(), { messageId });
            menu.Items().Append(move);

            menu.Items().Append(MenuFlyoutSeparator());
            MenuFlyoutSubItem show;
            show.Text(Strings::Get(L"ListShow"));
            FontIcon showIcon;
            showIcon.Glyph(L"");
            show.Icon(showIcon);
            FillShowMenu(show.Items());
            menu.Items().Append(show);
        });
        row.ContextFlyout(menu);
    }

    void MainWindow::FillShowMenu(Windows::Foundation::Collections::IVector<MenuFlyoutItemBase> const& items)
    {
        using Settings = ::Kabelpost::Core::AppSettings;
        auto toggle = [&](wchar_t const* key, bool Settings::*field)
        {
            ToggleMenuFlyoutItem entry;
            entry.Text(Strings::Get(key));
            entry.IsChecked(Services::Get().Settings.*field);
            entry.Click([this, field](auto&&, auto&&)
            {
                auto& services = Services::Get();
                services.Settings.*field = !(services.Settings.*field);
                services.SaveAndNotify();
                // Every row made again, the open message kept selected.
                m_shown.clear();
                LoadMessages();
            });
            items.Append(entry);
        };
        toggle(L"ListShowPictures", &Settings::ListPictures);
        toggle(L"ListShowSenderAddress", &Settings::ListSenderAddress);
        toggle(L"ListShowRecipients", &Settings::ListRecipients);
        toggle(L"ListShowPreview", &Settings::ListPreview);
        toggle(L"ListShowDate", &Settings::ListDate);
        toggle(L"ListShowSize", &Settings::ListSize);
    }

    std::vector<::Kabelpost::Core::Store::FolderRecord> MainWindow::MoveTargets(int64_t messageId)
    {
        std::vector<::Kabelpost::Core::Store::FolderRecord> targets;
        auto record = RecordOf(messageId);
        auto store = Services::Get().Store();
        if (!store || !record) return targets;
        try
        {
            auto current = store->Folder(record->FolderId, false);
            if (!current) return targets;
            for (auto const& folder : store->Folders(current->AccountId, false))
                if (folder.Selectable && folder.Id != current->Id && folder.Role != "all" && folder.Role != "flagged")
                    targets.push_back(folder);
        }
        catch (::Kabelpost::Core::Store::StoreError const&)
        {
        }
        return targets;
    }

    std::optional<::Kabelpost::Core::Store::FolderRecord> MainWindow::ArchiveFolder(int64_t messageId)
    {
        for (auto const& folder : MoveTargets(messageId))
            if (folder.Role == "archive") return folder;
        return std::nullopt;
    }

    void MainWindow::FillMoveMenu(Windows::Foundation::Collections::IVector<MenuFlyoutItemBase> const& items,
                                  std::vector<int64_t> const& ids)
    {
        // The first one's account's folders: those of another account stay
        // where they are.
        items.Clear();
        if (ids.empty()) return;
        auto targets = MoveTargets(ids.front());
        bool labels = false;
        if (auto store = Services::Get().Store(); store && !targets.empty())
        {
            try
            {
                labels = ::Kabelpost::Core::Ui::UsesLabels(store->Folders(targets.front().AccountId, false));
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        for (auto const& folder : targets)
        {
            MenuFlyoutItem entry;
            // The special folders in the user's language; others by path.
            std::wstring name = folder.Role.empty() ? folder.Name
                              : FolderName({ ::Kabelpost::Core::Json::FromUtf8(folder.Role), folder.Leaf(), 0 });
            entry.Text(name);
            FontIcon icon;
            icon.Glyph(::Kabelpost::Core::Ui::FolderGlyph(::Kabelpost::Core::Json::FromUtf8(folder.Key()), labels));
            entry.Icon(icon);
            auto id = folder.Id;
            entry.Click([this, ids, id](auto&&, auto&&) { MoveTo(ids, id); });
            items.Append(entry);
        }
    }

    void MainWindow::Remove(int64_t messageId, std::function<void()> const& send)
    {
        Remove(std::vector<int64_t>{ messageId }, send, L"");
    }

    void MainWindow::Remove(std::vector<int64_t> const& ids, std::function<void()> const& send, std::wstring const& undo)
    {
        // The open message among them, or a selection of several, is
        // followed by the next message, as in Outlook.
        int64_t open = m_view.OpenMessage();
        bool drafting = m_compose && m_composeMessage && std::find(ids.begin(), ids.end(), m_composeMessage) != ids.end();
        bool wasOpen = std::find(ids.begin(), ids.end(), open) != ids.end() ||
                       SelectionPanel().Visibility() == Visibility::Visible || drafting;
        if (drafting)
        {
            // The draft being finished is the one deleted: it goes, unsaved.
            auto panel = std::exchange(m_compose, nullptr);
            m_composeMessage = 0;
            panel->Visibility(Visibility::Collapsed);
            panel->Abandon();
        }
        int first = -1;
        std::vector<::Kabelpost::Core::Ui::Uncounted> counted;
        if (!undo.empty())
            for (auto id : ids)
                if (int index = IndexOf(id); index >= 0) counted.push_back(CountedAt(m_messages[index]));
        m_updatingList = true;
        for (auto id : ids)
        {
            int index = IndexOf(id);
            if (index < 0) continue;
            first = first < 0 ? index : std::min(first, index);
            m_messages.erase(m_messages.begin() + index);
            m_rowState.erase(m_rowState.begin() + index);
            m_shown.erase(m_shown.begin() + index);
            if (index < static_cast<int>(m_locations.size())) m_locations.erase(m_locations.begin() + index);
            MessageList().Items().RemoveAt(static_cast<uint32_t>(index));
        }
        m_updatingList = false;
        if (first < 0) return;
        // A new first or last row: no line above or under it.
        DrawDividers();
        MailEmptyText().Visibility(m_messages.empty() ? Visibility::Visible : Visibility::Collapsed);

        if (undo.empty())
        {
            send();
        }
        else
        {
            // The one before goes now; this one waits out its Undo.
            FlushPending();
            m_pending = PendingRemoval{ ids, send, std::find(ids.begin(), ids.end(), open) != ids.end() ? open : 0,
                                        std::move(counted) };
            BuildNavigation();
            Button button;
            button.Content(box_value(Strings::Get(L"UndoButton")));
            button.Click([this](auto&&, auto&&) { UndoPending(); });
            UndoBar().Severity(InfoBarSeverity::Informational);
            UndoBar().Message(undo);
            UndoBar().ActionButton(button);
            UndoBar().IsOpen(true);
            m_undoTimer.Stop();
            m_undoTimer.Start();
        }

        if (wasOpen)
        {
            m_view.Close();
            if (m_messages.empty()) SetReading(false);
            else MessageList().SelectedIndex(std::min(first, static_cast<int>(m_messages.size()) - 1));
        }
    }

    void MainWindow::FlushPending()
    {
        if (!m_pending) return;
        auto pending = std::move(*m_pending);
        m_pending.reset();
        m_undoTimer.Stop();
        UndoBar().IsOpen(false);
        // Down until the host's new counts come.
        m_unconfirmed.insert(m_unconfirmed.end(), pending.Counted.begin(), pending.Counted.end());
        if (pending.Send) pending.Send();
    }

    void MainWindow::UndoPending()
    {
        // Never sent: the list made again has them back where they were.
        if (!m_pending) return;
        auto pending = std::move(*m_pending);
        m_pending.reset();
        m_undoTimer.Stop();
        UndoBar().IsOpen(false);
        BuildNavigation(); // the badges back up
        LoadMessages();
        if (pending.Open) OpenMessage(pending.Open);
    }

    ::Kabelpost::Core::Ui::Uncounted MainWindow::CountedAt(::Kabelpost::Core::Store::MessageRecord const& m)
    {
        // Under the address on show - or, listed from anywhere (Flagged,
        // search), its account's.
        ::Kabelpost::Core::Ui::Uncounted u;
        u.Unread = !m.Seen;
        u.Flagged = m.Flagged;
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (auto folder = store->Folder(m.FolderId, false))
                {
                    std::wstring address = m_address;
                    if (address.empty())
                        if (auto account = store->Account(folder->AccountId)) address = account->Address;
                    u.Tag = ::Kabelpost::Core::Ui::TagOfFolder(address, ::Kabelpost::Core::Json::FromUtf8(folder->Key()));
                }
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        return u;
    }

    std::vector<int64_t> MainWindow::Targets()
    {
        // What is selected in the list - one or several - or, with nothing
        // selected, the message open; nothing while one is being written.
        std::vector<int64_t> ids;
        auto list = MessageList();
        if (list.SelectedItems().Size() >= 1)
        {
            std::vector<uint32_t> indexes;
            for (auto const& item : list.SelectedItems())
                if (uint32_t index = 0; list.Items().IndexOf(item, index) && index < m_messages.size()) indexes.push_back(index);
            std::sort(indexes.begin(), indexes.end());
            for (auto index : indexes) ids.push_back(m_messages[index].Id);
            return ids;
        }
        if (!m_compose && m_view.OpenMessage()) ids.push_back(m_view.OpenMessage());
        return ids;
    }

    void MainWindow::ShowSelection()
    {
        SelectionCount().Text(Strings::Format(L"SelectedCount", { std::to_wstring(MessageList().SelectedItems().Size()) }));
        SetReading(false);
    }

    void MainWindow::FlagAll(std::vector<int64_t> const& ids)
    {
        // All flagged already: unflagged; otherwise all flagged.
        bool all = !ids.empty();
        for (auto id : ids)
            if (int i = IndexOf(id); i >= 0 && !m_messages[i].Flagged) all = false;
        SetFlags(ids, "flagged", !all);
    }

    std::wstring MainWindow::FolderNameOf(int64_t folderId)
    {
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (auto folder = store->Folder(folderId, false))
                    return folder->Role.empty() ? folder->Name
                                                : FolderName({ ::Kabelpost::Core::Json::FromUtf8(folder->Role), folder->Leaf(), 0 });
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        return {};
    }

    void MainWindow::MoveEach(std::vector<std::pair<int64_t, int64_t>> const& moves)
    {
        // A draft written here is not on the server to be moved.
        if (std::any_of(moves.begin(), moves.end(), [](auto const& move) { return move.first < 0; }))
        {
            std::vector<std::pair<int64_t, int64_t>> real;
            for (auto const& move : moves)
                if (move.first > 0) real.push_back(move);
            MoveEach(real);
            return;
        }
        if (moves.empty()) return;
        std::vector<int64_t> ids;
        for (auto const& [id, folder] : moves) ids.push_back(id);
        auto name = FolderNameOf(moves.front().second);
        auto text = ids.size() == 1 ? Strings::Format(L"MessageMoved", { name })
                                    : Strings::Format(L"MessagesMoved", { std::to_wstring(ids.size()), name });
        Remove(ids, [moves]
        {
            if (auto& move = Services::Get().MoveMessages) move(moves);
        }, text);
    }

    void MainWindow::Archive(std::vector<int64_t> const& ids)
    {
        // Each to its own account's archive; one without stays.
        std::vector<std::pair<int64_t, int64_t>> moves;
        for (auto id : ids)
            if (auto archive = ArchiveFolder(id)) moves.emplace_back(id, archive->Id);
        MoveEach(moves);
    }

    ::Kabelpost::Core::Ui::JunkAction MainWindow::JunkPlan(int64_t messageId)
    {
        auto record = RecordOf(messageId);
        auto store = Services::Get().Store();
        if (!store || !record) return {};
        try
        {
            auto current = store->Folder(record->FolderId, false);
            if (!current) return {};
            return ::Kabelpost::Core::Ui::PlanJunk(*current, store->Folders(current->AccountId, false));
        }
        catch (::Kabelpost::Core::Store::StoreError const&)
        {
            return {};
        }
    }

    void MainWindow::Junk(int64_t messageId)
    {
        // To Junk, or out of it to the Inbox: the server learns from where
        // the user puts a message.
        auto plan = JunkPlan(messageId);
        if (plan.What != ::Kabelpost::Core::Ui::JunkAction::Kind::None) MoveEach({ { messageId, plan.TargetFolderId } });
    }

    void MainWindow::Delete(std::vector<int64_t> const& ids)
    {
        if (ids.empty()) return;
        auto text = ids.size() == 1 ? Strings::Get(L"MessageDeleted")
                                    : Strings::Format(L"MessagesDeleted", { std::to_wstring(ids.size()) });
        Remove(ids, [ids]
        {
            // A draft written here, not on the server yet: discarded.
            auto& services = Services::Get();
            std::vector<int64_t> stored;
            for (auto id : ids)
                if (id < 0 && services.DiscardDraft) services.DiscardDraft(-id);
                else if (id > 0) stored.push_back(id);
            if (services.DeleteMessages) services.DeleteMessages(stored);
        }, text);
    }

    void MainWindow::MoveTo(std::vector<int64_t> const& ids, int64_t folderId)
    {
        // Only those of the folder's account: a move is within one.
        int64_t account = 0;
        std::vector<std::pair<int64_t, int64_t>> moves;
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (auto target = store->Folder(folderId, false)) account = target->AccountId;
                for (auto id : ids)
                    if (auto record = RecordOf(id))
                        if (auto folder = store->Folder(record->FolderId, false);
                            folder && folder->AccountId == account && folder->Id != folderId)
                            moves.emplace_back(id, folderId);
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        MoveEach(moves);
    }

    int MainWindow::IndexOf(int64_t messageId) const
    {
        for (size_t i = 0; i < m_messages.size(); ++i)
            if (m_messages[i].Id == messageId) return static_cast<int>(i);
        return -1;
    }

    void MainWindow::UpdateRow(size_t index)
    {
        if (index >= m_messages.size() || index >= m_rowState.size()) return;
        auto const& m = m_messages[index];
        auto now = RowState(m);
        auto const& was = m_rowState[index];
        if (was == now) return;
        // An attachment come or gone is a part not there, and a new subject
        // or time are text laid out again: the row made again.
        bool same = std::get<2>(was) == std::get<2>(now) && std::get<4>(was) == std::get<4>(now) &&
                    std::get<5>(was) == std::get<5>(now) && std::get<6>(was) == std::get<6>(now);
        auto row = same ? MessageList().Items().GetAt(static_cast<uint32_t>(index)).try_as<Grid>() : Grid{ nullptr };
        auto dot = row ? FindTagged(row, L"dot") : nullptr;
        auto from = row ? FindTagged(row, L"from").try_as<TextBlock>() : nullptr;
        auto flag = row ? FindTagged(row, L"flag") : nullptr;
        auto preview = row ? FindTagged(row, L"preview").try_as<TextBlock>() : nullptr;
        bool previewShown = Services::Get().Settings.ListPreview;
        if (!dot || !from || !flag || (previewShown && !preview))
        {
            RefreshRow(index);
            return;
        }
        dot.Visibility(m.Seen ? Visibility::Collapsed : Visibility::Visible);
        from.FontWeight(m.Seen ? Windows::UI::Text::FontWeights::Normal() : Windows::UI::Text::FontWeights::SemiBold());
        flag.Visibility(m.Flagged ? Visibility::Visible : Visibility::Collapsed);
        if (preview)
        {
            preview.Text(m.Preview);
            preview.Visibility(m.Preview.empty() ? Visibility::Collapsed : Visibility::Visible);
        }
        Automation::AutomationProperties::SetName(row, hstring{ RowName(m) });
        m_rowState[index] = now;
    }

    void MainWindow::Divide(Grid const& row, size_t index, size_t count)
    {
        // A line between rows, as between the rows of a Settings card - drawn
        // half by the row above (its bottom border) and half by the row below
        // (its top), so that it lies on the edge between them, midway between
        // their highlights; a line drawn by one row alone hugs that row's
        // highlight, and the list clips what goes over a row's edge. Each
        // half whole screen pixels, so neither blurs: a one-pixel line, at
        // 100 %, is the upper row's alone.
        auto root = MessageList().XamlRoot();
        double scale = root ? root.RasterizationScale() : 1.0;
        int pixels = std::max(1, static_cast<int>(std::lround(scale)));
        double above = (pixels / 2) / scale, below = (pixels - pixels / 2) / scale;
        row.BorderBrush(Application::Current().Resources().Lookup(box_value(L"DividerStrokeColorDefaultBrush")).as<Media::Brush>());
        row.BorderThickness(ThicknessHelper::FromLengths(0, index > 0 ? above : 0, 0, index + 1 < count ? below : 0));
    }

    void MainWindow::DrawDividers()
    {
        auto items = MessageList().Items();
        for (uint32_t i = 0; i < items.Size(); ++i)
            if (auto row = items.GetAt(i).try_as<Grid>()) Divide(row, i, items.Size());
    }

    void MainWindow::RefreshRow(size_t index)
    {
        auto row = MessageRow(index);
        AttachMenu(row, m_messages[index].Id);
        Divide(row, index, m_messages.size());

        // Selected, it stays so - one of several too, the others kept.
        auto list = MessageList();
        uint32_t at = 0;
        bool selected = list.SelectedItems().IndexOf(list.Items().GetAt(static_cast<uint32_t>(index)), at);
        bool many = list.SelectedItems().Size() > 1;
        m_updatingList = true;
        list.Items().SetAt(static_cast<uint32_t>(index), row);
        if (selected && many) list.SelectedItems().Append(row);
        else if (selected) list.SelectedIndex(static_cast<int>(index));
        m_updatingList = false;
        m_rowState[index] = RowState(m_messages[index]);
    }

    void MainWindow::SetFlag(int64_t messageId, std::string const& kind, bool value, bool record)
    {
        SetFlags({ messageId }, kind, value, record);
    }

    void MainWindow::SetFlags(std::vector<int64_t> const& ids, std::string const& kind, bool value, bool record)
    {
        std::vector<int64_t> stored;
        for (auto id : ids)
        {
            int index = IndexOf(id);
            if (index >= 0)
            {
                auto& m = m_messages[index];
                if (kind == "seen") m.Seen = value;
                else m.Flagged = value;
                UpdateRow(static_cast<size_t>(index));
            }
            // A draft written here has no flags on a server.
            if (id > 0) stored.push_back(id);
        }
        UpdateActions();
        if (auto& set = Services::Get().SetFlags) set(stored, kind, value, record);
    }

    void MainWindow::UpdateActions()
    {
        int index = IndexOf(m_view.OpenMessage());
        if (index < 0) return;
        auto const& m = m_messages[index];

        auto label = [](Controls::Button const& button, std::wstring const& text)
        {
            ToolTipService::SetToolTip(button, box_value(hstring{ text }));
            Automation::AutomationProperties::SetName(button, hstring{ text });
        };
        // The open envelope marks unread; the closed one marks read.
        ReadToggleIcon().Glyph(m.Seen ? L"\uE715" : L"\uE8C3");
        label(ReadToggle(), Strings::Get(m.Seen ? L"MarkUnread" : L"MarkRead"));
        FlagToggleIcon().Glyph(m.Flagged ? L"\uE7C1" : L"\uE7C1");
        FlagToggleIcon().Foreground(m.Flagged ? Media::SolidColorBrush(Windows::UI::Color{ 255, 0xC4, 0x2B, 0x1C })
                                              : Application::Current().Resources().Lookup(box_value(L"TextFillColorPrimaryBrush")).as<Media::Brush>());
        label(FlagToggle(), Strings::Get(m.Flagged ? L"UnflagMessage" : L"FlagMessage"));
        ArchiveButton().IsEnabled(ArchiveFolder(m_view.OpenMessage()).has_value());
        auto junk = JunkPlan(m_view.OpenMessage()).What;
        m_junkWanted = junk != ::Kabelpost::Core::Ui::JunkAction::Kind::None;
        bool inJunk = junk == ::Kabelpost::Core::Ui::JunkAction::Kind::NotJunk;
        JunkToggleIcon().Glyph(inJunk ? L"\uE8FB" : L"\uE730");
        label(JunkToggle(), Strings::Get(inJunk ? L"NotJunk" : L"MarkJunk"));
        FitActions();
    }

    void MainWindow::FitActions()
    {
        // In their order; Reply, the first, always stays.
        std::array<FrameworkElement, 10> buttons{ ReplyButton(), ReplyAllButton(), ForwardButton(), ArchiveButton(),
                                                  DeleteButton(), JunkToggle(), MoveButton(), ReadToggle(), FlagToggle(),
                                                  AiButton() };
        std::array<bool, 10> wanted;
        wanted.fill(true);
        wanted[5] = m_junkWanted;
        wanted[9] = ::Kabelpost::Ai::Enabled;

        // Each button 36 wide and 2 apart, a separator about 10: what all
        // of it takes, against the row's room (the subject is on the page).
        constexpr double Button = 38, Separator = 10, More = 38;
        double width = ReadingHeader().ActualWidth();
        double room = width;
        if (BackButton().Visibility() == Visibility::Visible) room -= BackButton().ActualWidth() + 8;
        double need = 3 * Separator;
        for (bool w : wanted) need += w ? Button : 0;

        m_overflow.clear();
        std::array<bool, 10> shown = wanted;
        if (width > 0 && need > room)
        {
            need += More;
            for (size_t i = buttons.size(); i-- > 1 && need > room;)
                if (shown[i])
                {
                    shown[i] = false;
                    need -= Button;
                    m_overflow.insert(m_overflow.begin(), i);
                }
        }
        auto show = [](FrameworkElement const& e, bool on)
        {
            auto v = on ? Visibility::Visible : Visibility::Collapsed;
            if (e.Visibility() != v) e.Visibility(v);
        };
        for (size_t i = 0; i < buttons.size(); ++i) show(buttons[i], shown[i]);
        // A separator before nothing goes too.
        show(ActionsSep1(), shown[3] || shown[4] || shown[5] || shown[6]);
        show(ActionsSep2(), shown[7] || shown[8]);
        show(ActionsSep3(), shown[9]);
        show(MoreButton(), !m_overflow.empty());
    }

    void MainWindow::ShowMessage(::Kabelpost::Core::Store::MessageRecord const& m)
    {
        auto started = ::Kabelpost::Trace::NowMs();
        LeaveCompose();

        // In Drafts, a message is there to be finished: it opens as one
        // being written.
        bool draft = false;
        if (auto store = Services::Get().Store())
        {
            try
            {
                if (auto folder = store->Folder(m.FolderId, false)) draft = folder->Role == "drafts";
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        if (draft)
        {
            Services::ComposeStart start;
            start.What = Services::ComposeStart::Kind::ServerDraft;
            start.MessageId = m.Id;
            // Written here and not on the server yet: the draft itself.
            if (m.Id < 0)
            {
                start.What = Services::ComposeStart::Kind::Draft;
                start.DraftId = -m.Id;
            }
            start.Focus = false;
            Compose(start);
            return;
        }
        bool same = m.Id == m_view.OpenMessage();
        if (!same && AiPanel().Visibility() == Visibility::Visible)
        {
            ::Kabelpost::Ai::Engine::Get().Cancel();
            AiPanel().Visibility(Visibility::Collapsed);
        }
        // Kept as the one open in this list - not a search's - to open again
        // when the list is come back to (ReopenLast).
        m_view.Open(m.Id, m_search.empty() && IndexOf(m.Id) >= 0 ? ListKey() : std::wstring());
        if (!same) m_bodyRequested = false;
        RememberView();

        // The heading, on the reading page above the mail: the subject, who
        // from, to whom, when - short beside the sender, in full on hover.
        {
            m_openBrand.clear();
            ::Kabelpost::Core::Render::Heading heading;
            heading.Subject = m.Subject.empty() ? Strings::Get(L"NoSubject") : m.Subject;
            heading.Name = m.FromName.empty() ? m.FromAddress : m.FromName;
            if (!m.FromName.empty()) heading.Address = m.FromAddress;
            if (!m.To.empty()) heading.To = Strings::Format(L"ToLine", { m.To });
            auto when = m.Date ? m.Date : m.Received;
            heading.Date = Strings::When(when);
            if (Strings::DaysAgo(when) != 0) heading.Date += L" " + Strings::TimeOfDay(when);
            heading.FullDate = Strings::LongDateTime(when);
            if (!same || heading.Subject != m_heading.Subject) m_heading = std::move(heading);
        }

        if (!same)
        {
            ImagesBar().Visibility(Visibility::Collapsed);
            m_unsubscribe = {};
        }
        UpdatePromoActions();

        ReadingHeader().Visibility(Visibility::Visible);
        BodyCard().Visibility(Visibility::Visible);
        SelectMessage().Visibility(Visibility::Collapsed);
        SelectionPanel().Visibility(Visibility::Collapsed);
        SetReading(true);
        UpdateReplied();

        if (!same) ShowBody();

        // Opened is read, as in every mail client; Ctrl+U undoes it.
        // Not on the History page: nothing the user did as such.
        if (!same && !m.Seen) SetFlag(m.Id, "seen", true, false);
        UpdateActions();
        if (!same)
        {
            m_openStarted = started;
            m_openPrepared = ::Kabelpost::Trace::NowMs() - started;
        }
    }

    void MainWindow::ShowBody()
    {
        auto store = Services::Get().Store();
        if (!store || !m_view.OpenMessage()) return;

        std::optional<std::string> raw;
        try
        {
            raw = store->Body(m_view.OpenMessage());
        }
        catch (::Kabelpost::Core::Store::StoreError const& e)
        {
            ::Kabelpost::Trace::Log(L"ui: " + e.Message);
        }

        if (!raw)
        {
            // Not fetched yet - large, or newer than the last sync's batch.
            ShowBodyStatus(Strings::Get(L"LoadingMessage"));
            if (!m_bodyRequested)
            {
                m_bodyRequested = true;
                if (auto& fetch = Services::Get().FetchBody) fetch(m_view.OpenMessage());
            }
            return;
        }

        // An advertiser's way out, from its headers.
        auto headers = ::Kabelpost::Core::Identities::HeadersOf(*raw).Root.Headers;
        {
            std::string listUnsubscribe, post;
            for (auto const& h : headers)
            {
                if (_stricmp(h.Name.c_str(), "List-Unsubscribe") == 0) listUnsubscribe = h.Value;
                else if (_stricmp(h.Name.c_str(), "List-Unsubscribe-Post") == 0) post = h.Value;
            }
            m_unsubscribe = ::Kabelpost::Core::Ui::PlanUnsubscribe(listUnsubscribe, post);
            UpdatePromoActions();
        }

        // Pictures from the internet: as the user would have it.
        auto parsed = ::Kabelpost::Core::Mime::Parse(*raw);
        bool inJunk = false;
        std::wstring sender;
        if (auto record = RecordOf(m_view.OpenMessage()))
        {
            sender = record->FromAddress;
            try
            {
                if (auto folder = store->Folder(record->FolderId)) inJunk = folder->Role == "junk";
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        FindLogo(headers, sender);
        auto images = ::Kabelpost::Core::Ui::ChooseImages(Services::Get().Settings, sender,
                                                          ::Kabelpost::Core::Render::HasRemoteImages(parsed), inJunk,
                                                          m_imagesShownFor == m_view.OpenMessage());
        ImagesBar().Visibility(images.Offer && m_reading ? Visibility::Visible : Visibility::Collapsed);
        if (images.Offer) BuildImagesText(images.OfferAlways);
        auto html = ::Kabelpost::Core::Render::ReadingHtml(parsed, images.Show);
        // Answered: the answer itself above it, once its text is here (asked
        // for if not); until then the bar says so.
        m_replyShown = false;
        m_replyPending = 0;
        try
        {
            if (auto reply = store->ReplyTo(m_view.OpenMessage()))
            {
                if (auto replyRaw = store->Body(reply->Id))
                {
                    auto heading = Strings::Format(L"RepliedOn", { Strings::LongDateTime(reply->Date ? reply->Date : reply->Received) });
                    if (!reply->To.empty()) heading += L"  \u00B7  " + Strings::Format(L"ToLine", { reply->To });
                    html = ::Kabelpost::Core::Render::WithReply(std::move(html), ::Kabelpost::Core::Mime::Parse(*replyRaw), heading,
                                                                images.Show);
                    m_replyShown = true;
                }
                else
                {
                    m_replyPending = reply->Id;
                    if (auto& fetch = Services::Get().FetchBody) fetch(reply->Id);
                }
            }
        }
        catch (::Kabelpost::Core::Store::StoreError const&)
        {
        }
        UpdateReplied();
        ShowPage(html, {}, images.Show);
    }

    void MainWindow::FindLogo(std::vector<::Kabelpost::Core::Mime::Header> const& headers, std::wstring const& sender)
    {
        // Only for mail that passed DMARC as its sender's domain: a forged
        // From never wears the brand's logo.
        auto domain = ::Kabelpost::Core::Render::Bimi::VerifiedDomain(headers, sender);
        m_openBrand = domain.value_or("");
        if (!domain) return;
        if (auto kept = ::Kabelpost::Logos::Kept(*domain))
        {
            m_heading.Logo = *kept;
            return;
        }
        // Not known yet: looked up meanwhile, and put in the initial's place
        // when it comes, if its message is still open.
        LookUpLogo(*domain);
    }

    void MainWindow::LookUpLogo(std::string const& domain)
    {
        // Once per domain at a time, whether the list or the reading page asked.
        if (!m_logoLookups.insert(domain).second) return;
        std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), domain]
        {
            auto logo = ::Kabelpost::Logos::LookUp(domain);
            dispatcher.TryEnqueue([weak, domain, logo]
            {
                auto self = weak.get();
                if (!self) return;
                self->m_logoLookups.erase(domain);
                if (logo.empty()) return;
                self->m_listLogos.erase(domain);
                self->RefreshBrand(domain);
                if (self->m_openBrand != domain) return;
                self->m_heading.Logo = logo;
                auto script = ::Kabelpost::Core::Render::Bimi::LogoScript(logo);
                if (auto view = self->BodyView().CoreWebView2(); view && !script.empty()) view.ExecuteScriptAsync(script);
            });
        }).detach();
    }

    Media::ImageSource MainWindow::ListLogo(std::string const& domain)
    {
        if (domain.empty()) return nullptr;
        if (auto found = m_listLogos.find(domain); found != m_listLogos.end()) return found->second;
        auto svg = ::Kabelpost::Logos::KeptSvg(domain);
        if (!svg)
        {
            // Not known yet: the initial meanwhile, the logo when it comes.
            LookUpLogo(domain);
            return nullptr;
        }
        if (svg->empty())
        {
            m_listLogos.emplace(domain, nullptr);
            return nullptr;
        }
        // Drawn by XAML itself, sharp at any scale; a logo it cannot draw
        // leaves its rows to the initial.
        auto source = ::Kabelpost::Pictures::LogoSource(*svg, m_dividerScale, [weak = get_weak(), domain]
        {
            ::Kabelpost::Trace::Log(L"ui: a logo would not draw");
            auto self = weak.get();
            if (!self) return;
            self->m_listLogos.insert_or_assign(domain, nullptr);
            self->RefreshBrand(domain);
        });
        m_listLogos.emplace(domain, source);
        return source;
    }

    void MainWindow::SizeLogos()
    {
        for (auto const& [domain, source] : m_listLogos)
            if (auto svg = source.try_as<Media::Imaging::SvgImageSource>()) ::Kabelpost::Pictures::SizeLogo(svg, m_dividerScale);
    }

    Grid MainWindow::MessageRow(size_t index)
    {
        auto const& m = m_messages[index];
        Media::ImageSource logo{ nullptr };
        if (Services::Get().Settings.ListPictures && m.Brand) logo = ListLogo(*m.Brand);
        return MakeMessageRow(m, index < m_locations.size() ? m_locations[index] : std::wstring(), logo);
    }

    void MainWindow::RefreshBrand(std::string const& domain)
    {
        if (!Services::Get().Settings.ListPictures) return;
        auto items = MessageList().Items();
        for (size_t i = 0; i < m_messages.size() && i < items.Size(); ++i)
            if (m_messages[i].Brand && *m_messages[i].Brand == domain) RefreshRow(i);
    }

    void MainWindow::ShowPage(std::wstring const& mail, std::wstring const& status, bool remoteImages)
    {
        m_pageMail = mail;
        m_pageStatus = status;
        m_pageImages = remoteImages;
        auto page = ::Kabelpost::Core::Render::ReadingPage(m_heading, mail, status, remoteImages);
        BodyView().Visibility(Visibility::Visible);
        m_shownHtml = page;
        m_mailFrame = nullptr;
        ++m_mailFrameNumber;
        PaintReading();
        if (m_webReady) BodyView().NavigateToString(page);
        else m_pendingHtml = page;
    }

    void MainWindow::UpdatePromoActions()
    {
        bool promotion = false;
        if (auto store = Services::Get().Store(); store && m_view.OpenMessage())
        {
            try
            {
                promotion = store->IsPromotion(m_view.OpenMessage());
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        if (m_keptMessage == m_view.OpenMessage()) promotion = false; // said so already
        bool unsubscribe = m_unsubscribe.How != ::Kabelpost::Core::Ui::Unsubscribe::Kind::None;

        namespace Docs = Microsoft::UI::Xaml::Documents;
        // What can be done about an advertiser, on a slim bar of its own.
        auto inlines = PromoText().Inlines();
        inlines.Clear();
        auto link = [&](wchar_t const* key, std::function<void()> action)
        {
            if (inlines.Size() > 0)
            {
                Docs::Run dot;
                dot.Text(L"  \u00B7  ");
                inlines.Append(dot);
            }
            Docs::Hyperlink hyperlink;
            Docs::Run text;
            text.Text(Strings::Get(key));
            hyperlink.Inlines().Append(text);
            hyperlink.Click([action](auto&&, auto&&) { action(); });
            inlines.Append(hyperlink);
        };
        if (unsubscribe) link(L"UnsubscribeButton", [this] { Unsubscribe(); });
        if (promotion) link(L"NotPromotion", [this] { if (m_view.OpenMessage()) NotPromotion(m_view.OpenMessage()); });
        // Only in Promotions - where advertising is looked through to be
        // done with - not over mail read anywhere else.
        bool inPromotions = m_promotionsAccount != 0;
        PromoBar().Visibility(inlines.Size() > 0 && m_view.OpenMessage() && inPromotions ? Visibility::Visible
                                                                                        : Visibility::Collapsed);
    }

    void MainWindow::UpdateReplied()
    {
        std::optional<::Kabelpost::Core::Store::MessageRecord> reply;
        if (auto store = Services::Get().Store(); store && m_view.OpenMessage())
        {
            try
            {
                reply = store->ReplyTo(m_view.OpenMessage());
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        if (!reply || m_replyShown)
        {
            RepliedBar().Visibility(Visibility::Collapsed);
            return;
        }
        namespace Docs = Microsoft::UI::Xaml::Documents;
        auto inlines = RepliedText().Inlines();
        inlines.Clear();
        Docs::Run icon;
        icon.Text(L"\uE8CA  ");
        icon.FontFamily(Application::Current().Resources().Lookup(box_value(L"SymbolThemeFontFamily")).as<Media::FontFamily>());
        icon.Foreground(Application::Current().Resources().Lookup(box_value(L"AccentTextFillColorPrimaryBrush")).as<Media::Brush>());
        inlines.Append(icon);
        Docs::Run when;
        when.Text(Strings::Format(L"RepliedOn", { Strings::LongDateTime(reply->Date ? reply->Date : reply->Received) }) + L"  ");
        inlines.Append(when);
        Docs::Hyperlink show;
        Docs::Run showText;
        showText.Text(Strings::Get(L"ShowReply"));
        show.Inlines().Append(showText);
        show.Click([this, id = reply->Id](auto&&, auto&&) { OpenMessage(id); });
        inlines.Append(show);
        RepliedBar().Visibility(Visibility::Visible);
    }

    void MainWindow::BuildImagesText(bool offerAlways)
    {
        // "Pictures ... hidden ...  Show pictures · Always from this sender",
        // wrapping as the pane allows.
        namespace Docs = Microsoft::UI::Xaml::Documents;
        auto inlines = ImagesText().Inlines();
        inlines.Clear();
        Docs::Run icon;
        icon.Text(L"\uE946  ");
        icon.FontFamily(Application::Current().Resources().Lookup(box_value(L"SymbolThemeFontFamily")).as<Media::FontFamily>());
        icon.Foreground(Application::Current().Resources().Lookup(box_value(L"AccentTextFillColorPrimaryBrush")).as<Media::Brush>());
        inlines.Append(icon);
        Docs::Run message;
        message.Text(Strings::Get(L"ImagesBar/Message") + L"  ");
        inlines.Append(message);
        auto link = [&](wchar_t const* key, std::function<void()> action)
        {
            Docs::Hyperlink hyperlink;
            Docs::Run text;
            text.Text(Strings::Get(key));
            hyperlink.Inlines().Append(text);
            hyperlink.Click([action](auto&&, auto&&) { action(); });
            inlines.Append(hyperlink);
        };
        link(L"ImagesShow", [this]
        {
            m_imagesShownFor = m_view.OpenMessage();
            ShowBody();
        });
        if (!offerAlways) return;
        Docs::Run dot;
        dot.Text(L"  \u00B7  ");
        inlines.Append(dot);
        link(L"ImagesAlwaysSender", [this]
        {
            auto record = RecordOf(m_view.OpenMessage());
            if (!record) return;
            std::wstring sender = record->FromAddress;
            for (auto& c : sender) c = static_cast<wchar_t>(towlower(c));
            auto& s = Services::Get();
            if (!sender.empty()) s.Settings.ImageSenders.insert(sender);
            s.SaveAndNotify();
            m_imagesShownFor = m_view.OpenMessage();
            ShowBody();
        });
    }

    std::optional<::Kabelpost::Core::Store::MessageRecord> MainWindow::RecordOf(int64_t messageId)
    {
        // As listed; failing that - opened from elsewhere, restored after a
        // restart - as stored.
        if (int index = IndexOf(messageId); index >= 0) return m_messages[index];
        if (auto store = Services::Get().Store(); store && messageId)
        {
            try
            {
                return store->Message(messageId);
            }
            catch (::Kabelpost::Core::Store::StoreError const&)
            {
            }
        }
        return std::nullopt;
    }

    void MainWindow::NotPromotion(int64_t messageId)
    {
        // In Promotions: the sender's mail leaves the list at once; the host
        // does the rest.
        int index = IndexOf(messageId);
        if (m_promotionsAccount && index >= 0)
        {
            auto sender = m_messages[index].FromAddress;
            std::vector<int64_t> theirs;
            for (auto const& m : m_messages)
                if (m.Id != messageId && _wcsicmp(m.FromAddress.c_str(), sender.c_str()) == 0) theirs.push_back(m.Id);
            for (auto id : theirs) Remove(id, [] {});
            Remove(messageId, [messageId] { if (auto& keep = Services::Get().KeepSender) keep(messageId); });
            return;
        }
        if (auto& keep = Services::Get().KeepSender) keep(messageId);
        m_keptMessage = messageId;
        UpdatePromoActions();
    }

    fire_and_forget MainWindow::Unsubscribe()
    {
        using Kind = ::Kabelpost::Core::Ui::Unsubscribe::Kind;
        auto strong = get_strong();
        auto plan = m_unsubscribe;
        if (plan.How == Kind::None) co_return;
        auto record = RecordOf(m_view.OpenMessage());
        std::wstring sender = !record ? std::wstring() : record->FromName.empty() ? record->FromAddress : record->FromName;

        ContentDialog dialog;
        dialog.XamlRoot(Root().XamlRoot());
        dialog.Title(box_value(hstring{ Strings::Format(L"UnsubscribeTitle", { sender }) }));
        TextBlock text;
        text.Text(Strings::Format(plan.How == Kind::OneClick ? L"UnsubscribeOneClickText"
                                  : plan.How == Kind::Mail   ? L"UnsubscribeMailText"
                                                             : L"UnsubscribeWebText",
                                  { sender }));
        text.TextWrapping(TextWrapping::Wrap);
        dialog.Content(text);
        dialog.PrimaryButtonText(Strings::Get(L"UnsubscribeButton"));
        dialog.CloseButtonText(Strings::Get(L"Cancel"));
        dialog.DefaultButton(ContentDialogButton::Primary);
        if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) co_return;

        if (plan.How != Kind::OneClick)
        {
            Windows::System::Launcher::LaunchUriAsync(Windows::Foundation::Uri(plan.Target));
            co_return;
        }
        // RFC 8058: the sender's own one-click address, posted to - off this
        // thread, then the answer shown.
        std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), url = plan.Target, sender]
        {
            auto answer = ::Kabelpost::Native::Net::HttpsPostForm(url, "List-Unsubscribe=One-Click", 15000);
            bool ok = answer && answer->Status >= 200 && answer->Status < 300;
            dispatcher.TryEnqueue([weak, ok, sender]
            {
                auto self = weak.get();
                if (!self) return;
                ContentDialog done;
                done.XamlRoot(self->Root().XamlRoot());
                done.Title(box_value(Strings::Get(ok ? L"UnsubscribedTitle" : L"UnsubscribeFailedTitle")));
                TextBlock said;
                said.Text(Strings::Format(ok ? L"UnsubscribedText" : L"UnsubscribeFailedText", { sender }));
                said.TextWrapping(TextWrapping::Wrap);
                done.Content(said);
                done.CloseButtonText(Strings::Get(L"Close"));
                done.ShowAsync();
            });
        }).detach();
    }

    void MainWindow::AnswerImage(uint64_t id, Windows::Storage::Streams::IRandomAccessStream const& stream, std::wstring const& type)
    {
        auto found = m_pendingImages.find(id);
        if (found == m_pendingImages.end()) return;
        auto [args, deferral] = found->second;
        m_pendingImages.erase(found);
        try
        {
            if (m_webEnvironment)
            {
                auto response = stream ? m_webEnvironment.CreateWebResourceResponse(
                                             stream, 200, L"OK", L"Content-Type: " + (type.empty() ? std::wstring(L"image/*") : type))
                                       : m_webEnvironment.CreateWebResourceResponse(nullptr, 404, L"Not Found", L"");
                args.Response(response);
            }
        }
        catch (hresult_error const&)
        {
        }
        deferral.Complete();
    }

    void MainWindow::ShowBodyStatus(std::wstring const& text)
    {
        // The heading stays; the words go where the mail will be.
        ShowPage({}, text, false);
    }

    fire_and_forget MainWindow::RefitMail()
    {
        auto strong = get_strong();
        auto view = BodyView().CoreWebView2();
        if (!m_mailFrame || !view)
        {
            ::Kabelpost::Trace::Log(L"ui: mail not fitted - no frame");
            co_return;
        }
        try
        {
            // A mail wider than its frame, in the log: the frame's width, the
            // mail's, the zoom it is shown at - numbers only.
            auto fitted = co_await view.ExecuteScriptAsync(
                ::Kabelpost::Core::Render::InMailFrame(::Kabelpost::Core::Render::FitWidthScript));
            if (fitted.size() > 2 && fitted != L"\"\"" && fitted != L"null")
                ::Kabelpost::Trace::Log(L"ui: mail fitted (frame, mail, zoom): " + std::wstring(fitted));
            co_await view.ExecuteScriptAsync(::Kabelpost::Core::Render::FrameHeightScript);
            co_await view.ExecuteScriptAsync(::Kabelpost::Core::Render::WatchWidthScript());
        }
        catch (hresult_error const&)
        {
            // The page went meanwhile - another message opened.
        }
    }

    void MainWindow::PaintReading()
    {
        // The card and the view's own background as the page will be - white,
        // or the dark card colour mail is turned to - so nothing flashes.
        bool dark = Root().ActualTheme() == ElementTheme::Dark;
        Windows::UI::Color colour = dark ? Windows::UI::Color{ 255, 0x2b, 0x2b, 0x2b } : Windows::UI::Color{ 255, 255, 255, 255 };
        BodyCard().Background(Media::SolidColorBrush(colour));
        BodyView().DefaultBackgroundColor(colour);
        if (auto core = BodyView().CoreWebView2())
            core.Profile().PreferredColorScheme(dark ? Microsoft::Web::WebView2::Core::CoreWebView2PreferredColorScheme::Dark
                                                     : Microsoft::Web::WebView2::Core::CoreWebView2PreferredColorScheme::Light);
    }

    fire_and_forget MainWindow::InitBodyViewAsync()
    {
        auto strong = get_strong();
        try
        {
            co_await ::Kabelpost::Web::Start(BodyView());
        }
        catch (hresult_error const& e)
        {
            // No WebView2 runtime: the text says so instead of a blank card.
            ::Kabelpost::Trace::Log(L"ui: WebView2 unavailable: " + std::wstring(e.message()));
            co_return;
        }

        auto core = BodyView().CoreWebView2();
        m_webEnvironment = core.Environment();
        auto settings = core.Settings();
        // Mail is a document, not an application: nothing in it runs.
        settings.IsScriptEnabled(false);
        settings.IsWebMessageEnabled(false);
        settings.AreHostObjectsAllowed(false);
        settings.AreDevToolsEnabled(false);
        settings.IsStatusBarEnabled(true); // shows where a link really goes
        settings.IsGeneralAutofillEnabled(false);
        settings.IsPasswordAutosaveEnabled(false);
        settings.IsZoomControlEnabled(true);

        using namespace Microsoft::Web::WebView2::Core;
        // In the dark theme, mail turned dark as Outlook shows it (Render::
        // DarkMailScript): the app's own script, on every page, acting only
        // when the view is told the theme is dark.
        PaintReading();
        auto openOutside = [](hstring const& uri)
        {
            std::wstring_view u{ uri };
            if (u.starts_with(L"https://") || u.starts_with(L"http://") || u.starts_with(L"mailto:"))
                Windows::System::Launcher::LaunchUriAsync(Windows::Foundation::Uri(uri));
        };

        // The mail, in its frame on the reading page (Render::ReadingPage).
        // In the dark theme turned dark as Outlook shows it: the app's own
        // script (Render::DarkMailScript), run from here once the mail is
        // read in - its own scripts are off, and so is a script added to run
        // with it. It waits hidden meanwhile (its style), so the white does
        // not flash first. Then made to fit the pane's width, and its frame
        // as tall as it is, so heading and mail scroll as one page - again
        // once its pictures are in (they can widen it, and lengthen it).
        core.FrameCreated([weak = get_weak(), openOutside](CoreWebView2 const&, CoreWebView2FrameCreatedEventArgs const& args)
        {
            auto frame = args.Frame();
            auto self = weak.get();
            if (!self || frame.Name() != L"kp-mail") return;
            self->m_mailFrame = frame;
            // The frame told by its number, not compared: each event hands
            // over a new object for it, never equal to the one kept here.
            auto number = ++self->m_mailFrameNumber;
            frame.DOMContentLoaded([weak, number](CoreWebView2Frame const&, auto&&)
            {
                // A coroutine of its own, given copies: a lambda's captures
                // are the handler's, and the handler can be gone - the frame
                // replaced as new mail comes - before the script answers.
                [](auto weak, uint64_t number) -> fire_and_forget
                {
                    auto view = [&]() -> Microsoft::Web::WebView2::Core::CoreWebView2
                    {
                        auto self = weak.get();
                        return self ? self->BodyView().CoreWebView2() : nullptr;
                    }();
                    if (!view) co_return;
                    try
                    {
                        co_await view.ExecuteScriptAsync(::Kabelpost::Core::Render::InMailFrame(::Kabelpost::Core::Render::DarkMailScript));
                    }
                    catch (hresult_error const&)
                    {
                        co_return;
                    }
                    auto again = weak.get();
                    if (!again || again->m_mailFrameNumber != number) co_return;
                    again->RefitMail();
                    // A message opened: how long until its mail was there.
                    if (again->m_openStarted)
                    {
                        ::Kabelpost::Trace::Log(L"ui: message opened: " + std::to_wstring(std::lround(again->m_openPrepared)) +
                                                L" ms in the window, on the page after " +
                                                std::to_wstring(std::lround(::Kabelpost::Trace::NowMs() - again->m_openStarted)) +
                                                L" ms");
                        again->m_openStarted = 0;
                    }
                }(weak, number);
            });
            frame.NavigationCompleted([weak, number](CoreWebView2Frame const&, auto&&)
            {
                if (auto self = weak.get(); self && self->m_mailFrameNumber == number) self->RefitMail();
            });
            // Only the mail's own page in its frame: a link clicked there
            // opens in the browser, a redirect it tries goes nowhere.
            frame.NavigationStarting([openOutside](CoreWebView2Frame const&, CoreWebView2NavigationStartingEventArgs const& args)
            {
                winrt::hstring const uri = args.Uri();   // not a view of the temporary: it would be freed
                if (uri == L"about:srcdoc") return;
                args.Cancel(true);
                if (args.IsUserInitiated()) openOutside(uri);
            });
            frame.Destroyed([weak, number](CoreWebView2Frame const&, auto&&)
            {
                if (auto self = weak.get(); self && self->m_mailFrameNumber == number) self->m_mailFrame = nullptr;
            });
        });
        // A logo that came while the page was on its way, put in place now
        // the page is here (FindLogo).
        core.DOMContentLoaded([weak = get_weak()](CoreWebView2 const& sender, auto&&)
        {
            auto self = weak.get();
            if (!self || self->m_heading.Logo.empty()) return;
            auto script = ::Kabelpost::Core::Render::Bimi::LogoScript(self->m_heading.Logo);
            if (!script.empty()) sender.ExecuteScriptAsync(script);
        });
        // A pane of another width: fitted again.
        BodyView().SizeChanged([weak = get_weak()](auto&&, SizeChangedEventArgs const& args)
        {
            auto self = weak.get();
            if (!self || args.PreviousSize().Width == args.NewSize().Width) return;
            self->RefitMail();
        });
        // The scroll bar under a moving pointer, also while the focus is
        // elsewhere (the list): Chromium shows it only to a focused view.
        // Not while the wheel scrolls - the nudge would stop its glide.
        BodyView().AddHandler(UIElement::PointerWheelChangedEvent(),
                              box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                                  [weak = get_weak()](auto&&, auto&&)
                                  {
                                      if (auto self = weak.get()) self->m_bodyWheeled = GetTickCount64();
                                  })),
                              true);
        BodyView().AddHandler(UIElement::PointerMovedEvent(),
                              box_value(Microsoft::UI::Xaml::Input::PointerEventHandler(
                                  [weak = get_weak()](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& args)
                                  {
                                      auto self = weak.get();
                                      if (!self || args.Pointer().PointerDeviceType() != Microsoft::UI::Input::PointerDeviceType::Mouse) return;
                                      if (self->BodyView().FocusState() != FocusState::Unfocused) return;
                                      auto now = GetTickCount64();
                                      if (now - self->m_bodyWheeled < 800 || now - self->m_scrollbarShown < 400) return;
                                      self->m_scrollbarShown = now;
                                      if (auto view = self->BodyView().CoreWebView2())
                                          view.ExecuteScriptAsync(::Kabelpost::Core::Render::RevealScrollbarScript);
                                  })),
                              true);

        // The message's own page is the only one shown here. A link the user
        // clicks opens in their browser; a redirect the message attempts on
        // its own (meta refresh) goes nowhere.
        core.NavigationStarting([openOutside](CoreWebView2 const&, CoreWebView2NavigationStartingEventArgs const& args)
        {
            // Kept as the hstring itself: a view of the temporary would point
            // at freed memory, and a large data: page's is given back to the OS.
            winrt::hstring const uri = args.Uri();
            std::wstring_view const text{ uri };
            if (text.starts_with(L"data:") || text == L"about:blank") return;
            args.Cancel(true);
            if (args.IsUserInitiated()) openOutside(uri);
        });
        core.NewWindowRequested([openOutside](CoreWebView2 const&, CoreWebView2NewWindowRequestedEventArgs const& args)
        {
            args.Handled(true);
            if (args.IsUserInitiated()) openOutside(args.Uri());
        });

        // Pictures from the internet - when the user lets them show - are
        // fetched by Kabelpost itself, not the view: no cookies, no
        // referrer, nothing of the browser; the sender learns no more than
        // that something fetched them.
        core.AddWebResourceRequestedFilter(L"https://*", CoreWebView2WebResourceContext::Image);
        core.WebResourceRequested([this](CoreWebView2 const&, CoreWebView2WebResourceRequestedEventArgs const& args)
        {
            // The request stays on this thread, kept by a number; only its
            // address goes to the thread that fetches.
            auto id = ++m_nextImage;
            m_pendingImages.emplace(id, std::pair{ args, args.GetDeferral() });
            std::wstring url{ args.Request().Uri() };
            std::thread([weak = get_weak(), dispatcher = DispatcherQueue(), id, url]
            {
                auto answer = ::Kabelpost::Native::Net::HttpsImage(url);
                Windows::Storage::Streams::InMemoryRandomAccessStream stream{ nullptr };
                if (answer && answer->Status >= 200 && answer->Status < 300 && !answer->Body.empty())
                {
                    stream = Windows::Storage::Streams::InMemoryRandomAccessStream();
                    Windows::Storage::Streams::DataWriter writer(stream);
                    writer.WriteBytes(array_view<uint8_t const>(reinterpret_cast<uint8_t const*>(answer->Body.data()),
                                                                static_cast<uint32_t>(answer->Body.size())));
                    writer.StoreAsync().get();
                    writer.DetachStream();
                    stream.Seek(0);
                }
                std::wstring type = answer ? answer->ContentType : std::wstring();
                dispatcher.TryEnqueue([weak, id, stream, type]
                {
                    if (auto self = weak.get()) self->AnswerImage(id, stream, type);
                });
            }).detach();
        });

        m_webReady = true;
        if (!m_pendingHtml.empty())
            BodyView().NavigateToString(std::exchange(m_pendingHtml, {}));
    }

    void MainWindow::UpdateLayoutMode()
    {
        bool narrow = MailView().ActualWidth() < ::Kabelpost::Core::Ui::NarrowBelow;
        if (narrow == m_narrow) return;
        m_narrow = narrow;
        SetReading(m_reading);
    }

    namespace
    {
        /// A divider dragged sideways: the resize cursor, a line while the
        /// pointer is on it, and the width it changes - read when the drag
        /// starts, set as it goes, kept when it ends.
        void MakeSplitter(Border const& splitter, Shapes::Rectangle const& line, UIElement const& relativeTo,
                          std::function<double()> get, std::function<void(double)> set, std::function<void()> done)
        {
            splitter.as<IUIElementProtected>().ProtectedCursor(
                Microsoft::UI::Input::InputSystemCursor::Create(Microsoft::UI::Input::InputSystemCursorShape::SizeWestEast));
            struct Drag
            {
                bool Active{ false };
                double StartX{ 0 };
                double StartWidth{ 0 };
            };
            auto drag = std::make_shared<Drag>();
            splitter.PointerEntered([line](auto&&, auto&&) { line.Opacity(1); });
            splitter.PointerExited([line, drag](auto&&, auto&&) { if (!drag->Active) line.Opacity(0); });
            splitter.PointerPressed([splitter, relativeTo, get, drag](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e)
            {
                drag->Active = splitter.CapturePointer(e.Pointer());
                drag->StartX = e.GetCurrentPoint(relativeTo).Position().X;
                drag->StartWidth = get();
                e.Handled(true);
            });
            splitter.PointerMoved([relativeTo, set, drag](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e)
            {
                if (drag->Active) set(drag->StartWidth + e.GetCurrentPoint(relativeTo).Position().X - drag->StartX);
            });
            auto finish = [line, done, drag]
            {
                if (!drag->Active) return;
                drag->Active = false;
                line.Opacity(0);
                done();
            };
            splitter.PointerReleased([splitter, finish](auto&&, Microsoft::UI::Xaml::Input::PointerRoutedEventArgs const& e)
            {
                splitter.ReleasePointerCapture(e.Pointer());
                finish();
            });
            splitter.PointerCaptureLost([finish](auto&&, auto&&) { finish(); });
        }
    }

    double MainWindow::ListWidth()
    {
        return ::Kabelpost::Core::Ui::ListWidth(Services::Get().Settings.ListWidth, MailView().ActualWidth());
    }

    void MainWindow::SetPaneWidth(double width)
    {
        width = ::Kabelpost::Core::Ui::PaneWidth(width, Root().ActualWidth());
        Nav().OpenPaneLength(width);
        PaneSplitter().Margin(ThicknessHelper::FromLengths(width - 4, 0, 0, 0));
    }

    void MainWindow::SetupSplitters()
    {
        auto keep = [] { Services::Get().SaveAndNotify(); };
        SetPaneWidth(Services::Get().Settings.NavPaneWidth);
        MakeSplitter(PaneSplitter(), PaneSplitterLine(), Root(),
                     [this] { return Nav().OpenPaneLength(); },
                     [this](double width)
                     {
                         SetPaneWidth(width);
                         Services::Get().Settings.NavPaneWidth = static_cast<int>(Nav().OpenPaneLength());
                     },
                     keep);
        MakeSplitter(ListSplitter(), ListSplitterLine(), Root(),
                     [this] { return ListColumn().ActualWidth(); },
                     [this](double width)
                     {
                         Services::Get().Settings.ListWidth = static_cast<int>(std::clamp(width, 260.0, 1400.0));
                         ListColumn().Width(GridLength{ ListWidth(), GridUnitType::Pixel });
                     },
                     keep);
    }

    void MainWindow::SetReading(bool reading)
    {
        m_reading = reading && m_view.OpenMessage() != 0;
        if (!m_reading)
        {
            ReadingHeader().Visibility(Visibility::Collapsed);
            BodyCard().Visibility(Visibility::Collapsed);
            ImagesBar().Visibility(Visibility::Collapsed); // it belongs to the message
            PromoBar().Visibility(Visibility::Collapsed);
            RepliedBar().Visibility(Visibility::Collapsed);
            // Several selected: what can be done to them all, in its place.
            bool many = MessageList().SelectedItems().Size() > 1;
            SelectionPanel().Visibility(many ? Visibility::Visible : Visibility::Collapsed);
            SelectMessage().Visibility(many ? Visibility::Collapsed : Visibility::Visible);
            if (!reading) m_view.Close();
        }

        // Wide: both side by side. Narrow: one or the other, full width.
        // Writing a message takes the reading pane's place - in a narrow
        // window, the whole of it.
        bool composing = m_compose != nullptr;
        auto columns = ::Kabelpost::Core::Ui::LayOut(m_narrow, m_reading || composing, ListWidth());
        auto show = [](bool v) { return v ? Visibility::Visible : Visibility::Collapsed; };
        auto width = [](::Kabelpost::Core::Ui::ColumnWidth w)
        {
            return w.Star ? GridLength{ w.Pixels, GridUnitType::Star } : GridLength{ w.Pixels, GridUnitType::Pixel };
        };
        ListPane().Visibility(show(columns.ListVisible));
        ReadingPane().Visibility(show(columns.ReadingVisible && !composing));
        ComposeHost().Visibility(show(columns.ReadingVisible && composing));
        ListColumn().Width(width(columns.List));
        ListSplitter().Visibility(show(columns.Splitter));
        ReadingColumn().Width(width(columns.Reading));
        BackButton().Visibility(show(columns.BackButton));
    }

    void MainWindow::ShowSearch(std::wstring const& query, bool servers)
    {
        // Search is a page too: Back returns to where it was started from -
        // once, however the search is changed after.
        if (m_search.empty() || MailView().Visibility() != Visibility::Visible)
        {
            m_view.NavigateAway();
            AppTitleBar().IsBackButtonEnabled(m_view.CanGoBack());
            Nav().SelectedItem(nullptr);
        }

        // In the same list and reading pane as a folder, so a result can be
        // read, flagged, archived or deleted as anywhere else.
        m_search = query;
        m_address.clear();

        // With only recent mail kept here, the servers are asked for older.
        auto& services = Services::Get();
        m_searchingServer = servers && services.Settings.KeepMonths > 0 && services.SearchServer;
        if (m_searchingServer) services.SearchServer(query);
        m_folderId = 0;
        m_view.Close();
        FolderTitle().Text(Strings::Format(L"SearchResults", { query }));
        MailEmptyText().Text(Strings::Get(L"SearchNoResults"));
        LoadMessages();
        SetReading(false);
        Show(View::Mail);
    }

    void MainWindow::LeaveSearch()
    {
        if (m_search.empty()) return;
        if (m_view.CanGoBack()) GoBack();
        // Back somewhere that is not a folder (Settings): out of the search all the same.
        m_search.clear();
    }

    void MainWindow::Show(View view)
    {
        auto show = [](bool visible) { return visible ? Visibility::Visible : Visibility::Collapsed; };
        // The search box searches the History or Settings page, or the
        // calendar, while it is open, and mail again once it is left - its
        // words not carried from one to the other.
        auto searched = [](View v) { return v == View::History ? 1 : v == View::Settings ? 2 : v == View::Calendar ? 3 : 0; };
        int was = HistoryView().Visibility() == Visibility::Visible    ? 1
                  : SettingsView().Visibility() == Visibility::Visible ? 2
                  : CalendarView().Visibility() == Visibility::Visible ? 3
                                                                       : 0;
        if (searched(view) != was)
        {
            if (m_searchTimer) m_searchTimer.Stop();
            m_pageFilter.clear();
            if (m_calendarPane) m_calendarPane->Search({});
            if (!SearchBox().Text().empty()) SearchBox().Text(L"");
            ::Kabelpost::Suggestions::Set(SearchBox(), {});
            if (view == View::History) SearchBox().PlaceholderText(hstring{ Strings::Get(L"SearchHistory") });
            else if (view == View::Settings) SearchBox().PlaceholderText(hstring{ Strings::Get(L"SearchSettings") });
            else if (view == View::Calendar) SearchBox().PlaceholderText(hstring{ Strings::Get(L"SearchCalendar") });
            else if (!m_searchPlaceholder.empty()) SearchBox().PlaceholderText(m_searchPlaceholder);
        }
        WelcomeView().Visibility(show(view == View::Welcome));
        MailView().Visibility(show(view == View::Mail));
        AddAccountView().Visibility(show(view == View::AddAccount));
        SearchView().Visibility(show(view == View::Search));
        AskView().Visibility(show(view == View::Ask));
        SettingsView().Visibility(show(view == View::Settings));
        HistoryView().Visibility(show(view == View::History));
        CalendarView().Visibility(show(view == View::Calendar));
        if (view == View::History) BuildHistory();
        if (view == View::Calendar) m_calendarPane->Show();
        if (view == View::Settings)
        {
            BuildAccountCards();
            if (::Kabelpost::Ai::Enabled) BuildAiSettings();
            BuildMcpSettings();
            FilterSettings();
        }
    }

    bool MainWindow::PageSearched()
    {
        return HistoryView().Visibility() == Visibility::Visible || SettingsView().Visibility() == Visibility::Visible ||
               CalendarView().Visibility() == Visibility::Visible;
    }

    void MainWindow::FilterPage()
    {
        if (HistoryView().Visibility() == Visibility::Visible) BuildHistory();
        else if (SettingsView().Visibility() == Visibility::Visible) FilterSettings();
        else if (CalendarView().Visibility() == Visibility::Visible && m_calendarPane) m_calendarPane->Search(m_pageFilter);
    }

    void MainWindow::RefilterSettingsSoon()
    {
        // Cards made again while Settings is searched: searched again once
        // they are all there.
        if (m_pageFilter.empty() || SettingsView().Visibility() != Visibility::Visible) return;
        DispatcherQueue().TryEnqueue([weak = get_weak()]
        {
            if (auto self = weak.get()) self->FilterSettings();
        });
    }

    namespace
    {
        /// Everything a setting says: its card's title and description, and
        /// what its controls say - a switch's label, a list's choices, a
        /// button's caption - for searching Settings.
        std::wstring SettingText(Windows::Foundation::IInspectable const& item)
        {
            if (!item) return {};
            if (auto text = item.try_as<Windows::Foundation::IReference<hstring>>()) return std::wstring(text.Value()) + L" ";
            if (auto card = item.try_as<winrt::Kabelpost::SettingsCard>())
                return std::wstring(card.Header()) + L" " + std::wstring(card.Description()) + L" " + SettingText(card.Content()) +
                       SettingText(card.Body());
            if (auto block = item.try_as<TextBlock>()) return std::wstring(block.Text()) + L" ";
            if (auto toggle = item.try_as<ToggleSwitch>()) return SettingText(toggle.Header());
            if (auto combo = item.try_as<ComboBox>())
            {
                std::wstring all = SettingText(combo.Header());
                for (auto const& choice : combo.Items()) all += SettingText(choice);
                return all;
            }
            if (auto expander = item.try_as<Expander>()) return SettingText(expander.Header()) + SettingText(expander.Content());
            if (auto control = item.try_as<ContentControl>()) return SettingText(control.Content());
            if (auto panel = item.try_as<Panel>())
            {
                std::wstring all;
                for (auto const& child : panel.Children()) all += SettingText(child);
                return all;
            }
            if (auto border = item.try_as<Border>()) return SettingText(border.Child());
            return {};
        }
    }

    void MainWindow::FilterSettings()
    {
        // What the last search hid, back; then what does not match, hidden.
        // Only what is shown is looked at, so nothing the page keeps hidden
        // itself (details of a switch that is off) is ever brought out.
        for (auto const& weak : m_filteredOut)
            if (auto element = weak.get()) element.Visibility(Visibility::Visible);
        m_filteredOut.clear();
        SettingsNoMatch().Visibility(Visibility::Collapsed);

        auto lower = [](std::wstring s) { for (auto& c : s) c = static_cast<wchar_t>(towlower(c)); return s; };
        std::wstring needle;
        if (auto start = m_pageFilter.find_first_not_of(L" \t"); start != std::wstring::npos)
            needle = lower(m_pageFilter.substr(start, m_pageFilter.find_last_not_of(L" \t") - start + 1));
        if (needle.empty()) return;
        auto matches = [&](Windows::Foundation::IInspectable const& item) { return lower(SettingText(item)).find(needle) != std::wstring::npos; };
        auto hide = [this](UIElement const& element)
        {
            element.Visibility(Visibility::Collapsed);
            m_filteredOut.push_back(winrt::make_weak(element));
        };
        auto groupHeader = Application::Current().Resources().Lookup(box_value(L"GroupHeader"));

        int found = 0;
        TextBlock header{ nullptr };
        bool headerMatches = false, groupShown = false;
        auto endGroup = [&]
        {
            if (header && !groupShown) hide(header);
        };
        auto children = SettingsPanel().Children();
        for (uint32_t i = 1; i < children.Size(); ++i)
        {
            auto element = children.GetAt(i);
            if (element == SettingsNoMatch() || element == VersionText() || element.Visibility() != Visibility::Visible) continue;
            // A group's heading: the group shown whole when the heading itself matches.
            if (auto text = element.try_as<TextBlock>(); text && text.Style() == groupHeader)
            {
                endGroup();
                header = text;
                headerMatches = matches(text);
                groupShown = false;
                continue;
            }
            if (headerMatches)
            {
                groupShown = true;
                ++found;
                continue;
            }
            // A list of cards (the accounts, the assistant's): each looked at
            // on its own; a card set in under another (an account's own
            // settings) keeps that one shown with it.
            auto list = element.try_as<StackPanel>();
            if (list && !element.try_as<winrt::Kabelpost::SettingsCard>())
            {
                bool any = false;
                FrameworkElement head{ nullptr };
                bool headKept = false;
                for (auto const& child : list.Children())
                {
                    auto item = child.try_as<FrameworkElement>();
                    if (!item || item.Visibility() != Visibility::Visible) continue;
                    bool indented = item.Margin().Left > 0;
                    if (!indented)
                    {
                        if (head && !headKept) hide(head);
                        head = item;
                        headKept = matches(item);
                        if (headKept) any = true, ++found;
                        continue;
                    }
                    if (matches(item))
                    {
                        any = true;
                        ++found;
                        if (head) headKept = true;
                    }
                    else if (!(head && matches(head))) hide(item);
                }
                if (head && !headKept) hide(head);
                if (any) groupShown = true;
                else hide(element);
                continue;
            }
            if (matches(element))
            {
                groupShown = true;
                ++found;
            }
            else hide(element);
        }
        endGroup();
        if (found == 0)
        {
            SettingsNoMatch().Text(Strings::Format(L"SettingsNoMatch", { m_pageFilter }));
            SettingsNoMatch().Visibility(Visibility::Visible);
        }
    }

    void MainWindow::BuildHistory()
    {
        auto list = HistoryList();
        list.Children().Clear();
        auto style = [](wchar_t const* key)
        {
            return Application::Current().Resources().Lookup(box_value(key)).as<Microsoft::UI::Xaml::Style>();
        };

        std::vector<::Kabelpost::Core::Store::HistoryRecord> entries;
        std::map<int64_t, std::wstring> addresses;
        if (auto store = Services::Get().Store())
        {
            try
            {
                entries = store->History();
                for (auto const& account : store->Accounts()) addresses[account.Id] = account.Address;
            }
            catch (::Kabelpost::Core::Store::StoreError const& e)
            {
                ::Kabelpost::Trace::Log(L"ui: history: " + e.Message);
            }
        }
        if (entries.empty())
        {
            TextBlock none;
            none.Text(Strings::Get(L"HistoryNone"));
            none.Margin(ThicknessHelper::FromLengths(1, 24, 0, 0));
            none.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Media::Brush>());
            list.Children().Append(none);
            return;
        }

        // Which account, only when there are several to tell apart.
        bool several = addresses.size() > 1;
        auto folderName = [](std::string const& role, std::wstring const& name)
        {
            return FolderName({ ::Kabelpost::Core::Json::FromUtf8(role), name, 0 });
        };
        // What the search box asks for, in what each entry says - its line,
        // the time and the address under it - letter case aside.
        auto lower = [](std::wstring s) { for (auto& c : s) c = static_cast<wchar_t>(towlower(c)); return s; };
        std::wstring needle;
        {
            auto start = m_pageFilter.find_first_not_of(L" \t");
            if (start != std::wstring::npos)
                needle = lower(m_pageFilter.substr(start, m_pageFilter.find_last_not_of(L" \t") - start + 1));
        }
        int day = -1;
        int shown = 0;
        for (auto const& entry : entries)
        {
            auto line = ::Kabelpost::Core::Ui::DescribeHistory(entry, Strings::Get(L"NoSubject"), folderName);
            auto text = Strings::Format(line.Key.c_str(), line.Args);
            std::wstring about = Strings::TimeOfDay(entry.At);
            if (auto address = addresses.find(entry.AccountId); several && address != addresses.end())
                about += L"  \u00B7  " + address->second;
            if (entry.By == "mcp") about += L"  \u00B7  " + Strings::Get(L"HistoryByAssistant");
            if (!needle.empty())
            {
                std::wstring said = lower(text + L" " + about);
                if (auto address = addresses.find(entry.AccountId); address != addresses.end()) said += L" " + lower(address->second);
                if (said.find(needle) == std::wstring::npos) continue;
            }
            ++shown;

            // By day, newest first: Today, Yesterday, then the date.
            if (int ago = Strings::DaysAgo(entry.At); ago != day)
            {
                day = ago;
                TextBlock header;
                header.Text(ago == 0 ? Strings::Get(L"HistoryToday")
                            : ago == 1 ? Strings::Get(L"HistoryYesterday")
                                       : Strings::LongDate(entry.At));
                header.Style(style(L"GroupHeader"));
                if (list.Children().Size() == 0) header.Margin(ThicknessHelper::FromLengths(1, 16, 0, 6));
                list.Children().Append(header);
            }

            auto card = make<SettingsCard>();
            card.Glyph(line.Glyph);
            card.Header(text);
            card.Description(about);
            card.Margin(ThicknessHelper::FromLengths(0, 0, 0, 4));

            if (entry.Undone)
            {
                TextBlock undone;
                undone.Text(Strings::Get(L"HistoryUndone"));
                undone.VerticalAlignment(VerticalAlignment::Center);
                undone.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Media::Brush>());
                card.Content(undone);
            }
            else if (entry.CanUndo)
            {
                Button undo;
                undo.Content(box_value(Strings::Get(L"UndoButton")));
                Automation::AutomationProperties::SetName(undo, hstring{ Strings::Get(L"UndoButton") + L" " + text });
                undo.Click([id = entry.Id](Windows::Foundation::IInspectable const& sender, RoutedEventArgs const&)
                {
                    // The page is made again once the host has done it.
                    sender.as<Button>().IsEnabled(false);
                    if (auto& undo = Services::Get().UndoHistory) undo(id);
                });
                card.Content(undo);
            }
            list.Children().Append(card);
        }
        if (shown == 0)
        {
            TextBlock none;
            none.Text(Strings::Format(L"HistoryNoMatch", { m_pageFilter }));
            none.TextWrapping(TextWrapping::Wrap);
            none.Margin(ThicknessHelper::FromLengths(1, 24, 0, 0));
            none.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).as<Media::Brush>());
            list.Children().Append(none);
        }
    }

    void MainWindow::ShowSettings()
    {
        // From Add account, Settings is selected already: no event says so.
        m_view.NavigateToSettings();
        Nav().SelectedItem(NavSettings());
        Show(View::Settings);
    }

    void MainWindow::OpenMessage(int64_t messageId)
    {
        auto store = Services::Get().Store();
        if (!store) return;
        std::optional<Core::Store::MessageRecord> message;
        std::optional<Core::Store::FolderRecord> folder;
        std::optional<Core::Store::AccountRecord> account;
        std::optional<Core::Store::IdentityRecord> identity;
        try
        {
            message = store->Message(messageId);
            if (message) folder = store->Folder(message->FolderId);
            if (folder) account = store->Account(folder->AccountId);
            identity = store->IdentityOf(messageId);
        }
        catch (Core::Store::StoreError const& e)
        {
            ::Kabelpost::Trace::Log(L"ui: " + e.Message);
        }
        if (!message || !folder || !account) return;

        // Under its forwarded address when that keeps its mail apart.
        auto address = identity && identity->HideInPrimary ? identity->Address : account->Address;
        auto tag = FolderTag + address + L"|" + Core::Json::FromUtf8(folder->Key());
        if (auto item = RevealItem(tag))
        {
            if (Nav().SelectedItem() != item) Nav().SelectedItem(item);
            else ShowFolder(address, Core::Json::FromUtf8(folder->Key()));
            ScrollNavTo(item);
        }

        // In the list if it is among the newest; opened either way.
        if (int index = IndexOf(messageId); index >= 0)
            MessageList().SelectedIndex(index);
        else
            ShowMessage(*message);
    }

    void MainWindow::BuildAiSettings()
    {
        RefilterSettingsSoon();
        namespace Assistant = ::Kabelpost::Core::Assistant;
        namespace Files = ::Kabelpost::Ai::ModelFiles;
        m_aiCardsBuilt = GetTickCount64();
        AiCards().Children().Clear();

        auto gb = [](uint64_t bytes)
        {
            wchar_t text[16];
            swprintf_s(text, L"%.1f", bytes / (1024.0 * 1024 * 1024));
            return std::wstring(text);
        };
        auto memory = Files::CurrentMemory();

        // What this PC has, and what the assistant can do now.
        auto status = make<SettingsCard>();
        status.Header(Strings::Get(L"AiStatusHeader"));
        status.Glyph(L"\uE82F");
        auto why = ::Kabelpost::Ai::Engine::Get().Unavailable();
        auto now = why.empty() ? Strings::Format(L"AiReady", { ::Kabelpost::Ai::Engine::Get().ModelName() }) : why;
        status.Description(Strings::Format(L"AiMemory", { gb(memory.Total), gb(memory.Available) }) + L" " + now);
        AiCards().Children().Append(status);

        for (auto const& model : Assistant::Models())
        {
            auto card = make<SettingsCard>();
            card.Header(model.Name + L" \u00B7 " + Strings::Get(model.Id == L"small" ? L"AiSmall" : L"AiLarge"));
            card.Glyph(L"\uE896");
            std::wstring description = Strings::Format(L"AiModelSize", { gb(model.Size), model.Licence });
            if (model.Id == L"large")
                description += L" " + Strings::Get(Assistant::SuitsLarge(memory.Total, 0) ? L"AiLargeSuits" : L"AiLargeTooBig");

            StackPanel actions;
            actions.Orientation(Orientation::Horizontal);
            actions.Spacing(8);
            auto& download = m_downloads[model.Id];
            if (download.Running)
            {
                ProgressBar bar;
                bar.Width(160);
                bar.Maximum(static_cast<double>(model.Size));
                bar.Value(static_cast<double>(download.Done));
                bar.VerticalAlignment(VerticalAlignment::Center);
                actions.Children().Append(bar);
                description += L" " + Strings::Format(L"AiDownloading", { std::to_wstring(download.Done * 100 / model.Size) });
                Button cancel;
                cancel.Content(box_value(Strings::Get(L"Cancel")));
                cancel.Click([cancel = download.Cancel](auto&&, auto&&) { *cancel = true; });
                actions.Children().Append(cancel);
            }
            else if (Files::IsHere(model))
            {
                description += L" " + Strings::Get(L"AiDownloaded");
                Button remove;
                remove.Content(box_value(Strings::Get(L"RemoveAccount")));
                remove.Click([this, id = model.Id](auto&&, auto&&)
                {
                    ::Kabelpost::Ai::Engine::Get().Release();
                    if (auto m = ::Kabelpost::Core::Assistant::FindModel(id)) ::Kabelpost::Ai::ModelFiles::Remove(*m);
                    BuildAiSettings();
                });
                actions.Children().Append(remove);
            }
            else
            {
                if (!download.Error.empty()) description += L" " + download.Error;
                else if (auto partial = Files::Partial(model))
                    description += L" " + Strings::Format(L"AiPartial", { std::to_wstring(partial * 100 / model.Size) });
                Button get;
                get.Content(box_value(Strings::Get(L"AiDownload")));
                if (model.Id == L"small") get.Style(Application::Current().Resources().Lookup(box_value(L"AccentButtonStyle")).as<Microsoft::UI::Xaml::Style>());
                get.Click([this, id = model.Id](auto&&, auto&&) { StartDownload(id); });
                actions.Children().Append(get);
            }
            card.Description(description);
            card.Content(actions);
            AiCards().Children().Append(card);
        }

        // What it does, and how to report an answer.
        auto about = make<SettingsCard>();
        about.Header(Strings::Get(L"AiAboutHeader"));
        about.Description(Strings::Get(L"AiAboutText"));
        about.Glyph(L"\uE946");
        AiCards().Children().Append(about);
    }

    void MainWindow::StartDownload(std::wstring const& modelId)
    {
        auto model = ::Kabelpost::Core::Assistant::FindModel(modelId);
        if (!model) return;
        auto& download = m_downloads[modelId];
        if (download.Running) return;
        download = Download{ std::make_shared<std::atomic<bool>>(false), ::Kabelpost::Ai::ModelFiles::Partial(*model), L"", true };
        BuildAiSettings();

        auto queue = DispatcherQueue();
        auto cancel = download.Cancel;
        auto weak = get_weak();
        std::thread([queue, cancel, weak, info = *model]
        {
            auto error = ::Kabelpost::Ai::ModelFiles::Download(info, [queue, weak, id = info.Id](uint64_t done)
            {
                queue.TryEnqueue([weak, id, done]
                {
                    auto self = weak.get();
                    if (!self) return;
                    self->m_downloads[id].Done = done;
                    // The cards again, a few times a second at most.
                    if (self->SettingsView().Visibility() == Visibility::Visible && GetTickCount64() - self->m_aiCardsBuilt > 500)
                        self->BuildAiSettings();
                });
            }, *cancel);
            queue.TryEnqueue([weak, id = info.Id, error]
            {
                auto self = weak.get();
                if (!self) return;
                auto& d = self->m_downloads[id];
                d.Running = false;
                d.Error = error == L"Cancelled." ? L"" : error;
                self->BuildAiSettings();
            });
        }).detach();
    }

    void MainWindow::ShowAsk(std::wstring const& question)
    {
        m_view.NavigateAway();
        AppTitleBar().IsBackButtonEnabled(m_view.CanGoBack());
        Nav().SelectedItem(nullptr);
        AskBox().Text(question);
        Show(View::Ask);
        if (!question.empty()) RunAsk();
        else AskBox().Focus(FocusState::Programmatic);
    }

    void MainWindow::RunAsk()
    {
        std::wstring question{ AskBox().Text() };
        if (question.empty()) return;
        m_askQuestion = question;
        m_aiAnswer.clear();
        AskSources().Children().Clear();
        AskReport().Visibility(Visibility::Collapsed);
        AskAnswer().Text(L"");
        AskAnswerCard().Visibility(Visibility::Collapsed);
        AskStatus().Text(Strings::Get(L"AiThinking"));
        AskStop().Visibility(Visibility::Visible);
        AskButton().IsEnabled(false);

        auto weak = get_weak();
        ::Kabelpost::Ai::Engine::Get().Run(::Kabelpost::Ai::Features::Ask(question),
            [weak](std::wstring const& text)
            {
                auto self = weak.get();
                if (!self || text.empty()) return;
                self->AskStatus().Text(L"");
                self->AskAnswerCard().Visibility(Visibility::Visible);
                self->AskAnswer().Text(text);
            },
            [weak](bool ok, std::wstring const& text, std::wstring const& error)
            {
                auto self = weak.get();
                if (!self) return;
                self->AskStop().Visibility(Visibility::Collapsed);
                self->AskButton().IsEnabled(true);
                self->AskStatus().Text(ok ? L"" : error);
                if (text.empty()) return;
                self->m_aiAnswer = text;
                self->AskAnswerCard().Visibility(Visibility::Visible);
                self->AskAnswer().Text(text);
                self->AskReport().Visibility(Visibility::Visible);

                // The messages it cites, to open.
                auto store = Services::Get().Store();
                auto cited = ::Kabelpost::Ai::Features::CitedMessages(text);
                if (cited.empty()) cited = ::Kabelpost::Ai::Features::AskRead();
                for (auto id : cited)
                {
                    auto message = store ? store->Message(id) : std::nullopt;
                    if (!message) continue;
                    HyperlinkButton link;
                    link.Padding(ThicknessHelper::FromLengths(0, 2, 0, 2));
                    link.Content(box_value(hstring{ L"[#" + std::to_wstring(id) + L"]  " +
                                                    (message->FromName.empty() ? message->FromAddress : message->FromName) +
                                                    L" \u00B7 " + message->Subject + L" \u00B7 " + Strings::When(message->Received) }));
                    link.Click([weak, id](auto&&, auto&&)
                    {
                        if (auto s = weak.get()) s->OpenMessage(id);
                    });
                    self->AskSources().Children().Append(link);
                }
            });
    }

    void MainWindow::RunOnMessage(bool reply)
    {
        if (!m_view.OpenMessage()) return;
        auto messageId = m_view.OpenMessage();
        m_aiAnswer.clear();
        m_aiFeature = reply ? L"Help me reply" : L"Summarise";
        AiPanel().Visibility(Visibility::Visible);
        AiPanelTitle().Text(Strings::Get(reply ? L"AiWritingReply" : L"AiSummary"));
        AiPanelText().Text(Strings::Get(L"AiThinking"));
        AiPanelStop().Visibility(Visibility::Visible);
        AiPanelReport().Visibility(Visibility::Collapsed);

        auto weak = get_weak();
        auto request = reply ? ::Kabelpost::Ai::Features::Reply(messageId) : ::Kabelpost::Ai::Features::Summarise(messageId);
        ::Kabelpost::Ai::Engine::Get().Run(std::move(request),
            [weak, messageId](std::wstring const& text)
            {
                auto self = weak.get();
                if (!self || self->m_view.OpenMessage() != messageId || text.empty()) return;
                self->AiPanelText().Text(text);
            },
            [weak, messageId, reply](bool ok, std::wstring const& text, std::wstring const& error)
            {
                auto self = weak.get();
                if (!self || self->m_view.OpenMessage() != messageId) return;
                self->AiPanelStop().Visibility(Visibility::Collapsed);
                if (!ok && text.empty())
                {
                    if (error.empty()) self->AiPanel().Visibility(Visibility::Collapsed);
                    else self->AiPanelText().Text(error);
                    return;
                }
                self->m_aiAnswer = text;
                self->AiPanelText().Text(text);
                self->AiPanelReport().Visibility(Visibility::Visible);
                if (reply && ok)
                {
                    // Into a reply, to be gone over and sent - or not.
                    Services::ComposeStart start;
                    start.What = Services::ComposeStart::Kind::Reply;
                    start.MessageId = messageId;
                    start.Prefill = ::Kabelpost::Ai::Features::ToHtml(text);
                    if (auto& compose = Services::Get().Compose) compose(start);
                    self->AiPanelTitle().Text(Strings::Get(L"AiReplyOpened"));
                }
            });
    }

    void MainWindow::BuildMcpSettings()
    {
        RefilterSettingsSoon();
        McpDetails().Children().Clear();
        auto& settings = Services::Get().Settings;
        if (!settings.McpEnabled) return;

        auto style = [](wchar_t const* key)
        {
            return Application::Current().Resources().Lookup(box_value(key)).as<Microsoft::UI::Xaml::Style>();
        };

        // What to paste into a client's configuration.
        // Packaged, the alias kabelpost-mcp is on the PATH; otherwise the exe.
        bool packaged = ::Kabelpost::Native::Shell::IsPackaged();
        std::wstring exe = packaged ? L"kabelpost-mcp" : ::Kabelpost::Native::Shell::ExecutablePath();
        auto args = Core::Json::Value::MakeArray();
        if (!packaged) args.Append(L"--mcp");
        auto server = Core::Json::Value::MakeObject();
        server.Set(L"command", exe);
        server.Set(L"args", args);
        auto servers = Core::Json::Value::MakeObject();
        servers.Set(L"kabelpost", server);
        auto claude = Core::Json::Value::MakeObject();
        claude.Set(L"mcpServers", servers);
        auto vsServer = Core::Json::Value::MakeObject();
        vsServer.Set(L"type", L"stdio");
        vsServer.Set(L"command", exe);
        vsServer.Set(L"args", args);
        auto vsServers = Core::Json::Value::MakeObject();
        vsServers.Set(L"kabelpost", vsServer);
        auto vscode = Core::Json::Value::MakeObject();
        vscode.Set(L"servers", vsServers);
        std::wstring claudeText = Core::Json::Write(claude);
        std::wstring vscodeText = Core::Json::Write(vscode);

        auto copyButton = [](std::wstring const& label, std::wstring const& text)
        {
            Button button;
            button.Content(box_value(hstring{ label }));
            button.Click([text](auto&&, auto&&)
            {
                Windows::ApplicationModel::DataTransfer::DataPackage package;
                package.SetText(text);
                Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(package);
            });
            return button;
        };
        auto setup = make<SettingsCard>();
        setup.Header(Strings::Get(L"McpSetupHeader"));
        setup.Description(Strings::Get(L"McpSetupText"));
        setup.Glyph(L"\uE943");
        StackPanel copies;
        copies.Orientation(Orientation::Horizontal);
        copies.Spacing(8);
        copies.Children().Append(copyButton(Strings::Get(L"McpCopyClaude"), claudeText));
        copies.Children().Append(copyButton(Strings::Get(L"McpCopyVsCode"), vscodeText));
        setup.Content(copies);
        McpDetails().Children().Append(setup);

        Border code;
        code.Background(Application::Current().Resources().Lookup(box_value(L"CardBackgroundFillColorSecondaryBrush")).as<Media::Brush>());
        code.CornerRadius(CornerRadiusHelper::FromUniformRadius(4));
        code.Padding(ThicknessHelper::FromLengths(16, 10, 16, 10));
        code.Margin(ThicknessHelper::FromLengths(0, 0, 0, 4));
        TextBlock config;
        config.Text(claudeText);
        config.FontFamily(Media::FontFamily(L"Cascadia Mono, Consolas"));
        config.FontSize(12);
        config.IsTextSelectionEnabled(true);
        config.TextWrapping(TextWrapping::Wrap);
        code.Child(config);
        McpDetails().Children().Append(code);

        // What clients may do, a switch a group.
        auto permission = [&](wchar_t const* key, wchar_t const* glyph, bool on, std::function<void(bool)> set)
        {
            auto card = make<SettingsCard>();
            card.Header(Strings::Get((std::wstring(key) + L"Header").c_str()));
            card.Description(Strings::Get((std::wstring(key) + L"Text").c_str()));
            card.Glyph(glyph);
            StackPanel row;
            row.Orientation(Orientation::Horizontal);
            row.Spacing(12);
            TextBlock state;
            state.VerticalAlignment(VerticalAlignment::Center);
            ToggleSwitch toggle;
            toggle.OnContent(box_value(L""));
            toggle.OffContent(box_value(L""));
            toggle.MinWidth(0);
            toggle.IsOn(on);
            state.Text(Strings::Get(on ? L"On" : L"Off"));
            Automation::AutomationProperties::SetName(toggle, card.Header());
            toggle.Toggled([weak = make_weak(toggle), state, set](auto&&, auto&&)
            {
                auto toggle = weak.get();
                if (!toggle) return;
                state.Text(Strings::Get(toggle.IsOn() ? L"On" : L"Off"));
                set(toggle.IsOn());
                Services::Get().SaveAndNotify();
            });
            row.Children().Append(state);
            row.Children().Append(toggle);
            card.Content(row);
            McpDetails().Children().Append(card);
        };
        auto& s = Services::Get().Settings;
        permission(L"McpRead", L"\uE8A5", s.McpRead, [](bool on) { Services::Get().Settings.McpRead = on; });
        permission(L"McpDrafts", L"\uE70F", s.McpDrafts, [](bool on) { Services::Get().Settings.McpDrafts = on; });
        permission(L"McpOrganise", L"\uE8B7", s.McpOrganise, [](bool on) { Services::Get().Settings.McpOrganise = on; });
        permission(L"McpSend", L"\uE724", s.McpSend, [](bool on) { Services::Get().Settings.McpSend = on; });
        permission(L"McpConfirm", L"\uE8FB", s.McpSendConfirm, [](bool on) { Services::Get().Settings.McpSendConfirm = on; });
        permission(L"McpDelete", L"\uE74D", s.McpDelete, [](bool on) { Services::Get().Settings.McpDelete = on; });

        // Which addresses they see.
        auto addresses = make<SettingsCard>();
        addresses.Header(Strings::Get(L"McpAddressesHeader"));
        addresses.Description(Strings::Get(L"McpAddressesText"));
        addresses.Glyph(L"\uE715");
        StackPanel checks;
        for (auto const& identity : Services::Get().Mail.Identities)
        {
            CheckBox check;
            check.Content(box_value(hstring{ identity.Address }));
            check.IsChecked(!s.McpHiddenIdentities.contains(identity.Address));
            auto address = identity.Address;
            auto changed = [address](Windows::Foundation::IInspectable const& sender, RoutedEventArgs const&)
            {
                auto& settings = Services::Get().Settings;
                if (sender.as<CheckBox>().IsChecked().Value()) settings.McpHiddenIdentities.erase(address);
                else settings.McpHiddenIdentities.insert(address);
                Services::Get().SaveAndNotify();
            };
            check.Checked(changed);
            check.Unchecked(changed);
            checks.Children().Append(check);
        }
        addresses.Content(checks);
        McpDetails().Children().Append(addresses);

        // What they have done: the host's log, newest first.
        TextBlock activityHeader;
        activityHeader.Text(Strings::Get(L"McpActivityHeader"));
        activityHeader.Style(style(L"BodyStrongTextBlockStyle"));
        activityHeader.Margin(ThicknessHelper::FromLengths(1, 16, 0, 6));
        McpDetails().Children().Append(activityHeader);

        std::vector<std::wstring> lines;
        auto store = Core::Store::MailStore::DefaultPath();
        auto path = store.substr(0, store.find_last_of(L'\\')) + L"\\mcp-activity.jsonl";
        if (HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            file != INVALID_HANDLE_VALUE)
        {
            LARGE_INTEGER size{};
            GetFileSizeEx(file, &size);
            std::string bytes(static_cast<size_t>(std::min<LONGLONG>(size.QuadPart, 4 * 1024 * 1024)), '\0');
            DWORD read = 0;
            ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
            bytes.resize(read);
            CloseHandle(file);
            size_t at = 0;
            while (at < bytes.size())
            {
                auto end = bytes.find('\n', at);
                if (end == std::string::npos) end = bytes.size();
                if (auto entry = Core::Json::Parse(Core::Json::FromUtf8(bytes.substr(at, end - at))))
                {
                    auto time = entry->Find(L"time");
                    auto tool = entry->Find(L"tool");
                    auto summary = entry->Find(L"summary");
                    lines.push_back(Strings::When(time ? static_cast<long long>(time->AsNumber().value_or(0)) : 0) + L"   " +
                                    (tool ? tool->AsString().value_or(L"") : L"") + L"   " +
                                    (summary ? summary->AsString().value_or(L"") : L""));
                }
                at = end + 1;
            }
        }
        TextBlock activity;
        activity.TextWrapping(TextWrapping::Wrap);
        activity.IsTextSelectionEnabled(true);
        activity.Style(style(L"SecondaryText"));
        if (lines.empty())
        {
            activity.Text(Strings::Get(L"McpActivityNone"));
        }
        else
        {
            std::wstring text;
            for (size_t i = 0; i < std::min<size_t>(lines.size(), 20); ++i)
                text += (i ? L"\n" : L"") + lines[lines.size() - 1 - i];
            activity.Text(text);
        }
        McpDetails().Children().Append(activity);
    }

    void MainWindow::ConfirmSend(Core::Json::Value const& request)
    {
        m_confirmations.push_back(request);
        if (!m_confirming) NextConfirmation();
    }

    fire_and_forget MainWindow::NextConfirmation()
    {
        auto strong = get_strong();
        while (!m_confirmations.empty())
        {
            m_confirming = true;
            auto request = m_confirmations.front();
            m_confirmations.pop_front();
            auto text = [&](wchar_t const* name)
            {
                auto v = request.Find(name);
                return v ? v->AsString().value_or(L"") : L"";
            };

            ContentDialog dialog;
            dialog.XamlRoot(Root().XamlRoot());
            dialog.Title(box_value(Strings::Get(L"ConfirmSendTitle")));
            StackPanel panel;
            panel.Spacing(8);
            panel.MaxWidth(520);
            auto line = [&](std::wstring const& value, bool strong = false)
            {
                TextBlock block;
                block.Text(value);
                block.TextWrapping(TextWrapping::Wrap);
                if (strong) block.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
                panel.Children().Append(block);
            };
            line(Strings::Get(L"ConfirmSendText"));
            line(Strings::Get(L"WordFrom") + L": " + text(L"from"));
            line(Strings::Get(L"WordTo") + L": " + text(L"to"), true);
            line(Strings::Get(L"WordSubject") + L": " + text(L"subject"), true);
            ScrollViewer body;
            body.MaxHeight(220);
            TextBlock preview;
            preview.Text(text(L"text"));
            preview.TextWrapping(TextWrapping::Wrap);
            preview.IsTextSelectionEnabled(true);
            preview.Style(Application::Current().Resources().Lookup(box_value(L"SecondaryText")).as<Microsoft::UI::Xaml::Style>());
            body.Content(preview);
            panel.Children().Append(body);
            CheckBox dontAsk;
            dontAsk.Content(box_value(Strings::Get(L"ConfirmDontAsk")));
            panel.Children().Append(dontAsk);
            dialog.Content(panel);
            dialog.PrimaryButtonText(Strings::Get(L"SendText/Text"));
            dialog.CloseButtonText(Strings::Get(L"ConfirmDontSend"));
            dialog.DefaultButton(ContentDialogButton::Close);

            bool ok = false;
            try
            {
                ok = co_await dialog.ShowAsync() == ContentDialogResult::Primary;
            }
            catch (hresult_error const&)
            {
                ok = false; // another dialog was open: no is the safe answer
            }
            bool never = dontAsk.IsChecked() && dontAsk.IsChecked().Value();
            if (auto& answer = Services::Get().ConfirmResult) answer(text(L"request"), ok, ok && never);
        }
        m_confirming = false;
    }

    void MainWindow::RestoreAndActivate()
    {
        // Activating alone does nothing to a minimised window - it stays in
        // the taskbar and the click looks ignored.
        if (auto presenter = AppWindow().Presenter().try_as<OverlappedPresenter>())
            if (presenter.State() == OverlappedPresenterState::Minimized)
                presenter.Restore();

        Activate();
    }

    // ------------------------------------------------------------ settings

    void MainWindow::SetToggle(ToggleSwitch const& toggle, TextBlock const& state, bool on)
    {
        bool loading = std::exchange(m_loading, true);
        toggle.IsOn(on);
        state.Text(Strings::Get(on ? L"On" : L"Off"));
        m_loading = loading;
    }

    fire_and_forget MainWindow::ShowRunAtLoginAsync()
    {
        auto strong = get_strong();
        bool on = co_await ::Kabelpost::Native::Shell::StartupEnabledAsync();
        SetToggle(RunAtLogin(), RunAtLoginState(), on);
    }

    fire_and_forget MainWindow::SetRunAtLoginAsync(bool wanted)
    {
        auto strong = get_strong();

        // The registry write can fail under policy, and the Store build's
        // startup, once turned off in Windows' Startup apps, can only be
        // turned on again there. Reflect what actually happened.
        bool on = co_await ::Kabelpost::Native::Shell::SetStartupEnabledAsync(wanted);
        SetToggle(RunAtLogin(), RunAtLoginState(), on);
    }
}
