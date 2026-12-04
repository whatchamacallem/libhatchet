#pragma once
// SPDX-FileCopyrightText: © 2017-2026 Adrian Johnston.
// SPDX-License-Identifier: MIT
// This file is licensed under the MIT license found in the LICENSE.md file.

/// \file
/// Similar to `std::allocator`. Supports static or dynamic allocation.

#include "libhatchet.h"

// HX_USE_MACROS_WITH_MODULE allows including macros alongside the module.
#if HX_USE_MACROS_WITH_MODULE
#error Header does not provide macros alone.
#endif

#if HX_USE_STD_LIB
#include <iterator>
#endif

HX_NS_BEGIN_

/// \cond HIDDEN
#if HX_USE_SAFE_CXX
// Safe C++ refuses a non-const reference to an iterator as a return type, so
// `++it` returns the advanced copy.
#define hxiterator_step_t_ hxarray_iterator_
#else
#define hxiterator_step_t_ hxarray_iterator_&
#endif
/// \endcond

/// `hxarray_iterator_<T>` - Random access iterator for `hxarray` and
/// `hxvector`. Keeps the bounds of the elements it was made from and traps
/// on a dereference outside them. Outside Safe C++ it converts to `T*` for
/// code written against the old raw pointer iterators.
///
/// The fields are `const T*` even when `T` is not const: Safe C++ treats a
/// view whose fields are all const as read-only, so two iterators into one
/// container can be compared (`it != v.end()`). A view that can write is
/// counted as a mutable borrow there and may not meet another borrow of the
/// same container in one call. Writes go through `operator*` only.
template<typename T_>
class hxattr_view(T_) hxarray_iterator_ {
public:
	using value_t = T_;
	using difference_type = ptrdiff_t;
	using pointer = T_*;
	using reference = T_&;
#if HX_USE_STD_LIB
	using value_type = typename std::remove_cv<T_>::type;
	using iterator_category = std::random_access_iterator_tag;
#endif

	hxarray_iterator_(void) { }

	/// - `ptr` : Current position.
	/// - `begin`, `end` : The elements it may dereference.
	hxarray_iterator_(const T_* ptr_, const T_* begin_, const T_* end_)
		: m_ptr_(ptr_), m_begin_(begin_), m_end_(end_) { }

#if !HX_USE_SAFE_CXX
	// Safe C++ refuses conversion operators to views and pointers: its borrow
	// checker does not follow implicit conversions.
	operator hxarray_iterator_<const T_>(void) const {
		return hxarray_iterator_<const T_>(m_ptr_, m_begin_, m_end_);
	}
	operator T_*(void) const { return const_cast<T_*>(m_ptr_); }
#endif

	/// Returns the raw pointer, unchecked. For pointer-based APIs.
	hxattr_unsafe T_* get(void) const hxattr_view_lifetimebound { return const_cast<T_*>(m_ptr_); }

	hxattr_unsafe T_& operator*(void) const hxattr_view_lifetimebound {
		check_(m_ptr_);
		return *const_cast<T_*>(m_ptr_);
	}

	hxattr_unsafe T_* operator->(void) const hxattr_view_lifetimebound {
		check_(m_ptr_);
		return const_cast<T_*>(m_ptr_);
	}

	hxattr_unsafe T_& operator[](ptrdiff_t n_) const hxattr_view_lifetimebound {
		check_(m_ptr_ + n_);
		return const_cast<T_*>(m_ptr_)[n_];
	}

	hxattr_unsafe hxiterator_step_t_ operator++(void) hxattr_view_lifetimebound { ++m_ptr_; return *this; }
	hxattr_unsafe hxiterator_step_t_ operator--(void) hxattr_view_lifetimebound { --m_ptr_; return *this; }
	hxattr_unsafe hxarray_iterator_ operator++(int) hxattr_view_lifetimebound {
		hxarray_iterator_ t_(m_ptr_, m_begin_, m_end_); ++m_ptr_; return t_;
	}
	hxattr_unsafe hxarray_iterator_ operator--(int) hxattr_view_lifetimebound {
		hxarray_iterator_ t_(m_ptr_, m_begin_, m_end_); --m_ptr_; return t_;
	}
	hxattr_unsafe hxiterator_step_t_ operator+=(ptrdiff_t n_) hxattr_view_lifetimebound { m_ptr_ += n_; return *this; }
	hxattr_unsafe hxiterator_step_t_ operator-=(ptrdiff_t n_) hxattr_view_lifetimebound { m_ptr_ -= n_; return *this; }
	hxattr_unsafe hxarray_iterator_ operator+(ptrdiff_t n_) const hxattr_view_lifetimebound {
		return hxarray_iterator_(m_ptr_ + n_, m_begin_, m_end_);
	}
	hxattr_unsafe hxarray_iterator_ operator-(ptrdiff_t n_) const hxattr_view_lifetimebound {
		return hxarray_iterator_(m_ptr_ - n_, m_begin_, m_end_);
	}

	// Comparisons are friends: a member call on a view counts its object as a
	// mutable borrow in Safe C++, which would overlap the other iterator.
	hxattr_unsafe friend ptrdiff_t operator-(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ - b_.m_ptr_; }
	hxattr_unsafe friend bool operator==(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ == b_.m_ptr_; }
	hxattr_unsafe friend bool operator!=(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ != b_.m_ptr_; }
	hxattr_unsafe friend bool operator<(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ < b_.m_ptr_; }
	hxattr_unsafe friend bool operator>(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ > b_.m_ptr_; }
	hxattr_unsafe friend bool operator<=(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ <= b_.m_ptr_; }
	hxattr_unsafe friend bool operator>=(const hxarray_iterator_& a_, const hxarray_iterator_& b_) { return a_.m_ptr_ >= b_.m_ptr_; }

private:
	hxattr_unsafe void check_(const T_* p_) const {
		if(p_ < m_begin_ || p_ >= m_end_) {
			hxassert_hard(false, "bad_iterator");
			hxiterator_trap_();
		}
	}

	const T_* m_ptr_ = hxnull;
	const T_* m_begin_ = hxnull;
	const T_* m_end_ = hxnull;
};

#if HX_USE_SAFE_CXX
// Without the conversion operators, compare iterator with const_iterator here.
// C++20 derives the reversed and != forms.
template<typename T_>
hxattr_unsafe bool operator==(const hxarray_iterator_<T_>& a_, const hxarray_iterator_<const T_>& b_) {
	return a_.get() == b_.get();
}
#endif

/// \cond HIDDEN
// The iterator `hxarray` and `hxvector` hand out: the bounds-checked class with
// `HX_USE_CHECKED_ITERATORS`, a raw pointer otherwise.
#if HX_USE_CHECKED_ITERATORS
template<typename T_>
using hxarray_iter_t_ = hxarray_iterator_<T_>;
template<typename T_>
hxattr_unsafe hxarray_iterator_<T_> hxarray_iterator_make_(T_* ptr_ hxattr_lifetimebound, T_* begin_, T_* end_) {
	return hxarray_iterator_<T_>(ptr_, begin_, end_);
}
#else
template<typename T_>
using hxarray_iter_t_ = T_*;
template<typename T_>
hxinline T_* hxarray_iterator_make_(T_* ptr_, T_*, T_*) { return ptr_; }
#endif
// The element pointer under either kind of iterator.
template<typename T_>
hxattr_unsafe const T_* hxarray_iterator_ptr_(const hxarray_iterator_<T_>& it_ hxattr_lifetimebound) { return it_.get(); }
template<typename T_>
hxinline T_* hxarray_iterator_ptr_(T_* it_) { return it_; }
/// \endcond

/// `hxallocator_dynamic_capacity` - A capacity value that allows for dynamic
/// allocation.
hxinline_constexpr hxsize_t hxallocator_dynamic_capacity = 0;

/// `hxallocator<1+>` - Provides static allocation when capacity is greater than
/// zero. When `pow2_` is true, `fixed_capacity_` is interpreted as
/// `1 << fixed_capacity_` along with all other references to capacity.
template<typename T_, hxsize_t fixed_capacity_, bool pow2_=false>
class hxattr_owner(T_) hxallocator {
public:
	/// `value_t` - Publishes the value type.
	using value_t = T_;

	// Template specialization below should have been selected.
	static_assert(fixed_capacity_ > hxallocator_dynamic_capacity, "Fixed capacity must be > 0");

	/// Initializes memory to `0xab` when `HX_HARDENING_MODE ==
	/// HX_HARDENING_MODE_DEBUG`.
	hxattr_unsafe hxinline hxallocator(void) {
#if (HX_HARDENING_MODE) == HX_HARDENING_MODE_DEBUG
		::memset(m_data_, 0xab, sizeof m_data_);
#endif
	}

	/// Returns the number of elements of `T` allocated. When `pow2` is true the
	/// number of elements is `1 << capacity()`.
	hxinline hxattr_nodiscard hxsize_t capacity(void) const { return fixed_capacity_; }

	/// Returns a pointer to a const and potentially uninitialized array of `T`.
	hxattr_unsafe hxinline hxattr_nodiscard const T_* data(void) const hxattr_lifetimebound { return reinterpret_cast<const T_*>(m_data_); }

	/// Returns a pointer to a potentially uninitialized array of `T`.
	hxattr_unsafe hxinline hxattr_nodiscard T_* data(void) hxattr_lifetimebound { return reinterpret_cast<T_*>(m_data_); }

	/// Ensures capacity. Will not reallocate. Provided for interface
	/// compatibility with the dynamic allocator.
	/// - `size` : The number of elements of type `T` to ensure are available.
	///   When `pow2` is true this is the exponent instead.
	/// - `allocator` : Ignored.
	/// - `alignment` : Ignored.
	hxinline hxconstexpr void reserve_storage(hxsize_t size_,
			hxslab_allocator_t allocator_=hxslab_allocator_current,
			hxalignment_t alignment_=hxalignment) const {
		(void)allocator_; (void)alignment_;
		// Expected to compile to nothing.
		hxassert_always(size_ == fixed_capacity_, "bad_reserve already sized");
	}

private:
	hxallocator(const hxallocator&) = delete;
	void operator=(const hxallocator&) = delete;

	// An anonymous union: Safe C++ treats it as storage that only the
	// `hxattr_unsafe` methods above touch, and it needs no initializer.
	union {
		alignas(T_) unsigned char m_data_[((pow2_ ? hxsize_t{1} : fixed_capacity_) << (pow2_ ? fixed_capacity_ : 0)) * hxsizeof<T_>()];
	};
};

/// `hxallocator<0>` - Capacity is set by first call to `reserve_storage` and
/// may not be extended. May be moved using `hxswap_memcpy`. When `pow2` is
/// true, capacity is interpreted as `1 << capacity`.
template<typename T_, bool pow2_>
class hxattr_owner(T_) hxallocator<T_, hxallocator_dynamic_capacity, pow2_> {
public:
	/// `value_t` - Publishes the value type.
	using value_t = T_;

	/// Does not allocate until `reserve_storage` is called.
	hxattr_unsafe hxinline hxallocator(void) {
		m_data_ = hxnull;
		m_capacity_ = 0;
	}

	/// Calls `hxfree` with any allocated memory.
	hxattr_unsafe hxinline ~hxallocator(void) {
		if(m_data_) {
			m_capacity_ = 0;
			hxfree(m_data_);
			m_data_ = hxnull;
		}
	}

	/// Returns the number of elements of `T` allocated. When `pow2` is true the
	/// number of elements is `1 << capacity()`.
	hxinline hxattr_nodiscard hxsize_t capacity(void) const { return m_capacity_; }

	/// Returns a pointer to a const and potentially uninitialized array of `T`.
	hxattr_unsafe hxinline const T_* data(void) const hxattr_lifetimebound { return m_data_; }

	/// Returns a pointer to a potentially uninitialized array of `T`.
	hxattr_unsafe hxinline T_* data(void) hxattr_lifetimebound { return m_data_; }

	/// Capacity is set by first call to `reserve_storage` and may not be
	/// modified.
	/// - `size` : The number of elements of type `T` to allocate space for.
	///   When `pow2` is true this is the exponent instead.
	/// - `allocator` : The memory manager ID to use for allocation. (default:
	///   `hxslab_allocator_current`)
	/// - `alignment` : The alignment to use for the allocation. (default:
	///   `hxalignment`)
	hxattr_unsafe hxinline void reserve_storage(hxsize_t size_,
			hxslab_allocator_t allocator_=hxslab_allocator_current,
			hxalignment_t alignment_=hxalignment) {
		if(size_ == m_capacity_) {
			return;
		}
		hxassert_always(m_capacity_ == 0, "bad_reserve already sized");
		const hxsize_t element_count_ = pow2_ ? (static_cast<hxsize_t>(1) << size_) : size_;
		m_data_ = static_cast<T_*>(
			hxmalloc_ext(sizeof(T_) * static_cast<size_t>(element_count_), allocator_, alignment_));
		m_capacity_ = size_;
	}

private:
	hxallocator(const hxallocator&) = delete;
	void operator=(const hxallocator&) = delete;

	hxsize_t m_capacity_ = 0;
	T_* m_data_ = hxnull;
};

HX_NS_END_
