// -*- C++ -*-
//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef _LIBCPP___NUMERIC_REDUCE_H
#define _LIBCPP___NUMERIC_REDUCE_H

#include <__config>
#include <__functional/operations.h>
#include <__iterator/iterator_traits.h>
#include <__memory/pointer_traits.h>
#include <__type_traits/is_constant_evaluated.h>
#include <__type_traits/is_floating_point.h>
#include <__type_traits/is_same.h>
#include <__utility/move.h>

#if !defined(_LIBCPP_HAS_NO_PRAGMA_SYSTEM_HEADER)
#  pragma GCC system_header
#endif

_LIBCPP_PUSH_MACROS
#include <__undef_macros>

#if _LIBCPP_STD_VER >= 17

_LIBCPP_BEGIN_NAMESPACE_STD

template <class _InputIterator, class _Tp, class _BinaryOp>
[[nodiscard]]
_LIBCPP_CONSTEXPR_SINCE_CXX20 _Tp reduce(_InputIterator __first, _InputIterator __last, _Tp __init, _BinaryOp __b) {
#  ifndef __OPTIMIZE_SIZE__
#    if __has_builtin(__builtin_reduce_assoc_fadd)
  if constexpr (__libcpp_is_contiguous_iterator<_InputIterator>::value && is_same_v<_Tp, float> &&
                is_same_v<_BinaryOp, plus<float>> &&
                is_same_v<typename iterator_traits<_InputIterator>::value_type, float> &&
                (is_same_v<typename iterator_traits<_InputIterator>::reference, float&> ||
                 is_same_v<typename iterator_traits<_InputIterator>::reference, const float&>)) {
    if (!std::__libcpp_is_constant_evaluated() && __last - __first == 16) {
      using _Float16Vec = float __attribute__((vector_size(64)));
      _Float16Vec __v;
      __builtin_memcpy(&__v, std::__to_address(__first), sizeof(__v));
      return __builtin_reduce_assoc_fadd(__v, __init);
    }
  }
#    endif
  if constexpr (__has_random_access_iterator_category<_InputIterator>::value && is_floating_point_v<_Tp>) {
    // Unroll the loop using a 4-way tree reduction.
    // This is often more efficient than processing element by element.
    // However, apply it very conservatively: only for floating-point types.
    for (; __last - __first >= 4; __first += 4)
      __init = __b(std::move(__init), __b(__b(__first[0], __first[1]), __b(__first[2], __first[3])));
  }
#  endif
  for (; __first != __last; ++__first)
    __init = __b(std::move(__init), *__first);
  return __init;
}

template <class _InputIterator, class _Tp>
[[nodiscard]] _LIBCPP_CONSTEXPR_SINCE_CXX20 _Tp reduce(_InputIterator __first, _InputIterator __last, _Tp __init) {
  return std::reduce(__first, __last, __init, std::plus<>());
}

template <class _InputIterator>
[[nodiscard]] _LIBCPP_CONSTEXPR_SINCE_CXX20 typename iterator_traits<_InputIterator>::value_type
reduce(_InputIterator __first, _InputIterator __last) {
  return std::reduce(__first, __last, typename iterator_traits<_InputIterator>::value_type{});
}

_LIBCPP_END_NAMESPACE_STD

#endif // _LIBCPP_STD_VER >= 17

_LIBCPP_POP_MACROS

#endif // _LIBCPP___NUMERIC_REDUCE_H
