/**
 * @file memory.h
 * @brief Injectable allocator vtable, overflow-checked memory helpers, and OOM
 * fault-injection test seams.
 */

#ifndef CFC_MEMORY_H
#define CFC_MEMORY_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Custom malloc callback signature returning cfc_error_e.
 * @param ctx Opaque user allocator context pointer.
 * @param size Number of bytes requested (guaranteed >= 1 by cfc_alloc_malloc).
 * @param out_ptr Non-NULL pointer receiving allocated block address.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on allocation failure.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_malloc_fn)(void *ctx, size_t size, void **out_ptr);

/**
 * @brief Custom realloc callback signature returning cfc_error_e.
 * @param ctx Opaque user allocator context pointer.
 * @param ptr Existing allocation pointer (or NULL for fresh allocation).
 * @param new_size Requested new allocation byte size (guaranteed >= 1).
 * @param out_ptr Non-NULL pointer receiving resized block address.
 * @return CFC_OK on success, or CFC_ERR_NOMEM on allocation failure.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_realloc_fn)(void *ctx,
                                                            void *ptr,
                                                            size_t new_size,
                                                            void **out_ptr);

/**
 * @brief Custom free callback signature returning cfc_error_e.
 * @param ctx Opaque user allocator context pointer.
 * @param ptr Non-NULL pointer previously allocated by this allocator.
 * @return CFC_OK on success, or an error code if deallocation fails.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_free_fn)(void *ctx, void *ptr);

/**
 * @brief Pluggable memory allocator virtual method table.
 */
typedef struct cfc_allocator {
  /** @brief Opaque user context forwarded to allocation callbacks. */
  void *ctx;
  /** @brief Allocation function pointer. */
  cfc_malloc_fn malloc_fn;
  /** @brief Reallocation function pointer. */
  cfc_realloc_fn realloc_fn;
  /** @brief Deallocation function pointer. */
  cfc_free_fn free_fn;
} cfc_allocator_t;

/**
 * @brief Sets or resets the process-wide default allocator.
 * @param alloc Custom allocator vtable to copy, or NULL to restore the CRT
 * default allocator.
 * @return CFC_OK on success, or CFC_ERR_INVAL if alloc has any NULL callback.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_allocator_set_default(const cfc_allocator_t *alloc);

/**
 * @brief Copies the active process-wide default allocator into out_alloc.
 * @param out_alloc Non-NULL output struct receiving the active allocator.
 * @return CFC_OK on success, or CFC_ERR_INVAL if out_alloc is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_allocator_get_default(cfc_allocator_t *out_alloc);

/**
 * @brief Allocates uninitialized memory using alloc (or default if NULL).
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param size Requested allocation size in bytes (0 allocates 1 byte).
 * @param out_ptr Non-NULL output pointer receiving the allocated address.
 * @return CFC_OK on success, CFC_ERR_INVAL if out_ptr or vtable is invalid, or
 * CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_alloc_malloc(const cfc_allocator_t *alloc, size_t size, void **out_ptr);

/**
 * @brief Allocates zero-initialized array memory with overflow protection.
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param count Number of elements to allocate.
 * @param size Size of each element in bytes.
 * @param out_ptr Non-NULL output pointer receiving the zeroed block address.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW if count * size overflows size_t,
 * CFC_ERR_INVAL on invalid args, or CFC_ERR_NOMEM on OOM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_alloc_calloc(
    const cfc_allocator_t *alloc, size_t count, size_t size, void **out_ptr);

/**
 * @brief Resizes an existing memory allocation using alloc (or default).
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param ptr Existing pointer to resize (NULL behaves like cfc_alloc_malloc).
 * @param new_size New byte size requested (0 allocates 1 byte).
 * @param out_ptr Non-NULL output pointer receiving the resized block address.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid args, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_alloc_realloc(
    const cfc_allocator_t *alloc, void *ptr, size_t new_size, void **out_ptr);

/**
 * @brief Frees a raw pointer using alloc (or default); NULL ptr is a safe
 * no-op.
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param ptr Pointer to free (may be NULL).
 * @return CFC_OK on success, or CFC_ERR_INVAL if alloc has a NULL free_fn.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_alloc_free_ptr(const cfc_allocator_t *alloc, void *ptr);

/**
 * @brief Frees *ptr using alloc (or default) and nullifies *ptr = NULL.
 * @param alloc Optional custom allocator vtable (NULL uses default allocator).
 * @param ptr Non-NULL address of a void* pointer variable to free and clear.
 * @return CFC_OK on success, or CFC_ERR_INVAL if ptr is NULL or alloc invalid.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_alloc_free(const cfc_allocator_t *alloc, void **ptr);

/**
 * @brief Allocates uninitialized memory from the active default allocator.
 * @param size Requested allocation size in bytes.
 * @param out_ptr Non-NULL output pointer receiving the allocated address.
 * @return CFC_OK on success, CFC_ERR_INVAL if out_ptr is NULL, or
 * CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_malloc(size_t size, void **out_ptr);

/**
 * @brief Allocates zero-initialized array memory from the default allocator.
 * @param count Number of elements to allocate.
 * @param size Size of each element in bytes.
 * @param out_ptr Non-NULL output pointer receiving the zeroed block address.
 * @return CFC_OK on success, CFC_ERR_OVERFLOW, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_calloc(size_t count, size_t size,
                                                 void **out_ptr);

/**
 * @brief Resizes an allocation using the active default allocator.
 * @param ptr Existing allocation pointer (or NULL).
 * @param new_size New byte size requested.
 * @param out_ptr Non-NULL output pointer receiving the resized block address.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_realloc(void *ptr, size_t new_size,
                                                  void **out_ptr);

/**
 * @brief Frees a raw pointer using the default allocator (NULL is a no-op).
 * @param ptr Pointer to free (may be NULL).
 * @return CFC_OK on success.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_free_ptr(void *ptr);

/**
 * @brief Frees *ptr using the default allocator and sets *ptr = NULL.
 * @param ptr Non-NULL address of a void* variable to free and clear.
 * @return CFC_OK on success, or CFC_ERR_INVAL if ptr is NULL.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_free(void **ptr);

#if defined(CFC_TESTING) || defined(__DOXYGEN__)
/**
 * @brief Configures deterministic OOM fault injection on the CRT allocator.
 * @param enable Non-zero to arm OOM injection, 0 to disarm.
 * @param fail_after_n Number of successful allocations permitted before failing
 * with CFC_ERR_NOMEM (0 fails on the very next allocation; negative values are
 * rejected with CFC_ERR_INVAL).
 * @return CFC_OK on success, or CFC_ERR_INVAL if enable != 0 and fail_after_n <
 * 0.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mock_alloc_set(int enable,
                                                         int fail_after_n);

/**
 * @brief Disarms deterministic OOM fault injection on the CRT allocator.
 * @return CFC_OK always.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mock_alloc_reset(void);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_MEMORY_H */
