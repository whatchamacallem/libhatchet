// False positive: every non-const method of a [[gsl::Owner]] class of our own
// invalidates, including operator[]; std::vector's operator[] does not.
#include <hx/hxvector.hpp>

int two(hxvector<int> &v) {
  int &a = v[0];
  int &b = v[1];
  a += b;
  return a;
}
