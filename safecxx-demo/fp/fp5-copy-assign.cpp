// Rule conflict: the owner rule asks for a hand-written copy assignment
// (marked __unsafe) when the class has its own destructor, but Safe C++
// refuses every hand-written copy or move assignment.
#include <hx/hxvector.hpp>

void copy(hxvector<int> &dst, const hxvector<int> &src) { dst = src; }
