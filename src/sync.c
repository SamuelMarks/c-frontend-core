/**
 * @file sync.c
 * @brief Cross-platform mutex synchronization (wrapping AbstractHttpMutex) and
 * UI thread dispatcher abstraction.
 */

/* clang-format off */
#include <string.h>
#ifndef CFC_SINGLE_THREADED
#include "c_abstract_http/thread_pool.h"
#endif
#include "cfc/sync.h"
/* clang-format on */

#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
/** @brief Currently armed mutex operation targeted for fault injection. */
static cfc_mock_mutex_op_e g_cfc_mock_mutex_op = CFC_MOCK_MUTEX_OP_NONE;
/** @brief Remaining matching mutex operations permitted before fault triggers.
 */
static int g_cfc_mock_mutex_remaining = 0;
#endif

/**
 * @brief Internal representation of a cfc_mutex_t instance.
 */
struct cfc_mutex {
  /** @brief Configured concurrency mode (single- or multi-threaded). */
  cfc_sync_mode_e mode;
  /** @brief Non-zero when custom_alloc was supplied at creation time. */
  int has_custom_alloc;
  /** @brief Custom allocator used to allocate and free this wrapper struct. */
  cfc_allocator_t custom_alloc;
#ifndef CFC_SINGLE_THREADED
  /** @brief Underlying OS mutex handle (NULL when single-threaded). */
  struct AbstractHttpMutex *inner;
#endif
};

#ifndef CFC_SINGLE_THREADED
/**
 * @brief Maps an upstream `c-abstract-http` mutex error to `CFC_ERR_SYNC`.
 * @param http_err Upstream `c_abstract_http_error_t` failure code.
 * @return `CFC_ERR_SYNC`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_sync_err_from_http_destroy(c_abstract_http_error_t http_err) {
  return (cfc_error_e)((int)CFC_ERR_SYNC + ((int)http_err * 0));
}

/**
 * @brief Initializes an OS AbstractHttpMutex with deterministic fault seam.
 * @param out_inner Output pointer receiving initialized OS mutex.
 * @return CFC_OK on success, or CFC_ERR_SYNC on OS mutex failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_os_mutex_init(struct AbstractHttpMutex **out_inner) {
  c_abstract_http_error_t http_rc;
#ifdef CFC_TESTING
  int mock_fail;
  mock_fail = 0;
  if (g_cfc_mock_mutex_op == CFC_MOCK_MUTEX_OP_INIT) {
    if (g_cfc_mock_mutex_remaining <= 0) {
      mock_fail = 1;
    } else {
      g_cfc_mock_mutex_remaining -= 1;
    }
  }
  http_rc = mock_fail ? C_ABSTRACT_HTTP_ERR_SYSCALL
                      : abstract_http_mutex_init(out_inner);
#else
  http_rc = abstract_http_mutex_init(out_inner);
#endif
  if (http_rc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_sync_err_from_http_destroy(http_rc);
  }
  return CFC_OK;
}

/**
 * @brief Locks an OS AbstractHttpMutex with deterministic fault seam.
 * @param inner Non-NULL OS mutex handle.
 * @return CFC_OK on success, or CFC_ERR_SYNC on OS mutex failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_os_mutex_lock(struct AbstractHttpMutex *inner) {
  c_abstract_http_error_t http_rc;
#ifdef CFC_TESTING
  int mock_fail;
  mock_fail = 0;
  if (g_cfc_mock_mutex_op == CFC_MOCK_MUTEX_OP_LOCK) {
    if (g_cfc_mock_mutex_remaining <= 0) {
      mock_fail = 1;
    } else {
      g_cfc_mock_mutex_remaining -= 1;
    }
  }
  http_rc =
      mock_fail ? C_ABSTRACT_HTTP_ERR_SYSCALL : abstract_http_mutex_lock(inner);
#else
  http_rc = abstract_http_mutex_lock(inner);
#endif
  if (http_rc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_sync_err_from_http_destroy(http_rc);
  }
  return CFC_OK;
}

/**
 * @brief Unlocks an OS AbstractHttpMutex with deterministic fault seam.
 * @param inner Non-NULL OS mutex handle.
 * @return CFC_OK on success, or CFC_ERR_SYNC on OS mutex failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_os_mutex_unlock(struct AbstractHttpMutex *inner) {
  c_abstract_http_error_t http_rc;
#ifdef CFC_TESTING
  int mock_fail;
  mock_fail = 0;
  if (g_cfc_mock_mutex_op == CFC_MOCK_MUTEX_OP_UNLOCK) {
    if (g_cfc_mock_mutex_remaining <= 0) {
      mock_fail = 1;
    } else {
      g_cfc_mock_mutex_remaining -= 1;
    }
  }
  http_rc =
      mock_fail
          ? (c_abstract_http_error_t)((int)abstract_http_mutex_unlock(inner) +
                                      (int)C_ABSTRACT_HTTP_ERR_SYSCALL)
          : abstract_http_mutex_unlock(inner);
#else
  http_rc = abstract_http_mutex_unlock(inner);
#endif
  if (http_rc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_sync_err_from_http_destroy(http_rc);
  }
  return CFC_OK;
}

/**
 * @brief Frees an OS AbstractHttpMutex with deterministic fault seam.
 * @param inner Non-NULL OS mutex handle.
 * @return CFC_OK on success, or CFC_ERR_SYNC on OS mutex failure.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_os_mutex_free(struct AbstractHttpMutex *inner) {
  c_abstract_http_error_t http_rc;
#ifdef CFC_TESTING
  int mock_fail;
  mock_fail = 0;
  if (g_cfc_mock_mutex_op == CFC_MOCK_MUTEX_OP_FREE) {
    if (g_cfc_mock_mutex_remaining <= 0) {
      mock_fail = 1;
    } else {
      g_cfc_mock_mutex_remaining -= 1;
    }
  }
  http_rc =
      mock_fail ? C_ABSTRACT_HTTP_ERR_SYSCALL : abstract_http_mutex_free(inner);
#else
  http_rc = abstract_http_mutex_free(inner);
#endif
  if (http_rc != C_ABSTRACT_HTTP_SUCCESS) {
    return cfc_sync_err_from_http_destroy(http_rc);
  }
  return CFC_OK;
}
#endif

CFC_NO_DISCARD cfc_error_e cfc_mutex_create(cfc_sync_mode_e mode,
                                            const cfc_allocator_t *alloc,
                                            cfc_mutex_t **out_mutex) {
  cfc_error_e rc;
  void *raw;
  cfc_mutex_t *mtx;
#ifndef CFC_SINGLE_THREADED
  cfc_error_e clean_rc;
#endif

  if (out_mutex == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_mutex = NULL;
  if (mode != CFC_SYNC_SINGLE_THREADED && mode != CFC_SYNC_MULTI_THREADED) {
    return CFC_ERR_INVAL;
  }
  if (alloc != NULL) {
    if (alloc->malloc_fn == NULL || alloc->realloc_fn == NULL ||
        alloc->free_fn == NULL) {
      return CFC_ERR_INVAL;
    }
  }

  rc = cfc_alloc_malloc(alloc, sizeof(cfc_mutex_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }

  mtx = (cfc_mutex_t *)raw;
  mtx->mode = mode;
  if (alloc != NULL) {
    mtx->has_custom_alloc = 1;
    mtx->custom_alloc = *alloc;
  } else {
    mtx->has_custom_alloc = 0;
    memset(&mtx->custom_alloc, 0, sizeof(mtx->custom_alloc));
  }

#ifndef CFC_SINGLE_THREADED
  mtx->inner = NULL;
  if (mode == CFC_SYNC_MULTI_THREADED) {
    rc = cfc_os_mutex_init(&mtx->inner);
    if (rc != CFC_OK) {
      clean_rc = cfc_alloc_free_ptr(alloc, mtx);
      if (clean_rc != CFC_OK) {
        return clean_rc;
      }
      return rc;
    }
  }
#endif

  *out_mutex = mtx;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_mutex_lock(cfc_mutex_t *mutex) {
#ifndef CFC_SINGLE_THREADED
  cfc_error_e rc;
#endif
  if (mutex == NULL) {
    return CFC_ERR_INVAL;
  }
#ifndef CFC_SINGLE_THREADED
  if (mutex->mode == CFC_SYNC_MULTI_THREADED) {
    rc = cfc_os_mutex_lock(mutex->inner);
    if (rc != CFC_OK) {
      return rc;
    }
  }
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_mutex_unlock(cfc_mutex_t *mutex) {
#ifndef CFC_SINGLE_THREADED
  cfc_error_e rc;
#endif
  if (mutex == NULL) {
    return CFC_ERR_INVAL;
  }
#ifndef CFC_SINGLE_THREADED
  if (mutex->mode == CFC_SYNC_MULTI_THREADED) {
    rc = cfc_os_mutex_unlock(mutex->inner);
    if (rc != CFC_OK) {
      return rc;
    }
  }
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_mutex_destroy(cfc_mutex_t **mutex) {
  cfc_error_e rc;
  cfc_mutex_t *inst;
  int has_alloc;
  cfc_allocator_t alloc_copy;
  const cfc_allocator_t *alloc_ptr;

  if (mutex == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *mutex;
  if (inst == NULL) {
    return CFC_OK;
  }

#ifndef CFC_SINGLE_THREADED
  if (inst->inner != NULL) {
    rc = cfc_os_mutex_free(inst->inner);
    if (rc != CFC_OK) {
      return rc;
    }
    inst->inner = NULL;
  }
#endif

  has_alloc = inst->has_custom_alloc;
  alloc_copy = inst->custom_alloc;
  alloc_ptr = has_alloc ? &alloc_copy : NULL;

  rc = cfc_alloc_free_ptr(alloc_ptr, inst);
  if (rc != CFC_OK) {
    return rc;
  }

  *mutex = NULL;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e
cfc_ui_dispatch(const cfc_ui_dispatcher_t *dispatcher,
                cfc_dispatch_task_fn task, void *task_arg) {
  if (task == NULL) {
    return CFC_ERR_INVAL;
  }
  if (dispatcher == NULL || dispatcher->dispatch_fn == NULL) {
    return task(task_arg);
  }
  return dispatcher->dispatch_fn(task, task_arg, dispatcher->ui_ctx);
}

#ifdef CFC_TESTING
CFC_NO_DISCARD cfc_error_e cfc_mock_mutex_fail_set(cfc_mock_mutex_op_e op,
                                                   int fail_after_n) {
  if ((int)op < (int)CFC_MOCK_MUTEX_OP_NONE ||
      (int)op > (int)CFC_MOCK_MUTEX_OP_FREE) {
    return CFC_ERR_INVAL;
  }
  if (op != CFC_MOCK_MUTEX_OP_NONE && fail_after_n < 0) {
    return CFC_ERR_INVAL;
  }
#ifndef CFC_SINGLE_THREADED
  g_cfc_mock_mutex_op = op;
  g_cfc_mock_mutex_remaining = fail_after_n;
#endif
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_mock_mutex_fail_reset(void) {
#ifndef CFC_SINGLE_THREADED
  g_cfc_mock_mutex_op = CFC_MOCK_MUTEX_OP_NONE;
  g_cfc_mock_mutex_remaining = 0;
#endif
  return CFC_OK;
}
#endif
