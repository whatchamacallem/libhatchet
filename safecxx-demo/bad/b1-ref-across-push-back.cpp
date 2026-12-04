// MUST BE REFUSED: a reference into the vector kept across push_back, which
// may move the elements.
#include <hx/hxvector.hpp>

int f() {
  hxvector<int> v;
  v.reserve(4);
  v.push_back(1);
  int &first = v[0];
  v.push_back(2);
  return first;
}
