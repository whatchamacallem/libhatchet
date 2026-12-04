// hxvector and hxarray used the ordinary way from checked code.
#include <hx/hxarray.hpp>
#include <hx/hxvector.hpp>

static int sum(const hxvector<int> &v) {
  int s = 0;
  for (int x : v)
    s += x;
  return s;
}

static void bump(hxvector<int> &v) {
  for (int &x : v)
    x += 1;
}

static int sum_indexed(const hxvector<int> &v) {
  int s = 0;
  for (hxsize_t i = 0; i < v.size(); ++i)
    s += v[i];
  return s;
}

int run() {
  hxvector<int> v;
  v.reserve(8);
  v.push_back(3);
  v.push_back(1);
  v.push_back(2);
  v[0] = 5;
  bump(v);
  v.sort();
  int s = sum(v) + sum_indexed(v) + static_cast<int>(v.size());
  v.pop_back();
  v.erase(hxsize_t{0});
  if (!v.empty())
    s += v.back() + v.front();

  hxvector<int, 4> fixed;
  fixed.push_back(7);
  s += fixed[0];

  hxarray<int, 3> a;
  for (int &x : a)
    x = 1;
  a[2] = 4;
  for (int x : a)
    s += x;
  return s;
}
