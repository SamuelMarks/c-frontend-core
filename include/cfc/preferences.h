/**
 * @file preferences.h
 * @brief Cross-platform typed preferences, reactive key observation, and
 * authenticated ChaCha20-HMAC-SHA256 encrypted secret datastore.
 */

#ifndef CFC_PREFERENCES_H
#define CFC_PREFERENCES_H

/* clang-format off */
#include <stddef.h>
#include "cfc/error.h"
#include "cfc/export.h"
#include "cfc/memory.h"
#include "cfc/signals.h"
#include "cfc/types.h"
/* clang-format on */

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/** @brief Forward declaration of Room database handle (`room_db.h`). */
struct cfc_room_db;

/**
 * @brief Storage backend selection for `cfc_preferences_t`.
 */
typedef enum cfc_preferences_backend {
  /** @brief Ephemeral in-memory key-value store (testing / session cache). */
  CFC_PREFS_BACKEND_MEMORY = 0,
  /** @brief Persistent SQLite `_cfc_preferences` table via `cfc_room_db_t`. */
  CFC_PREFS_BACKEND_ROOM_SQLITE = 1,
  /** @brief Atomic temp-write-and-rename JSON file via `c-fs` + `cdd-c`. */
  CFC_PREFS_BACKEND_CFS_JSON = 2,
  /** @brief Browser Web Storage (`localStorage` + IDB/vtable) for WASM. */
  CFC_PREFS_BACKEND_WASM_STORAGE = 3
} cfc_preferences_backend_e;

/**
 * @brief Pluggable Web / custom KV storage bridge for
 * `CFC_PREFS_BACKEND_WASM_STORAGE` (used automatically via `EM_JS` when NULL
 * under `__EMSCRIPTEN__`, or injectable on native targets for custom/test web
 * storage).
 */
typedef struct cfc_wasm_storage_vtable {
  /** @brief Opaque context pointer passed to storage callbacks. */
  void *ctx;
  /**
   * @brief Reads a NUL-terminated UTF-8 payload for `storage_key`.
   * @param ctx Bridge context.
   * @param storage_key Non-NULL storage namespace key.
   * @param out_str Non-NULL output receiving heap string (allocated via store
   * allocator or freed by `free_str_fn`), or NULL when absent.
   * @return `CFC_OK` on success (including when absent with `*out_str ==
   * NULL`), `CFC_ERR_NOT_FOUND` when absent, or `CFC_ERR_IO` / `CFC_ERR_NOMEM`.
   */
  CFC_NO_DISCARD_FN_PTR cfc_error_e (*get_item_fn)(void *ctx,
                                                   const char *storage_key,
                                                   char **out_str);
  /**
   * @brief Persists a NUL-terminated UTF-8 payload under `storage_key`.
   * @param ctx Bridge context.
   * @param storage_key Non-NULL storage namespace key.
   * @param value_str Non-NULL UTF-8 payload string.
   * @return `CFC_OK` on success, or `CFC_ERR_IO` / `CFC_ERR_NOMEM`.
   */
  CFC_NO_DISCARD_FN_PTR cfc_error_e (*set_item_fn)(void *ctx,
                                                   const char *storage_key,
                                                   const char *value_str);
  /**
   * @brief Removes `storage_key` from external Web storage.
   * @param ctx Bridge context.
   * @param storage_key Non-NULL storage namespace key.
   * @return `CFC_OK` on success, or `CFC_ERR_IO`.
   */
  CFC_NO_DISCARD_FN_PTR cfc_error_e (*remove_item_fn)(void *ctx,
                                                      const char *storage_key);
  /**
   * @brief Optional deallocator for strings returned by `get_item_fn` (when
   * NULL, `cfc_alloc_free` with the preferences allocator is used).
   * @param ctx Bridge context.
   * @param str Non-NULL string returned by `get_item_fn`.
   * @return `CFC_OK` on success, or error code.
   */
  CFC_NO_DISCARD_FN_PTR cfc_error_e (*free_str_fn)(void *ctx, char *str);
} cfc_wasm_storage_vtable_t;

/**
 * @brief Configuration options for `cfc_preferences_open`.
 */
typedef struct cfc_preferences_config {
  /** @brief Selected persistence backend. */
  cfc_preferences_backend_e backend;
  /**
   * @brief Target file path for `CFC_PREFS_BACKEND_CFS_JSON`, dedicated SQLite
   * `.db` path when `room_db == NULL` for `CFC_PREFS_BACKEND_ROOM_SQLITE`, or
   * optional `localStorage` namespace key for `CFC_PREFS_BACKEND_WASM_STORAGE`
   * (defaults to `"_cfc_preferences"` when NULL on WASM).
   */
  const char *file_path;
  /**
   * @brief Optional borrowed `cfc_room_db_t *` for
   * `CFC_PREFS_BACKEND_ROOM_SQLITE` (not closed by `cfc_preferences_close`).
   * When NULL, `file_path` is opened and owned internally.
   */
  struct cfc_room_db *room_db;
  /**
   * @brief Automatically flush mutations to the backing store on every `set_*`,
   * `remove_key`, `clear_all`, and `set_secret` call when `CFC_TRUE`.
   */
  cfc_bool_e auto_flush;
  /** @brief Optional custom allocator vtable (NULL uses default allocator). */
  const cfc_allocator_t *allocator;
  /** @brief Optional reactive signal graph for `cfc_preferences_observe_key`.
   */
  cfc_signal_graph_t *signal_graph;
  /** @brief Optional Web storage vtable for `CFC_PREFS_BACKEND_WASM_STORAGE`.
   */
  const cfc_wasm_storage_vtable_t *wasm_vtable;
} cfc_preferences_config_t;

/**
 * @brief Opens and hydrates a preferences & encrypted secret datastore.
 * @param config Optional configuration (NULL opens an in-memory store).
 * @param out_prefs Non-NULL output pointer receiving the opened handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_UNSUPPORTED`,
 * `CFC_ERR_NOMEM`, `CFC_ERR_PARSE`, `CFC_ERR_DB`, or `CFC_ERR_IO`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_open(
    const cfc_preferences_config_t *config, cfc_preferences_t **out_prefs);

/**
 * @brief Explicitly flushes all in-memory preferences and secrets to the
 * configured persistent backend (`ROOM_SQLITE`, `CFS_JSON`, or `WASM_STORAGE`).
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, `CFC_ERR_DB`,
 * or `CFC_ERR_IO`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_flush(cfc_preferences_t *prefs);

/**
 * @brief Flushes any unpersisted changes, destroys owned reactive signals,
 * scrubs secret ciphertexts, closes any internally-owned Room DB, frees the
 * handle, and sets `*prefs = NULL`.
 * @param prefs Non-NULL address of `cfc_preferences_t *` (`*prefs` may be
 * NULL).
 * @return `CFC_OK` on success, or earliest flush/teardown error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_close(cfc_preferences_t **prefs);

/**
 * @brief Stores a NUL-terminated UTF-8 string preference under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param value Non-NULL UTF-8 string value.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_string(
    cfc_preferences_t *prefs, const char *key, const char *value);

/**
 * @brief Reads a heap-allocated copy of a string preference stored under `key`
 * (caller frees `*out_value` with the preferences allocator or `cfc_free`).
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_value Non-NULL output receiving newly allocated string copy.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND` if absent, `CFC_ERR_INVAL`
 * on NULL args or non-string entry type, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_string(
    const cfc_preferences_t *prefs, const char *key, char **out_value);

/**
 * @brief Stores a signed 32-bit integer preference under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param value Signed 32-bit integer value.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_int32(
    cfc_preferences_t *prefs, const char *key, int32_t value);

/**
 * @brief Reads a signed 32-bit integer preference stored under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_value Non-NULL output receiving the `int32_t` value.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND`, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_int32(
    const cfc_preferences_t *prefs, const char *key, int32_t *out_value);

/**
 * @brief Stores a signed 64-bit integer preference under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param value Signed 64-bit integer value.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_int64(
    cfc_preferences_t *prefs, const char *key, int64_t value);

/**
 * @brief Reads a signed 64-bit integer preference stored under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_value Non-NULL output receiving the `int64_t` value.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND`, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_int64(
    const cfc_preferences_t *prefs, const char *key, int64_t *out_value);

/**
 * @brief Stores an IEEE-754 double-precision float preference under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param value `double` value.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_float64(
    cfc_preferences_t *prefs, const char *key, double value);

/**
 * @brief Reads an IEEE-754 double-precision float preference stored under
 * `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_value Non-NULL output receiving the `double` value.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND`, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_float64(
    const cfc_preferences_t *prefs, const char *key, double *out_value);

/**
 * @brief Stores a boolean preference (`CFC_TRUE` / `CFC_FALSE`) under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param value Boolean value.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_bool(
    cfc_preferences_t *prefs, const char *key, cfc_bool_e value);

/**
 * @brief Reads a boolean preference stored under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_value Non-NULL output receiving `CFC_TRUE` or `CFC_FALSE`.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND`, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_bool(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_value);

/**
 * @brief Stores an arbitrary binary byte buffer (`len >= 0`) under `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param data Pointer to `len` bytes (may be NULL only when `len == 0`).
 * @param len Byte count of `data`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush
 * error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_binary(
    cfc_preferences_t *prefs, const char *key, const void *data, size_t len);

/**
 * @brief Reads a heap-allocated copy of a binary blob stored under `key`
 * (caller frees `*out_data` when non-NULL; `*out_data` is NULL when `len ==
 * 0`).
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_data Non-NULL output receiving allocated byte buffer (or NULL if
 * 0-byte blob).
 * @param out_len Non-NULL output receiving byte length.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND`, `CFC_ERR_INVAL`, or
 * `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_get_binary(const cfc_preferences_t *prefs, const char *key,
                           void **out_data, size_t *out_len);

/**
 * @brief Checks whether `key` exists in `prefs` (any scalar, binary, or secret
 * entry).
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_exists Non-NULL output receiving `CFC_TRUE` or `CFC_FALSE`.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_has_key(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_exists);

/**
 * @brief Removes `key` from `prefs`, resetting any active `observe_key` signal
 * back to its `default_payload`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND` if absent, `CFC_ERR_INVAL`,
 * or flush/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_remove_key(cfc_preferences_t *prefs, const char *key);

/**
 * @brief Removes every entry from `prefs`, resetting all active `observe_key`
 * signals to their `default_payload` values and clearing the backing store on
 * flush.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, or flush/signal error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_clear_all(cfc_preferences_t *prefs);

/**
 * @brief Returns a borrowed live `cfc_signal_t *` observing `key` (owned by
 * `prefs` and destroyed on `cfc_preferences_close`), initialized to the stored
 * value if compatible or `default_payload` otherwise, and automatically updated
 * on `set_*`, `remove_key`, and `clear_all`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param default_payload Fallback value emitted when `key` is absent or
 * removed.
 * @param type Observed signal payload type (`INT32`, `INT64`, `FLOAT64`,
 * `BOOL`, or `STRING`).
 * @param out_signal Non-NULL output receiving borrowed `cfc_signal_t *`.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_CONFLICT` if `key` is
 * already observed with a different `type`, `CFC_ERR_UNSUPPORTED` when built
 * with `CFC_NO_SIGNALS`, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e
cfc_preferences_observe_key(cfc_preferences_t *prefs, const char *key,
                            cfc_signal_payload_u default_payload,
                            cfc_signal_type_e type, cfc_signal_t **out_signal);

/**
 * @brief Scrubs `len` bytes at `buf` with zeroes using a volatile byte write
 * barrier that optimizing compilers and LTO cannot dead-store-eliminate.
 * @param buf Buffer to scrub (may be NULL only when `len == 0`).
 * @param len Number of bytes to scrub.
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL` if `buf == NULL && len > 0`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_secure_zero(void *buf, size_t len);

/**
 * @brief Configures an explicit 32-byte (256-bit) master key for authenticated
 * secret encryption (`ChaCha20-HMAC-SHA256` Encrypt-then-MAC). Pass `key ==
 * NULL` and `key_len == 0` to clear/reset the configured master key.
 * @param prefs Non-NULL preferences handle.
 * @param key 32-byte key buffer (or NULL when `key_len == 0`).
 * @param key_len Must be `32` (or `0` when `key == NULL`).
 * @return `CFC_OK` on success, or `CFC_ERR_INVAL`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_encryption_key(
    cfc_preferences_t *prefs, const unsigned char *key, size_t key_len);

/**
 * @brief Encrypts `plaintext` using authenticated `ChaCha20-HMAC-SHA256`
 * Encrypt-then-MAC (`c_orm_oauth2_encrypt_token`) and stores it under `key`
 * with owner-only `0600` file permissions when file-backed.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty secret key.
 * @param plaintext Non-NULL NUL-terminated secret string.
 * @return `CFC_OK` on success, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`,
 * `CFC_ERR_CRYPTO`, or flush error.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_set_secret(
    cfc_preferences_t *prefs, const char *key, const char *plaintext);

/**
 * @brief Authenticates and decrypts a secret stored under `key` into a newly
 * allocated NUL-terminated string `*out_plaintext` (caller should scrub with
 * `cfc_secure_zero` before freeing via `cfc_alloc_free` / `cfc_free`).
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty secret key.
 * @param out_plaintext Non-NULL output receiving decrypted heap string.
 * @return `CFC_OK` on success, `CFC_ERR_NOT_FOUND` if absent, `CFC_ERR_INVAL`
 * on NULL args or non-secret entry, `CFC_ERR_CRYPTO` on authentication tag
 * tampering / corruption, or `CFC_ERR_NOMEM`.
 */
CFC_NO_DISCARD CFC_EXPORT cfc_error_e cfc_preferences_get_secret(
    const cfc_preferences_t *prefs, const char *key, char **out_plaintext);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* CFC_PREFERENCES_H */
