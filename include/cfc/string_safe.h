/**
 * @file string_safe.h
 * @brief Bounds-checked C89 & MSVC Safe CRT string/memory primitives and
 * allocator-aware string duplication helpers.
 */

#ifndef CFC_STRING_SAFE_H
#define CFC_STRING_SAFE_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Bounds-checked memory copy using MSVC memcpy_s or C89 memcpy.
 * @param dst Non-NULL destination buffer.
 * @param dst_cap Total capacity of dst in bytes.
 * @param src Non-NULL source buffer (when count > 0; checked unconditionally).
 * @param count Number of bytes to copy.
 * @return CFC_OK on success, CFC_ERR_INVAL if dst or src is NULL, or
 * CFC_ERR_OVERFLOW if count > dst_cap.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_memcpy_s(void *dst, size_t dst_cap,
                                                   const void *src,
                                                   size_t count);

/**
 * @brief Bounds-checked NUL-terminated string copy.
 * @param dst Non-NULL destination character buffer.
 * @param dst_cap Total capacity of dst in bytes (must be >= strlen(src) + 1).
 * @param src Non-NULL NUL-terminated source string.
 * @return CFC_OK on success, CFC_ERR_INVAL if dst or src is NULL or dst_cap ==
 * 0, or CFC_ERR_OVERFLOW if src does not fit in dst_cap (dst[0] is set to
 * '\0').
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strcpy_s(char *dst, size_t dst_cap,
                                                   const char *src);

/**
 * @brief Bounds-checked bounded string copy up to max_chars characters.
 * @param dst Non-NULL destination character buffer.
 * @param dst_cap Total capacity of dst in bytes (must be >= 1).
 * @param src Non-NULL NUL-terminated source string.
 * @param max_chars Maximum number of non-NUL characters to copy from src.
 * @return CFC_OK on success, CFC_ERR_INVAL if dst or src is NULL or dst_cap ==
 * 0, or CFC_ERR_OVERFLOW if copied length + 1 exceeds dst_cap (dst[0] set to
 * '\0').
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strncpy_s(char *dst, size_t dst_cap,
                                                    const char *src,
                                                    size_t max_chars);

/**
 * @brief Bounds-checked NUL-terminated string concatenation.
 * @param dst Non-NULL destination character buffer containing an existing
 * NUL-terminated string within dst_cap.
 * @param dst_cap Total capacity of dst in bytes.
 * @param src Non-NULL NUL-terminated source string to append.
 * @return CFC_OK on success, CFC_ERR_INVAL if dst/src is NULL, dst_cap == 0, or
 * dst lacks a NUL terminator within dst_cap, or CFC_ERR_OVERFLOW if the
 * concatenated result does not fit in dst_cap.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strcat_s(char *dst, size_t dst_cap,
                                                   const char *src);

/**
 * @brief Bounded string length computation scanning at most max_len bytes.
 * @param str Non-NULL character buffer to inspect.
 * @param max_len Maximum number of characters to scan before stopping.
 * @param out_len Non-NULL output pointer receiving the bounded string length.
 * @return CFC_OK if a NUL terminator was found within max_len bytes,
 * CFC_ERR_INVAL if str or out_len is NULL, or CFC_ERR_OVERFLOW if no NUL
 * terminator was found within max_len bytes (*out_len is set to max_len).
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strlen_s(const char *str,
                                                   size_t max_len,
                                                   size_t *out_len);

/**
 * @brief Bounds-checked formatted string writer rejecting silent truncation.
 * @param dst Non-NULL destination character buffer.
 * @param dst_cap Total capacity of dst in bytes (must be >= 1).
 * @param fmt Non-NULL printf-compatible format string.
 * @param ... Variadic format arguments matching fmt.
 * @return CFC_OK on success, CFC_ERR_INVAL if dst or fmt is NULL or dst_cap ==
 * 0, or CFC_ERR_OVERFLOW if formatted output exceeds dst_cap - 1 (dst[0] =
 * '\0').
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_sprintf_s(char *dst, size_t dst_cap,
                                                    const char *fmt, ...)
    CFC_PRINTF_ATTR(3, 4);

#if !defined(__DOXYGEN__) && defined(__GNUC__) && !defined(__clang__)
#define cfc_sprintf_s __extension__ cfc_sprintf_s
#endif

/**
 * @brief Duplicates a NUL-terminated string using alloc (or default allocator).
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param src Non-NULL NUL-terminated source string.
 * @param out_str Non-NULL output pointer receiving the newly allocated copy.
 * @return CFC_OK on success, CFC_ERR_INVAL if src or out_str is NULL, or
 * CFC_ERR_NOMEM on allocation failure.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strdup(const cfc_allocator_t *alloc,
                                                 const char *src,
                                                 char **out_str);

/**
 * @brief Duplicates at most max_len bytes of src with guaranteed NUL
 * terminator.
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param src Non-NULL source string.
 * @param max_len Maximum number of characters to copy from src.
 * @param out_str Non-NULL output pointer receiving the newly allocated copy.
 * @return CFC_OK on success, CFC_ERR_INVAL if src or out_str is NULL,
 * CFC_ERR_OVERFLOW if max_len + 1 overflows size_t, or CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_strndup(const cfc_allocator_t *alloc,
                                                  const char *src,
                                                  size_t max_len,
                                                  char **out_str);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_STRING_SAFE_H */
