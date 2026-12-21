// Fixed-size array helpers: element-wise copy/fill and sized memcpy wrappers.
// The array extent is deduced from the argument type, so a length can be
// checked against the real storage in debug builds.
#pragma once

#include <cassert>
#include <cstddef>
#include <cstring>

// ---- element-wise copies (use operator=, safe for non-trivial T) ----------

template <typename T, std::size_t Len>
inline void ArrayCopy(T (&to)[Len], const T (&from)[Len])
{
	for (std::size_t k = 0; k < Len; ++k)
		to[k] = from[k];
}

// Copy the first `count` elements; the destination must hold that many.
template <typename T, std::size_t Len>
inline void ArrayCopy(T (&to)[Len], const T (&from)[Len], std::size_t count)
{
	assert(count <= Len);
	for (std::size_t k = 0; k < count; ++k)
		to[k] = from[k];
}

// Array source, raw-pointer destination.
template <typename T, std::size_t Len>
inline void ArrayCopy(T* to, const T (&from)[Len], std::size_t count)
{
	assert(count <= Len);
	for (std::size_t k = 0; k < count; ++k)
		to[k] = from[k];
}

// Raw-pointer source, array destination.
template <typename T, std::size_t Len>
inline void ArrayCopy(T (&to)[Len], const T* from, std::size_t count)
{
	assert(count <= Len);
	for (std::size_t k = 0; k < count; ++k)
		to[k] = from[k];
}

// Two-dimensional arrays, row by row.
template <typename T, std::size_t Rows, std::size_t Cols>
inline void ArrayCopy2(T (&to)[Rows][Cols], const T (&from)[Rows][Cols])
{
	for (std::size_t r = 0; r < Rows; ++r)
		for (std::size_t c = 0; c < Cols; ++c)
			to[r][c] = from[r][c];
}

// Assign `value` (converted to T) to every element. Returns the array address.
template <typename T, std::size_t Len>
inline void* ArraySet(T (&to)[Len], unsigned char value)
{
	for (std::size_t k = 0; k < Len; ++k)
		to[k] = value;
	return to;
}

// ---- byte-wise wrappers -------------------------------------------------

// Fill the whole array with a byte value.
template <typename T, std::size_t Len>
inline void* MemSet(T (&to)[Len], unsigned char value)
{
	return std::memset(to, value, sizeof(T) * Len);
}

// Copy `bytes` bytes from a raw pointer into an array.
template <typename T, std::size_t Len>
inline void* MemCpy(T (&to)[Len], const T* from, std::size_t bytes)
{
	assert(bytes <= sizeof(T) * Len);
	return std::memcpy(to, from, bytes);
}

// Fill a whole array from an untyped source.
template <typename T, std::size_t Len>
inline void* MemCpy(T (&to)[Len], const void* from)
{
	return std::memcpy(to, from, sizeof(T) * Len);
}

// Copy a whole array to an untyped destination.
template <typename T, std::size_t Len>
inline void* MemCpy(void* to, const T (&from)[Len])
{
	return std::memcpy(to, from, sizeof(T) * Len);
}

// Copy `bytes` bytes out of an array through a typed pointer.
template <typename T, std::size_t Len>
inline void* MemCpy(T* to, const T (&from)[Len], std::size_t bytes)
{
	assert(bytes <= sizeof(T) * Len);
	return std::memcpy(to, from, bytes);
}

// Array to array, whole.
template <typename T, std::size_t Len>
inline void* MemCpy(T (&to)[Len], const T (&from)[Len])
{
	return std::memcpy(to, from, sizeof(T) * Len);
}

// Array to array, first `bytes` bytes.
template <typename T, std::size_t Len>
inline void* MemCpy(T (&to)[Len], const T (&from)[Len], std::size_t bytes)
{
	assert(bytes <= sizeof(T) * Len);
	return std::memcpy(to, from, bytes);
}

// Two-dimensional array copies.
template <typename T, std::size_t Rows, std::size_t Cols>
inline void* MemCpy2(T (&to)[Rows][Cols], const T (&from)[Rows][Cols])
{
	return std::memcpy(to, from, sizeof(T) * Rows * Cols);
}

template <typename T, std::size_t Rows, std::size_t Cols>
inline void* MemCpy2(T (&to)[Rows][Cols], const T (&from)[Rows][Cols], std::size_t bytes)
{
	assert(bytes <= sizeof(T) * Rows * Cols);
	return std::memcpy(to, from, bytes);
}
