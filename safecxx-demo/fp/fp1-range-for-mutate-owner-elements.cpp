// False positive: changing an element that is itself an owner through a
// range-for over a class-iterator container. Same code with std::vector, or
// with raw pointer begin()/end(), is accepted.
#include <hx/hxvector.hpp>
#include <string>

void shout(hxvector<std::string> &names) {
  for (std::string &s : names)
    s += "!";
}
