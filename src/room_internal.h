/**
 * @file room_internal.h
 * @brief Internal shared structures and helper declarations for room_db.c,
 * room_invalidation.c, room_dao.c, room_sync.c, room_sync_json.c, and
 * room_sync_realtime.c.
 */

#ifndef CFC_ROOM_INTERNAL_H
#define CFC_ROOM_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#include "cfc/room_dao.h"
#include "cfc/room_db.h"
#include "cfc/room_invalidation.h"
#include "cfc/room_sync.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#ifdef CFC_TESTING
/** @brief Exports internal Room helpers solely in test builds for white-box
 * shared-library unit tests. */
#define CFC_ROOM_INTERNAL_API CFC_EXPORT
#else
/** @brief Keeps internal Room helpers hidden in production shared libraries. */
#define CFC_ROOM_INTERNAL_API
#endif

/**
 * @brief Tracked table slot in cfc_room_invalidation_t.
 */
typedef struct cfc_room_table_slot {
  /** @brief Owned heap-duplicated NUL-terminated table name. */
  char *name;
  /** @brief Monotonically increasing committed mutation counter. */
  int64_t version;
#ifndef CFC_NO_SIGNALS
  /** @brief Optional lazily created INT64 signal reflecting version. */
  cfc_signal_t *version_signal;
#endif
} cfc_room_table_slot_t;

/**
 * @brief Subscribed table invalidation callback record.
 */
typedef struct cfc_room_observer {
  /** @brief Unique non-zero subscription identifier. */
  uint64_t sub_id;
  /** @brief Dynamic bitset of watched table slots. */
  uint64_t *watch_bits;
  /** @brief Number of 64-bit words allocated in watch_bits[]. */
  size_t word_count;
  /** @brief User observer callback function. */
  cfc_room_invalidation_cb callback_fn;
  /** @brief Opaque user context forwarded to callback_fn. */
  void *userdata;
} cfc_room_observer_t;

/**
 * @brief Concrete table InvalidationTracker embedded inside cfc_room_db_t.
 */
struct cfc_room_invalidation {
  /** @brief Back-pointer to owning Room database. */
  cfc_room_db_t *db;
  /** @brief Dynamic array of registered table slots. */
  cfc_room_table_slot_t *tables;
  /** @brief Number of registered tables. */
  size_t table_count;
  /** @brief Allocated element capacity of tables[]. */
  size_t table_cap;
  /** @brief Number of uint64_t words required to cover table_cap slots. */
  size_t bitset_words;
  /** @brief Dynamic array of active callback subscriptions. */
  cfc_room_observer_t *observers;
  /** @brief Number of active callback subscriptions. */
  size_t observer_count;
  /** @brief Allocated element capacity of observers[]. */
  size_t observer_cap;
  /** @brief Next monotonic non-zero subscription ID to assign. */
  uint64_t next_sub_id;
  /** @brief Per-transaction-depth stack of dirty table bitsets. */
  uint64_t **tx_dirty_stack;
  /** @brief Allocated depth capacity of tx_dirty_stack[]. */
  size_t tx_dirty_cap;
};

#ifndef CFC_NO_SIGNALS
/**
 * @brief Live observed query binding owned by a cfc_room_dao_t.
 */
typedef struct cfc_room_observed_query {
  /** @brief Back-pointer to owning DAO handle. */
  cfc_room_dao_t *dao;
  /** @brief CFC_TRUE for observe_by_id_int32, CFC_FALSE for observe_all. */
  cfc_bool_e is_by_id;
  /** @brief Observed int32_t primary key when is_by_id == CFC_TRUE. */
  int32_t target_id;
  /** @brief Active subscription ID on db's InvalidationTracker (0 if detached).
   */
  uint64_t sub_id;
  /** @brief Owned CFC_SIGNAL_TYPE_POINTER signal emitting snapshots. */
  cfc_signal_t *signal;
  /** @brief Payload destructor callback for pre-adoption refresh cleanup. */
  cfc_destructor_fn dtor_fn;
} cfc_room_observed_query_t;
#endif

/**
 * @brief Concrete metadata-driven Room Data Access Object structure.
 */
struct cfc_room_dao {
  /** @brief Owning Room database (NULL after db is closed prior to dao). */
  cfc_room_db_t *db;
  /** @brief Entity table metadata descriptor. */
  const c_orm_table_meta_t *meta;
  /** @brief Copy of custom allocator vtable when alloc != NULL. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (&custom_alloc or NULL for default). */
  const cfc_allocator_t *alloc;
  /** @brief Previous DAO in db->dao_head doubly-linked list. */
  struct cfc_room_dao *prev;
  /** @brief Next DAO in db->dao_head doubly-linked list. */
  struct cfc_room_dao *next;
  /** @brief Optional attached offline-first synchronization engine. */
  cfc_room_sync_t *sync;
  /** @brief Head of linked list of attached `cfc_room_paging_t` bridges. */
  void *paging_head;
  /** @brief Optional detach hook invoked when `dao` detaches from `db` or is
   * destroyed. */
  CFC_NO_DISCARD_FN_PTR cfc_error_e (*paging_detach_fn)(cfc_room_dao_t *dao,
                                                        cfc_error_e prev_err);
#ifndef CFC_NO_SIGNALS
  /** @brief Dynamic array of stable heap pointers to live observed queries. */
  cfc_room_observed_query_t **observed;
  /** @brief Number of active observed queries on this DAO. */
  size_t observed_count;
  /** @brief Allocated capacity of observed[]. */
  size_t observed_cap;
#endif
};

/**
 * @brief Internal DAO mutation kind forwarded to attached `cfc_room_sync_t`.
 */
typedef enum cfc_room_sync_mut_op {
  /** @brief Local row insert mutation. */
  CFC_ROOM_MUT_CREATE = 0,
  /** @brief Local row update or upsert mutation. */
  CFC_ROOM_MUT_UPDATE = 1,
  /** @brief Local row delete mutation. */
  CFC_ROOM_MUT_DELETE = 2
} cfc_room_sync_mut_op_e;

/**
 * @brief Concrete Room offline-first synchronization engine structure.
 */
struct cfc_room_sync {
  /** @brief Attached DAO handle (NULL if DAO/DB closed prior to sync destroy).
   */
  cfc_room_dao_t *dao;
  /** @brief Copy of custom allocator vtable when alloc != NULL. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (&custom_alloc or NULL for default). */
  const cfc_allocator_t *alloc;
  /** @brief Configured c-abstract-http client transport (may be NULL for
   * offline-only outbox tracking). */
  struct HttpClient *http_client;
  /** @brief Owned heap copy of REST collection URL (may be NULL when
   * http_client == NULL). */
  char *collection_url;
  /** @brief Optional mutable OAuth2 token pointer. */
  c_orm_oauth2_token_t *oauth2_token;
  /** @brief Optional owned heap copy of OAuth2 refresh endpoint URL. */
  char *oauth2_refresh_url;
  /** @brief Optional owned heap copy of OAuth2 client ID. */
  char *oauth2_client_id;
  /** @brief Optional owned heap copy of OAuth2 client secret. */
  char *oauth2_client_secret;
  /** @brief Optional owned heap copy of encrypted token persistence path. */
  char *oauth2_token_store_path;
  /** @brief Optional progress and cooperative cancellation binding. */
  struct CmpProgressBinding *progress_binding;
  /** @brief Configured conflict resolution policy. */
  cfc_room_conflict_policy_e conflict_policy;
  /** @brief Optional custom conflict resolver callback. */
  cfc_room_conflict_resolver_fn conflict_resolver_fn;
  /** @brief Opaque user context forwarded to conflict_resolver_fn. */
  void *conflict_userdata;
  /** @brief Optional cdd-c JSON reflection/callback codec. */
  cfc_room_json_codec_t json_codec;
  /** @brief Use HTTP_PATCH instead of HTTP_PUT for updates when CFC_TRUE. */
  cfc_bool_e use_patch_for_updates;
  /** @brief Owned heap copy of timestamp column name (default "updated_at"). */
  char *updated_at_column;
  /** @brief Maximum pull pagination hops per pull call. */
  size_t max_pull_pages;
  /** @brief Optional deterministic clock callback. */
  cfc_room_clock_fn clock_fn;
  /** @brief Opaque user context forwarded to clock_fn. */
  void *clock_userdata;
  /** @brief Suppresses automatic DAO outbox recording during internal remote
   * hydration. */
  cfc_bool_e suppress_outbox;
#ifndef CFC_NO_SIGNALS
  /** @brief Reactive BOOL signal indicating active sync execution. */
  cfc_signal_t *is_syncing_signal;
  /** @brief Reactive INT32 signal tracking dirty outbox row count. */
  cfc_signal_t *pending_dirty_count_signal;
  /** @brief Reactive INT32 signal holding last sync cfc_error_e code. */
  cfc_signal_t *last_sync_error_signal;
#endif
};

/**
 * @brief Concrete Room database lifecycle structure.
 */
struct cfc_room_db {
  /** @brief Underlying c-orm database connection handle. */
  c_orm_db_t *orm_db;
  /** @brief Custom allocator vtable copy when alloc != NULL. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (&custom_alloc or NULL for default). */
  const cfc_allocator_t *alloc;
  /** @brief Synchronization mode configured on open/wrap. */
  cfc_sync_mode_e sync_mode;
  /** @brief Database & tracker synchronization mutex. */
  cfc_mutex_t *mutex;
  /** @brief Optional UI dispatcher for reactive signal/observer marshaling. */
  cfc_ui_dispatcher_t ui_dispatcher;
  /** @brief Optional isolated signal graph (NULL uses default graph). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Whether PRAGMA foreign_keys = ON was requested. */
  cfc_bool_e enable_foreign_keys;
  /** @brief Current nested transaction/savepoint depth (0 = autocommit). */
  size_t tx_depth;
  /** @brief Embedded table InvalidationTracker state. */
  struct cfc_room_invalidation invalidation;
  /** @brief Head of doubly-linked list of attached DAOs. */
  cfc_room_dao_t *dao_head;
};

/**
 * @brief Preserves earliest cleanup error across teardown calls.
 * @param next_err Error returned by latest cleanup operation.
 * @param prev_err Previously accumulated error (CFC_OK if none yet).
 * @return prev_err if non-OK, otherwise next_err.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_err_acc_destroy(cfc_error_e next_err, cfc_error_e prev_err);

/**
 * @brief Frees *ptr via alloc, sets *ptr = NULL, and preserves earliest error.
 * @param alloc Optional custom allocator pointer.
 * @param ptr Non-NULL address of heap pointer to free and clear.
 * @param prev_err Previously accumulated error (CFC_OK if none yet).
 * @return prev_err if non-OK, otherwise free error code.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_room_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err);

/**
 * @brief Translates a c-orm error code and accumulates with prev_err.
 * @param orm_err Error code returned by c-orm.
 * @param prev_err Previously accumulated error (CFC_OK if none yet).
 * @return prev_err if non-OK, otherwise mapped orm_err.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_orm_acc_destroy(c_orm_error_t orm_err, cfc_error_e prev_err);

/**
 * @brief Finalizes `query` (when non-NULL) and accumulates any driver finalize
 * error with `prev_err`.
 * @param orm_db Non-NULL `c-orm` database connection.
 * @param query Prepared statement handle (may be NULL).
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise mapped finalize error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_room_stmt_fin_acc_destroy(
    c_orm_db_t *orm_db, c_orm_query_t *query, cfc_error_e prev_err);

/**
 * @brief Translates a c-fs error code and accumulates with prev_err.
 * @param cfs_err Integer cfs_errc code returned by c-fs.
 * @param prev_err Previously accumulated error (CFC_OK if none yet).
 * @return prev_err if non-OK, otherwise mapped cfs_err.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_cfs_acc_destroy(int cfs_err, cfc_error_e prev_err);

/**
 * @brief Translates a c-orm error code into cfc_error_e via scratch slot.
 * @param orm_err Error code returned by c-orm.
 * @param scratch Non-NULL scratch pointer used for translation output.
 * @return Mapped cfc_error_e, or CFC_ERR_INVAL if scratch is NULL.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_orm_err_ex(c_orm_error_t orm_err, cfc_error_e *scratch);

/**
 * @brief Translates a c-fs error code into cfc_error_e via scratch slot.
 * @param cfs_err Integer cfs_errc code returned by c-fs.
 * @param scratch Non-NULL scratch pointer used for translation output.
 * @return Mapped cfc_error_e, or CFC_ERR_INVAL if scratch is NULL.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_cfs_err_ex(int cfs_err, cfc_error_e *scratch);

/**
 * @brief Unlocks mutex and preserves earliest error across prev_err and unlock.
 * @param mutex Non-NULL mutex handle to unlock.
 * @param prev_err Previously accumulated error (CFC_OK if none yet).
 * @return prev_err if non-OK, otherwise unlock result.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_mutex_unlock_destroy(cfc_mutex_t *mutex, cfc_error_e prev_err);

/**
 * @brief Rolls back an open Room transaction scope when `db->tx_depth >
 * base_depth` while preserving `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param base_depth Transaction depth recorded prior to `begin_transaction`.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise rollback result.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_tx_rollback_acc_destroy(cfc_room_db_t *db, size_t base_depth,
                                 cfc_error_e prev_err);

/**
 * @brief Double-quotes an SQL identifier ("name"), doubling embedded quotes.
 * @param ident Non-NULL NUL-terminated identifier string.
 * @param out_buf Non-NULL destination buffer.
 * @param buf_cap Capacity of out_buf in bytes.
 * @return CFC_OK on success, or CFC_ERR_OVERFLOW if out_buf is too small.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_quote_ident(const char *ident, char *out_buf, size_t buf_cap);

/**
 * @brief Concatenates two NUL-terminated strings `a` and `b` into `dst` with
 * Safe CRT bounds checking while preserving `prev_err`.
 * @param a Non-NULL first string.
 * @param b Non-NULL second string.
 * @param dst Non-NULL destination buffer.
 * @param dst_cap Capacity of `dst` in bytes.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` on success, or earliest error (`CFC_ERR_OVERFLOW` /
 * `CFC_ERR_INVAL`).
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_concat2_destroy(const char *a, const char *b, char *dst,
                         size_t dst_cap, cfc_error_e prev_err);

/**
 * @brief Formats `prefix` followed by decimal `uint64_t` `val` into `dst` with
 * Safe CRT bounds checking while preserving `prev_err`.
 * @param prefix Non-NULL NUL-terminated prefix string.
 * @param val Unsigned 64-bit integer value to append in base 10.
 * @param dst Non-NULL destination buffer.
 * @param dst_cap Capacity of `dst` in bytes.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` on success, or earliest error (`CFC_ERR_OVERFLOW` /
 * `CFC_ERR_INVAL`).
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_fmt_u64_prefix_destroy(const char *prefix, uint64_t val, char *dst,
                                size_t dst_cap, cfc_error_e prev_err);

/**
 * @brief Releases all table slots, signals, observers, and tx bitsets in
 * db->invalidation.
 * @param db Non-NULL Room database handle.
 * @param prev_err Accumulated teardown error code.
 * @return Earliest teardown error encountered, or CFC_OK.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_cleanup_destroy(cfc_room_db_t *db, cfc_error_e prev_err);

/**
 * @brief Pushes a zeroed dirty bitset frame for a newly opened transaction
 * level (`new_depth >= 1`).
 * @param db Non-NULL Room database handle.
 * @param new_depth Target transaction depth (1-based).
 * @return CFC_OK on success, or CFC_ERR_NOMEM.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_tx_push(cfc_room_db_t *db, size_t new_depth);

/**
 * @brief Snapshots and clears `inv->tx_dirty_stack[0]` when outermost
 * transaction (`prev_depth == 1`) commits while `db->mutex` is held.
 * @param db Non-NULL Room database handle (mutex locked).
 * @param out_copy_raw Non-NULL output receiving heap bitset snapshot (or NULL
 * if no tables were dirtied).
 * @param out_words Non-NULL output receiving bitset word count.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM`.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_tx_take_locked_destroy(cfc_room_db_t *db,
                                             void **out_copy_raw,
                                             size_t *out_words);

/**
 * @brief Dispatches and frees a dirty-bitset snapshot captured by
 * `cfc_room_invalidation_tx_take_locked_destroy` after `db->mutex` is released,
 * preserving `prev_err`.
 * @param db Non-NULL Room database handle (mutex unlocked).
 * @param io_copy_raw Non-NULL address of snapshot buffer pointer (safe when
 * `*io_copy_raw == NULL`).
 * @param words Number of 64-bit words in `*io_copy_raw`.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_tx_flush_taken_destroy(cfc_room_db_t *db,
                                             void **io_copy_raw, size_t words,
                                             cfc_error_e prev_err);

/**
 * @brief Merges dirty bits on inner savepoint commit (`prev_depth >= 2`) while
 * `db->mutex` is held.
 * @param db Non-NULL Room database handle (mutex locked).
 * @param prev_depth Inner savepoint depth prior to commit (`>= 2`).
 * @return `CFC_OK` always.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_tx_merge_locked_destroy(cfc_room_db_t *db,
                                              size_t prev_depth);

/**
 * @brief Discards dirty bits for the rolled-back transaction/savepoint scope.
 * @param db Non-NULL Room database handle.
 * @param prev_depth Previous transaction depth prior to rollback (>= 1).
 * @return CFC_OK always.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_tx_rollback_destroy(cfc_room_db_t *db, size_t prev_depth);

/**
 * @brief Marks every registered table slot dirty and flushes notifications
 * (used after cfc_room_db_import_file).
 * @param db Non-NULL Room database handle.
 * @return CFC_OK on success, or percolated error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_invalidation_notify_all(cfc_room_db_t *db);

/**
 * @brief Detaches a live DAO from db during cfc_room_db_close, tearing down its
 * active observed queries and signals safely.
 * @param dao Non-NULL DAO handle currently linked to db.
 * @param prev_err Previously accumulated teardown error.
 * @return Earliest teardown error encountered, or CFC_OK.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_dao_detach_from_db_destroy(cfc_room_dao_t *dao, cfc_error_e prev_err);

/**
 * @brief Extracts the primary key column of `entity` as NUL-terminated text.
 * @param meta Non-NULL entity table metadata with a primary key column.
 * @param entity Non-NULL pointer to entity struct.
 * @param out_buf Non-NULL destination character buffer.
 * @param buf_cap Capacity of out_buf in bytes.
 * @return CFC_OK on success, CFC_ERR_INVAL, or CFC_ERR_OVERFLOW.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_room_sync_extract_pk_text(
    const c_orm_table_meta_t *meta, const void *entity, char *out_buf,
    size_t buf_cap);

/**
 * @brief Records or coalesces outbox mutations for `count` contiguous entities
 * mutated through `dao` when `dao->sync != NULL` and `!suppress_outbox`.
 * @param dao Non-NULL DAO handle.
 * @param entities_array Non-NULL contiguous entity array (`count >= 1`).
 * @param count Number of entities in `entities_array`.
 * @param op Mutation operation (`CREATE`, `UPDATE`, `DELETE`).
 * @return CFC_OK on success, or percolated outbox error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_entities(cfc_room_dao_t *dao, const void *entities_array,
                              size_t count, cfc_room_sync_mut_op_e op);

/**
 * @brief Records or coalesces an outbox deletion for `pk_text` when
 * `dao->sync != NULL` and `!suppress_outbox`.
 * @param dao Non-NULL DAO handle.
 * @param pk_text Non-NULL, non-empty primary key text.
 * @return CFC_OK on success, or percolated outbox error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_pk_deleted(cfc_room_dao_t *dao, const char *pk_text);

/**
 * @brief Pre-delete hook executed before `cfc_room_dao_delete_all` to record
 * outbox tombstones (and drop `LOCAL_CREATED` rows) when `dao->sync != NULL`.
 * @param dao Non-NULL DAO handle.
 * @return CFC_OK on success, or percolated query/outbox error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_sync_on_dao_delete_all_pre(cfc_room_dao_t *dao);

/**
 * @brief Applies a single remote hydrated entity into `sync`'s local DB table
 * (resolving dirty outbox conflicts and notifying `InvalidationTracker`).
 * @param sync Non-NULL active sync engine handle.
 * @param remote_entity Non-NULL hydrated remote entity struct.
 * @param etag Optional ETag string to record as clean `base_etag` (may be
 * NULL).
 * @return CFC_OK on success, or percolated DB/conflict error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_sync_apply_remote_entity(cfc_room_sync_t *sync,
                                  const void *remote_entity, const char *etag);

/**
 * @brief Applies a remote deletion notification for `pk_text` onto `sync`'s
 * local DB table (respecting dirty local outbox edits unless `SERVER_WINS`).
 * @param sync Non-NULL active sync engine handle.
 * @param pk_text Non-NULL, non-empty primary key text string.
 * @return CFC_OK on success, or percolated DB error.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_sync_apply_remote_delete(cfc_room_sync_t *sync, const char *pk_text);

/**
 * @brief Releases reflected struct fields (when `reflect_type != NULL`) and
 * `c-orm` columns/relations on `entity` while preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param reflect_type Optional `cdd-c` reflection type descriptor.
 * @param entity Entity struct buffer (no-op if NULL).
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e
cfc_room_codec_entity_fields_destroy(const c_orm_table_meta_t *meta,
                                     const struct cdd_type_info *reflect_type,
                                     void *entity, cfc_error_e prev_err);

/**
 * @brief Releases reflected struct fields (when `codec != NULL &&
 * codec->reflect_type != NULL`) across all elements of `arr` and frees `arr`
 * via `cfc_room_array_free` while preserving `prev_err`.
 * @param meta Non-NULL entity table metadata.
 * @param codec Optional JSON codec descriptor.
 * @param arr Non-NULL array pointer to release.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_ROOM_INTERNAL_API CFC_NO_DISCARD cfc_error_e cfc_room_codec_array_destroy(
    const c_orm_table_meta_t *meta, const cfc_room_json_codec_t *codec,
    cfc_room_array_t *arr, cfc_error_e prev_err);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_ROOM_INTERNAL_H */
