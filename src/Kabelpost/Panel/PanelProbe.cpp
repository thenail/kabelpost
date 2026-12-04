#include "pch.h"
#include "Probes.h"

#include <wincodec.h>

#include "Panel/PanelView.h"
#include "Panel/PanelWindow.h"
#include "Settings.h"
#include "Store/MailStore.h"
#include "Trace.h"
#include "Ui/MainModel.h"

#pragma comment(lib, "windowscodecs.lib")

namespace Kabelpost::Probes
{
    namespace
    {
        bool SavePng(IWICImagingFactory* wic, IWICBitmap* bitmap, std::wstring const& path)
        {
            winrt::com_ptr<IWICStream> stream;
            winrt::com_ptr<IWICBitmapEncoder> encoder;
            winrt::com_ptr<IWICBitmapFrameEncode> frame;
            if (FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
                FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) ||
                FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache)) ||
                FAILED(encoder->CreateNewFrame(frame.put(), nullptr)) || FAILED(frame->Initialize(nullptr)) ||
                FAILED(frame->WriteSource(bitmap, nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
                return false;
            return true;
        }
    }

    int RunPanelProbe(std::wstring const& folder)
    {
        // The taskbar panel drawn into pictures, as the host draws it on the
        // screen - for a look at it without opening it. The pictures show
        // the user's own latest mail, so they go only where asked.
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        auto settings = Core::AppSettings::LoadDefault();
        Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
        auto mail = store.Summary(Core::AppSettings::MaxPanelMessageCount, settings.HidePromotions,
                                  [&](std::wstring const& address) { return Core::Ui::PanelFoldersOf(settings, address); });

        winrt::com_ptr<ID2D1Factory1> d2d;
        winrt::com_ptr<IDWriteFactory> dwrite;
        winrt::com_ptr<IWICImagingFactory> wic;
        winrt::check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.put()));
        winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                 reinterpret_cast<IUnknown**>(dwrite.put())));
        winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put())));

        std::wstring log;
        struct Case
        {
            wchar_t const* Name;
            bool Dark;
            bool HighContrast;
            bool Marked;
            float MaxHeight;
        };
        for (auto const& c : { Case{ L"light", false, false, false, 2000 }, Case{ L"dark", true, false, false, 2000 },
                               Case{ L"light-marked", false, false, true, 2000 }, Case{ L"dark-short", true, false, true, 520 },
                               Case{ L"contrast", false, true, true, 2000 } })
        {
            constexpr float scale = 1.5f;
            Panel::View view(d2d.get(), dwrite.get());
            view.SetContent(Panel::ContentOf(mail, settings));
            auto theme = Panel::CurrentTheme();
            theme.Dark = c.Dark;
            theme.HighContrast = c.HighContrast;
            view.SetTheme(theme);

            auto started = Trace::NowMs();
            float height = view.Layout(c.MaxHeight);
            auto laidOut = Trace::NowMs();
            if (c.Marked)
            {
                // Hover on the second row, the keyboard on the first, the
                // pointer over the rows (their scroll bar), hover on the gear.
                view.SetHover({ Panel::Target::Kind::Row, 1 });
                view.SetFocus({ Panel::Target::Kind::Row, 0 }, true);
                view.SetPointerInRows(true);
                if (c.MaxHeight < 1000) view.ScrollBy(60);
            }

            UINT w = static_cast<UINT>(std::ceil(Panel::View::Width * scale)), h = static_cast<UINT>(std::ceil(height * scale));
            winrt::com_ptr<IWICBitmap> bitmap;
            winrt::check_hresult(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.put()));
            auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                           D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                           96 * scale, 96 * scale);
            winrt::com_ptr<ID2D1RenderTarget> target;
            winrt::check_hresult(d2d->CreateWicBitmapRenderTarget(bitmap.get(), properties, target.put()));
            auto dc = target.as<ID2D1DeviceContext>();
            dc->BeginDraw();
            view.Draw(dc.get(), scale, true);
            winrt::check_hresult(dc->EndDraw());
            auto drawn = Trace::NowMs();

            auto path = folder + L"\\panel-" + c.Name + L".png";
            bool saved = SavePng(wic.get(), bitmap.get(), path);
            log += std::wstring(c.Name) + L": " + std::to_wstring(view.RowCount()) + L" rows, " +
                   std::to_wstring(std::lround(height)) + L" DIPs high, laid out in " +
                   std::to_wstring(std::lround(laidOut - started)) + L" ms, drawn in " + std::to_wstring(std::lround(drawn - laidOut)) +
                   L" ms" + (saved ? L"" : L" - NOT SAVED") + L"\r\n";
        }
        log += L"title: " + Panel::View(d2d.get(), dwrite.get()).TitleText() + L"\r\n";

        auto out = folder + L"\\panel.txt";
        auto utf8 = winrt::to_string(log);
        HANDLE file = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            CloseHandle(file);
        }
        return 0;
    }
    namespace
    {
        /// What is on the screen in rect, as DWM composed it, to a PNG.
        bool SaveScreen(RECT rect, std::wstring const& path)
        {
            int w = rect.right - rect.left, h = rect.bottom - rect.top;
            HDC screen = GetDC(nullptr);
            HDC memory = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, w, h);
            auto old = SelectObject(memory, bitmap);
            BitBlt(memory, 0, 0, w, h, screen, rect.left, rect.top, SRCCOPY | CAPTUREBLT);
            SelectObject(memory, old);
            DeleteDC(memory);
            ReleaseDC(nullptr, screen);

            winrt::com_ptr<IWICImagingFactory> wic;
            winrt::com_ptr<IWICBitmap> picture;
            bool saved = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()))) &&
                         SUCCEEDED(wic->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, picture.put())) &&
                         SavePng(wic.get(), picture.get(), path);
            DeleteObject(bitmap);
            return saved;
        }

        void Pump(double ms)
        {
            double until = Trace::NowMs() + ms;
            MSG msg;
            while (Trace::NowMs() < until)
            {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
        }
    }

    int RunPanelWindowProbe(std::wstring const& folder)
    {
        // The panel's own window, opened as the tray opens it - but without
        // the focus, so whatever the user is doing stays in front - and
        // photographed where it lands. Twice: the second open is the one a
        // user mostly meets, its fonts loaded and its window made.
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        auto settings = Core::AppSettings::LoadDefault();
        Core::Store::MailStore store(Core::Store::MailStore::DefaultPath(), true);
        auto mail = store.Summary(Core::AppSettings::MaxPanelMessageCount, settings.HidePromotions,
                                  [&](std::wstring const& address) { return Core::Ui::PanelFoldersOf(settings, address); });

        std::wstring log;
        auto started = Trace::NowMs();
        Panel::Window window(Panel::Actions{});
        window.Pin(true);
        window.SetContent(Panel::ContentOf(mail, settings));
        log += L"made in " + std::to_wstring(std::lround(Trace::NowMs() - started)) + L" ms, " +
               std::to_wstring(Trace::PrivateMb()) + L" MB\r\n";

        for (int round = 1; round <= 2; ++round)
        {
            bool opened = false;
            window.Opened = [&] { opened = true; };
            auto shown = Trace::NowMs();
            window.Show(false);
            auto drawn = Trace::NowMs();
            while (!opened && Trace::NowMs() - shown < 3000) Pump(5);
            auto done = Trace::NowMs();
            Pump(150);

            RECT r{};
            GetWindowRect(window.Hwnd(), &r);
            RECT around{ r.left - 24, r.top - 24, r.right + 24, r.bottom + 24 };
            auto path = folder + L"\\panel-live-" + std::to_wstring(round) + L".png";
            bool saved = SaveScreen(around, path);
            log += L"open " + std::to_wstring(round) + L": drawn and showing in " + std::to_wstring(std::lround(drawn - shown)) +
                   L" ms, in place after " + std::to_wstring(std::lround(done - shown)) + L" ms, " + std::to_wstring(Trace::PrivateMb()) + L" MB" +
                   (saved ? L"" : L" - NOT SAVED") + L"\r\n";

            window.Hide();
            Pump(400);
            log += L"hidden: " + std::to_wstring(Trace::PrivateMb()) + L" MB\r\n";
        }

        auto out = folder + L"\\panel-live.txt";
        auto utf8 = winrt::to_string(log);
        HANDLE file = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
            CloseHandle(file);
        }
        return 0;
    }
}
