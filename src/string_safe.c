/**
 * @file string_safe.c
 * @brief Bounds-checked Safe CRT & ANSI C89 string/memory primitives and
 * allocator-aware string duplication functions.
 */

/* clang-format off */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "c89stringutils_string_extras.h"
#include "cfc/string_safe.h"
/* clang-format on */

#ifdef cfc_sprintf_s
#undef cfc_sprintf_s
#endif

CFC_NO_DISCARD cfc_error_e cfc_memcpy_s(void *dst, size_t dst_cap,
                                        const void *src, size_t count) {
  if (dst == NULL || src == NULL) {
    return CFC_ERR_INVAL;
  }
  if (count > dst_cap) {
    return CFC_ERR_OVERFLOW;
  }
  if (count > 0) {
#if defined(_MSC_VER) && (_MSC_VER >= 1400)
    if (memcpy_s(dst, dst_cap, src, count) != 0) {
      return CFC_ERR_OVERFLOW;
    }
#else
    memcpy(dst, src, count);
#endif
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_strlen_s(const char *str, size_t max_len,
                                        size_t *out_len) {
  size_t i;
  if (str == NULL || out_len == NULL) {
    return CFC_ERR_INVAL;
  }
  i = 0;
  while (i < max_len) {
    if (str[i] == '\0') {
      *out_len = i;
      return CFC_OK;
    }
    i += 1;
  }
  *out_len = max_len;
  return CFC_ERR_OVERFLOW;
}

CFC_NO_DISCARD cfc_error_e cfc_strcpy_s(char *dst, size_t dst_cap,
                                        const char *src) {
  cfc_error_e rc;
  size_t src_len;
  if (dst == NULL || src == NULL || dst_cap == 0) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_strlen_s(src, dst_cap, &src_len);
  if (rc != CFC_OK) {
    dst[0] = '\0';
    return rc;
  }
#if defined(_MSC_VER) && (_MSC_VER >= 1400)
  if (strcpy_s(dst, dst_cap, src) != 0) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
#else
  memcpy(dst, src, src_len + 1);
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_strncpy_s(char *dst, size_t dst_cap,
                                         const char *src, size_t max_chars) {
  size_t copy_len;
  if (dst == NULL || src == NULL || dst_cap == 0) {
    return CFC_ERR_INVAL;
  }
  copy_len = 0;
  while (copy_len < max_chars && src[copy_len] != '\0') {
    copy_len += 1;
  }
  if (copy_len >= dst_cap) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
#if defined(_MSC_VER) && (_MSC_VER >= 1400)
  if (strncpy_s(dst, dst_cap, src, copy_len) != 0) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
#else
  if (copy_len > 0) {
    memcpy(dst, src, copy_len);
  }
  dst[copy_len] = '\0';
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_strcat_s(char *dst, size_t dst_cap,
                                        const char *src) {
  cfc_error_e rc;
  size_t dst_len;
  size_t src_len;
  if (dst == NULL || src == NULL || dst_cap == 0) {
    return CFC_ERR_INVAL;
  }
  dst_len = 0;
  while (dst_len < dst_cap && dst[dst_len] != '\0') {
    dst_len += 1;
  }
  if (dst_len == dst_cap) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_strlen_s(src, dst_cap - dst_len, &src_len);
  if (rc != CFC_OK) {
    return rc;
  }
#if defined(_MSC_VER) && (_MSC_VER >= 1400)
  if (strcat_s(dst, dst_cap, src) != 0) {
    return CFC_ERR_OVERFLOW;
  }
#else
  memcpy(dst + dst_len, src, src_len + 1);
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_sprintf_s(char *dst, size_t dst_cap,
                                         const char *fmt, ...) {
  va_list ap;
  int written;
  if (dst == NULL || fmt == NULL || dst_cap == 0) {
    return CFC_ERR_INVAL;
  }
  va_start(ap, fmt);
#if defined(_MSC_VER) && (_MSC_VER >= 1400)
  written = _vsnprintf_s(dst, dst_cap, _TRUNCATE, fmt, ap);
  va_end(ap);
  if (written < 0 || (size_t)written >= dst_cap) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
#else
  written = c89stringutils_vsnprintf(dst, dst_cap, fmt, ap);
  va_end(ap);
  if ((size_t)written >= dst_cap) {
    dst[0] = '\0';
    return CFC_ERR_OVERFLOW;
  }
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_strdup(const cfc_allocator_t *alloc,
                                      const char *src, char **out_str) {
  size_t len;
  if (src == NULL || out_str == NULL) {
    return CFC_ERR_INVAL;
  }
  len = strlen(src);
  return cfc_strndup(alloc, src, len, out_str);
}

CFC_NO_DISCARD cfc_error_e cfc_strndup(const cfc_allocator_t *alloc,
                                       const char *src, size_t max_len,
                                       char **out_str) {
  cfc_error_e rc;
  size_t copy_len;
  void *buf;
  char *str;
  if (src == NULL || out_str == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_str = NULL;
  if (max_len == (size_t)-1) {
    return CFC_ERR_OVERFLOW;
  }
  copy_len = 0;
  while (copy_len < max_len && src[copy_len] != '\0') {
    copy_len += 1;
  }
  rc = cfc_alloc_malloc(alloc, copy_len + 1, &buf);
  if (rc != CFC_OK) {
    return rc;
  }
  str = (char *)buf;
  if (copy_len > 0) {
    memcpy(str, src, copy_len);
  }
  str[copy_len] = '\0';
  *out_str = str;
  return CFC_OK;
}
