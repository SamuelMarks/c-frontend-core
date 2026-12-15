/**
 * @file export.h
 * @brief Symbol visibility export macros and compiler format attributes for
 * cfc.
 */

#ifndef CFC_EXPORT_H
#define CFC_EXPORT_H

/* clang-format off */
#include <stddef.h>
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#if defined(__DOXYGEN__)
/** @brief Public API symbol visibility macro. */
#define CFC_EXPORT
#elif defined(_WIN32) || defined(_WIN64) || defined(__CYGWIN__)
#if defined(CFC_BUILD_SHARED)
#if defined(CFC_EXPORTS)
/** @brief Public API symbol export macro for Windows DLL builds. */
#define CFC_EXPORT __declspec(dllexport)
#else
/** @brief Public API symbol import macro for Windows DLL consumers. */
#define CFC_EXPORT __declspec(dllimport)
#endif
#elif defined(CFC_USE_SHARED)
/** @brief Public API symbol import macro for explicit shared consumers. */
#define CFC_EXPORT __declspec(dllimport)
#else
/** @brief Public API symbol visibility macro for static Windows builds. */
#define CFC_EXPORT
#endif
#elif (defined(__GNUC__) && __GNUC__ >= 4) || defined(__clang__)
/** @brief Public API symbol default visibility attribute for ELF/Mach-O. */
#define CFC_EXPORT __attribute__((visibility("default")))
#else
/** @brief Public API symbol visibility fallback macro. */
#define CFC_EXPORT
#endif

#if !defined(__DOXYGEN__) && (defined(__GNUC__) || defined(__clang__))
#if defined(__MINGW_PRINTF_FORMAT)
/**
 * @brief Marks a printf-like function for compile-time format checking.
 * @param fmt_idx 1-based index of the format string parameter.
 * @param arg_idx 1-based index of the first variadic argument.
 */
#define CFC_PRINTF_ATTR(fmt_idx, arg_idx)                                      \
  __attribute__((__format__(__MINGW_PRINTF_FORMAT, fmt_idx, arg_idx)))
#elif (defined(__MINGW32__) || defined(__MINGW64__)) &&                        \
    (defined(_UCRT) ||                                                         \
     (defined(__USE_MINGW_ANSI_STDIO) && __USE_MINGW_ANSI_STDIO))
/**
 * @brief Marks a printf-like function for compile-time format checking.
 * @param fmt_idx 1-based index of the format string parameter.
 * @param arg_idx 1-based index of the first variadic argument.
 */
#define CFC_PRINTF_ATTR(fmt_idx, arg_idx)                                      \
  __attribute__((__format__(__gnu_printf__, fmt_idx, arg_idx)))
#else
/**
 * @brief Marks a printf-like function for compile-time format checking.
 * @param fmt_idx 1-based index of the format string parameter.
 * @param arg_idx 1-based index of the first variadic argument.
 */
#define CFC_PRINTF_ATTR(fmt_idx, arg_idx)                                      \
  __attribute__((__format__(__printf__, fmt_idx, arg_idx)))
#endif
#else
/**
 * @brief Fallback no-op printf format checking attribute.
 * @param fmt_idx 1-based index of the format string parameter.
 * @param arg_idx 1-based index of the first variadic argument.
 */
#define CFC_PRINTF_ATTR(fmt_idx, arg_idx)
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_EXPORT_H */
