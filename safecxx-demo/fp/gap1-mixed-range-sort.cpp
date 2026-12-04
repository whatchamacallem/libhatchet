// Gap, not refused at compile time: hxsort is an __unsafe library algorithm,
// so ends from two different vectors are accepted. The iterators' bounds
// check traps on the first dereference outside 'a'.
#include <hx/hxsort.hpp>
#include <hx/hxvector.hpp>

void f(hxvector<int> &a, hxvector<int> &b) {
  hxsort(a.begin(), b.end());
}
