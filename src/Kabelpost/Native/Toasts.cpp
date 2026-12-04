#include "pch.h"
#include "Native/Toasts.h"
#include "AppIcon.h"
#include "Store/MailStore.h"
#include "Trace.h"
#include "Native/Shell.h"

#include <deque>
#include <mutex>
#include <propkey.h>
#include <propvarutil.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>
#include <wincodec.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "propsys.lib")

namespace Kabelpost::Native::Toasts
{
    namespace
    {
        using namespace winrt::Windows::UI::Notifications;

        constexpr wchar_t Group[] = L"mail";

        std::wstring Escape(std::wstring_view text)
        {
            std::wstring out;
            for (wchar_t c : text)
            {
                switch (c)
                {
                case L'&': out += L"&amp;"; break;
                case L'<': out += L"&lt;"; break;
                case L'>': out += L"&gt;"; break;
                case L'"': out += L"&quot;"; break;
                default:
                    if (c >= 32 || c == L'\t') out.push_back(c);
                }
            }
            return out;
        }

        /// The app's icon as a PNG beside the mail store, for Windows to
        /// show with the notifications: the registration wants a file.
        std::wstring IconFile()
        {
            auto store = Core::Store::MailStore::DefaultPath();
            auto path = store.substr(0, store.find_last_of(L'\\')) + L"\\notification-icon.png";
            // Drawn already, and not older than the program - whose icon may
            // have changed since.
            WIN32_FILE_ATTRIBUTE_DATA drawn{}, program{};
            wchar_t self[MAX_PATH]{};
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &drawn) &&
                GetFileAttributesExW(self, GetFileExInfoStandard, &program) &&
                CompareFileTime(&drawn.ftLastWriteTime, &program.ftLastWriteTime) >= 0)
                return path;

            HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                                       256, 256, LR_DEFAULTCOLOR));
            if (!icon) return {};
            bool ok = false;
            winrt::com_ptr<IWICImagingFactory> factory;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()))))
            {
                winrt::com_ptr<IWICBitmap> bitmap;
                winrt::com_ptr<IWICStream> stream;
                winrt::com_ptr<IWICBitmapEncoder> encoder;
                winrt::com_ptr<IWICBitmapFrameEncode> frame;
                if (SUCCEEDED(factory->CreateBitmapFromHICON(icon, bitmap.put())) &&
                    SUCCEEDED(factory->CreateStream(stream.put())) &&
                    SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
                    SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) &&
                    SUCCEEDED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(encoder->CreateNewFrame(frame.put(), nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                    SUCCEEDED(frame->WriteSource(bitmap.get(), nullptr)) && SUCCEEDED(frame->Commit()) &&
                    SUCCEEDED(encoder->Commit()))
                    ok = true;
            }
            DestroyIcon(icon);
            return ok ? path : std::wstring();
        }

        /// Windows shows an unpackaged app's notifications when a Start menu
        /// shortcut carries its app id - as the installer's will. One is made
        /// if there is none; one that is there is left as it is.
        bool EnsureShortcut()
        {
            PWSTR programs = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return false;
            std::wstring link = std::wstring(programs) + L"\\Kabelpost.lnk";
            CoTaskMemFree(programs);
            if (GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES) return true;

            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            winrt::com_ptr<IShellLinkW> shell;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(shell.put()))))
                return false;
            shell->SetPath(exe);
            std::wstring folder(exe);
            shell->SetWorkingDirectory(folder.substr(0, folder.find_last_of(L'\\')).c_str());
            shell->SetDescription(L"Kabelpost");
            auto store = shell.try_as<IPropertyStore>();
            if (!store) return false;
            PROPVARIANT id{};
            if (FAILED(InitPropVariantFromString(AppId, &id))) return false;
            bool ok = SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, id)) && SUCCEEDED(store->Commit());
            PropVariantClear(&id);
            if (!ok) return false;
            auto file = shell.try_as<IPersistFile>();
            return file && SUCCEEDED(file->Save(link.c_str(), TRUE));
        }

        /// The notifications shown, kept so their click handlers stay alive.
        std::mutex& Lock()
        {
            static std::mutex lock;
            return lock;
        }
        std::deque<ToastNotification>& Shown()
        {
            static std::deque<ToastNotification> shown;
            return shown;
        }
    }

    bool Register()
    {
        // A package has its own app id and Start entry already.
        if (Native::Shell::IsPackaged()) return true;
        HKEY key = nullptr;
        std::wstring path = std::wstring(L"Software\\Classes\\AppUserModelId\\") + AppId;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            return false;
        auto set = [&](wchar_t const* name, std::wstring const& value)
        {
            RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<BYTE const*>(value.c_str()),
                           static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
        };
        set(L"DisplayName", L"Kabelpost");
        if (auto icon = IconFile(); !icon.empty()) set(L"IconUri", icon);
        RegCloseKey(key);
        if (!EnsureShortcut()) Trace::Log(L"notifications: no Start menu shortcut");
        return SUCCEEDED(SetCurrentProcessExplicitAppUserModelID(AppId));
    }

    void Show(std::vector<std::wstring> const& lines, std::wstring const& attribution, std::wstring const& launch,
              std::vector<Button> const& buttons, std::wstring const& tag,
              std::function<void(std::wstring const& arguments)> const& activated)
    {
        std::wstring xml = L"<toast launch=\"" + Escape(launch) + L"\"><visual><binding template=\"ToastGeneric\">";
        for (auto const& line : lines) xml += L"<text>" + Escape(line) + L"</text>";
        if (!attribution.empty()) xml += L"<text placement=\"attribution\">" + Escape(attribution) + L"</text>";
        xml += L"</binding></visual>";
        if (!buttons.empty())
        {
            xml += L"<actions>";
            for (auto const& b : buttons)
                xml += L"<action content=\"" + Escape(b.Text) + L"\" arguments=\"" + Escape(b.Arguments) +
                       L"\" activationType=\"foreground\"/>";
            xml += L"</actions>";
        }
        xml += L"</toast>";

        try
        {
            winrt::Windows::Data::Xml::Dom::XmlDocument document;
            document.LoadXml(xml);
            ToastNotification toast(document);
            if (!tag.empty())
            {
                toast.Tag(tag);
                toast.Group(Group);
            }
            toast.Activated([activated](ToastNotification const&, winrt::Windows::Foundation::IInspectable const& args)
            {
                if (auto toastArgs = args.try_as<ToastActivatedEventArgs>())
                    activated(std::wstring(toastArgs.Arguments()));
            });
            (Native::Shell::IsPackaged() ? ToastNotificationManager::CreateToastNotifier()
                                         : ToastNotificationManager::CreateToastNotifier(AppId)).Show(toast);

            std::lock_guard guard(Lock());
            auto& shown = Shown();
            shown.push_back(toast);
            while (shown.size() > 30) shown.pop_front();
        }
        catch (winrt::hresult_error const& e)
        {
            Trace::Log(L"notifications: " + std::wstring(e.message()));
        }
    }

    void Remove(std::wstring const& tag)
    {
        try
        {
            if (Native::Shell::IsPackaged()) ToastNotificationManager::History().Remove(tag, Group);
            else ToastNotificationManager::History().Remove(tag, Group, AppId);
        }
        catch (winrt::hresult_error const&)
        {
        }
    }
}
