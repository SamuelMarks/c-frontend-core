/**
 * @file test_room_sync_common.h
 * @brief Shared Room sync entities, table metadata, mock clock, custom JSON
 * codecs, programmable `HttpClient` transport, conflict resolver, and SQLite
 * forwarding proxy vtable helpers for `test_room_sync*.c`.
 */

#ifndef CFC_TEST_ROOM_SYNC_COMMON_H
#define CFC_TEST_ROOM_SYNC_COMMON_H

/* clang-format off */
#ifndef C_ORM_TEST_ALLOCATOR
#define C_ORM_TEST_ALLOCATOR 1
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include "c_cdd/json_dom.h"
#include "c_cdd/reflect.h"
#include "greatest.h"
#include "c_abstract_http/cmp_integration.h"
#include "c_abstract_http/http_sse.h"
#include "c_abstract_http/http_types.h"
#include "c_abstract_http/http_ws.h"
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#include "c_orm_oauth2.h"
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
 * @brief Integer-PK task entity for offline-first sync tests (`INT64`
 * `updated_at`).
 */
typedef struct sync_task {
  /** @brief Primary key ID. */
  int32_t id;
  /** @brief Task title string. */
  char *title;
  /** @brief Completion flag. */
  bool done;
  /** @brief Unix epoch timestamp. */
  int64_t updated_at;
} sync_task_t;

/**
 * @brief String-PK note entity with `INT32` `updated_at` timestamp column.
 */
typedef struct sync_note {
  /** @brief String primary key ID. */
  char *id;
  /** @brief Note body text. */
  char *body;
  /** @brief 32-bit Unix epoch timestamp. */
  int32_t updated_at;
} sync_note_t;

/**
 * @brief Multi-type entity covering all `c-orm` scalar/string types in
 * `room_sync_json.c`.
 */
typedef struct json_all_types {
  /** @brief Primary key ID. */
  int32_t id;
  /** @brief 64-bit integer field. */
  int64_t big;
  /** @brief 32-bit float field. */
  float ratio;
  /** @brief 64-bit double field. */
  double score;
  /** @brief Boolean flag field. */
  bool active;
  /** @brief Nullable string pointer field. */
  char *label;
  /** @brief Nullable boxed int32 pointer field. */
  int32_t *nullable_num;
} json_all_types_t;

/** @brief Custom codec state for `cfc_room_json_codec_t` tests. */
typedef struct custom_codec_ctx {
  /** @brief Optional error injected into `to_json_fn`. */
  cfc_error_e to_err;
  /** @brief Optional error injected into `from_json_fn`. */
  cfc_error_e from_err;
  /** @brief Optional error injected into `free_json_fn`. */
  cfc_error_e free_err;
  /** @brief When true, `to_json_fn` returns `CFC_OK` with `*out_json = NULL`.
   */
  cfc_bool_e return_null_str;
  /** @brief Number of `free_json_fn` calls observed. */
  int free_calls;
} custom_codec_ctx_t;

/** @brief Programmable HTTP response step for `mock_http_ctx_t`. */
typedef struct mock_http_step {
  /** @brief Transport return code (`0` for `C_ABSTRACT_HTTP_SUCCESS`). */
  int transport_rc;
  /** @brief HTTP response status code. */
  int status_code;
  /** @brief Response body string (or `NULL`). */
  const char *body;
  /** @brief Optional `ETag` response header string. */
  const char *etag;
  /** @brief When true, returns `*out_res = NULL` with `SUCCESS`. */
  cfc_bool_e return_null_res;
  /** @brief When true, sets `progress->cancel_requested = 1` after step. */
  cfc_bool_e trigger_cancel_after;
} mock_http_step_t;

/** @brief Recorded HTTP request snapshot captured by `mock_http_send`. */
typedef struct mock_http_recorded {
  /** @brief HTTP method enum. */
  enum HttpMethod method;
  /** @brief Request URL snapshot. */
  char url[256];
  /** @brief `Authorization` header snapshot. */
  char auth[128];
  /** @brief `If-Match` header snapshot. */
  char if_match[128];
  /** @brief `If-None-Match` header snapshot. */
  char if_none_match[128];
  /** @brief `X-Force-Overwrite` header snapshot. */
  char force_overwrite[32];
  /** @brief Request body snapshot. */
  char body[512];
  /** @brief Whether `is_syncing` signal was `CFC_TRUE` during request. */
  cfc_bool_e was_syncing;
} mock_http_recorded_t;

/** @brief Programmable `HttpClient` context supporting multi-step scripts. */
typedef struct mock_http_ctx {
  /** @brief Scripted response steps. */
  mock_http_step_t steps[16];
  /** @brief Number of configured response steps. */
  size_t step_count;
  /** @brief Current 0-based call index. */
  size_t call_index;
  /** @brief Captured outgoing requests. */
  mock_http_recorded_t recorded[16];
  /** @brief Optional sync engine inspected during HTTP send. */
  cfc_room_sync_t *inspect_sync;
  /** @brief Optional progress binding toggled on `trigger_cancel_after`. */
  struct CmpProgressBinding *progress;
} mock_http_ctx_t;

/** @brief Custom conflict resolver configuration for sync conflict tests. */
typedef struct custom_conflict_ctx {
  /** @brief Resolution decision to emit. */
  cfc_room_conflict_resolution_e mode;
  /** @brief Optional error code to force from resolver callback. */
  cfc_error_e force_err;
} custom_conflict_ctx_t;

/** @brief Shared `tasks` column metadata array (`4` columns). */
extern const c_orm_column_meta_t g_sync_task_cols[4];
/** @brief Shared `tasks` table metadata descriptor. */
extern const c_orm_table_meta_t g_sync_task_meta;
/** @brief Shared `tasks` SQLite DDL string. */
extern const char *k_tasks_ddl;
/** @brief Shared `notes` table metadata descriptor. */
extern const c_orm_table_meta_t g_sync_note_meta;
/** @brief Shared `notes` SQLite DDL string. */
extern const char *k_notes_ddl;
/** @brief Shared `all_types` table metadata descriptor. */
extern const c_orm_table_meta_t g_all_types_meta;

/** @brief Programmable fake clock current epoch value. */
extern int64_t g_fake_clock_now;
/** @brief Optional error injected by `test_clock_cb`. */
extern cfc_error_e g_fake_clock_err;
/** @brief Optional progress binding cancelled on `g_cancel_clock_countdown`. */
extern struct CmpProgressBinding *g_cancel_prog_on_clock;
/** @brief Countdown of `test_clock_cb` calls before requesting cancellation. */
extern int g_cancel_clock_countdown;

/**
 * @brief Fake clock callback returning `*userdata` or `g_fake_clock_now`.
 * @param userdata Optional `int64_t *` override epoch.
 * @param out_epoch Output epoch seconds.
 * @return `CFC_OK` or `g_fake_clock_err`.
 */
CFC_NO_DISCARD cfc_error_e test_clock_cb(void *userdata, int64_t *out_epoch);

/**
 * @brief Custom `sync_task_t` JSON serializer callback.
 * @param entity Pointer to `sync_task_t`.
 * @param userdata Optional `custom_codec_ctx_t *`.
 * @param out_json Output heap-allocated JSON string.
 * @return `CFC_OK` or injected/allocation error.
 */
CFC_NO_DISCARD cfc_error_e custom_task_to_json(const void *entity,
                                               void *userdata, char **out_json);

/**
 * @brief Custom `sync_task_t` JSON deserializer callback.
 * @param json_str Source JSON text.
 * @param userdata Optional `custom_codec_ctx_t *`.
 * @param out_entity Destination `sync_task_t *`.
 * @return `CFC_OK` or injected/parse error.
 */
CFC_NO_DISCARD cfc_error_e custom_task_from_json(const char *json_str,
                                                 void *userdata,
                                                 void *out_entity);

/**
 * @brief Initializes a `struct cdd_type_info` descriptor for `sync_task_t`.
 * @param fields Caller-owned array of at least 4 `struct cdd_field_info`.
 * @param tinfo Output `struct cdd_type_info` descriptor.
 * @return `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e init_task_reflect_type(struct cdd_field_info *fields,
                                                  struct cdd_type_info *tinfo);

/**
 * @brief Initializes a mock `HttpClient` bound to `mock_http_ctx_t`.
 * @param client Output `struct HttpClient`.
 * @param ctx Output `mock_http_ctx_t`.
 * @return `CFC_OK` on success, or error code.
 */
CFC_NO_DISCARD cfc_error_e init_mock_http(struct HttpClient *client,
                                          mock_http_ctx_t *ctx);

/**
 * @brief Programmable custom conflict resolver callback for `sync_task_t`.
 * @param sync Active sync engine.
 * @param pk_text Primary key text.
 * @param local_entity Local entity pointer (or `NULL`).
 * @param server_entity Server entity pointer (or `NULL`).
 * @param out_merged_entity Output merged entity buffer.
 * @param userdata Pointer to `custom_conflict_ctx_t`.
 * @param out_resolution Output conflict resolution decision.
 * @return `CFC_OK` or injected/allocation error.
 */
CFC_NO_DISCARD cfc_error_e test_conflict_resolver(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution);

#ifdef CFC_TESTING
/** @brief Underlying real SQLite `c_orm_driver_vtable_t` forwarded by proxy. */
extern const c_orm_driver_vtable_t *g_proxy_orig_vt;
/** @brief Non-zero when SQLite proxy operation fault countdown is enabled. */
extern int g_proxy_fail_enabled;
/** @brief 1-based counter of intercepted SQLite proxy vtable operations. */
extern int g_proxy_op_count;
/** @brief 1-based operation index at which SQLite proxy injects an error. */
extern int g_proxy_fail_at;
/** @brief Non-zero to force `proxy_step` to report zero rows (`has_row = 0`).
 */
extern int g_proxy_force_empty_step;

/**
 * @brief Forwarding SQLite `prepare` proxy with countdown fault injection.
 * @param db ORM database handle.
 * @param sql SQL query string.
 * @param out_q Output prepared query handle.
 * @return `C_ORM_OK` or `C_ORM_ERROR_SQL`.
 */
c_orm_error_t proxy_prepare(c_orm_db_t *db, const char *sql,
                            c_orm_query_t **out_q);

/**
 * @brief Forwarding SQLite `step` proxy with countdown/empty-row injection.
 * @param q Prepared query handle.
 * @param out_has_row Output row-present flag.
 * @return `C_ORM_OK` or `C_ORM_ERROR_STEP`.
 */
c_orm_error_t proxy_step(c_orm_query_t *q, int *out_has_row);
#endif /* CFC_TESTING */

#endif /* !CFC_NO_SIGNALS */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_TEST_ROOM_SYNC_COMMON_H */
