// Iterators and lookups on a container borrowed const.
#include <hx/hxvector.hpp>

static int find_or_zero(const hxvector<int> &v, int key) {
  hxvector<int>::const_iterator it = v.find(key);
  if (it != v.end())
    return *it;
  return 0;
}

static int sum_by_iterator(const hxvector<int> &v) {
  int s = 0;
  for (hxvector<int>::const_iterator it = v.begin(); it != v.end(); ++it)
    s += *it;
  return s;
}

static int last_two(const hxvector<int> &v) {
  hxvector<int>::const_iterator e = v.end();
  return e[-1] + *(e - 2) + int(e - v.begin());
}

int run() {
  hxvector<int> v;
  v.reserve(8);
  for (int i = 0; i < 5; ++i)
    v.push_back(10 - i);
  v.sort();
  int s = find_or_zero(v, 7) + sum_by_iterator(v) + last_two(v);
  s += v.all_of([](int x) { return x > 0; }) ? 1 : 0;
  v.for_each([](int &x) { x *= 2; });
  return s;
}
