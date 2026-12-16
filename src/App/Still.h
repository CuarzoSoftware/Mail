#ifndef ML_STILL_H
#define ML_STILL_H

#include <CZ/AK/Nodes/AKScroll.h>

namespace ML
{

/// A scroll (or a list) the arrow keys don't move by themselves: they select messages and move the caret.
template <class T = CZ::AKScroll>
class Still : public T
{
public:
    using T::T;

protected:
    bool eventFilter(const CZ::CZEvent &event, CZ::CZObject &target) noexcept override { return CZ::AKContainer::eventFilter(event, target); }
};

}

#endif // ML_STILL_H
