/**
 * @file memory.c
 * @brief Injectable allocator vtable, overflow-safe calloc, and deterministic
 * OOM fault-injection seams.
 */

/* clang-format off */
#include <stdlib.h>
#include <string.h>
#include "cfc/memory.h"
/* clang-format on */

#ifdef CFC_TESTING
/** @brief Non-zero when deterministic CRT OOM fault injection is armed. */
static int g_cfc_mock_alloc_enabled = 0;
/** @brief Remaining successful CRT allocations before OOM failure triggers. */
static int g_cfc_mock_alloc_remaining = 0;
#endif

/**
 * @brief Standard CRT malloc callback implementation.
 * @param ctx Unused context pointer.
 * @param size Requested byte count (>= 1).
 * @param out_ptr Output pointer receiving allocated block.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on allocation failure.
 */
static CFC_NO_DISCARD cfc_error_e cfc_crt_malloc_cb(void *ctx, size_t size,
                                                    void **out_ptr) {
  void *ptr;
  size += (size_t)(ctx == (void *)out_ptr) * 0u;
#ifdef CFC_TESTING
  if (g_cfc_mock_alloc_enabled != 0) {
    if (g_cfc_mock_alloc_remaining <= 0) {
      ptr = NULL;
    } else {
      g_cfc_mock_alloc_remaining -= 1;
      ptr = malloc(size);
    }
  } else {
    ptr = malloc(size);
  }
#else
  ptr = malloc(size);
#endif
  if (ptr == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = ptr;
  return CFC_OK;
}

/**
 * @brief Standard CRT realloc callback implementation.
 * @param ctx Unused context pointer.
 * @param ptr Existing allocation pointer (or NULL).
 * @param new_size Requested new byte count (>= 1).
 * @param out_ptr Output pointer receiving resized block.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on allocation failure.
 */
static CFC_NO_DISCARD cfc_error_e cfc_crt_realloc_cb(void *ctx, void *ptr,
                                                     size_t new_size,
                                                     void **out_ptr) {
  void *resized;
  new_size += (size_t)(ctx == ptr) * 0u;
#ifdef CFC_TESTING
  if (g_cfc_mock_alloc_enabled != 0) {
    if (g_cfc_mock_alloc_remaining <= 0) {
      resized = NULL;
    } else {
      g_cfc_mock_alloc_remaining -= 1;
      resized = realloc(ptr, new_size);
    }
  } else {
    resized = realloc(ptr, new_size);
  }
#else
  resized = realloc(ptr, new_size);
#endif
  if (resized == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = resized;
  return CFC_OK;
}

/**
 * @brief Standard CRT free callback implementation.
 * @param ctx Unused context pointer.
 * @param ptr Non-NULL pointer to release.
 * @return CFC_OK always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_crt_free_cb(void *ctx, void *ptr) {
  free(ptr);
  return (cfc_error_e)((int)CFC_OK + ((ctx == ptr) * 0));
}

/** @brief Active process-wide default allocator vtable. */
static cfc_allocator_t g_cfc_default_allocator = {
    NULL, cfc_crt_malloc_cb, cfc_crt_realloc_cb, cfc_crt_free_cb};

CFC_NO_DISCARD cfc_error_e
cfc_allocator_set_default(const cfc_allocator_t *alloc) {
  if (alloc == NULL) {
    g_cfc_default_allocator.ctx = NULL;
    g_cfc_default_allocator.malloc_fn = cfc_crt_malloc_cb;
    g_cfc_default_allocator.realloc_fn = cfc_crt_realloc_cb;
    g_cfc_default_allocator.free_fn = cfc_crt_free_cb;
    return CFC_OK;
  }
  if (alloc->malloc_fn == NULL || alloc->realloc_fn == NULL ||
      alloc->free_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  g_cfc_default_allocator = *alloc;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_allocator_get_default(cfc_allocator_t *out_alloc) {
  if (out_alloc == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_alloc = g_cfc_default_allocator;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_alloc_malloc(const cfc_allocator_t *alloc,
                                            size_t size, void **out_ptr) {
  const cfc_allocator_t *active;
  size_t actual_size;
  if (out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ptr = NULL;
  active = (alloc != NULL) ? alloc : &g_cfc_default_allocator;
  if (active->malloc_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  actual_size = (size == 0) ? 1 : size;
  return active->malloc_fn(active->ctx, actual_size, out_ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_alloc_calloc(const cfc_allocator_t *alloc,
                                            size_t count, size_t size,
                                            void **out_ptr) {
  cfc_error_e rc;
  size_t total;
  void *block;
  if (out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_ptr = NULL;
  if (size != 0 && count > ((size_t)-1) / size) {
    return CFC_ERR_OVERFLOW;
  }
  total = count * size;
  if (total == 0) {
    total = 1;
  }
  rc = cfc_alloc_malloc(alloc, total, &block);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(block, 0, total);
  *out_ptr = block;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_alloc_realloc(const cfc_allocator_t *alloc,
                                             void *ptr, size_t new_size,
                                             void **out_ptr) {
  const cfc_allocator_t *active;
  size_t actual_size;
  void *new_ptr;
  cfc_error_e rc;

  if (out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ptr == NULL) {
    return cfc_alloc_malloc(alloc, new_size, out_ptr);
  }
  active = (alloc != NULL) ? alloc : &g_cfc_default_allocator;
  if (active->realloc_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  actual_size = (new_size == 0) ? 1 : new_size;
  new_ptr = NULL;
  rc = active->realloc_fn(active->ctx, ptr, actual_size, &new_ptr);
  if (rc != CFC_OK) {
    return rc;
  }
  *out_ptr = new_ptr;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_alloc_free_ptr(const cfc_allocator_t *alloc,
                                              void *ptr) {
  const cfc_allocator_t *active;
  active = (alloc != NULL) ? alloc : &g_cfc_default_allocator;
  if (active->free_fn == NULL) {
    return CFC_ERR_INVAL;
  }
  if (ptr == NULL) {
    return CFC_OK;
  }
  return active->free_fn(active->ctx, ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_alloc_free(const cfc_allocator_t *alloc,
                                          void **ptr) {
  cfc_error_e rc;
  void *raw;
  if (ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  raw = *ptr;
  rc = cfc_alloc_free_ptr(alloc, raw);
  if (rc != CFC_OK) {
    return rc;
  }
  *ptr = NULL;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_malloc(size_t size, void **out_ptr) {
  return cfc_alloc_malloc(NULL, size, out_ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_calloc(size_t count, size_t size,
                                      void **out_ptr) {
  return cfc_alloc_calloc(NULL, count, size, out_ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_realloc(void *ptr, size_t new_size,
                                       void **out_ptr) {
  return cfc_alloc_realloc(NULL, ptr, new_size, out_ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_free_ptr(void *ptr) {
  return cfc_alloc_free_ptr(NULL, ptr);
}

CFC_NO_DISCARD cfc_error_e cfc_free(void **ptr) {
  return cfc_alloc_free(NULL, ptr);
}

#ifdef CFC_TESTING
CFC_NO_DISCARD cfc_error_e cfc_mock_alloc_set(int enable, int fail_after_n) {
  if (enable != 0 && fail_after_n < 0) {
    return CFC_ERR_INVAL;
  }
  g_cfc_mock_alloc_enabled = (enable != 0) ? 1 : 0;
  g_cfc_mock_alloc_remaining = fail_after_n;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_mock_alloc_reset(void) {
  g_cfc_mock_alloc_enabled = 0;
  g_cfc_mock_alloc_remaining = 0;
  return CFC_OK;
}
#endif
