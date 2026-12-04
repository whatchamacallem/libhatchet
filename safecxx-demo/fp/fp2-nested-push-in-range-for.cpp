// False positive: growing an inner container while iterating the outer one.
// Accepted for std::vector<std::vector<int>>.
#include <hx/hxvector.hpp>

void grow(hxvector<hxvector<int>> &grid) {
  for (hxvector<int> &row : grid)
    row.push_back(0);
}
