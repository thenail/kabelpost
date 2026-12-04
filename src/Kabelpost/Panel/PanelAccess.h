#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <UIAutomation.h>

#include "Panel/PanelView.h"

/// The panel to a screen reader (UI Automation): the window, and in it a
/// button for each message and the footer's two - as the WinUI panel's
/// controls were. Drawn with Direct2D, the panel has no controls for UIA to
/// find by itself, so it says what is there.
namespace Kabelpost::Panel
{
    /// What the providers ask the window. All on the window's own thread:
    /// UIA calls a provider it was given through WM_GETOBJECT there.
    struct Accessible
    {
        virtual ~Accessible() = default;
        virtual HWND Hwnd() const = 0;
        /// Its parts, in order: the rows, then the footer's buttons.
        virtual std::vector<Target> Items() const = 0;
        virtual std::wstring NameOf(Target const& target) const = 0;
        virtual std::wstring Title() const = 0;
        virtual std::wstring Status() const = 0;
        virtual RECT ScreenRectOf(Target const& target) const = 0;
        virtual bool InView(Target const& target) const = 0;
        virtual Target Focused() const = 0;
        /// A row's message, for an identity that outlives the rows' order.
        virtual int64_t IdOf(Target const& target) const = 0;
        virtual std::optional<Target> FindById(Target::Kind kind, int64_t id) const = 0;
        virtual Target TargetAt(POINT screen) const = 0;
        virtual void Invoke(Target const& target) = 0;
        virtual void FocusOn(Target const& target) = 0;
    };

    namespace Access
    {
        /// The window's root provider. alive is cleared when the window
        /// goes: providers a client still holds then answer that the
        /// element is gone.
        winrt::com_ptr<IRawElementProviderSimple> MakeRoot(std::shared_ptr<Accessible*> alive);

        /// The keyboard has moved to target: told to whoever is listening.
        void RaiseFocus(IRawElementProviderSimple* root, Target const& target);

        /// The rows have changed.
        void RaiseChildrenChanged(IRawElementProviderSimple* root);
    }
}
