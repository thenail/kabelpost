#include "pch.h"
#include "Panel/PanelAccess.h"

#include <UIAutomationCoreApi.h>

#pragma comment(lib, "uiautomationcore.lib")

namespace Kabelpost::Panel::Access
{
    namespace
    {
        using Alive = std::shared_ptr<Accessible*>;

        VARIANT Text(std::wstring const& s)
        {
            VARIANT v{};
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(s.c_str());
            return v;
        }

        VARIANT Number(int value)
        {
            VARIANT v{};
            v.vt = VT_I4;
            v.lVal = value;
            return v;
        }

        VARIANT Flag(bool value)
        {
            VARIANT v{};
            v.vt = VT_BOOL;
            v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
            return v;
        }

        UiaRect RectOf(RECT r)
        {
            return { static_cast<double>(r.left), static_cast<double>(r.top), static_cast<double>(r.right - r.left),
                     static_cast<double>(r.bottom - r.top) };
        }

        winrt::com_ptr<IRawElementProviderFragment> MakeItem(Alive const& alive, Target const& target,
                                                             IRawElementProviderFragmentRoot* root);

        /// A message's row, or one of the footer's buttons: a button, as
        /// the WinUI panel's were.
        class Item : public winrt::implements<Item, IRawElementProviderSimple, IRawElementProviderFragment, IInvokeProvider>
        {
        public:
            Item(Alive alive, Target::Kind kind, int64_t id, IRawElementProviderFragmentRoot* root)
                : m_alive(std::move(alive)), m_kind(kind), m_id(id)
            {
                m_root.copy_from(root);
            }

            // IRawElementProviderSimple

            IFACEMETHODIMP get_ProviderOptions(ProviderOptions* options) override
            {
                if (!options) return E_INVALIDARG;
                *options = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
                return S_OK;
            }

            IFACEMETHODIMP GetPatternProvider(PATTERNID pattern, IUnknown** provider) override
            {
                if (!provider) return E_INVALIDARG;
                *provider = nullptr;
                if (pattern == UIA_InvokePatternId)
                {
                    *provider = static_cast<IInvokeProvider*>(this);
                    (*provider)->AddRef();
                }
                return S_OK;
            }

            IFACEMETHODIMP GetPropertyValue(PROPERTYID property, VARIANT* value) override
            {
                if (!value) return E_INVALIDARG;
                VariantInit(value);
                auto target = Current();
                if (!target) return UIA_E_ELEMENTNOTAVAILABLE;
                auto window = *m_alive;
                switch (property)
                {
                case UIA_ControlTypePropertyId: *value = Number(UIA_ButtonControlTypeId); break;
                case UIA_NamePropertyId: *value = Text(window->NameOf(*target)); break;
                case UIA_AutomationIdPropertyId:
                    *value = Text(m_kind == Target::Kind::Row    ? L"Message" + std::to_wstring(m_id)
                                  : m_kind == Target::Kind::Open ? L"OpenButton"
                                                                 : L"SettingsButton");
                    break;
                case UIA_IsKeyboardFocusablePropertyId: *value = Flag(true); break;
                case UIA_HasKeyboardFocusPropertyId: *value = Flag(window->Focused() == *target); break;
                case UIA_IsEnabledPropertyId: *value = Flag(true); break;
                case UIA_IsOffscreenPropertyId: *value = Flag(!window->InView(*target)); break;
                case UIA_IsControlElementPropertyId:
                case UIA_IsContentElementPropertyId: *value = Flag(true); break;
                case UIA_IsInvokePatternAvailablePropertyId: *value = Flag(true); break;
                default: break;
                }
                return S_OK;
            }

            IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** provider) override
            {
                if (!provider) return E_INVALIDARG;
                *provider = nullptr;
                return S_OK;
            }

            // IRawElementProviderFragment

            IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** next) override
            {
                if (!next) return E_INVALIDARG;
                *next = nullptr;
                auto target = Current();
                if (!target) return UIA_E_ELEMENTNOTAVAILABLE;
                if (direction == NavigateDirection_Parent)
                {
                    m_root.as<IRawElementProviderFragment>().copy_to(next);
                    return S_OK;
                }
                if (direction != NavigateDirection_NextSibling && direction != NavigateDirection_PreviousSibling) return S_OK;
                auto items = (*m_alive)->Items();
                auto at = std::find(items.begin(), items.end(), *target);
                if (at == items.end()) return S_OK;
                if (direction == NavigateDirection_NextSibling && at + 1 != items.end())
                    *next = MakeItem(m_alive, *(at + 1), m_root.get()).detach();
                else if (direction == NavigateDirection_PreviousSibling && at != items.begin())
                    *next = MakeItem(m_alive, *(at - 1), m_root.get()).detach();
                return S_OK;
            }

            IFACEMETHODIMP GetRuntimeId(SAFEARRAY** id) override
            {
                if (!id) return E_INVALIDARG;
                int parts[] = { UiaAppendRuntimeId, static_cast<int>(m_kind), static_cast<int>(m_id & 0xFFFFFFFF),
                                static_cast<int>(m_id >> 32) };
                *id = SafeArrayCreateVector(VT_I4, 0, ARRAYSIZE(parts));
                if (!*id) return E_OUTOFMEMORY;
                for (LONG i = 0; i < static_cast<LONG>(ARRAYSIZE(parts)); ++i) SafeArrayPutElement(*id, &i, &parts[i]);
                return S_OK;
            }

            IFACEMETHODIMP get_BoundingRectangle(UiaRect* rect) override
            {
                if (!rect) return E_INVALIDARG;
                *rect = {};
                auto target = Current();
                if (!target) return UIA_E_ELEMENTNOTAVAILABLE;
                *rect = RectOf((*m_alive)->ScreenRectOf(*target));
                return S_OK;
            }

            IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** roots) override
            {
                if (!roots) return E_INVALIDARG;
                *roots = nullptr;
                return S_OK;
            }

            IFACEMETHODIMP SetFocus() override
            {
                auto target = Current();
                if (!target) return UIA_E_ELEMENTNOTAVAILABLE;
                (*m_alive)->FocusOn(*target);
                return S_OK;
            }

            IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** root) override
            {
                if (!root) return E_INVALIDARG;
                m_root.copy_to(root);
                return S_OK;
            }

            // IInvokeProvider

            IFACEMETHODIMP Invoke() override
            {
                auto target = Current();
                if (!target) return UIA_E_ELEMENTNOTAVAILABLE;
                // Not from inside the client's call: what it opens takes the
                // foreground, and the panel goes.
                PostMessageW((*m_alive)->Hwnd(), WM_APP + 9, static_cast<WPARAM>(m_kind), static_cast<LPARAM>(m_id));
                return S_OK;
            }

        private:
            std::optional<Target> Current() const
            {
                if (!m_alive || !*m_alive) return std::nullopt;
                return (*m_alive)->FindById(m_kind, m_id);
            }

            Alive m_alive;
            Target::Kind m_kind;
            int64_t m_id;
            winrt::com_ptr<IRawElementProviderFragmentRoot> m_root;
        };

        winrt::com_ptr<IRawElementProviderFragment> MakeItem(Alive const& alive, Target const& target,
                                                             IRawElementProviderFragmentRoot* root)
        {
            return winrt::make<Item>(alive, target.What, (*alive)->IdOf(target), root).as<IRawElementProviderFragment>();
        }

        /// The window itself: its name is the panel's title, and its
        /// children its parts.
        class Root
            : public winrt::implements<Root, IRawElementProviderSimple, IRawElementProviderFragment, IRawElementProviderFragmentRoot>
        {
        public:
            explicit Root(Alive alive) : m_alive(std::move(alive)) {}

            IFACEMETHODIMP get_ProviderOptions(ProviderOptions* options) override
            {
                if (!options) return E_INVALIDARG;
                *options = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
                return S_OK;
            }

            IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown** provider) override
            {
                if (!provider) return E_INVALIDARG;
                *provider = nullptr;
                return S_OK;
            }

            IFACEMETHODIMP GetPropertyValue(PROPERTYID property, VARIANT* value) override
            {
                if (!value) return E_INVALIDARG;
                VariantInit(value);
                if (!*m_alive) return UIA_E_ELEMENTNOTAVAILABLE;
                if (property == UIA_NamePropertyId) *value = Text((*m_alive)->Title());
                else if (property == UIA_HelpTextPropertyId)
                {
                    auto status = (*m_alive)->Status();
                    if (!status.empty()) *value = Text(status);
                }
                return S_OK;
            }

            IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** provider) override
            {
                if (!provider) return E_INVALIDARG;
                *provider = nullptr;
                if (!*m_alive) return UIA_E_ELEMENTNOTAVAILABLE;
                return UiaHostProviderFromHwnd((*m_alive)->Hwnd(), provider);
            }

            IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** next) override
            {
                if (!next) return E_INVALIDARG;
                *next = nullptr;
                if (!*m_alive) return UIA_E_ELEMENTNOTAVAILABLE;
                if (direction != NavigateDirection_FirstChild && direction != NavigateDirection_LastChild) return S_OK;
                auto items = (*m_alive)->Items();
                if (items.empty()) return S_OK;
                *next = MakeItem(m_alive, direction == NavigateDirection_FirstChild ? items.front() : items.back(), this).detach();
                return S_OK;
            }

            IFACEMETHODIMP GetRuntimeId(SAFEARRAY** id) override
            {
                if (!id) return E_INVALIDARG;
                *id = nullptr; // the window's, from its host provider
                return S_OK;
            }

            IFACEMETHODIMP get_BoundingRectangle(UiaRect* rect) override
            {
                if (!rect) return E_INVALIDARG;
                *rect = {}; // likewise
                return S_OK;
            }

            IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** roots) override
            {
                if (!roots) return E_INVALIDARG;
                *roots = nullptr;
                return S_OK;
            }

            IFACEMETHODIMP SetFocus() override { return S_OK; }

            IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** root) override
            {
                if (!root) return E_INVALIDARG;
                *root = this;
                AddRef();
                return S_OK;
            }

            IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** element) override
            {
                if (!element) return E_INVALIDARG;
                *element = nullptr;
                if (!*m_alive) return UIA_E_ELEMENTNOTAVAILABLE;
                auto target = (*m_alive)->TargetAt({ static_cast<LONG>(x), static_cast<LONG>(y) });
                if (target) *element = MakeItem(m_alive, target, this).detach();
                return S_OK;
            }

            IFACEMETHODIMP GetFocus(IRawElementProviderFragment** element) override
            {
                if (!element) return E_INVALIDARG;
                *element = nullptr;
                if (!*m_alive) return UIA_E_ELEMENTNOTAVAILABLE;
                auto target = (*m_alive)->Focused();
                if (target) *element = MakeItem(m_alive, target, this).detach();
                return S_OK;
            }

            Alive const& Window() const { return m_alive; }

        private:
            Alive m_alive;
        };
    }

    winrt::com_ptr<IRawElementProviderSimple> MakeRoot(std::shared_ptr<Accessible*> alive)
    {
        return winrt::make<Root>(std::move(alive)).as<IRawElementProviderSimple>();
    }

    void RaiseFocus(IRawElementProviderSimple* root, Target const& target)
    {
        if (!root || !target || !UiaClientsAreListening()) return;
        auto self = static_cast<Root*>(root); // ours: made by MakeRoot
        if (!*self->Window()) return;
        auto item = MakeItem(self->Window(), target, self);
        UiaRaiseAutomationEvent(item.as<IRawElementProviderSimple>().get(), UIA_AutomationFocusChangedEventId);
    }

    void RaiseChildrenChanged(IRawElementProviderSimple* root)
    {
        if (!root || !UiaClientsAreListening()) return;
        UiaRaiseStructureChangedEvent(root, StructureChangeType_ChildrenInvalidated, nullptr, 0);
    }
}
