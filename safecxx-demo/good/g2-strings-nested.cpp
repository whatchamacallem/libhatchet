// Containers of std::string and containers of containers.
#include <hx/hxarray.hpp>
#include <hx/hxvector.hpp>
#include <string>

static hxsize_t total_length(const hxvector<std::string> &names) {
  hxsize_t n = 0;
  for (const std::string &s : names)
    n += s.size();
  return n;
}

// Elements that are owners themselves are changed by index; see
// fp/fp1-range-for-mutate-owner-elements.cpp for the range-for form.
static void shout(hxvector<std::string> &names) {
  for (hxsize_t i = 0; i < names.size(); ++i)
    names[i] += "!";
}

int run() {
  hxvector<std::string> names;
  names.reserve(4);
  names.push_back(std::string("ada"));
  names.push_back("grace");
  names.emplace_back(3, 'x');
  shout(names);
  names[0] = "barbara";
  hxsize_t n = total_length(names);

  hxvector<hxvector<int>> grid;
  grid.reserve(3);
  for (int r = 0; r < 3; ++r) {
    grid.emplace_back();
    grid[hxsize_t(r)].reserve(4);
    for (int c = 0; c < 3; ++c)
      grid[hxsize_t(r)].push_back(r * 3 + c);
  }
  int s = 0;
  for (const hxvector<int> &row : grid)
    for (int x : row)
      s += x;
  for (hxsize_t r = 0; r < grid.size(); ++r)
    grid[r].push_back(0);

  hxarray<std::string, 2> pair;
  pair[0] = "left";
  pair[1] = names[1];
  return s + int(n) + int(pair[0].size());
}
