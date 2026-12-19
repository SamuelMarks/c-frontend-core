/**
 * @file preferences_internal.h
 * @brief Internal shared structures and helpers across `preferences.c`,
 * `preferences_backends.c`, and `preferences_crypto.c`.
 */

#ifndef CFC_PREFERENCES_INTERNAL_H
#define CFC_PREFERENCES_INTERNAL_H

/* clang-format off */
#include <stddef.h>
#include "cfc/preferences.h"
#ifndef CFC_NO_ROOM
#include "cfc/room_db.h"
#endif
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @brief Internal persisted value type tag for `_cfc_preferences` and JSON.
 */
typedef enum cfc_pref_val_type {
  /** @brief UTF-8 string entry (`str_val`). */
  CFC_PREF_VAL_STRING = 1,
  /** @brief Signed 32-bit integer entry (`i32_val`). */
  CFC_PREF_VAL_INT32 = 2,
  /** @brief Signed 64-bit integer entry (`i64_val`). */
  CFC_PREF_VAL_INT64 = 3,
  /** @brief IEEE-754 double entry (`f64_val`). */
  CFC_PREF_VAL_FLOAT64 = 4,
  /** @brief Boolean entry (`bool_val`). */
  CFC_PREF_VAL_BOOL = 5,
  /** @brief Raw binary blob entry (`blob_data`, `blob_len`). */
  CFC_PREF_VAL_BINARY = 6,
  /** @brief Hex-encoded authenticated ciphertext entry (`str_val`). */
  CFC_PREF_VAL_SECRET = 7
} cfc_pref_val_type_e;

/**
 * @brief Single in-memory preference / secret entry inside `cfc_preferences_t`.
 */
typedef struct cfc_pref_entry {
  /** @brief Owned heap key name. */
  char *key;
  /** @brief Entry value type discriminator. */
  cfc_pref_val_type_e type;
  /** @brief Owned heap UTF-8 string or hex ciphertext (`STRING` / `SECRET`). */
  char *str_val;
  /** @brief Signed 32-bit integer payload (`INT32`). */
  int32_t i32_val;
  /** @brief Signed 64-bit integer payload (`INT64`). */
  int64_t i64_val;
  /** @brief IEEE-754 double payload (`FLOAT64`). */
  double f64_val;
  /** @brief Boolean payload (`BOOL`). */
  cfc_bool_e bool_val;
  /** @brief Owned binary buffer (`BINARY`, NULL when `blob_len == 0`). */
  unsigned char *blob_data;
  /** @brief Byte length of `blob_data` (`BINARY`). */
  size_t blob_len;
} cfc_pref_entry_t;

#ifndef CFC_NO_SIGNALS
/**
 * @brief Registered live `cfc_signal_t *` observer for a specific preference
 * key.
 */
typedef struct cfc_pref_observer {
  /** @brief Owned heap key name being observed. */
  char *key;
  /** @brief Signal value type (`INT32`, `INT64`, `FLOAT64`, `BOOL`, `STRING`).
   */
  cfc_signal_type_e sig_type;
  /** @brief Owned clone of default payload restored when `key` is removed. */
  cfc_signal_payload_u default_val;
  /** @brief Owned reactive `cfc_signal_t *` returned to observers. */
  cfc_signal_t *signal;
} cfc_pref_observer_t;
#endif

/**
 * @brief Concrete `cfc_preferences_t` datastore state.
 */
struct cfc_preferences {
  /** @brief Copy of custom allocator when `alloc != NULL`. */
  cfc_allocator_t custom_alloc;
  /** @brief Active allocator pointer (`&custom_alloc` or NULL). */
  const cfc_allocator_t *alloc;
  /** @brief Active storage backend. */
  cfc_preferences_backend_e backend;
  /** @brief Owned heap copy of file path or WASM storage namespace key. */
  char *file_path;
  /** @brief Flush immediately on every mutation when `CFC_TRUE`. */
  cfc_bool_e auto_flush;
  /** @brief `CFC_TRUE` when unpersisted mutations exist since last flush. */
  cfc_bool_e is_dirty;
  /** @brief `CFC_TRUE` once any `CFC_PREF_VAL_SECRET` entry is stored/loaded.
   */
  cfc_bool_e has_secrets;
  /** @brief Copy of optional custom WASM storage bridge vtable. */
  cfc_wasm_storage_vtable_t wasm_vtable;
  /** @brief `CFC_TRUE` when `wasm_vtable` was supplied by caller. */
  cfc_bool_e has_wasm_vtable;
#ifndef CFC_NO_SIGNALS
  /** @brief Target signal graph for `observe_key` signals (NULL = default). */
  cfc_signal_graph_t *signal_graph;
  /** @brief Dynamic array of key observers. */
  cfc_pref_observer_t *observers;
  /** @brief Number of registered key observers. */
  size_t obs_count;
  /** @brief Allocated capacity of `observers`. */
  size_t obs_cap;
#endif
#ifndef CFC_NO_ROOM
  /** @brief Active Room database handle for `CFC_PREFS_BACKEND_ROOM_SQLITE`. */
  cfc_room_db_t *room_db;
  /** @brief `CFC_TRUE` if `room_db` was opened internally and must be closed.
   */
  cfc_bool_e owns_room_db;
#endif
  /** @brief Dynamic array of key-value/secret entries. */
  cfc_pref_entry_t *entries;
  /** @brief Number of entries in `entries`. */
  size_t count;
  /** @brief Allocated capacity of `entries`. */
  size_t cap;
};

/**
 * @brief Preserves earliest error across sequential cleanup operations.
 * @param next_err Error from latest teardown call.
 * @param prev_err Previously accumulated error (`CFC_OK` if none).
 * @return `prev_err` if non-OK, else `next_err`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err);

/**
 * @brief Frees `*ptr` via `alloc`, clears `*ptr`, and preserves `prev_err`.
 * @param alloc Optional custom allocator.
 * @param ptr Non-NULL address of heap pointer to free.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err);

/**
 * @brief Zero-scrubs `*str_ptr` (when non-NULL), frees it via `alloc`, clears
 * `*str_ptr = NULL`, and preserves `prev_err`.
 * @param alloc Optional custom allocator.
 * @param str_ptr Non-NULL address of heap string pointer.
 * @param prev_err Previously accumulated error code.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_scrub_free_str_destroy(
    const cfc_allocator_t *alloc, char **str_ptr, cfc_error_e prev_err);

/**
 * @brief Releases owned payload buffers inside `entry` (scrubbing secret
 * ciphertexts first) while preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param entry Non-NULL entry whose value fields are cleared.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
CFC_NO_DISCARD cfc_error_e
cfc_pref_clear_entry_val_destroy(const cfc_allocator_t *alloc,
                                 cfc_pref_entry_t *entry, cfc_error_e prev_err);

/**
 * @brief Finds or appends an entry slot for `key` in `prefs->entries`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_slot Non-NULL output receiving mutable `cfc_pref_entry_t *`.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_ensure_slot(cfc_preferences_t *prefs,
                                                const char *key,
                                                cfc_pref_entry_t **out_slot);

/**
 * @brief Inserts or updates a string/secret entry (`CFC_PREF_VAL_STRING` or
 * `CFC_PREF_VAL_SECRET`), notifies observers, and auto-flushes if configured.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param val_type `CFC_PREF_VAL_STRING` or `CFC_PREF_VAL_SECRET`.
 * @param str_val Non-NULL string/ciphertext to copy.
 * @return `CFC_OK` on success, or percolated error.
 */
CFC_NO_DISCARD cfc_error_e
cfc_pref_put_str_internal(cfc_preferences_t *prefs, const char *key,
                          cfc_pref_val_type_e val_type, const char *str_val);

/**
 * @brief Looks up an entry by `key` in `prefs` (`*out_entry` is NULL if
 * absent).
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL preference key.
 * @param out_entry Non-NULL output receiving borrowed entry pointer or NULL.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e
cfc_pref_find_entry_destroy(const cfc_preferences_t *prefs, const char *key,
                            const cfc_pref_entry_t **out_entry);

/**
 * @brief Applies owner-only (`0600`) file permissions to `utf8_path` via
 * `cfs_permissions`.
 * @param alloc Optional allocator for temporary path conversion.
 * @param utf8_path Non-NULL target filesystem path.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM` / `CFC_ERR_IO`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_apply_owner_only_perms(
    const cfc_allocator_t *alloc, const char *utf8_path);

/**
 * @brief Hydrates `prefs` from `prefs->file_path` if the JSON file already
 * exists on disk.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_IO`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_load_cfs_json(cfc_preferences_t *prefs);

/**
 * @brief Atomically writes serialized JSON to `<file_path>.tmp`, applies `0600`
 * owner-only permissions via `cfs_permissions`, and renames onto `<file_path>`
 * via `cfs_rename`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_IO`.
 */
CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_cfs_json(const cfc_preferences_t *prefs);

#ifndef CFC_NO_ROOM
/**
 * @brief Bootstraps `_cfc_preferences` and hydrates persisted rows from
 * `prefs->room_db`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_DB`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_load_room_sqlite(cfc_preferences_t *prefs);

/**
 * @brief Flushes all entries into `_cfc_preferences` inside an atomic Room
 * transaction.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK` or `CFC_ERR_DB`.
 */
CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_room_sqlite(const cfc_preferences_t *prefs);
#endif

/**
 * @brief Hydrates `prefs` from `CFC_PREFS_BACKEND_WASM_STORAGE`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_IO`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_load_wasm(cfc_preferences_t *prefs);

/**
 * @brief Flushes `prefs` to `CFC_PREFS_BACKEND_WASM_STORAGE`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_IO`.
 */
CFC_NO_DISCARD cfc_error_e cfc_pref_flush_wasm(const cfc_preferences_t *prefs);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_PREFERENCES_INTERNAL_H */
