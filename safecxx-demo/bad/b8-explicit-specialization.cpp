// MUST BE REFUSED: an explicit specialization of a member is not the class's
// own code but would reach its storage.
#include <hx/hxvector.hpp>

template <> void hxvector<int>::clear() noexcept { m_end_ = this->data(); }

void f(hxvector<int> &v) { v.clear(); }
