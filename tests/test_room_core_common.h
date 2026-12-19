/**
 * @file test_room_core_common.h
 * @brief Shared Room core entity types, table metadata, custom allocators,
 * invalidation observers, UI dispatchers, and temp-file helpers for
 * `test_room_core.c` and `test_room_core_faults.c`.
 */

#ifndef CFC_TEST_ROOM_CORE_COMMON_H
#define CFC_TEST_ROOM_CORE_COMMON_H

/* clang-format off */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#include "c_orm_sqlite.h"
#include "cfs/cfs.h"
#include "cfc/cfc.h"
#include "../src/room_internal.h"
#include "test_oom_common.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifndef CFC_NO_SIGNALS

/**
 * @brief Integer-PK user test entity with string column and optimistic version.
 */
typedef struct room_user {
  /** @brief Integer primary key. */
  int32_t id;
  /** @brief Heap/borrowed user display name. */
  char *name;
  /** @brief User age in years. */
  int32_t age;
  /** @brief Optimistic concurrency version counter. */
  int32_t version;
} room_user_t;

/**
 * @brief String-PK key-value test entity.
 */
typedef struct room_kv {
  /** @brief String primary key. */
  char *id;
  /** @brief String payload value. */
  char *val;
} room_kv_t;

/**
 * @brief Flat scalar struct entity (no owned heap columns) for default signal
 * destructor coverage.
 */
typedef struct room_counter {
  /** @brief Integer primary key. */
  int32_t id;
  /** @brief Integer counter value. */
  int32_t tally;
} room_counter_t;

/**
 * @brief Custom test allocator state.
 */
typedef struct room_test_alloc_ctx {
  /** @brief Count of malloc calls. */
  int malloc_count;
  /** @brief Count of realloc calls. */
  int realloc_count;
  /** @brief Count of free calls. */
  int free_count;
} room_test_alloc_ctx_t;

/**
 * @brief Observer tracking state for InvalidationTracker tests.
 */
typedef struct room_obs_log {
  /** @brief Number of callback invocations. */
  int calls;
  /** @brief Total matched table names across invocations. */
  size_t matched_total;
  /** @brief Copy of last first invalidated table name. */
  char last_first[64];
  /** @brief Optional subscription ID to unsubscribe when invoked. */
  uint64_t unsub_other_id;
  /** @brief Error code to return from callback. */
  cfc_error_e return_err;
} room_obs_log_t;

/**
 * @brief UI dispatcher tracking context.
 */
typedef struct room_ui_ctx {
  /** @brief Count of dispatched tasks. */
  int dispatch_calls;
  /** @brief When non-zero, fail dispatch before running task. */
  int fail_dispatch;
  /** @brief When non-zero, reset mock mutex fault prior to running task. */
  int reset_mock_mutex;
} room_ui_ctx_t;

/**
 * @brief Transaction body test state.
 */
typedef struct room_tx_ctx {
  /** @brief DAO to insert into inside transaction. */
  cfc_room_dao_t *dao;
  /** @brief ID to insert. */
  int32_t id;
  /** @brief Error code to return after inserting. */
  cfc_error_e return_err;
} room_tx_ctx_t;

/**
 * @brief Reactive effect counter state for signal observation tests.
 */
typedef struct room_effect_state {
  /** @brief Watched INT64 version signal (optional). */
  cfc_signal_t *ver_sig;
  /** @brief Last observed INT64 version. */
  int64_t last_ver;
  /** @brief Number of effect executions. */
  int runs;
} room_effect_state_t;

/** @brief Shared `users` ORM table metadata. */
extern const c_orm_table_meta_t g_room_user_meta;
/** @brief Shared `kv_items` ORM table metadata. */
extern const c_orm_table_meta_t g_room_kv_meta;
/** @brief Shared `counters` ORM table metadata. */
extern const c_orm_table_meta_t g_room_counter_meta;
/** @brief Shared `users` table SQLite DDL. */
extern const char *g_users_ddl;
/** @brief Shared `kv_items` table SQLite DDL. */
extern const char *g_kv_ddl;
/** @brief Shared `counters` table SQLite DDL. */
extern const char *g_counters_ddl;

/**
 * @brief Destructor callback releasing a single hydrated `room_user_t *`.
 * @param val Signal payload containing `room_user_t *`.
 * @return `CFC_OK` or error code.
 */
CFC_NO_DISCARD cfc_error_e room_user_entity_dtor(cfc_signal_payload_u val);

/**
 * @brief Destructor callback releasing a `cfc_room_array_t *` of `room_user_t`.
 * @param val Signal payload containing `cfc_room_array_t *`.
 * @return `CFC_OK` or error code.
 */
CFC_NO_DISCARD cfc_error_e room_user_array_dtor(cfc_signal_payload_u val);

/**
 * @brief Custom malloc wrapper forwarding to stdlib malloc.
 * @param ctx Pointer to `room_test_alloc_ctx_t`.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e room_custom_malloc(void *ctx, size_t size,
                                              void **out_ptr);

/**
 * @brief Custom realloc wrapper forwarding to stdlib realloc.
 * @param ctx Pointer to `room_test_alloc_ctx_t`.
 * @param ptr Existing block.
 * @param new_size New byte count.
 * @param out_ptr Output pointer.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e room_custom_realloc(void *ctx, void *ptr,
                                               size_t new_size, void **out_ptr);

/**
 * @brief Custom free wrapper forwarding to stdlib free.
 * @param ctx Pointer to `room_test_alloc_ctx_t`.
 * @param ptr Block to free.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e room_custom_free(void *ctx, void *ptr);

/**
 * @brief InvalidationTracker test callback recording invocations.
 * @param db Owning Room database.
 * @param invalidated_tables Invalidated table names.
 * @param num_tables Number of invalidated tables.
 * @param userdata Pointer to `room_obs_log_t`.
 * @return Configured `return_err`.
 */
CFC_NO_DISCARD cfc_error_e
room_test_obs_cb(cfc_room_db_t *db, const char *const *invalidated_tables,
                 size_t num_tables, void *userdata);

/**
 * @brief Test UI dispatcher callback.
 * @param task Task function.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to `room_ui_ctx_t`.
 * @return `CFC_ERR_SYNC` if `fail_dispatch != 0`, else task result.
 */
CFC_NO_DISCARD cfc_error_e room_test_dispatch_fn(cfc_dispatch_task_fn task,
                                                 void *task_arg, void *ui_ctx);

/**
 * @brief Transaction callback inserting a user and returning `return_err`.
 * @param db Active Room DB.
 * @param userdata Pointer to `room_tx_ctx_t`.
 * @return Configured `return_err`.
 */
CFC_NO_DISCARD cfc_error_e room_test_tx_cb(cfc_room_db_t *db, void *userdata);

/**
 * @brief Removes a temporary file path if present (ignoring absence).
 * @param utf8_path File path to delete.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e
room_cleanup_temp_file_destroy(const char *utf8_path);

/**
 * @brief Writes a UTF-8 text fixture file using MSVC Safe CRT `fopen_s` on
 * MSVC >= 2005 and standard C89 `fopen` elsewhere.
 * @param utf8_path Destination file path.
 * @param contents NUL-terminated contents to write.
 * @return `CFC_OK` on success, or `CFC_ERR_IO` on open/write/close failure.
 */
CFC_NO_DISCARD cfc_error_e room_write_temp_file(const char *utf8_path,
                                                const char *contents);

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_ROOM_CORE_COMMON_H */
