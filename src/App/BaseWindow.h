#ifndef ML_BASEWINDOW_H
#define ML_BASEWINDOW_H

#include <Model/Files.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/Marco/Roles/MMenu.h>
#include <CZ/Marco/Roles/MToplevel.h>

namespace ML
{

/// What Mail's windows share: the shortcuts keep coming after a click out of a field.
class BaseWindow : public CZ::MToplevel
{
public:
    // Mail's, not the window's
    using Role = ML::Role;
    using Change = ML::Change;

    BaseWindow() noexcept
    {
        setKeyboardFocusable(true);
        setKeepsKeyboardFocus(true);
    }
};

}

#endif // ML_BASEWINDOW_H
