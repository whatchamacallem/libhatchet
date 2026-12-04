#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

/// \file
/// Implements `std::array` with a few things added and a few unimplemented.

#include "libhatchet.h"

// HX_USE_MACROS_WITH_MODULE allows including macros alongside the module.
#if HX_USE_MACROS_WITH_MODULE
#error Header does not provide macros alone.
#endif

#include "hxallocator.hpp"
#include "hxrange.hpp"
#include "hxinitializer_list.hpp"
#include "hxsort.hpp"

HX_NS_BEGIN_

#if HX_CPLUSPLUS >= 202002L
/// \cond HIDDEN
template<typename T_>
concept hxarray_concept_ = requires(T_& x_) {
	sizeof(T_);
	x_.~T_();
};

template<hxarray_concept_ T_, hxsize_t capacity_> class hxarray;
template<typename T_> struct hxis_hxarray_ : public hxfalse_t { };
template<typename T_, hxsize_t capacity_>
struct hxis_hxarray_<hxarray<T_, capacity_> > : public hxtrue_t { };
/// \endcond
#else
#define hxarray_concept_ typename
#endif

/// `hxarray` - Implements `std::array` with a few things added. It also
/// implements a dynamically allocated array that does not change size using
/// `hxallocator_dynamic_capacity` which provides an optimization the standard
/// does not. Uses raw pointers as an iterator type so that you get compile
/// errors and debug symbols that use plain C++ pointers instead. There are
/// exhaustive asserts. `hxarray` uses the `hxkey_less_t` and `hxkey_equal_t`
/// callables. They default to using operators `<` and `==`. See
/// `hxrange.hpp` for callable versions of the algorithms here.
///
/// Unlike `hxvector`, `hxarray` always has a fixed size equal to its capacity.
/// Size-changing operations are not provided. Use `hxvector` when dynamic
/// sizing is needed. When `capacity` is `hxallocator_dynamic_capacity`, storage
/// must be allocated by calling `reserve` before use.
/// - `T` : Element type stored by the array.
/// - `capacity` : Fixed element count or `hxallocator_dynamic_capacity` for
///   heap-allocated storage set once by `reserve`.
template<hxarray_concept_ T_, hxsize_t capacity_=hxallocator_dynamic_capacity>
class hxattr_owner(T_) hxarray : private hxallocator<T_, capacity_> {
public:
	/// `iterator` - Random access iterator.
	using iterator = hxarray_iter_t_<T_>;

	/// `const_iterator` - Const random access iterator.
	using const_iterator = hxarray_iter_t_<const T_>;

	/// `value_type` - Publishes the value type.
	using value_t = T_;

	/// Default constructs all elements.
	hxattr_unsafe explicit hxarray(void) noexcept;

	/// Constructs all elements as copies of `x`.
	/// - `x` : The `const T&` to be duplicated.
	hxattr_unsafe explicit hxarray(const T_& x_) noexcept;

	/// Copy constructs from another `hxarray` of the same capacity.
	/// - `x` : An `hxarray<T, capacity>`.
	hxattr_unsafe hxarray(const hxarray& x_) noexcept;

	template<hxsize_t capacity_x_>
	hxarray(const hxarray<T_, capacity_x_>& x_) noexcept = delete;

	/// Move constructs from a temporary `hxarray`. Requires
	/// `hxallocator_dynamic_capacity`.
	/// - `x` : A temporary `hxarray<T, hxallocator_dynamic_capacity>`.
	hxattr_unsafe hxarray(hxarray&& x_) noexcept;

	/// Constructs from a C-style array. Usable as an `initializer_list` when the
	/// `std` namespace is not available. e.g.,
	/// ```cpp
	/// static const int initial_values[] = { 5, 4, 3 };
	/// hxarray<int, 3> current_values(initial_values);
	/// ```
	/// - `array` : A const array of exactly `capacity` elements.
	template<typename other_value_t_, hxsize_t array_length_>
	hxattr_unsafe hxarray(const other_value_t_(&array_)[array_length_]) noexcept;

	/// Pass values of `std::initializer_list` as initializers.
	/// - `x` : A `std::initializer_list<other_value_t>` of exactly `capacity`
	///   elements.
	template<typename other_value_t_>
	hxattr_unsafe hxarray(std::initializer_list<other_value_t_> x_) noexcept;

#if HX_CPLUSPLUS >= 202002L
	/// Constructs by copying or moving elements from a range of exactly
	/// `capacity` elements. Elements are moved when `range` is an rvalue.
	/// - `range` : A range of exactly `capacity` elements.
	template<hxrange_concept_ range_t_>
	requires(!hxis_hxarray_<hxremove_cvref_t<range_t_> >::value)
	hxattr_unsafe explicit hxarray(range_t_&& range_) noexcept;
#endif

	/// Destructs the array and destroys all elements.
	hxattr_unsafe ~hxarray(void) noexcept;

#if HX_CPLUSPLUS >= 202302L
	/// Returns the result of calling `callable` with the element at `index`,
	/// otherwise returns `hxnil`. Use `and_then` to return `hxptr`, `hxref` or
	/// `hxexpected`.
	/// - `index` : The 0-based position of the element.
	/// - `callable` : The function to call with the element.
	template<typename self_t_, typename callable_t_>
	hxattr_unsafe hxattr_nodiscard auto and_then(
		this self_t_&& self_, hxsize_t index_, callable_t_&& callable_)
		-> hxremove_cvref_t<decltype(
			hxforward<callable_t_>(callable_)(
				hxforward_like<self_t_>(hxdeclval<T_&>())))>;

	/// Iterator overload of `and_then`.
	/// - `it` : A const iterator to an element or `end()`.
	/// - `callable` : The function to call with the element.
	template<typename self_t_, typename callable_t_>
	hxattr_unsafe hxattr_nodiscard auto and_then(
		this self_t_&& self_, const T_* it_, callable_t_&& callable_)
		-> hxremove_cvref_t<decltype(
			hxforward<callable_t_>(callable_)(hxforward_like<self_t_>(
				hxdeclval<const T_&>())))>;
#endif // HX_CPLUSPLUS >= 202302L

	/// Assigns the contents of another `hxarray` of the same capacity.
	/// - `x` : A non-temporary `hxarray<T, capacity>`.
	hxattr_unsafe void operator=(const hxarray& x_) noexcept;

	template<hxsize_t capacity_x_>
	void operator=(const hxarray<T_, capacity_x_>& x_) noexcept = delete;

	/// Move assigns from a temporary `hxarray`. Requires
	/// `hxallocator_dynamic_capacity`.
	/// - `x` : A temporary `hxarray<T, hxallocator_dynamic_capacity>`.
	hxattr_unsafe void operator=(hxarray&& x_) noexcept;

	/// Assign from a C-style array. Usable as an `initializer_list` when the
	/// `std` namespace is not available. e.g.,
	/// ```cpp
	/// static const int initial_values[] = { 5, 4, 3 };
	/// current_values = initial_values;
	/// ```
	/// - `array` : A const array of exactly `capacity` elements.
	template<typename other_value_t_, hxsize_t array_length_>
	hxattr_unsafe void operator=(const other_value_t_(&array_)[array_length_]) noexcept;

	/// Returns a const reference to the element at the specified index.
	/// - `index` : The 0-based offset of the element.
	hxattr_unsafe const T_& operator[](hxsize_t index_) const hxattr_lifetimebound;

	hxattr_unsafe T_& operator[](hxsize_t index_) hxattr_lifetimebound;

	/// Returns true if this array compares equivalent to `x` using `hxkey_equal`.
	/// - `x` : The other array.
	hxattr_nodiscard bool operator==(const hxarray& x_) const;

#if HX_CPLUSPLUS < 202002L
	/// Returns true if the arrays do not compare equivalent using `hxkey_equal`.
	/// - `x` : The other array.
	hxattr_nodiscard bool operator!=(const hxarray& x_) const;

	/// Returns true if the C array `a` compares equivalent to `b` using
	/// `hxkey_equal`.
	/// - `a` : A C array of exactly `capacity` elements.
	/// - `b` : An array.
	template<typename other_t_, hxsize_t length_> hxattr_nodiscard friend bool
	operator==(const other_t_(&a_)[length_], const hxarray& b_) { return b_ == hxarray(a_); }
#endif

	/// Returns true if this array compares less than `x` using `hxkey_equal` and
	/// `hxkey_less`.
	/// - `x` : The other array.
	template<hxsize_t capacity_x_>
	hxattr_nodiscard bool operator<(const hxarray<T_, capacity_x_>& x_) const;

	/// Returns true if the predicate returns true for every element and false
	/// otherwise. Will stop iterating when the predicate returns false. e.g.,
	/// ```cpp
	/// // Assert an array of ints contains all 10s.
	/// EXPECT_TRUE(ints.all_of([&](const int& value) -> bool {
	///   return value == 10;
	/// }));
	/// ```
	/// - `callable` : A callable returning boolean. `!all_of(x)` -> `any_not(x)`.
	template<typename callable_t_>
	hxattr_unsafe hxattr_nodiscard bool all_of(callable_t_&& callable_) const;

	template<typename callable_t_>
	hxattr_unsafe bool all_of(callable_t_&& callable_);

	/// Returns true if the predicate returns true for any element and false
	/// otherwise. Will stop iterating when the predicate returns true. e.g.,
	/// ```cpp
	/// // Assert an array of ints contains at least one 10.
	/// EXPECT_TRUE(ints.any_of([&](const int& value) -> bool {
	///   return value == 10;
	/// }));
	/// ```
	/// - `callable` : A callable returning boolean. `!any_of(x)` -> `none_of(x)`.
	template<typename callable_t_>
	hxattr_unsafe hxattr_nodiscard bool any_of(callable_t_&& callable_) const;

	template<typename callable_t_>
	hxattr_unsafe bool any_of(callable_t_&& callable_);

	/// Returns a `const T*` to the beginning of the array.
	hxattr_unsafe const_iterator begin(void) const hxattr_lifetimebound { return hxarray_iterator_make_<const T_>(this->data(), this->data(), this->data() + this->capacity()); }

	hxattr_unsafe iterator begin(void) hxattr_lifetimebound { return hxarray_iterator_make_<T_>(this->data(), this->data(), this->data() + this->capacity()); }

	/// Returns the capacity of the array.
	hxattr_nodiscard hxsize_t capacity(void) const;

	/// Returns a `const T*` to the beginning of the array (alias for `begin`).
	hxattr_unsafe const_iterator cbegin(void) const hxattr_lifetimebound { return begin(); }

	/// Returns a `const T*` to the end of the array.
	hxattr_unsafe const_iterator cend(void) const hxattr_lifetimebound { return end(); }

	/// Returns a pointer to a potentially uninitialized array of `T`.
	using hxallocator<T_, capacity_>::data;

	/// Returns true if the array contains no elements.
	hxinline hxattr_nodiscard bool empty(void) const { return this->size() == 0; }

	/// Returns a `const T*` to the end of the array.
	hxattr_unsafe const_iterator end(void) const hxattr_lifetimebound { return hxarray_iterator_make_<const T_>(this->data() + this->capacity(), this->data(), this->data() + this->capacity()); }

	hxattr_unsafe iterator end(void) hxattr_lifetimebound { return hxarray_iterator_make_<T_>(this->data() + this->capacity(), this->data(), this->data() + this->capacity()); }

	/// Finds the first occurrence of `value` using `hxkey_equal`. Returns
	/// `end()` if no element matches.
	/// - `value` : The value to locate.
	hxattr_unsafe hxattr_nodiscard const_iterator find(const T_& value_) const hxattr_lifetimebound;

	hxattr_unsafe hxattr_nodiscard iterator find(const T_& value_) hxattr_lifetimebound;

	/// Finds the first element for which the predicate returns true. Returns
	/// `end()` if no element matches.
	/// - `callable` : A callable returning boolean.
	template<typename callable_t_>
	hxattr_unsafe hxattr_nodiscard const_iterator find_if(callable_t_&& callable_) const hxattr_lifetimebound;

	template<typename callable_t_>
	hxattr_unsafe hxattr_nodiscard iterator find_if(callable_t_&& callable_) hxattr_lifetimebound;

	/// Returns true if the array has been allocated.
	hxinline hxattr_nodiscard bool full(void) const { return this->capacity() != 0; }

	/// Calls a function, lambda, or `std::function` on each element.
	/// - `callable` : A callable.
	template<typename callable_t_>
	hxattr_unsafe void for_each(callable_t_&& callable_) const;

	template<typename callable_t_>
	hxattr_unsafe void for_each(callable_t_&& callable_);

	/// Returns a hash mixing the hashes of every element in order using
	/// `hxkey_hash`.
	hxattr_nodiscard hxhash_t hash(void) const;

	/// Sorts the array with insertion sort using `hxkey_less`.
	hxattr_unsafe void insertion_sort(void) noexcept;

	/// Returns the capacity of the array.
	hxinline hxattr_nodiscard hxsize_t max_size(void) const { return this->capacity(); }

	/// Copies another `hxarray` using `memcpy`.
	/// - `x` : The other array.
	hxattr_unsafe void memcpy(const hxarray& x_);

	/// Calls `memset` on the array. The default fill byte is `0x00`.
	/// - `byte` : The byte that is repeated. May be a negative char value.
	hxattr_unsafe void memset(int byte_=0x00);

#if HX_CPLUSPLUS >= 202302L
	/// Returns an iterator to the element at `index`, or the result of
	/// calling `callable` when the index is outside the array.
	/// - `index` : The 0-based position of the element.
	/// - `callable` : The function to call when lookup fails. Must return a
	///   iterator.
	template<typename self_t_, typename callable_t_>
	hxattr_unsafe hxattr_nodiscard auto or_else(
		this self_t_&& self_ hxattr_lifetimebound, hxsize_t index_, callable_t_&& callable_)
		-> decltype(self_.end());

	/// Iterator overload of `or_else`.
	/// - `it` : An iterator to an element or `end()`.
	/// - `callable` : The function to call for `end()`. Must return an
	///   iterator.
	template<typename self_t_, typename callable_t_>
	hxattr_unsafe hxattr_nodiscard auto or_else(
		this self_t_&& self_ hxattr_lifetimebound, const T_* it_, callable_t_&& callable_)
		-> decltype(self_.end());
#endif // HX_CPLUSPLUS >= 202302L

	/// Forwards `size`, `allocator` and `alignment` unchanged to
	/// `reserve_storage`, then default constructs the newly backed elements
	/// when `capacity` is `hxallocator_dynamic_capacity` and this is the first
	/// call.
	/// - `size` : The number of elements to allocate and construct.
	/// - `allocator` : The memory manager ID to use for allocation.
	/// - `alignment` : The alignment to use for the allocation.
	hxattr_unsafe void reserve(hxsize_t size_,
			hxslab_allocator_t allocator_=hxslab_allocator_current,
			hxalignment_t alignment_=hxalignment) noexcept;

	/// Performs a binary search using `hxkey_less`. Returns `end()` when not
	/// found.
	/// - `value` : The value to locate.
	hxattr_unsafe hxattr_nodiscard const_iterator search(const T_& value_) const hxattr_lifetimebound;

	hxattr_unsafe hxattr_nodiscard iterator search(const T_& value_) hxattr_lifetimebound;

	/// Returns the number of elements in the array.
	hxinline hxattr_nodiscard hxsize_t size(void) const { return this->capacity(); }

	/// Returns the number of bytes in the array. (Non-standard.)
	hxattr_nodiscard hxsize_t size_bytes(void) const;

	/// Sorts the array using `hxkey_less`.
	hxattr_unsafe void sort(void) noexcept;

	/// Swap contents with a temporary array. Only works with
	/// `hxallocator_dynamic_capacity`. Dynamically allocated arrays are swapped
	/// with very little overhead.
	/// - `x` : The array to swap with.
	hxattr_unsafe void swap(hxarray& x_) noexcept;

#if HX_CPLUSPLUS >= 202302L
	/// Returns a copy of the element at `index`, or a `T` constructed from
	/// `args` when the index is outside the array.
	/// - `index` : The 0-based position of the element.
	/// - `args` : The arguments used to construct the value when lookup fails.
	template<typename self_t_, typename... args_t_>
	hxattr_unsafe hxattr_nodiscard T_ value_or(
		this self_t_&& self_, hxsize_t index_, args_t_&&... args_);

	/// Iterator overload of `value_or`.
	/// - `it` : A const iterator to an element or `end()`.
	/// - `args` : The arguments used to construct the value for `end()`.
	template<typename self_t_, typename... args_t_>
	hxattr_unsafe hxattr_nodiscard T_ value_or(
		this self_t_&& self_, const T_* it_, args_t_&&... args_);
#endif // HX_CPLUSPLUS >= 202302L

private:
	hxattr_unsafe iterator at_(T_* p_) hxattr_lifetimebound {
		return hxarray_iterator_make_<T_>(p_, this->data(), this->data() + this->capacity());
	}
	hxattr_unsafe const_iterator at_(const T_* p_) const hxattr_lifetimebound {
		return hxarray_iterator_make_<const T_>(p_, this->data(), this->data() + this->capacity());
	}

	hxattr_unsafe void destruct_(T_* begin_, T_* end_) noexcept;
};

/// `hxkey_hash_t<hxarray<T, N>>` - Returns a hash mixing the hashes of every
/// element in order.
template<typename T_, hxsize_t capacity_>
class hxkey_hash_t<hxarray<T_, capacity_> > {
public:
	hxattr_nodiscard hxinline hxattr_flatten
	hxhash_t operator()(const hxarray<T_, capacity_>& x_) const { return x_.hash(); }
};

#include "detail/hxarray.inl"
HX_NS_END_
