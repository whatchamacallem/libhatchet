// MUST BE REFUSED: an iterator kept across a call that changes the vector.
#include <hx/hxvector.hpp>

int f(hxvector<int> &v) {
  hxvector<int>::iterator it = v.begin();
  v.push_back(3);
  return *it;
}
