/**
 * @file test_oom_common.c
 * @brief Implementation of greatest.h tracked OOM allocator bridges, enum
 * string formatter, and LIFO DEFER cleanup helpers.
 */

/* clang-format off */
#include "test_oom_common.h"
#if !defined(CFC_NO_ROOM) || !defined(CFC_NO_PREFERENCES) || !defined(CFC_NO_I18N)
#include "c_cdd/json_dom.h"
#endif
#if !defined(CFC_NO_ROOM) && defined(C_ORM_TEST_ALLOCATOR)
#include "c_orm_meta.h"
#endif
/* clang-format on */

/** @brief Shared greatest_allocator_t bound to greatest's global OOM state. */
static greatest_allocator_t g_cfc_greatest_oom_vtable;

/**
 * @brief Allocates tracked heap memory through greatest's OOM allocator.
 * @param ctx Optional greatest_allocator_t pointer (NULL uses TRACK_ALLOC).
 * @param size Requested byte count.
 * @param out_ptr Non-NULL output pointer receiving allocated block.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid args, or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_greatest_oom_malloc_cb(void *ctx,
                                                             size_t size,
                                                             void **out_ptr) {
  const greatest_allocator_t *al = (const greatest_allocator_t *)ctx;
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  if (al != NULL && al->alloc_fn != NULL) {
    grc = al->alloc_fn(size, al->udata, out_ptr);
  } else {
    grc = TRACK_ALLOC(size, out_ptr);
  }
  if (grc == GREATEST_ERR_SUCCESS) {
    return CFC_OK;
  }
  if (grc == GREATEST_ERR_OUT_OF_MEMORY) {
    return CFC_ERR_NOMEM;
  }
  return CFC_ERR_OVERFLOW;
}

/**
 * @brief Resizes tracked heap memory through greatest's OOM allocator.
 * @param ctx Optional greatest_allocator_t pointer (NULL uses TRACK_REALLOC).
 * @param ptr Existing tracked pointer (or NULL).
 * @param new_size New byte size requested.
 * @param out_ptr Non-NULL output pointer receiving resized block.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid/untracked ptr, or
 * CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e cfc_greatest_oom_realloc_cb(void *ctx,
                                                              void *ptr,
                                                              size_t new_size,
                                                              void **out_ptr) {
  const greatest_allocator_t *al = (const greatest_allocator_t *)ctx;
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (out_ptr == NULL) {
    return CFC_ERR_INVAL;
  }
  if (al != NULL && al->realloc_fn != NULL) {
    grc = al->realloc_fn(ptr, new_size, al->udata, out_ptr);
  } else {
    grc = TRACK_REALLOC(ptr, new_size, out_ptr);
  }
  if (grc == GREATEST_ERR_SUCCESS) {
    return CFC_OK;
  }
  if (grc == GREATEST_ERR_OUT_OF_MEMORY) {
    return CFC_ERR_NOMEM;
  }
  return CFC_ERR_INVAL;
}

/**
 * @brief Releases tracked heap memory through greatest's OOM allocator.
 * @param ctx Optional greatest_allocator_t pointer (NULL uses TRACK_FREE).
 * @param ptr Tracked pointer to free.
 * @return CFC_OK on success, or CFC_ERR_INVAL on double/untracked free.
 */
static CFC_NO_DISCARD cfc_error_e cfc_greatest_oom_free_cb(void *ctx,
                                                           void *ptr) {
  const greatest_allocator_t *al = (const greatest_allocator_t *)ctx;
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (al != NULL && al->free_fn != NULL) {
    grc = al->free_fn(ptr, al->udata);
  } else {
    grc = TRACK_FREE(ptr);
  }
  return grc == GREATEST_ERR_SUCCESS ? CFC_OK : CFC_ERR_INVAL;
}

NO_DISCARD greatest_err_t cfc_greatest_error_str(int value,
                                                 const char **out_str) {
  cfc_error_e rc = CFC_OK;

  if (out_str == NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  rc = cfc_error_string((cfc_error_e)value, out_str);
  return rc == CFC_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_oom_rc(cfc_error_e rc) {
  if (rc == CFC_OK) {
    return GREATEST_ERR_SUCCESS;
  }
  if (rc == CFC_ERR_NOMEM) {
    return GREATEST_ERR_OUT_OF_MEMORY;
  }
  return GREATEST_ERR_FAILURE;
}

CFC_NO_DISCARD cfc_error_e
cfc_greatest_oom_allocator_init(cfc_allocator_t *out_alloc) {
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (out_alloc == NULL) {
    return CFC_ERR_INVAL;
  }
  grc = greatest_oom_get_allocator(&g_cfc_greatest_oom_vtable);
  if (grc != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_INVAL;
  }
  out_alloc->ctx = &g_cfc_greatest_oom_vtable;
  out_alloc->malloc_fn = cfc_greatest_oom_malloc_cb;
  out_alloc->realloc_fn = cfc_greatest_oom_realloc_cb;
  out_alloc->free_fn = cfc_greatest_oom_free_cb;
  return CFC_OK;
}

NO_DISCARD greatest_err_t cfc_greatest_oom_install_default(void) {
  cfc_allocator_t alloc;
  cfc_error_e rc = CFC_OK;

  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return GREATEST_ERR_FAILURE;
  }
  rc = cfc_allocator_set_default(&alloc);
  return rc == CFC_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_oom_uninstall_default(void) {
  cfc_error_e rc = cfc_allocator_set_default(NULL);
  return rc == CFC_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_oom_uninstall_defer_cb(void *udata) {
  const cfc_allocator_t *restore = (const cfc_allocator_t *)udata;
  cfc_error_e rc = cfc_allocator_set_default(restore);
  return rc == CFC_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

#if !defined(CFC_NO_ROOM) || !defined(CFC_NO_PREFERENCES) ||                   \
    !defined(CFC_NO_I18N)
void *cfc_greatest_cdd_oom_malloc(size_t sz) {
  void *p = NULL;
  greatest_err_t rc = TRACK_ALLOC(sz, &p);
  return rc == GREATEST_ERR_SUCCESS ? p : NULL;
}

void cfc_greatest_cdd_oom_free(void *p) {
  greatest_err_t rc = TRACK_FREE(p);
  if (rc != GREATEST_ERR_SUCCESS) {
    return;
  }
}

NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_install(void) {
  cdd_c_error_t rc = cdd_json_set_allocation_functions(
      cfc_greatest_cdd_oom_malloc, cfc_greatest_cdd_oom_free);
  return rc == CDD_C_SUCCESS ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_uninstall(void) {
  cdd_c_error_t rc = cdd_json_set_allocation_functions(NULL, NULL);
  return rc == CDD_C_SUCCESS ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_cdd_oom_uninstall_defer_cb(void *udata) {
  if (udata != NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  return cfc_greatest_cdd_oom_uninstall();
}
#endif

#if !defined(CFC_NO_ROOM) && defined(C_ORM_TEST_ALLOCATOR)
/**
 * @brief c-orm malloc hook backed by greatest's TRACK_ALLOC.
 * @param sz Requested byte count.
 * @param out_ptr Output pointer receiving allocated block.
 * @return C_ORM_OK on success, or C_ORM_ERROR_MEMORY on OOM.
 */
static c_orm_error_t cfc_greatest_orm_malloc_cb(size_t sz, void **out_ptr) {
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (out_ptr == NULL) {
    return C_ORM_ERROR_VALIDATION;
  }
  grc = TRACK_ALLOC(sz, out_ptr);
  return grc == GREATEST_ERR_SUCCESS ? C_ORM_OK : C_ORM_ERROR_MEMORY;
}

/**
 * @brief c-orm realloc hook backed by greatest's TRACK_REALLOC.
 * @param ptr Existing tracked pointer (or NULL).
 * @param sz New byte size requested.
 * @param out_ptr Output pointer receiving resized block.
 * @return C_ORM_OK on success, or C_ORM_ERROR_MEMORY on OOM.
 */
static c_orm_error_t cfc_greatest_orm_realloc_cb(void *ptr, size_t sz,
                                                 void **out_ptr) {
  greatest_err_t grc = GREATEST_ERR_SUCCESS;

  if (out_ptr == NULL) {
    return C_ORM_ERROR_VALIDATION;
  }
  grc = TRACK_REALLOC(ptr, sz, out_ptr);
  return grc == GREATEST_ERR_SUCCESS ? C_ORM_OK : C_ORM_ERROR_MEMORY;
}

/**
 * @brief c-orm free hook backed by greatest's TRACK_FREE.
 * @param ptr Tracked pointer to free (or NULL).
 * @return C_ORM_OK on success, or C_ORM_ERROR_MEMORY on double/untracked free.
 */
static c_orm_error_t cfc_greatest_orm_free_cb(void *ptr) {
  greatest_err_t grc = TRACK_FREE(ptr);
  return grc == GREATEST_ERR_SUCCESS ? C_ORM_OK : C_ORM_ERROR_MEMORY;
}

NO_DISCARD greatest_err_t cfc_greatest_orm_oom_install(void) {
  c_orm_error_t rc = c_orm_set_allocators(cfc_greatest_orm_malloc_cb,
                                          cfc_greatest_orm_realloc_cb,
                                          cfc_greatest_orm_free_cb);
  return rc == C_ORM_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_orm_oom_uninstall(void) {
  c_orm_error_t rc = c_orm_reset_allocators();
  return rc == C_ORM_OK ? GREATEST_ERR_SUCCESS : GREATEST_ERR_FAILURE;
}

NO_DISCARD greatest_err_t cfc_greatest_orm_oom_uninstall_defer_cb(void *udata) {
  if (udata != NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  return cfc_greatest_orm_oom_uninstall();
}
#endif
