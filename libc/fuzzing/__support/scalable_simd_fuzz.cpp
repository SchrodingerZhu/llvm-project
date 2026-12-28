//===----------------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// Fuzzing test that compares each ScalableSIMD operation with a scalar model.
///
//===----------------------------------------------------------------------===//

#include "hdr/func/free.h"
#include "hdr/func/malloc.h"
#include "hdr/stdint_proxy.h"
#include "hdr/types/size_t.h"
#include "src/__support/CPP/algorithm.h"
#include "src/__support/CPP/bit.h"
#include "src/__support/CPP/scalable_simd.h"

using namespace LIBC_NAMESPACE::cpp;

static void check(bool condition) {
  if (!condition)
    __builtin_trap();
}

namespace {

// The input bytes, repeated when the test needs more of them.
class Input {
public:
  Input(const uint8_t *data, size_t size) : data(data), size(size) {}

  uint8_t next() {
    uint8_t byte = data[pos];
    pos = (pos + 1) % size;
    return byte;
  }

  // Few values, so that lanes are often equal, or different in one byte only.
  template <typename T> T next_lane() {
    constexpr uint8_t VALUE_BITS = 0xc1;
    uint8_t byte = next();
    return static_cast<T>(static_cast<T>(byte & VALUE_BITS)
                          << (8 * ((byte >> 1) % sizeof(T))));
  }

private:
  const uint8_t *data;
  size_t size;
  size_t pos = 0;
};

// A heap array with the exact size, so that AddressSanitizer finds an access
// after its end.
template <typename T> class Array {
public:
  explicit Array(size_t size)
      : ptr(static_cast<T *>(malloc(size * sizeof(T)))) {}
  Array(const T *from, size_t size) : Array(size) {
    for (size_t i = 0; i < size; ++i)
      ptr[i] = from[i];
  }
  ~Array() { free(ptr); }
  Array(const Array &) = delete;
  Array &operator=(const Array &) = delete;
  operator T *() { return ptr; }

private:
  T *ptr;
};

} // namespace

template <typename T, typename Expected>
static void check_vec(ScalableSIMD<T> d, Vec<ScalableSIMD<T>> v, size_t count,
                      Expected expected) {
  Array<T> out(lanes(d));
  store_u(d, v, out);
  for (size_t i = 0; i < count; ++i)
    check(out[i] == expected(i));
}

template <typename T, typename Expected>
static void check_mask(ScalableSIMD<T> d, Mask<ScalableSIMD<T>> m,
                       Expected expected) {
  size_t count = 0;
  size_t first = lanes(d);
  for (size_t i = lanes(d); i-- > 0;) {
    if (expected(i)) {
      ++count;
      first = i;
    }
  }
  check_vec(d, select(d, m, set(d, T(1)), zero(d)), lanes(d),
            [&](size_t i) { return static_cast<T>(expected(i)); });
  check(count_true(d, m) == count);
  check(all_false(d, m) == (count == 0));
  check(find_first_true(d, m) ==
        (count == 0 ? -1 : static_cast<intptr_t>(first)));
  if (count != 0)
    check(find_known_first_true(d, m) == first);
}

// Checks an operation that finds the first of `size` lanes that matches.
template <typename Find, typename Expected>
static void check_first(size_t size, bool any, Find find, Expected expected) {
  size_t first = 0;
  while (first < size && !expected(first))
    ++first;
  check(any == (first < size));
  if (any)
    check(find() == first);
}

template <typename T> static void test(Input &input) {
  using D = ScalableSIMD<T>;
  D d;
  size_t size = lanes(d);
  check(has_single_bit(size));
  check(size >= D::MIN_LANES && size <= D::MAX_LANES);
  check(D::IS_SCALABLE || D::MIN_LANES == D::MAX_LANES);
  check(D::MIN_BYTES == D::MIN_LANES * sizeof(T));
  check(D::MAX_BYTES == D::MAX_LANES * sizeof(T));

  // Some values of `n` are after the end of the vector, and some of these do
  // not fit in T.
  size_t n = input.next();
  n = (n << 8 | input.next()) % (2 * size + 2);
  if (n > size)
    n <<= 8 * (input.next() % sizeof(size_t));
  bool similar = input.next() % 2;
  Array<T> a(2 * size);
  Array<T> b(2 * size);
  for (size_t i = 0; i < 2 * size; ++i) {
    a[i] = input.next_lane<T>();
    b[i] = similar && input.next() % 16 != 0 ? a[i] : input.next_lane<T>();
  }
  T value = input.next_lane<T>();

  // Loads and stores.
  Vec<D> va = load_u(d, Array<T>(a, size));
  Vec<D> vb = load_u(d, b);
  check_vec(d, va, size, [&](size_t i) { return a[i]; });
  check_vec(d, set(d, value), size, [&](size_t) { return value; });
  check_vec(d, zero(d), size, [&](size_t) { return T(0); });

  Array<T> space(2 * size);
  uintptr_t vector_bytes = size * sizeof(T);
  T *aligned = reinterpret_cast<T *>(
      (reinterpret_cast<uintptr_t>(static_cast<T *>(space)) + vector_bytes -
       1) /
      vector_bytes * vector_bytes);
  store_u(d, vb, aligned);
  check_vec(d, load(d, aligned), size, [&](size_t i) { return b[i]; });

  size_t part = min(n, size);
  check_vec(d, load_n(d, Array<T>(a, part), n), size,
            [&](size_t i) { return i < part ? a[i] : T(0); });
  Array<T> out(b, part);
  store_n(d, va, out, n);
  for (size_t i = 0; i < part; ++i)
    check(out[i] == a[i]);
  Array<T> kept(b, size);
  store_n(d, va, kept, n);
  for (size_t i = 0; i < size; ++i)
    check(kept[i] == (i < part ? a[i] : b[i]));

  if constexpr (D::HAS_FIRST_FAULT_SUPPORT) {
    size_t available = max(part, size_t(1));
    size_t count;
    Vec<D> v = load_first_fault(d, Array<T>(a, available), count);
    check(count >= 1 && count <= size);
    check_vec(d, v, min(count, available), [&](size_t i) { return a[i]; });
  }

  // Operations on lanes and masks.
  check_vec(d, min(d, va, vb), size, [&](size_t i) { return min(a[i], b[i]); });
  Mask<D> equal = eq(d, va, vb);
  Mask<D> below = first_n(d, n);
  check_mask(d, equal, [&](size_t i) { return a[i] == b[i]; });
  check_mask(d, ne(d, va, vb), [&](size_t i) { return a[i] != b[i]; });
  check_mask(d, below, [&](size_t i) { return i < n; });
  check_mask(d, after_n(d, n), [&](size_t i) { return i >= n; });
  check_mask(d, masked_eq(d, below, va, vb),
             [&](size_t i) { return i < n && a[i] == b[i]; });
  check_mask(d, masked_ne(d, below, va, vb),
             [&](size_t i) { return i < n && a[i] != b[i]; });
  check_mask(d, mask_and(d, below, equal),
             [&](size_t i) { return i < n && a[i] == b[i]; });
  check_mask(d, mask_or(d, below, equal),
             [&](size_t i) { return i < n || a[i] == b[i]; });
  check_mask(d, mask_not(d, equal), [&](size_t i) { return a[i] != b[i]; });
  check_vec(d, select(d, equal, set(d, value), vb), size,
            [&](size_t i) { return a[i] == b[i] ? value : b[i]; });

  // Operations on two vectors.
  Vec2<D> a2 = load2_u(d, Array<T>(a, 2 * size));
  Vec2<D> b2 = create2(d, vb, load_u(d, b + size));
  check_vec(d, lower(d, a2), size, [&](size_t i) { return a[i]; });
  check_vec(d, upper(d, a2), size, [&](size_t i) { return a[size + i]; });
  check_vec(d, lower(d, b2), size, [&](size_t i) { return b[i]; });
  check_vec(d, upper(d, b2), size, [&](size_t i) { return b[size + i]; });

  check_first(
      2 * size, any_eq(d, a2, value),
      [&] { return find_known_first_eq(d, a2, value); },
      [&](size_t i) { return a[i] == value; });
  // The compiler knows this value, and any_eq can use a different sequence.
  check_first(
      2 * size, any_eq(d, a2, T(0)),
      [&] { return find_known_first_eq(d, a2, T(0)); },
      [&](size_t i) { return a[i] == 0; });
  check_first(
      2 * size, any_ne(d, a2, b2),
      [&] { return find_known_first_ne(d, a2, b2); },
      [&](size_t i) { return a[i] != b[i]; });
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0)
    return 0;
  Input input(data, size);
  switch (input.next() % 4) {
  case 0:
    test<uint8_t>(input);
    break;
  case 1:
    test<uint16_t>(input);
    break;
  case 2:
    test<uint32_t>(input);
    break;
  default:
    test<uint64_t>(input);
  }
  return 0;
}
