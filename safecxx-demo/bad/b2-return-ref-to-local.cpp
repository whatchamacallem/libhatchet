// MUST BE REFUSED: returning a reference into a local container.
#include <hx/hxvector.hpp>

int &f() {
  hxvector<int> v;
  v.reserve(1);
  v.push_back(1);
  return v[0];
}
