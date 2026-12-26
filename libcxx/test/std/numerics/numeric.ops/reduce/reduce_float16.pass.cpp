// UNSUPPORTED: c++03, c++11, c++14

#include <cassert>
#include <functional>
#include <list>
#include <numeric>

#if __cplusplus >= 202002L
constexpr
#endif
bool test() {
  const float values[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  return std::reduce(values, values + 16, 1.f, std::plus<float>()) == 137.f &&
         std::reduce(values, values + 15, 1.f, std::plus<float>()) == 121.f;
}

int main(int, char**) {
#if __cplusplus >= 202002L
  static_assert(test());
#endif
  assert(test());
  std::list<float> values(16, 2.f);
  assert(std::reduce(values.begin(), values.end(), 1.f, std::plus<float>()) == 33.f);
  return 0;
}
