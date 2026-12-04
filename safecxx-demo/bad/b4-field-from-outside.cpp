// MUST BE REFUSED: reaching the vector's end pointer from outside the class.
// Its fields are private; explicit instantiation ignores access, which is
// the standard way around that, so the member pointer is what is refused.
#include <hx/hxvector.hpp>

template <auto M> struct rob {
  friend auto end_field() { return M; }
};
template struct rob<&hxvector<int>::m_end_>;
auto end_field();

void f(hxvector<int> &v) {
  int *hxvector<int>::*p = end_field();
  v.*p = nullptr;
}
