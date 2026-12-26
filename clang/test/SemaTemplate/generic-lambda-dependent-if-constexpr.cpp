// RUN: %clang_cc1 -std=c++17 -verify %s
// expected-no-diagnostics

template<class C, class T> struct HasFoo {
  static constexpr bool value = false;
};

template<class C> void probe(C &c) {
  auto check = [&](auto value) {
    if constexpr (HasFoo<C, decltype(value)>::value)
      c.foo(value);
  };
}
template void probe(int &);
