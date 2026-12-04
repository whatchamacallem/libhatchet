// MUST BE REFUSED: an iterator used after its vector's scope ended.
#include <hx/hxvector.hpp>

int f() {
  hxvector<int>::const_iterator it;
  {
    hxvector<int> v;
    v.reserve(1);
    v.push_back(1);
    const hxvector<int> &cv = v;
    it = cv.begin();
  }
  return *it;
}
