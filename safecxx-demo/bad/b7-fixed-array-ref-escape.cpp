// MUST BE REFUSED: a reference into a local hxarray returned to the caller.
#include <hx/hxarray.hpp>

const int &f() {
  hxarray<int, 3> a(7);
  return a[1];
}
