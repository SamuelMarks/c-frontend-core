/**
 * @file room_sync.h
 * @brief Room offline-first synchronization engine (NetworkBoundResource) with
 * non-intrusive SQLite outbox/cursor metadata tables, cdd-c struct <-> JSON
 * codecs and reflection/meta hydration, OAuth2 401 auto-refresh, 4-policy
 * conflict resolution, CmpProgressBinding cancellation, and SSE/WebSocket
 * real-time invalidation adapters.
 */

#ifndef CFC_ROOM_SYNC_H
#define CFC_ROOM_SYNC_H

/* clang-format off */
#include <stddef.h>
#include "c_abstract_http/http_types.h"
#include "c_orm_meta.h"
#include "c_orm_oauth2.h"
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/room_dao.h"
#include "cfc/room_db.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

struct CmpProgressBinding;
struct cdd_type_info;
struct c_abstract_http_sse_event;
struct c_abstract_http_ws_event;

/**
 * @brief Per-row offline outbox synchronization state stored in
 * `_cfc_room_sync_outbox`.
 */
typedef enum cfc_room_sync_state {
  /** @brief Row is synchronized with the remote server (no pending mutation).
   */
  CFC_SYNC_CLEAN = 0,
  /** @brief Row was created locally while offline (pending HTTP POST). */
  CFC_SYNC_LOCAL_CREATED = 1,
  /** @brief Row was updated locally while offline (pending HTTP PUT/PATCH). */
  CFC_SYNC_LOCAL_UPDATED = 2,
  /** @brief Row was deleted locally while offline (tombstone pending DELETE).
   */
  CFC_SYNC_LOCAL_DELETED = 3,
  /** @brief Row encountered an unresolved HTTP 409/412 or pull conflict. */
  CFC_SYNC_CONFLICT = 4
} cfc_room_sync_state_e;

/**
 * @brief Conflict resolution policy applied on HTTP 409/412 or dirty-row pull
 * collisions.
 */
typedef enum cfc_room_conflict_policy {
  /** @brief Server state overwrites local state and marks outbox entry CLEAN.
   */
  CFC_CONFLICT_SERVER_WINS = 0,
  /** @brief Client state overwrites server state (force-push / retain local).
   */
  CFC_CONFLICT_CLIENT_WINS = 1,
  /** @brief Entity with larger `updated_at` timestamp wins (ties favor client).
   */
  CFC_CONFLICT_LAST_WRITE_WINS = 2,
  /** @brief Delegates conflict decision to user `conflict_resolver_fn`. */
  CFC_CONFLICT_CUSTOM = 3
} cfc_room_conflict_policy_e;

/**
 * @brief Outcome chosen by a custom `cfc_room_conflict_resolver_fn` callback.
 */
typedef enum cfc_room_conflict_resolution {
  /** @brief Accept `server_entity`, overwrite local DB row, and mark CLEAN. */
  CFC_RESOLVE_USE_SERVER = 0,
  /** @brief Keep `local_entity` and force-push to remote server. */
  CFC_RESOLVE_USE_CLIENT = 1,
  /** @brief Upsert and force-push caller-populated `out_merged_entity`. */
  CFC_RESOLVE_USE_MERGED = 2,
  /** @brief Leave row marked `CFC_SYNC_CONFLICT` in `_cfc_room_sync_outbox`. */
  CFC_RESOLVE_UNRESOLVED = 3
} cfc_room_conflict_resolution_e;

/**
 * @brief Custom conflict resolver callback invoked when
 * `conflict_policy == CFC_CONFLICT_CUSTOM`.
 * @param sync Active synchronization engine handle.
 * @param pk_text Primary key text representation of the conflicting row.
 * @param local_entity Pointer to local entity struct (NULL if `LOCAL_DELETED`).
 * @param server_entity Pointer to hydrated server entity struct (NULL if server
 * omitted body).
 * @param out_merged_entity Pre-zeroed entity buffer of `meta->struct_size`
 * bytes populated by callback when returning `CFC_RESOLVE_USE_MERGED`.
 * @param userdata Opaque user pointer from `cfc_room_sync_config_t`.
 * @param out_resolution Non-NULL output receiving chosen resolution action.
 * @return CFC_OK on success, or any non-zero cfc_error_e to abort sync.
 */
typedef CFC_NO_DISCARD_FN_PTR cfc_error_e (*cfc_room_conflict_resolver_fn)(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution);

/**
 * @brief Custom or `cdd-c`-generated `<struct>_to_json` serialization callback.
 * @param entity Non-NULL pointer to entity C struct instance.
 * @param userdata Opaque user context from `cfc_room_json_codec_t`.
 * @param out_json Non-NULL output receiving heap-allocated JSON object string.
 * @return CFC_OK on success, or error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_room_to_json_fn)(const void *entity, void *userdata,
                                       char **out_json);

/**
 * @brief Custom or `cdd-c`-generated `<struct>_from_json` deserialization
 * callback.
 * @param json_str Non-NULL NUL-terminated JSON object string.
 * @param userdata Opaque user context from `cfc_room_json_codec_t`.
 * @param out_entity Non-NULL pointer to caller-allocated entity struct to
 * populate.
 * @return CFC_OK on success, or error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_room_from_json_fn)(const char *json_str, void *userdata,
                                         void *out_entity);

/**
 * @brief Optional deallocator for strings returned by `cfc_room_to_json_fn`
 * (defaults to `cfc_free_ptr` when NULL).
 * @param json_str Heap string returned by `to_json_fn`.
 * @param userdata Opaque user context from `cfc_room_json_codec_t`.
 * @return CFC_OK on success, or error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_room_free_json_fn)(char *json_str, void *userdata);

/**
 * @brief Optional deterministic clock callback returning current UNIX epoch
 * seconds.
 * @param userdata Opaque user context from `cfc_room_sync_config_t`.
 * @param out_epoch_sec Non-NULL output receiving current UNIX timestamp.
 * @return CFC_OK on success, or error code.
 */
typedef CFC_NO_DISCARD_FN_PTR
    cfc_error_e (*cfc_room_clock_fn)(void *userdata, int64_t *out_epoch_sec);

/**
 * @brief Pluggable `cdd-c` JSON codec descriptor bridging generated
 * `<struct>_to_json` / `<struct>_from_json` callbacks, `struct cdd_type_info`
 * reflection tables, or default `c_orm_table_meta_t` field introspection.
 */
typedef struct cfc_room_json_codec {
  /** @brief Optional `cdd-c` runtime reflection type info (nested structs &
   * arrays). */
  const struct cdd_type_info *reflect_type;
  /** @brief Optional generated/custom entity -> JSON serializer callback. */
  cfc_room_to_json_fn to_json_fn;
  /** @brief Optional generated/custom JSON -> entity deserializer callback. */
  cfc_room_from_json_fn from_json_fn;
  /** @brief Optional deallocator for `to_json_fn` output (NULL uses
   * `cfc_free_ptr`). */
  cfc_room_free_json_fn free_json_fn;
  /** @brief Opaque user context forwarded to codec callbacks. */
  void *userdata;
} cfc_room_json_codec_t;

/**
 * @brief Configuration parameters for creating a `cfc_room_sync_t` engine
 * attached to a `cfc_room_dao_t`.
 */
typedef struct cfc_room_sync_config {
  /** @brief `c-abstract-http` client transport used for push, pull, and OAuth2
   * refresh. */
  struct HttpClient *http_client;
  /** @brief Remote REST collection endpoint URL (e.g.
   * `"https://api.example.com/v1/users"`). */
  const char *collection_url;
  /** @brief Optional mutable OAuth2 Bearer token checked pre-flight and
   * auto-refreshed on HTTP 401. */
  c_orm_oauth2_token_t *oauth2_token;
  /** @brief Optional OAuth2 token endpoint URL for `grant_type=refresh_token`.
   */
  const char *oauth2_refresh_url;
  /** @brief Optional OAuth2 client identifier sent during token refresh. */
  const char *oauth2_client_id;
  /** @brief Optional OAuth2 client secret sent during token refresh. */
  const char *oauth2_client_secret;
  /** @brief Optional filesystem path persisted via
   * `c_orm_store_token_secure_at` after token rotation. */
  const char *oauth2_token_store_path;
  /** @brief Optional `c-abstract-http` progress & cooperative cancellation
   * binding (`cancel_requested`). */
  struct CmpProgressBinding *progress_binding;
  /** @brief Conflict resolution policy for HTTP 409/412 and dirty pull rows. */
  cfc_room_conflict_policy_e conflict_policy;
  /** @brief Custom conflict resolver callback (required when
   * `conflict_policy == CFC_CONFLICT_CUSTOM`). */
  cfc_room_conflict_resolver_fn conflict_resolver_fn;
  /** @brief Opaque user pointer forwarded to `conflict_resolver_fn`. */
  void *conflict_userdata;
  /** @brief Optional `cdd-c` JSON reflection/callback codec (zeroed uses
   * `dao->meta`). */
  cfc_room_json_codec_t json_codec;
  /** @brief Send `HTTP_PATCH` instead of `HTTP_PUT` for `LOCAL_UPDATED` rows
   * when `CFC_TRUE`. */
  cfc_bool_e use_patch_for_updates;
  /** @brief Optional timestamp column name for `LAST_WRITE_WINS` (NULL defaults
   * to `"updated_at"`). */
  const char *updated_at_column;
  /** @brief Maximum pagination hops per `cfc_room_sync_pull` call (0 defaults
   * to 64). */
  size_t max_pull_pages;
  /** @brief Optional deterministic clock callback (NULL uses
   * `c_orm_oauth2_get_current_timestamp`). */
  cfc_room_clock_fn clock_fn;
  /** @brief Opaque user context forwarded to `clock_fn`. */
  void *clock_userdata;
} cfc_room_sync_config_t;

/**
 * @brief Inspected outbox row snapshot retrieved from `_cfc_room_sync_outbox`.
 */
typedef struct cfc_room_sync_outbox_entry {
  /** @brief Current synchronization state of the row. */
  cfc_room_sync_state_e sync_state;
  /** @brief Local mutation UNIX timestamp in seconds. */
  int64_t local_updated_at;
  /** @brief Optional base ETag string buffer (`""` when unset). */
  char base_etag[128];
  /** @brief Number of failed push attempts recorded for this row. */
  int32_t retry_count;
  /** @brief Last push error summary buffer (`""` when unset). */
  char last_error[128];
} cfc_room_sync_outbox_entry_t;

/* ========================================================================== */
/* cdd-c Struct <-> JSON Serialization, Hydration & Merge-Patch Helpers       */
/* ========================================================================== */

/**
 * @brief Serializes a C entity struct into a compact heap-allocated JSON object
 * string using `codec` (`to_json_fn` or `cdd_reflect_to_json`) or `meta`
 * (`c_orm_get_field_value` + `cdd_json_*`).
 * @param meta Non-NULL table metadata describing `entity` (may be NULL only
 * when `codec` provides `to_json_fn` or `reflect_type`).
 * @param codec Optional JSON codec descriptor (may be NULL).
 * @param alloc Optional allocator used to allocate `*out_json` (NULL uses
 * default allocator).
 * @param entity Non-NULL entity struct pointer.
 * @param out_json Non-NULL output receiving heap JSON string (free via
 * `cfc_alloc_free` / `cfc_free`).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_PARSE.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_json_entity_to_string(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const cfc_allocator_t *alloc, const void *entity, char **out_json);

/**
 * @brief Hydrates or delta-patches an entity C struct in-place from a JSON
 * object string using `codec` (`from_json_fn` or
 * `cdd_reflect_from_json_object`) or `meta` (`cdd_json_*` +
 * `c_orm_set_field_value`).
 * @param meta Non-NULL table metadata describing `out_entity` (may be NULL only
 * when `codec` provides `from_json_fn` or `reflect_type`).
 * @param codec Optional JSON codec descriptor (may be NULL).
 * @param json_str Non-NULL NUL-terminated JSON object text.
 * @param out_entity Non-NULL pointer to caller-allocated entity struct.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_PARSE.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_json_entity_from_string(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const char *json_str, void *out_entity);

/**
 * @brief Applies an RFC 7396 JSON Merge Patch string onto an existing hydrated
 * entity C struct in-place (preserving unmentioned fields and clearing fields
 * set to `null`).
 * @param meta Table metadata describing `target_entity` (may be NULL when
 * `codec->reflect_type != NULL`).
 * @param codec Optional JSON codec descriptor (uses
 * `cdd_reflect_apply_merge_patch` when `reflect_type != NULL`).
 * @param target_entity Non-NULL mutable entity struct instance.
 * @param patch_json Non-NULL NUL-terminated JSON Merge Patch object string.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_PARSE.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_json_entity_merge_patch(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    void *target_entity, const char *patch_json);

/**
 * @brief Parses either a bare JSON array (`[{...}, ...]`) or an envelope
 * response (`{"items": [{...}], "next_cursor": "..."}`) into a hydrated
 * `cfc_room_array_t` (free with `cfc_room_array_free`) and optional
 * `*out_next_cursor` string.
 * @param meta Non-NULL table metadata describing array elements.
 * @param codec Optional JSON codec descriptor (may be NULL).
 * @param alloc Optional allocator for `*out_next_cursor` (NULL uses default).
 * @param json_str Non-NULL NUL-terminated JSON payload.
 * @param out_items Non-NULL zero-initialized `cfc_room_array_t` output.
 * @param out_next_cursor Optional output pointer receiving heap cursor string
 * (or NULL when absent/null).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_NOMEM, or CFC_ERR_PARSE.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_json_parse_collection(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    const cfc_allocator_t *alloc, const char *json_str,
    cfc_room_array_t *out_items, char **out_next_cursor);

/* ========================================================================== */
/* Room Offline-First Sync Engine Lifecycle, Outbox & Push/Pull Execution     */
/* ========================================================================== */

/**
 * @brief Bootstraps `_cfc_room_sync_outbox` and `_cfc_room_sync_cursor`
 * metadata tables on `dao`'s database, attaches offline mutation tracking to
 * `dao`, and creates reactive sync telemetry signals.
 * @param dao Non-NULL DAO handle (must have at least one primary key column and
 * must not already have another active `cfc_room_sync_t` attached).
 * @param config Non-NULL sync configuration (`collection_url` must be non-NULL
 * and non-empty when `http_client != NULL`; `conflict_resolver_fn` must be
 * non-NULL when `conflict_policy == CFC_CONFLICT_CUSTOM`).
 * @param out_sync Non-NULL output pointer receiving created sync engine handle.
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_CONFLICT if `dao` already
 * has a sync engine attached, CFC_ERR_NOMEM, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_create(cfc_room_dao_t *dao, const cfc_room_sync_config_t *config,
                     cfc_room_sync_t **out_sync);

/**
 * @brief Detaches sync tracking from its DAO, destroys reactive sync telemetry
 * signals, frees owned strings, and sets `*sync = NULL` (persisted SQLite
 * outbox and cursor tables remain intact across restarts).
 * @param sync Non-NULL address of sync engine pointer (`*sync` may be NULL).
 * @return CFC_OK on success, or percolated teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_destroy(cfc_room_sync_t **sync);

/**
 * @brief Records or coalesces a local `CREATE` mutation for `pk_text` in
 * `_cfc_room_sync_outbox`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_record_created(cfc_room_sync_t *sync, const char *pk_text);

/**
 * @brief Records or coalesces a local `UPDATE` mutation for `pk_text` in
 * `_cfc_room_sync_outbox` (`LOCAL_CREATED + update -> LOCAL_CREATED`;
 * `CLEAN + update -> LOCAL_UPDATED`).
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_record_updated(cfc_room_sync_t *sync, const char *pk_text);

/**
 * @brief Records or coalesces a local `DELETE` mutation for `pk_text` in
 * `_cfc_room_sync_outbox` (`LOCAL_CREATED + delete` removes outbox row
 * immediately; `CLEAN / LOCAL_UPDATED + delete -> LOCAL_DELETED` tombstone).
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_record_deleted(cfc_room_sync_t *sync, const char *pk_text);

/**
 * @brief Associates a known server `base_etag` with `pk_text` in
 * `_cfc_room_sync_outbox` for conditional `If-Match` updates/deletes.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @param base_etag Optional ETag string (NULL or `""` clears stored ETag).
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_set_base_etag(
    cfc_room_sync_t *sync, const char *pk_text, const char *base_etag);

/**
 * @brief Queries the current outbox state of `pk_text` (returning
 * `CFC_SYNC_CLEAN` when absent from `_cfc_room_sync_outbox`).
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @param out_state Non-NULL output receiving `cfc_room_sync_state_e`.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_get_row_state(cfc_room_sync_t *sync, const char *pk_text,
                            cfc_room_sync_state_e *out_state);

/**
 * @brief Queries the full `_cfc_room_sync_outbox` metadata record for
 * `pk_text`.
 * @param sync Non-NULL sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @param out_entry Non-NULL output receiving outbox entry details.
 * @return CFC_OK on success, CFC_ERR_NOT_FOUND if absent, CFC_ERR_INVAL, or
 * CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_get_outbox_entry(cfc_room_sync_t *sync, const char *pk_text,
                               cfc_room_sync_outbox_entry_t *out_entry);

/**
 * @brief Counts pending non-clean rows (`sync_state != CFC_SYNC_CLEAN`) for
 * `sync`'s table in `_cfc_room_sync_outbox`.
 * @param sync Non-NULL sync engine handle.
 * @param out_count Non-NULL output receiving dirty row count.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_get_pending_count(cfc_room_sync_t *sync, size_t *out_count);

/**
 * @brief Reads persisted pull cursor and ETag state from
 * `_cfc_room_sync_cursor` for `sync`'s table.
 * @param sync Non-NULL sync engine handle.
 * @param out_cursor_buf Optional buffer receiving `last_sync_cursor` (`""` if
 * unset).
 * @param cursor_buf_cap Capacity of `out_cursor_buf` in bytes.
 * @param out_etag_buf Optional buffer receiving `last_etag` (`""` if unset).
 * @param etag_buf_cap Capacity of `out_etag_buf` in bytes.
 * @param out_last_synced_at Optional output receiving `last_synced_at` epoch
 * seconds (0 if never synced).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_OVERFLOW, or CFC_ERR_DB.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_get_cursor(
    cfc_room_sync_t *sync, char *out_cursor_buf, size_t cursor_buf_cap,
    char *out_etag_buf, size_t etag_buf_cap, int64_t *out_last_synced_at);

/**
 * @brief Pushes all pending local outbox mutations (`LOCAL_CREATED` via POST,
 * `LOCAL_UPDATED` via PUT/PATCH + `If-Match`, `LOCAL_DELETED` via DELETE) to
 * the configured REST endpoint with OAuth2 auto-refresh and conflict handling.
 * @param sync Non-NULL sync engine handle with configured `http_client` and
 * `collection_url`.
 * @return CFC_OK on success, CFC_ERR_CANCELLED, CFC_ERR_AUTH, CFC_ERR_CONFLICT,
 * CFC_ERR_NETWORK, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_push(cfc_room_sync_t *sync);

/**
 * @brief Pulls remote delta pages (`?since=<cursor>` / `If-None-Match: <etag>`,
 * fast-pathing HTTP 304), resolves conflicts against unpushed dirty rows,
 * batch-upserts clean items inside a single Room transaction, updates
 * `_cfc_room_sync_cursor`, and flushes `InvalidationTracker` once.
 * @param sync Non-NULL sync engine handle with configured `http_client` and
 * `collection_url`.
 * @return CFC_OK on success, CFC_ERR_CANCELLED, CFC_ERR_AUTH, CFC_ERR_CONFLICT,
 * CFC_ERR_NETWORK, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_pull(cfc_room_sync_t *sync);

/**
 * @brief Executes a full bidirectional offline-first sync cycle
 * (`cfc_room_sync_push` followed by `cfc_room_sync_pull`), toggling
 * `is_syncing_signal` and updating `pending_dirty_count_signal` and
 * `last_sync_error_signal`.
 * @param sync Non-NULL sync engine handle.
 * @return CFC_OK on success, or percolated push/pull error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_run(cfc_room_sync_t *sync);

/**
 * @brief Drop-in 1-call convenience helper matching `cmn_room_dao_sync`:
 * attaches a sync engine to `dao` (or reuses its active one if unset), runs a
 * bidirectional push+pull against `sync_url`, and detaches temporary state.
 * @param dao Non-NULL DAO handle.
 * @param http_client Non-NULL `c-abstract-http` client handle.
 * @param sync_url Non-NULL, non-empty REST collection endpoint URL.
 * @return CFC_OK on success, or percolated sync error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_dao_sync(
    cfc_room_dao_t *dao, struct HttpClient *http_client, const char *sync_url);

/* ========================================================================== */
/* Reactive Sync Telemetry Signals                                            */
/* ========================================================================== */

/**
 * @brief Retrieves the borrowed `CFC_SIGNAL_TYPE_BOOL` signal indicating
 * whether a sync operation is currently in flight.
 * @param sync Non-NULL sync engine handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_UNSUPPORTED when built
 * with `CFC_ENABLE_SIGNALS=OFF`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_get_is_syncing_signal(
    const cfc_room_sync_t *sync, cfc_signal_t **out_signal);

/**
 * @brief Retrieves the borrowed `CFC_SIGNAL_TYPE_INT32` signal tracking the
 * count of pending dirty rows in `_cfc_room_sync_outbox`.
 * @param sync Non-NULL sync engine handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_UNSUPPORTED when built
 * with `CFC_ENABLE_SIGNALS=OFF`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_room_sync_get_pending_dirty_count_signal(const cfc_room_sync_t *sync,
                                             cfc_signal_t **out_signal);

/**
 * @brief Retrieves the borrowed `CFC_SIGNAL_TYPE_INT32` signal holding the most
 * recent `cfc_error_e` status from push/pull/run (`CFC_OK` when healthy).
 * @param sync Non-NULL sync engine handle.
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_UNSUPPORTED when built
 * with `CFC_ENABLE_SIGNALS=OFF`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_get_last_sync_error_signal(
    const cfc_room_sync_t *sync, cfc_signal_t **out_signal);

/* ========================================================================== */
/* Real-Time SSE & WebSocket Invalidation / Delta Adapters                    */
/* ========================================================================== */

/**
 * @brief Processes a real-time JSON notification or delta payload (e.g.
 * `{"table":"users","action":"invalidate"}`,
 * `{"table":"users","action":"pull"}`,
 * `{"table":"users","action":"upsert","entity":{...}}`, or
 * `{"table":"users","action":"delete","id":42}`).
 * @param sync Non-NULL sync engine handle.
 * @param json_payload Non-NULL UTF-8 JSON buffer.
 * @param payload_len Byte length of `json_payload` (must be > 0).
 * @return CFC_OK on success, CFC_ERR_INVAL, CFC_ERR_PARSE, or percolated DB/net
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_handle_realtime_json(
    cfc_room_sync_t *sync, const char *json_payload, size_t payload_len);

/**
 * @brief Handles a parsed `c-abstract-http` Server-Sent Event (`http_sse.h`),
 * forwarding non-empty `ev->data` JSON payloads to
 * `cfc_room_sync_handle_realtime_json`.
 * @param sync Non-NULL sync engine handle.
 * @param ev Non-NULL SSE event descriptor.
 * @return CFC_OK on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_handle_sse_event(
    cfc_room_sync_t *sync, const struct c_abstract_http_sse_event *ev);

/**
 * @brief Handles a parsed `c-abstract-http` WebSocket frame (`http_ws.h`),
 * forwarding `TEXT` frame payloads to `cfc_room_sync_handle_realtime_json` and
 * ignoring control frames (`PING`, `PONG`, `CLOSE`).
 * @param sync Non-NULL sync engine handle.
 * @param ev Non-NULL WebSocket frame event descriptor.
 * @return CFC_OK on success, or percolated error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_room_sync_handle_ws_event(
    cfc_room_sync_t *sync, const struct c_abstract_http_ws_event *ev);

/**
 * @brief Direct `c_abstract_http_sse_on_event`-compatible callback adapter
 * (`user_data` must be `cfc_room_sync_t *`).
 * @param ev Incoming SSE event from `c-abstract-http`.
 * @param user_data Pointer to `cfc_room_sync_t`.
 * @return `C_ABSTRACT_HTTP_SUCCESS` on success, or mapped
 * `c_abstract_http_error_t`.
 */
CFC_NO_DISCARD CFC_EXPORT c_abstract_http_error_t cfc_room_sync_sse_adapter_cb(
    const struct c_abstract_http_sse_event *ev, void *user_data);

/**
 * @brief Direct `c_abstract_http_ws_on_message`-compatible callback adapter
 * (`user_data` must be `cfc_room_sync_t *`).
 * @param ev Incoming WebSocket frame from `c-abstract-http`.
 * @param user_data Pointer to `cfc_room_sync_t`.
 * @return `C_ABSTRACT_HTTP_SUCCESS` on success, or mapped
 * `c_abstract_http_error_t`.
 */
CFC_NO_DISCARD CFC_EXPORT c_abstract_http_error_t cfc_room_sync_ws_adapter_cb(
    const struct c_abstract_http_ws_event *ev, void *user_data);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_SYNC_H */
