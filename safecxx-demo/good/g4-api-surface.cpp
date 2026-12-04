// The rest of the everyday hxvector/hxarray API, from checked code.
#include <hx/hxarray.hpp>
#include <hx/hxvector.hpp>

static bool same(const hxvector<int> &a, const hxvector<int> &b) {
  return a == b && !(a < b);
}

int run() {
  hxvector<int> v{4, 2, 9};
  hxvector<int> w(hxsize_t{3}, 7);
  hxvector<int, 8> fixed;
  fixed.resize(2);
  int s = int(fixed.size());

  v.reserve(8); // no-op: already sized by the initializer list
  v.insert(hxsize_t{1}, 5);
  v.erase_unordered(hxsize_t{0});
  v.resize(6, 1);
  s += v.any_of([](int x) { return x == 9; }) ? 1 : 0;
  s += int(v.erase_if_unordered([](int x) { return x == 1; }));
  v.insertion_sort();
  hxvector<int>::const_iterator hit = static_cast<const hxvector<int> &>(v).search(9);
  s += *hit;
  hxvector<int>::iterator it = v.find(5);
  *it = 50;
  s += same(v, w) ? 100 : 0;
  s += int(v.hash() & 1u);
  w.clear();
  s += w.empty() ? 1 : 0;

  hxarray<int, 4> a(3);
  a.sort();
  s += a.find(3) != static_cast<const hxarray<int, 4> &>(a).end() ? 1 : 0;
  hxarray<int> dyn;
  dyn.reserve(2);
  dyn[1] = 6;
  s += dyn[1] + int(dyn.size());
  return s;
}
