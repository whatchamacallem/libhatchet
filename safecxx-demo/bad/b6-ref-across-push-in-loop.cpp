// MUST BE REFUSED: push_back into the vector being iterated.
#include <hx/hxvector.hpp>

void f(hxvector<int> &v) {
  for (int x : v)
    v.push_back(x);
}
