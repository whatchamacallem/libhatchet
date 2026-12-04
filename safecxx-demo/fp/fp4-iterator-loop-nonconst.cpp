// False positive: the classic iterator loop over a non-const container. The
// non-const end() call invalidates 'it'. Accepted for std::vector.
#include <hx/hxvector.hpp>

void bump(hxvector<int> &v) {
  for (hxvector<int>::iterator it = v.begin(); it != v.end(); ++it)
    *it += 1;
}
