// Rule conflict: a member named swap is refused even when it is __unsafe.
#include <hx/hxvector.hpp>

void exchange(hxvector<int> &a, hxvector<int> &b) { a.swap(b); }
