/**
 * @file sync.h
 * @brief Cross-platform mutex synchronization (backed by AbstractHttpMutex) and
 * UI thread dispatcher abstraction.
 */

#ifndef CFC_SYNC_H
#define CFC_SYNC_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Synchronization concurrency mode for cfc subsystems.
 */
typedef enum cfc_sync_mode {
  /** @brief Single-threaded zero-cost deterministic no-op locking. */
  CFC_SYNC_SINGLE_THREADED = 0,
  /** @brief Multi-threaded OS mutex locking (no-op if built single-threaded).
   */
  CFC_SYNC_MULTI_THREADED = 1
} cfc_sync_mode_e;

/**
 * @brief Creates a mutex instance configured for single- or multi-threaded use.
 * @param mode Synchronization mode (CFC_SYNC_SINGLE_THREADED or
 * MULTI_THREADED).
 * @param alloc Optional custom allocator for wrapper struct (NULL uses
 * default).
 * @param out_mutex Non-NULL output pointer receiving the created mutex handle.
 * @return CFC_OK on success, CFC_ERR_INVAL on invalid args, CFC_ERR_NOMEM on
 * wrapper allocation failure, or CFC_ERR_SYNC on OS mutex init failure.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_mutex_create(cfc_sync_mode_e mode, const cfc_allocator_t *alloc,
                 cfc_mutex_t **out_mutex);

/**
 * @brief Acquires exclusive ownership of a mutex (no-op in single-threaded
 * mode).
 * @param mutex Non-NULL mutex handle.
 * @return CFC_OK on success, CFC_ERR_INVAL if mutex is NULL, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mutex_lock(cfc_mutex_t *mutex);

/**
 * @brief Releases exclusive ownership of a mutex (no-op in single-threaded
 * mode).
 * @param mutex Non-NULL mutex handle.
 * @return CFC_OK on success, CFC_ERR_INVAL if mutex is NULL, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mutex_unlock(cfc_mutex_t *mutex);

/**
 * @brief Destroys a mutex handle and sets *mutex = NULL.
 * @param mutex Non-NULL address of a mutex handle pointer (*mutex may be NULL).
 * @return CFC_OK on success, CFC_ERR_INVAL if mutex is NULL, or CFC_ERR_SYNC.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mutex_destroy(cfc_mutex_t **mutex);

/**
 * @brief Task callback signature marshaled onto a UI or execution thread.
 * @param task_arg Opaque user argument forwarded to the task.
 * @return CFC_OK on success, or a cfc_error_e error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_dispatch_task_fn)(void *task_arg);

/**
 * @brief UI event-loop dispatcher function pointer signature.
 * @param task Non-NULL task callback to execute on the target UI thread.
 * @param task_arg Opaque task argument forwarded to task.
 * @param ui_ctx Opaque UI runtime context pointer.
 * @return CFC_OK if queued/executed, or a cfc_error_e failure code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_dispatch_fn)(cfc_dispatch_task_fn task, void *task_arg,
                                   void *ui_ctx);

/**
 * @brief Pluggable UI thread dispatcher binding for cmn and c-multiplatform.
 */
typedef struct cfc_ui_dispatcher {
  /** @brief Optional dispatch callback (NULL executes tasks synchronously). */
  cfc_dispatch_fn dispatch_fn;
  /** @brief Opaque host UI loop context pointer passed to dispatch_fn. */
  void *ui_ctx;
} cfc_ui_dispatcher_t;

/**
 * @brief Dispatches a task via dispatcher, or runs it inline if unbound.
 * @param dispatcher Optional UI dispatcher (NULL or NULL dispatch_fn runs
 * inline).
 * @param task Non-NULL task callback to execute.
 * @param task_arg Opaque task argument forwarded to task.
 * @return CFC_OK on success, CFC_ERR_INVAL if task is NULL, or percolated
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_ui_dispatch(const cfc_ui_dispatcher_t *dispatcher,
                cfc_dispatch_task_fn task, void *task_arg);

#if defined(CFC_TESTING) || defined(__DOXYGEN__)
/**
 * @brief Identifies which mutex operation to target for fault injection.
 */
typedef enum cfc_mock_mutex_op {
  /** @brief No mutex fault injection armed. */
  CFC_MOCK_MUTEX_OP_NONE = 0,
  /** @brief Fail abstract_http_mutex_init during cfc_mutex_create. */
  CFC_MOCK_MUTEX_OP_INIT = 1,
  /** @brief Fail abstract_http_mutex_lock during cfc_mutex_lock. */
  CFC_MOCK_MUTEX_OP_LOCK = 2,
  /** @brief Fail abstract_http_mutex_unlock during cfc_mutex_unlock. */
  CFC_MOCK_MUTEX_OP_UNLOCK = 3,
  /** @brief Fail abstract_http_mutex_free during cfc_mutex_destroy. */
  CFC_MOCK_MUTEX_OP_FREE = 4
} cfc_mock_mutex_op_e;

/**
 * @brief Arms deterministic fault injection on a specific mutex operation.
 * @param op Mutex operation to fail (or CFC_MOCK_MUTEX_OP_NONE to disarm).
 * @param fail_after_n Number of matching operations permitted before failing
 * (0 fails on the next matching operation; negative values return
 * CFC_ERR_INVAL).
 * @return CFC_OK on success, or CFC_ERR_INVAL if op is out of range or
 * fail_after_n < 0 when op != CFC_MOCK_MUTEX_OP_NONE.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_mock_mutex_fail_set(cfc_mock_mutex_op_e op, int fail_after_n);

/**
 * @brief Disarms all mutex fault injection hooks.
 * @return CFC_OK always.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_mock_mutex_fail_reset(void);
#endif

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_SYNC_H */
