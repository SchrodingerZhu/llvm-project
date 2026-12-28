//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// A vector interface for algorithms that do not depend on the vector length.
/// ScalableSIMD<T> selects the scalable vectors of the target (SVE or RVV) when
/// it has them, and the longest cpp::simd<T> otherwise.
///
/// The size of a scalable vector is not a compile-time constant, and such a
/// vector cannot be a class member or an array element. Thus the operations are
/// functions on the vector types. Their first argument is a ScalableSIMD<T>
/// value, which has no state and only selects the overload.
///
/// T is one of uint8_t, uint16_t, uint32_t and uint64_t. These rules are the
/// same for all targets:
///
/// - Pointers have the alignment of T. For `load`, they have the alignment of a
///   full vector.
/// - `lanes` is a power of two.
/// - `load_n` and `store_n` access min(n, lanes) lanes. `load_n` sets the other
///   lanes to zero.
/// - `load_first_fault` reads one lane or more, and stops before a lane that
///   faults. `count` gets the number of lanes, which can also be small when no
///   lane faults. The other lanes have no specified value.
/// - `find_known_first_true`, `find_known_first_eq` and `find_known_first_ne`
///   have a result only when a lane matches. The index for a Vec2 is in its
///   2 * lanes lanes.
///
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIBC_SRC___SUPPORT_CPP_SCALABLE_SIMD_H
#define LLVM_LIBC_SRC___SUPPORT_CPP_SCALABLE_SIMD_H

#include "hdr/limits_macros.h"
#include "hdr/stdint_proxy.h"
#include "hdr/types/size_t.h"
#include "src/__support/CPP/algorithm.h"
#include "src/__support/CPP/simd.h"
#include "src/__support/CPP/type_traits.h"
#include "src/__support/macros/attributes.h"
#include "src/__support/macros/config.h"
#include "src/__support/macros/properties/cpu_features.h"

#if defined(LIBC_TARGET_CPU_HAS_SVE)
#include <arm_sve.h>
#elif defined(LIBC_TARGET_CPU_HAS_RISCV_V)
#include <riscv_vector.h>
#endif // LIBC_TARGET_CPU_HAS_RISCV_V

namespace LIBC_NAMESPACE_DECL {
// The operations have the names of cpp::simd operations but other arguments, so
// they are in their own namespace. A call finds them through its first
// argument.
namespace cpp::scalable {

/// Selects the vectors of the target for the lane type T.
///
///   IS_SCALABLE                The vector length is known only at run time.
///   HAS_PARTIAL_LOAD_SUPPORT   load_n is one masked or length-limited load.
///   HAS_FIRST_FAULT_SUPPORT    load_first_fault is available.
///   MIN_LANES, MAX_LANES       Limits of `lanes`.
///   MIN_BYTES, MAX_BYTES       Limits of the vector size.
///
/// The two limits are equal when IS_SCALABLE is false, or when a compiler
/// option sets the length of the scalable vectors.
template <typename T> struct ScalableSIMD;

template <typename D> using Lane = typename D::value_type;
template <typename D> using Vec = typename D::type;
/// Two consecutive vectors.
template <typename D> using Vec2 = typename D::pair_type;
/// One boolean for each lane.
template <typename D> using Mask = typename D::mask_type;

namespace internal {

template <typename D> struct is_scalable_simd : cpp::false_type {};
template <typename T>
struct is_scalable_simd<ScalableSIMD<T>> : cpp::true_type {};

template <typename D>
using enable_if_scalable_simd_t =
    cpp::enable_if_t<is_scalable_simd<D>::value, bool>;

} // namespace internal

#if defined(LIBC_TARGET_CPU_HAS_SVE)

namespace internal {

#if defined(__ARM_FEATURE_SVE_BITS) && __ARM_FEATURE_SVE_BITS > 0
LIBC_INLINE_VAR constexpr size_t MIN_VECTOR_BITS = __ARM_FEATURE_SVE_BITS;
LIBC_INLINE_VAR constexpr size_t MAX_VECTOR_BITS = __ARM_FEATURE_SVE_BITS;
#else
LIBC_INLINE_VAR constexpr size_t MIN_VECTOR_BITS = 128;
LIBC_INLINE_VAR constexpr size_t MAX_VECTOR_BITS = 2048;
#endif

} // namespace internal

template <typename T> struct ScalableSIMD {
  using value_type = T;
  using type = decltype(svld1(svptrue_b8(), static_cast<const T *>(nullptr)));
  using pair_type =
      decltype(svld2(svptrue_b8(), static_cast<const T *>(nullptr)));
  using mask_type = svbool_t;
  static constexpr bool IS_SCALABLE = true;
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = true;
  static constexpr bool HAS_FIRST_FAULT_SUPPORT = true;
  static constexpr size_t MIN_BYTES = internal::MIN_VECTOR_BITS / CHAR_BIT;
  static constexpr size_t MAX_BYTES = internal::MAX_VECTOR_BITS / CHAR_BIT;
  static constexpr size_t MIN_LANES = MIN_BYTES / sizeof(T);
  static constexpr size_t MAX_LANES = MAX_BYTES / sizeof(T);
};

namespace internal {

// A predicate has one bit for each byte. Only the lowest bit of a lane is set
// in the predicates of this file.
template <typename T> LIBC_INLINE svbool_t all_lanes() {
  if constexpr (sizeof(T) == 1)
    return svptrue_b8();
  else if constexpr (sizeof(T) == 2)
    return svptrue_b16();
  else if constexpr (sizeof(T) == 4)
    return svptrue_b32();
  else
    return svptrue_b64();
}

template <typename T> LIBC_INLINE size_t count_lanes(svbool_t m) {
  if constexpr (sizeof(T) == 1)
    return svcntp_b8(all_lanes<T>(), m);
  else if constexpr (sizeof(T) == 2)
    return svcntp_b16(all_lanes<T>(), m);
  else if constexpr (sizeof(T) == 4)
    return svcntp_b32(all_lanes<T>(), m);
  else
    return svcntp_b64(all_lanes<T>(), m);
}

} // namespace internal

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t lanes(D) {
  return svcntb() / sizeof(Lane<D>);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> set(D, Lane<D> value) {
  if constexpr (sizeof(Lane<D>) == 1)
    return svdup_u8(value);
  else if constexpr (sizeof(Lane<D>) == 2)
    return svdup_u16(value);
  else if constexpr (sizeof(Lane<D>) == 4)
    return svdup_u32(value);
  else
    return svdup_u64(value);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> first_n(D, size_t n) {
  uint64_t limit = n;
  if constexpr (sizeof(Lane<D>) == 1)
    return svwhilelt_b8(uint64_t(0), limit);
  else if constexpr (sizeof(Lane<D>) == 2)
    return svwhilelt_b16(uint64_t(0), limit);
  else if constexpr (sizeof(Lane<D>) == 4)
    return svwhilelt_b32(uint64_t(0), limit);
  else
    return svwhilelt_b64(uint64_t(0), limit);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load_u(D, const Lane<D> *ptr) {
  return svld1(internal::all_lanes<Lane<D>>(), ptr);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load(D d, const Lane<D> *ptr) {
  return load_u(d, ptr);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> load_n(D d, const Lane<D> *ptr, size_t n) {
  return svld1(first_n(d, n), ptr);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D>
load_first_fault(D, const Lane<D> *ptr, size_t &count) {
  svbool_t all = internal::all_lanes<Lane<D>>();
  svsetffr();
  Vec<D> v = svldff1(all, ptr);
  count = internal::count_lanes<Lane<D>>(svrdffr_z(all));
  return v;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_u(D, Vec<D> v, Lane<D> *ptr) {
  svst1(internal::all_lanes<Lane<D>>(), ptr, v);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_n(D d, Vec<D> v, Lane<D> *ptr, size_t n) {
  svst1(first_n(d, n), ptr, v);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_eq(D, Mask<D> m, Vec<D> a, Vec<D> b) {
  return svcmpeq(m, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_ne(D, Mask<D> m, Vec<D> a, Vec<D> b) {
  return svcmpne(m, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> eq(D d, Vec<D> a, Vec<D> b) {
  return masked_eq(d, internal::all_lanes<Lane<D>>(), a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> ne(D d, Vec<D> a, Vec<D> b) {
  return masked_ne(d, internal::all_lanes<Lane<D>>(), a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> min(D, Vec<D> a, Vec<D> b) {
  return svmin_x(internal::all_lanes<Lane<D>>(), a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> select(D, Mask<D> m, Vec<D> a, Vec<D> b) {
  return svsel(m, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_and(D, Mask<D> a, Mask<D> b) {
  return svand_z(internal::all_lanes<Lane<D>>(), a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_or(D, Mask<D> a, Mask<D> b) {
  return svorr_z(internal::all_lanes<Lane<D>>(), a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_not(D, Mask<D> m) {
  return svnot_z(internal::all_lanes<Lane<D>>(), m);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool all_false(D, Mask<D> m) {
  return !svptest_any(internal::all_lanes<Lane<D>>(), m);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t count_true(D, Mask<D> m) {
  return internal::count_lanes<Lane<D>>(m);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_true(D, Mask<D> m) {
  return internal::count_lanes<Lane<D>>(
      svbrkb_z(internal::all_lanes<Lane<D>>(), m));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec2<D> create2(D, Vec<D> a, Vec<D> b) {
  return svcreate2(a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> lower(D, Vec2<D> v) {
  return svget2(v, 0);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> upper(D, Vec2<D> v) {
  return svget2(v, 1);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec2<D> load2_u(D d, const Lane<D> *ptr) {
  return create2(d, load_u(d, ptr), load_u(d, ptr + lanes(d)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_eq(D d, Vec2<D> a, Lane<D> value) {
  // The minimum has a zero lane when one of the two vectors has one.
  if (__builtin_constant_p(value) && value == 0)
    return !all_false(d,
                      eq(d, min(d, lower(d, a), upper(d, a)), set(d, value)));
  return !all_false(d, mask_or(d, eq(d, lower(d, a), set(d, value)),
                               eq(d, upper(d, a), set(d, value))));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_ne(D d, Vec2<D> a, Vec2<D> b) {
  return !all_false(d, mask_or(d, ne(d, lower(d, a), lower(d, b)),
                               ne(d, upper(d, a), upper(d, b))));
}

#elif defined(LIBC_TARGET_CPU_HAS_RISCV_V)

namespace internal {

#if defined(__riscv_v_fixed_vlen)
LIBC_INLINE_VAR constexpr size_t MIN_VECTOR_BITS = __riscv_v_fixed_vlen;
LIBC_INLINE_VAR constexpr size_t MAX_VECTOR_BITS = __riscv_v_fixed_vlen;
#else
LIBC_INLINE_VAR constexpr size_t MIN_VECTOR_BITS = __riscv_v_min_vlen;
LIBC_INLINE_VAR constexpr size_t MAX_VECTOR_BITS = 65536;
#endif

// The intrinsics that have the element type in their name. The others are
// overloaded. A vector has a register group of one (m1), and a Vec2 has a
// register group of two (m2).
template <typename T> struct RVV;

#define LIBC_RVV_ELEMENT(BITS, MASK_RATIO)                                     \
  template <> struct RVV<uint##BITS##_t> {                                     \
    using T = uint##BITS##_t;                                                  \
    using type = vuint##BITS##m1_t;                                            \
    using pair_type = vuint##BITS##m2_t;                                       \
    using mask_type = vbool##MASK_RATIO##_t;                                   \
    LIBC_INLINE static size_t lanes() {                                        \
      return __riscv_vsetvlmax_e##BITS##m1();                                  \
    }                                                                          \
    LIBC_INLINE static type set(T value, size_t vl) {                          \
      return __riscv_vmv_v_x_u##BITS##m1(value, vl);                           \
    }                                                                          \
    LIBC_INLINE static type set_tu(type tail, T value, size_t vl) {            \
      return __riscv_vmv_v_x_u##BITS##m1_tu(tail, value, vl);                  \
    }                                                                          \
    LIBC_INLINE static type load(const T *ptr, size_t vl) {                    \
      return __riscv_vle##BITS##_v_u##BITS##m1(ptr, vl);                       \
    }                                                                          \
    LIBC_INLINE static type load_tu(type tail, const T *ptr, size_t vl) {      \
      return __riscv_vle##BITS##_v_u##BITS##m1_tu(tail, ptr, vl);              \
    }                                                                          \
    LIBC_INLINE static type load_ff(const T *ptr, size_t *new_vl, size_t vl) { \
      return __riscv_vle##BITS##ff_v_u##BITS##m1(ptr, new_vl, vl);             \
    }                                                                          \
    LIBC_INLINE static pair_type load2(const T *ptr, size_t vl) {              \
      return __riscv_vle##BITS##_v_u##BITS##m2(ptr, vl);                       \
    }                                                                          \
    LIBC_INLINE static void store(T *ptr, type v, size_t vl) {                 \
      __riscv_vse##BITS##_v_u##BITS##m1(ptr, v, vl);                           \
    }                                                                          \
    LIBC_INLINE static pair_type create2(type a, type b) {                     \
      return __riscv_vcreate_v_u##BITS##m1_u##BITS##m2(a, b);                  \
    }                                                                          \
    template <size_t I> LIBC_INLINE static type get2(pair_type v) {            \
      return __riscv_vget_v_u##BITS##m2_u##BITS##m1(v, I);                     \
    }                                                                          \
  }

LIBC_RVV_ELEMENT(8, 8);
LIBC_RVV_ELEMENT(16, 16);
LIBC_RVV_ELEMENT(32, 32);
#if __riscv_v_elen >= 64
LIBC_RVV_ELEMENT(64, 64);
#endif

#undef LIBC_RVV_ELEMENT

} // namespace internal

template <typename T> struct ScalableSIMD {
  using value_type = T;
  using type = typename internal::RVV<T>::type;
  using pair_type = typename internal::RVV<T>::pair_type;
  using mask_type = typename internal::RVV<T>::mask_type;
  static constexpr bool IS_SCALABLE = true;
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = true;
  static constexpr bool HAS_FIRST_FAULT_SUPPORT = true;
  static constexpr size_t MIN_BYTES = internal::MIN_VECTOR_BITS / CHAR_BIT;
  static constexpr size_t MAX_BYTES = internal::MAX_VECTOR_BITS / CHAR_BIT;
  static constexpr size_t MIN_LANES = MIN_BYTES / sizeof(T);
  static constexpr size_t MAX_LANES = MAX_BYTES / sizeof(T);
};

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t lanes(D) {
  return internal::RVV<Lane<D>>::lanes();
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> set(D d, Lane<D> value) {
  return internal::RVV<Lane<D>>::set(value, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load_u(D d, const Lane<D> *ptr) {
  return internal::RVV<Lane<D>>::load(ptr, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load(D d, const Lane<D> *ptr) {
  return load_u(d, ptr);
}

// The hardware can select a length below the maximum when the requested length
// is between one and two vectors. Thus the functions below limit `n` first.
template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> load_n(D d, const Lane<D> *ptr, size_t n) {
  return internal::RVV<Lane<D>>::load_tu(set(d, Lane<D>(0)), ptr,
                                         cpp::min(n, lanes(d)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D>
load_first_fault(D d, const Lane<D> *ptr, size_t &count) {
  return internal::RVV<Lane<D>>::load_ff(ptr, &count, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_u(D d, Vec<D> v, Lane<D> *ptr) {
  internal::RVV<Lane<D>>::store(ptr, v, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_n(D d, Vec<D> v, Lane<D> *ptr, size_t n) {
  internal::RVV<Lane<D>>::store(ptr, v, cpp::min(n, lanes(d)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> eq(D d, Vec<D> a, Vec<D> b) {
  return __riscv_vmseq(a, b, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> ne(D d, Vec<D> a, Vec<D> b) {
  return __riscv_vmsne(a, b, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> min(D d, Vec<D> a, Vec<D> b) {
  return __riscv_vminu(a, b, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> select(D d, Mask<D> m, Vec<D> a, Vec<D> b) {
  return __riscv_vmerge(b, a, m, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_and(D d, Mask<D> a, Mask<D> b) {
  return __riscv_vmand(a, b, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_or(D d, Mask<D> a, Mask<D> b) {
  return __riscv_vmor(a, b, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_not(D d, Mask<D> m) {
  return __riscv_vmnot(m, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_eq(D d, Mask<D> m, Vec<D> a, Vec<D> b) {
  return mask_and(d, m, eq(d, a, b));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_ne(D d, Mask<D> m, Vec<D> a, Vec<D> b) {
  return mask_and(d, m, ne(d, a, b));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> first_n(D d, size_t n) {
  Vec<D> zero = set(d, Lane<D>(0));
  return ne(
      d,
      internal::RVV<Lane<D>>::set_tu(zero, Lane<D>(1), cpp::min(n, lanes(d))),
      zero);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool all_false(D d, Mask<D> m) {
  return __riscv_vfirst(m, lanes(d)) < 0;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t count_true(D d, Mask<D> m) {
  return __riscv_vcpop(m, lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_true(D d, Mask<D> m) {
  return static_cast<size_t>(__riscv_vfirst(m, lanes(d)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec2<D> create2(D, Vec<D> a, Vec<D> b) {
  return internal::RVV<Lane<D>>::create2(a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> lower(D, Vec2<D> v) {
  return internal::RVV<Lane<D>>::template get2<0>(v);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> upper(D, Vec2<D> v) {
  return internal::RVV<Lane<D>>::template get2<1>(v);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec2<D> load2_u(D d, const Lane<D> *ptr) {
  return internal::RVV<Lane<D>>::load2(ptr, 2 * lanes(d));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_eq(D d, Vec2<D> a, Lane<D> value) {
  size_t vl = 2 * lanes(d);
  return __riscv_vfirst(__riscv_vmseq(a, value, vl), vl) >= 0;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_ne(D d, Vec2<D> a, Vec2<D> b) {
  size_t vl = 2 * lanes(d);
  return __riscv_vfirst(__riscv_vmsne(a, b, vl), vl) >= 0;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_eq(D d, Vec2<D> a, Lane<D> value) {
  size_t vl = 2 * lanes(d);
  return static_cast<size_t>(__riscv_vfirst(__riscv_vmseq(a, value, vl), vl));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_ne(D d, Vec2<D> a, Vec2<D> b) {
  size_t vl = 2 * lanes(d);
  return static_cast<size_t>(__riscv_vfirst(__riscv_vmsne(a, b, vl), vl));
}

#elif LIBC_HAS_VECTOR_TYPE

template <typename T> struct ScalableSIMD {
  using value_type = T;
  using type = simd<T>;
  struct pair_type {
    type first;
    type second;
  };
  using mask_type = simd_mask<T>;
  static constexpr size_t MAX_LANES = simd_size_v<type>;
  static constexpr size_t MIN_LANES = MAX_LANES;
  static constexpr size_t MAX_BYTES = MAX_LANES * sizeof(T);
  static constexpr size_t MIN_BYTES = MAX_BYTES;
  static constexpr bool IS_SCALABLE = false;
#if defined(LIBC_TARGET_CPU_HAS_AVX512BW)
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = true;
#elif defined(LIBC_TARGET_CPU_HAS_MVE)
  // MVE does not have a masked load for 64-bit lanes.
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = MAX_LANES > 1 &&
                                                   sizeof(T) <= 4;
#elif defined(LIBC_TARGET_CPU_HAS_AVX2)
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = sizeof(T) >= 4;
#else
  static constexpr bool HAS_PARTIAL_LOAD_SUPPORT = false;
#endif
  static constexpr bool HAS_FIRST_FAULT_SUPPORT = false;
};

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE constexpr size_t lanes(D) {
  return D::MAX_LANES;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> set(D, Lane<D> value) {
  return splat<Lane<D>>(value);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> first_n([[maybe_unused]] D d, size_t n) {
#if defined(LIBC_TARGET_CPU_HAS_MVE)
  // The compiler makes a VCTP instruction from this form.
  return simd_cast<bool>(iota<size_t, D::MAX_LANES>() < n);
#else
  constexpr Vec<D> INDICES = iota<Lane<D>>();
  return simd_cast<bool>(INDICES <
                         set(d, static_cast<Lane<D>>(cpp::min(n, lanes(d)))));
#endif
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load_u(D, const Lane<D> *ptr) {
  return cpp::load<simd<Lane<D>>>(ptr);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec<D> load(D, const Lane<D> *ptr) {
  return cpp::load<simd<Lane<D>>>(ptr, /*aligned=*/true);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> load_n(D d, const Lane<D> *ptr, size_t n) {
  if constexpr (D::MAX_LANES == 1)
    return simd<Lane<D>>(n == 0 ? Lane<D>(0) : *ptr);
  else
    return load_masked<simd<Lane<D>>>(first_n(d, n), ptr, simd<Lane<D>>{});
}

// A function that is not a template must have this declaration, although it
// calls the function only when HAS_FIRST_FAULT_SUPPORT is true.
template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> load_first_fault(D, const Lane<D> *, size_t &) {
  static_assert(D::HAS_FIRST_FAULT_SUPPORT,
                "The target does not have first-fault loads");
  return {};
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_u(D, Vec<D> v, Lane<D> *ptr) {
  cpp::store(v, ptr);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE void store_n(D d, Vec<D> v, Lane<D> *ptr, size_t n) {
  if constexpr (D::MAX_LANES == 1) {
    if (n != 0)
      *ptr = v[0];
  } else {
    store_masked<simd<Lane<D>>>(first_n(d, n), v, ptr);
  }
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> eq(D, Vec<D> a, Vec<D> b) {
  return simd_cast<bool>(a == b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> ne(D, Vec<D> a, Vec<D> b) {
  return simd_cast<bool>(a != b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_eq(D d, Mask<D> m, Vec<D> a, Vec<D> b) {
  return m & eq(d, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> masked_ne(D d, Mask<D> m, Vec<D> a, Vec<D> b) {
  return m & ne(d, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> min(D, Vec<D> a, Vec<D> b) {
  return cpp::min(a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> select(D, Mask<D> m, Vec<D> a, Vec<D> b) {
  return cpp::select(m, a, b);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_and(D, Mask<D> a, Mask<D> b) {
  return a & b;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_or(D, Mask<D> a, Mask<D> b) {
  return a | b;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> mask_not(D, Mask<D> m) {
  return ~m;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool all_false(D, Mask<D> m) {
  return none_of(m);
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t count_true(D, Mask<D> m) {
  return static_cast<size_t>(popcount(m));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_true(D, Mask<D> m) {
  return static_cast<size_t>(find_first_set(m));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec2<D> create2(D, Vec<D> a, Vec<D> b) {
  return {a, b};
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> lower(D, Vec2<D> v) {
  return v.first;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> upper(D, Vec2<D> v) {
  return v.second;
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE_NO_SANITIZE_OOB_ACCESS Vec2<D> load2_u(D d, const Lane<D> *ptr) {
  return create2(d, load_u(d, ptr), load_u(d, ptr + lanes(d)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_eq(D d, Vec2<D> a, Lane<D> value) {
  return any_of(eq(d, a.first, set(d, value)) | eq(d, a.second, set(d, value)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE bool any_ne(D d, Vec2<D> a, Vec2<D> b) {
  return any_of(ne(d, a.first, b.first) | ne(d, a.second, b.second));
}

#endif // LIBC_HAS_VECTOR_TYPE

#if defined(LIBC_TARGET_CPU_HAS_SVE) ||                                        \
    defined(LIBC_TARGET_CPU_HAS_RISCV_V) || LIBC_HAS_VECTOR_TYPE

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Vec<D> zero(D d) {
  return set(d, Lane<D>(0));
}

/// The lanes at index `n` and after are true.
template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE Mask<D> after_n(D d, size_t n) {
  return mask_not(d, first_n(d, n));
}

/// Returns -1 when all lanes are false.
template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE intptr_t find_first_true(D d, Mask<D> m) {
  if (all_false(d, m))
    return -1;
  return static_cast<intptr_t>(find_known_first_true(d, m));
}

#if !defined(LIBC_TARGET_CPU_HAS_RISCV_V)
template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_eq(D d, Vec2<D> a, Lane<D> value) {
  Mask<D> m = eq(d, lower(d, a), set(d, value));
  if (!all_false(d, m))
    return find_known_first_true(d, m);
  return lanes(d) + find_known_first_true(d, eq(d, upper(d, a), set(d, value)));
}

template <typename D, internal::enable_if_scalable_simd_t<D> = 0>
LIBC_INLINE size_t find_known_first_ne(D d, Vec2<D> a, Vec2<D> b) {
  Mask<D> m = ne(d, lower(d, a), lower(d, b));
  if (!all_false(d, m))
    return find_known_first_true(d, m);
  return lanes(d) + find_known_first_true(d, ne(d, upper(d, a), upper(d, b)));
}
#endif // !LIBC_TARGET_CPU_HAS_RISCV_V

#endif // LIBC_TARGET_CPU_HAS_SVE || LIBC_TARGET_CPU_HAS_RISCV_V || ...

} // namespace cpp::scalable

namespace cpp {
using scalable::Lane;
using scalable::Mask;
using scalable::ScalableSIMD;
using scalable::Vec;
using scalable::Vec2;
} // namespace cpp
} // namespace LIBC_NAMESPACE_DECL

#endif // LLVM_LIBC_SRC___SUPPORT_CPP_SCALABLE_SIMD_H
