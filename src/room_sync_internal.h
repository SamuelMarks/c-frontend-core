/**
 * @file room_sync_internal.h
 * @brief Internal shared structures and cross-module prototypes for
 * `room_sync_outbox.c`, `room_sync_http.c`, and `room_sync.c`.
 */

#ifndef CFC_ROOM_SYNC_INTERNAL_H
#define CFC_ROOM_SYNC_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#include "c_abstract_http/http_types.h"
#include "room_internal.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Internal snapshot of a pending dirty outbox row queued for HTTP push.
 */
typedef struct cfc_room_outbox_work_item {
  /** @brief Owned heap copy of primary key text. */
  char *pk_text;
  /** @brief Outbox synchronization state (`CREATED`, `UPDATED`, `DELETED`). */
  cfc_room_sync_state_e sync_state;
  /** @brief Local mutation timestamp in UNIX epoch seconds. */
  int64_t local_updated_at;
  /** @brief Optional owned heap copy of `base_etag` (NULL when unset). */
  char *base_etag;
} cfc_room_outbox_work_item_t;

/**
 * @brief Validates that `sync` and its attached `dao` and `db` are active.
 * @param sync Sync engine handle to validate.
 * @return `CFC_OK` when valid, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_check(const cfc_room_sync_t *sync);

/**
 * @brief Duplicates `src` via `alloc` when `src` is non-NULL and non-empty.
 * @param alloc Optional custom allocator.
 * @param src Optional source string.
 * @param out_dup Non-NULL output pointer receiving duplicated string or NULL.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_opt_strdup(
    const cfc_allocator_t *alloc, const char *src, char **out_dup);

/**
 * @brief Frees a dynamic array of `cfc_room_outbox_work_item_t` items while
 * preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param items_ptr Non-NULL address of work items array pointer.
 * @param count Number of initialized entries in `*items_ptr`.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_work_items_destroy(
    const cfc_allocator_t *alloc, cfc_room_outbox_work_item_t **items_ptr,
    size_t count, cfc_error_e prev_err);

/**
 * @brief Locates the primary key column descriptor inside `meta`.
 * @param meta Entity table metadata.
 * @param out_col Non-NULL output receiving `const c_orm_column_meta_t *`.
 * @return `CFC_OK` if found, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_find_pk_col(
    const c_orm_table_meta_t *meta, const c_orm_column_meta_t **out_col);

/**
 * @brief Loads a local entity row from `dao` matching `pk_text`.
 * @param dao Non-NULL attached DAO handle.
 * @param pk_text Non-NULL primary key text string.
 * @param out_entity Non-NULL zeroed entity struct buffer.
 * @return `CFC_OK` if found, `CFC_ERR_NOT_FOUND` if absent, or error code.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_load_local_by_pk(cfc_room_dao_t *dao,
                                                          const char *pk_text,
                                                          void *out_entity);

/**
 * @brief Deletes a local entity row from `dao->db->orm_db` by `pk_text` without
 * recording an outbox mutation.
 * @param dao Non-NULL attached DAO handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_delete_local_raw(cfc_room_dao_t *dao,
                                                          const char *pk_text);

/**
 * @brief Retrieves the current UNIX timestamp in seconds from `sync->clock_fn`
 * or `c_orm_oauth2_get_current_timestamp`.
 * @param sync Non-NULL sync engine handle.
 * @param out_now Non-NULL output receiving UNIX epoch seconds.
 * @return `CFC_OK` on success, or percolated clock error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_now(const cfc_room_sync_t *sync,
                                             int64_t *out_now);

/**
 * @brief Updates `sync->is_syncing_signal` when signals are enabled.
 * @param sync Non-NULL sync engine handle.
 * @param is_syncing Boolean syncing flag.
 * @return `CFC_OK` on success, or signal propagation error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_emit_syncing(cfc_room_sync_t *sync,
                                                      cfc_bool_e is_syncing);

/**
 * @brief Updates `sync->is_syncing_signal` to `CFC_FALSE` on teardown/exit
 * while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_clear_syncing_destroy(
    cfc_room_sync_t *sync, cfc_error_e prev_err);

/**
 * @brief Updates `sync->last_sync_error_signal` when signals are enabled,
 * preserving `sync_err` as return value when `sync_err != CFC_OK`.
 * @param sync Non-NULL sync engine handle.
 * @param sync_err Error status to record and return.
 * @return `sync_err` if non-OK, otherwise signal update result.
 */
CFC_NO_DISCARD cfc_error_e
cfc_room_sync_record_err_destroy(cfc_room_sync_t *sync, cfc_error_e sync_err);

/**
 * @brief Refreshes `pending_dirty_count_signal` while preserving `prev_err`.
 * @param sync Non-NULL sync engine handle.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_refresh_pending_destroy(
    cfc_room_sync_t *sync, cfc_error_e prev_err);

/**
 * @brief Writes or replaces a row in `_cfc_room_sync_outbox`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param state Target synchronization state.
 * @param updated_at Mutation timestamp in epoch seconds.
 * @param base_etag Optional base ETag string (NULL or `""` binds SQL NULL).
 * @param retry_count Push retry counter.
 * @param last_error Optional error message (NULL or `""` binds SQL NULL).
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_write_outbox_row(
    cfc_room_sync_t *sync, const char *pk_text, cfc_room_sync_state_e state,
    int64_t updated_at, const char *base_etag, int32_t retry_count,
    const char *last_error);

/**
 * @brief Deletes a row from `_cfc_room_sync_outbox` for `(table_name,
 * pk_text)`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
CFC_NO_DISCARD cfc_error_e
cfc_room_sync_delete_outbox_row(cfc_room_sync_t *sync, const char *pk_text);

/**
 * @brief Marks `pk_text` clean in the outbox: retains a `CFC_SYNC_CLEAN` row if
 * `etag` is non-empty (so future updates send `If-Match`), or removes the
 * outbox row completely when `etag` is empty/NULL.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param etag Optional server ETag string.
 * @return `CFC_OK` on success, or percolated DB error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_mark_row_clean(cfc_room_sync_t *sync,
                                                        const char *pk_text,
                                                        const char *etag);

/**
 * @brief Upserts `(last_sync_cursor, last_etag, last_synced_at)` in
 * `_cfc_room_sync_cursor`.
 * @param sync Non-NULL sync engine handle.
 * @param cursor Optional cursor string (NULL or `""` binds SQL NULL).
 * @param etag Optional ETag string (NULL or `""` binds SQL NULL).
 * @param synced_at Epoch timestamp in seconds.
 * @return `CFC_OK` on success, or mapped `c-orm` error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_save_cursor(cfc_room_sync_t *sync,
                                                     const char *cursor,
                                                     const char *etag,
                                                     int64_t synced_at);

/**
 * @brief Collects all pending pushable outbox entries (`CREATED`, `UPDATED`,
 * `DELETED`) for `sync`'s table.
 * @param sync Non-NULL sync engine handle.
 * @param out_items Non-NULL output receiving heap work items array (or NULL).
 * @param out_count Non-NULL output receiving number of collected items.
 * @return `CFC_OK` on success, or percolated DB/OOM error.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_collect_outbox(
    cfc_room_sync_t *sync, cfc_room_outbox_work_item_t **out_items,
    size_t *out_count);

/**
 * @brief Destroys a temporary `cfc_room_sync_t` handle while preserving
 * `prev_err`.
 * @param sync_ptr Non-NULL address of sync engine pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_tmp_sync_destroy(cfc_room_sync_t **sync_ptr,
                                                     cfc_error_e prev_err);

/**
 * @brief Frees a `c-abstract-http` `HttpResponse *` box and its internal
 * headers/body while preserving `prev_err`.
 * @param res_ptr Non-NULL address of `struct HttpResponse *` (`*res_ptr` may be
 * NULL).
 * @param prev_err Previously accumulated error code.
 * @return `prev_err` unchanged.
 */
CFC_NO_DISCARD cfc_error_e
cfc_room_http_res_destroy(struct HttpResponse **res_ptr, cfc_error_e prev_err);

/**
 * @brief Looks up an optional `"ETag"` header value in `hdrs` (`*out_etag`
 * becomes NULL when absent).
 * @param hdrs Non-NULL HTTP headers collection.
 * @param out_etag Non-NULL output receiving borrowed header value or NULL.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_peek_etag_destroy(
    const struct HttpHeaders *hdrs, const char **out_etag);

/**
 * @brief Checks whether cooperative cancellation has been requested via
 * `sync->progress_binding`.
 * @param sync Non-NULL sync engine handle.
 * @return `CFC_ERR_CANCELLED` if `cancel_requested != 0`, else `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e
cfc_room_sync_check_cancel(const cfc_room_sync_t *sync);

/**
 * @brief Maps an HTTP status code to `cfc_error_e` during sync cleanup/error
 * percolation.
 * @param status_code HTTP response status code.
 * @return Mapped `cfc_error_e`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_http_status_err_destroy(int status_code);

/**
 * @brief Executes an HTTP request with pre-flight OAuth2 expiry check and
 * automatic 1-time 401 token refresh + retry.
 * @param sync Non-NULL sync engine handle.
 * @param method HTTP verb.
 * @param url Non-NULL destination URL.
 * @param json_body Optional JSON request body.
 * @param if_match Optional `If-Match` ETag header.
 * @param if_none_match Optional `If-None-Match` ETag header.
 * @param force_overwrite Attach `X-Force-Overwrite: true` when `CFC_TRUE`.
 * @param out_res Non-NULL output receiving `struct HttpResponse *`.
 * @return `CFC_OK` when HTTP response is ready for status handling, or
 * `CFC_ERR_AUTH` / `CFC_ERR_CANCELLED` / `CFC_ERR_NETWORK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_send_authed(
    cfc_room_sync_t *sync, enum HttpMethod method, const char *url,
    const char *json_body, const char *if_match, const char *if_none_match,
    cfc_bool_e force_overwrite, struct HttpResponse **out_res);

/**
 * @brief Builds `<collection_url>/<pk_text>` onto the heap via `sync->alloc`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL primary key text string.
 * @param out_url Non-NULL output receiving heap URL string.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_item_url(
    const cfc_room_sync_t *sync, const char *pk_text, char **out_url);

/**
 * @brief Builds `<collection_url>?since=<cursor>` (or `&since=<cursor>` when
 * `collection_url` already contains `'?'`) onto the heap via `sync->alloc`.
 * @param sync Non-NULL sync engine handle.
 * @param cursor Optional cursor string (NULL or `""` duplicates
 * `collection_url`).
 * @param out_url Non-NULL output receiving heap URL string.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_room_sync_build_pull_url(
    const cfc_room_sync_t *sync, const char *cursor, char **out_url);

/**
 * @brief Extracts a NUL-terminated copy of `res->body` when non-empty and
 * starting with `'{'`, or sets `*out_json = NULL`.
 * @param sync Non-NULL sync engine handle.
 * @param res Non-NULL HTTP response.
 * @param out_json Non-NULL output receiving heap JSON object string or NULL.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e
cfc_room_sync_extract_obj_body(const cfc_room_sync_t *sync,
                               const struct HttpResponse *res, char **out_json);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_SYNC_INTERNAL_H */
