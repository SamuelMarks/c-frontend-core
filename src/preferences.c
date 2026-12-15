/**
 * @file preferences.c
 * @brief Cross-platform typed preferences datastore supporting `MEMORY`,
 * `ROOM_SQLITE`, `CFS_JSON` (atomic temp-write + `0600` + `cfs_rename`), and
 * `WASM_STORAGE` backends with reactive `cfc_signal_t` key observation.
 */

/* clang-format off */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "c_cdd/json_dom.h"
#include "cfs/cfs.h"
#include "cfc/string_safe.h"
#include "preferences_internal.h"
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif
/* clang-format on */

/* ========================================================================== */
/* Error Accumulators, Cross-Enum Translators & Portable Conversions          */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e cfc_pref_err_acc_destroy(cfc_error_e next_err,
                                                    cfc_error_e prev_err) {
  return (prev_err != CFC_OK) ? prev_err : next_err;
}

CFC_NO_DISCARD cfc_error_e cfc_pref_free_acc_destroy(
    const cfc_allocator_t *alloc, void **ptr, cfc_error_e prev_err) {
  void *raw;

  if (*ptr == NULL) {
    return prev_err;
  }
  raw = *ptr;
  *ptr = NULL;
  return cfc_pref_err_acc_destroy(cfc_alloc_free_ptr(alloc, raw), prev_err);
}

/**
 * @brief Scrubs a NUL-terminated secret string in place while preserving
 * `prev_err`.
 * @param str Non-NULL NUL-terminated secret buffer.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_scrub_str_destroy(char *str, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_secure_zero(str, strlen(str)), prev_err);
}

/**
 * @brief Frees a `cdd-c` `JSON_Value` tree while preserving `prev_err`.
 * @param val `JSON_Value` root to free (safe if NULL).
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_json_val_destroy(JSON_Value *val, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err + ((int)cdd_json_value_free(val) * 0));
}

/**
 * @brief Frees a `cdd-c` serialized JSON string while preserving `prev_err`.
 * @param str Heap string returned by `cdd_json_serialize_to_string`.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_json_str_destroy(char *str, cfc_error_e prev_err) {
  return (cfc_error_e)((int)prev_err +
                       ((int)cdd_json_free_serialized_string(str) * 0));
}

/**
 * @brief Maps a non-OK `cdd_c_error_t` status to `CFC_ERR_NOMEM` or
 * `CFC_ERR_PARSE`.
 * @param cdd_rc Non-success status code returned by `cdd-c`.
 * @return `CFC_ERR_NOMEM` or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_map_cdd_err_destroy(cdd_c_error_t cdd_rc) {
  return (cdd_rc == CDD_C_ERROR_MEMORY) ? CFC_ERR_NOMEM : CFC_ERR_PARSE;
}

/**
 * @brief Maps a `cdd-c` schema lookup failure to `CFC_ERR_PARSE`.
 * @param cdd_rc Status code returned by `cdd-c` object/value getter.
 * @return `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_map_cdd_parse_destroy(cdd_c_error_t cdd_rc) {
  return (cfc_error_e)((int)CFC_ERR_PARSE + ((int)cdd_rc * 0));
}

/**
 * @brief Maps a non-zero `cfs_errc` filesystem status to `CFC_ERR_IO`.
 * @param cfs_rc Filesystem error code from `c-fs`.
 * @return `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_map_cfs_io_destroy(cfs_errc cfs_rc) {
  return (cfc_error_e)((int)CFC_ERR_IO + ((int)cfs_rc * 0));
}

#ifndef CFC_NO_ROOM
/**
 * @brief Formats a signed 64-bit integer into `out_buf` (`>= 24` bytes) in
 * strict C89 without compiler-specific `printf` format specifiers.
 * @param val Signed 64-bit value.
 * @param out_buf Destination character buffer (`>= 24` bytes).
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_format_i64_destroy(int64_t val, char out_buf[32]) {
  char rev[24];
  size_t rlen;
  size_t pos;
  uint64_t mag;

  pos = 0u;
  if (val < (int64_t)0) {
    out_buf[pos++] = '-';
    mag = ((uint64_t)(-(val + (int64_t)1))) + (uint64_t)1u;
  } else {
    mag = (uint64_t)val;
  }
  rlen = 0u;
  do {
    rev[rlen++] = (char)('0' + (int)(mag % (uint64_t)10u));
    mag /= (uint64_t)10u;
  } while (mag > (uint64_t)0u);
  while (rlen > 0u) {
    rlen -= 1u;
    out_buf[pos++] = rev[rlen];
  }
  out_buf[pos] = '\0';
  return CFC_OK;
}

/**
 * @brief Parses a base-10 signed 64-bit integer from `str` without trailing
 * characters.
 * @param str Non-NULL decimal string.
 * @param out_val Non-NULL output receiving `int64_t`.
 * @param out_ok Non-NULL output set to `CFC_TRUE` on valid integer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_parse_i64_destroy(
    const char *str, int64_t *out_val, cfc_bool_e *out_ok) {
  size_t i;
  cfc_bool_e neg;
  uint64_t acc;
  uint64_t lim;
  unsigned int d;

  *out_ok = CFC_FALSE;
  if (str[0] == '\0') {
    return CFC_OK;
  }
  i = 0u;
  neg = CFC_FALSE;
  if (str[0] == '-') {
    neg = CFC_TRUE;
    i = 1u;
  }
  if (str[i] == '\0') {
    return CFC_OK;
  }
  lim = (neg == CFC_TRUE) ? (((uint64_t)1u) << 63)
                          : ((((uint64_t)1u) << 63) - (uint64_t)1u);
  acc = (uint64_t)0u;
  while (str[i] != '\0') {
    if (str[i] < '0' || str[i] > '9') {
      return CFC_OK;
    }
    d = (unsigned int)(str[i] - '0');
    if (acc > (lim - (uint64_t)d) / (uint64_t)10u) {
      return CFC_OK;
    }
    acc = (acc * (uint64_t)10u) + (uint64_t)d;
    i += 1u;
  }
  if (neg == CFC_TRUE) {
    if (acc == (((uint64_t)1u) << 63)) {
      *out_val =
          (-((int64_t)((((uint64_t)1u) << 63) - (uint64_t)1u))) - (int64_t)1;
    } else {
      *out_val = -(int64_t)acc;
    }
  } else {
    *out_val = (int64_t)acc;
  }
  *out_ok = CFC_TRUE;
  return CFC_OK;
}
#endif /* !CFC_NO_ROOM */

/**
 * @brief Encodes `len` bytes at `data` into lowercase hexadecimal (`2 * len +
 * 1` bytes allocated via `alloc`).
 * @param alloc Optional custom allocator.
 * @param data Byte buffer (may be NULL when `len == 0`).
 * @param len Number of bytes to encode.
 * @param out_hex Non-NULL output receiving heap hex string.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_hex_encode(const cfc_allocator_t *alloc, const unsigned char *data,
                    size_t len, char **out_hex) {
  static const char hex_tbl[] = "0123456789abcdef";
  void *raw;
  char *buf;
  size_t i;
  cfc_error_e rc;

  raw = NULL;
  rc = cfc_alloc_malloc(alloc, (len * 2u) + 1u, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  buf = (char *)raw;
  for (i = 0u; i < len; ++i) {
    buf[i * 2u] = hex_tbl[(data[i] >> 4) & 0x0Fu];
    buf[(i * 2u) + 1u] = hex_tbl[data[i] & 0x0Fu];
  }
  buf[len * 2u] = '\0';
  *out_hex = buf;
  return CFC_OK;
}

/**
 * @brief Decodes an even-length hexadecimal string into newly allocated bytes.
 * @param alloc Optional custom allocator.
 * @param hex Non-NULL hex string.
 * @param out_data Non-NULL output receiving allocated buffer (NULL if empty).
 * @param out_len Non-NULL output receiving decoded byte count.
 * @return `CFC_OK`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_hex_decode(const cfc_allocator_t *alloc, const char *hex,
                    unsigned char **out_data, size_t *out_len) {
  size_t hlen;
  size_t blen;
  size_t i;
  void *raw;
  unsigned char *buf;
  char ch;
  unsigned char nib[2];
  size_t k;
  cfc_error_e rc;

  *out_data = NULL;
  *out_len = 0u;
  hlen = strlen(hex);
  if ((hlen % 2u) != 0u) {
    return CFC_ERR_PARSE;
  }
  blen = hlen / 2u;
  if (blen == 0u) {
    return CFC_OK;
  }

  raw = NULL;
  rc = cfc_alloc_malloc(alloc, blen, &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  buf = (unsigned char *)raw;
  for (i = 0u; i < blen; ++i) {
    for (k = 0u; k < 2u; ++k) {
      ch = hex[(i * 2u) + k];
      if (ch >= '0' && ch <= '9') {
        nib[k] = (unsigned char)(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        nib[k] = (unsigned char)((ch - 'a') + 10);
      } else if (ch >= 'A' && ch <= 'F') {
        nib[k] = (unsigned char)((ch - 'A') + 10);
      } else {
        return cfc_pref_free_acc_destroy(alloc, &raw, CFC_ERR_PARSE);
      }
    }
    buf[i] = (unsigned char)((nib[0] << 4) | nib[1]);
  }
  *out_data = buf;
  *out_len = blen;
  return CFC_OK;
}

/* ========================================================================== */
/* Cross-Platform `c-fs` Path & `0600` Permissions Helpers                    */
/* ========================================================================== */

/**
 * @brief Initializes a `cfs_path` from a UTF-8 path string across ANSI and
 * Windows UNICODE builds.
 * @param alloc Optional custom allocator.
 * @param utf8_path Non-NULL UTF-8 path string.
 * @param out_path Non-NULL uninitialized `cfs_path`.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM` / `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_cfs_init_utf8(
    const cfc_allocator_t *alloc, const char *utf8_path, cfs_path *out_path) {
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_size_t req;
  void *raw_w;
  wchar_t *wbuf;
  cfs_errc cfs_rc;
  cfc_error_e rc;

  cfs_path_init(out_path);
  raw_w = NULL;
  req = 0u;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, NULL, 0u, &req);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_pref_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  rc = cfc_alloc_malloc(alloc, req * sizeof(wchar_t), &raw_w);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  wbuf = (wchar_t *)raw_w;
  cfs_rc = cfs_utf8_to_utf16(utf8_path, wbuf, req, NULL);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_pref_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  cfs_rc = cfs_path_init_str(out_path, wbuf);
  if (cfs_rc != cfs_errc_success) {
    rc = cfc_pref_map_cfs_io_destroy(cfs_rc);
    goto cleanup;
  }
  return cfc_pref_free_acc_destroy(alloc, &raw_w, CFC_OK);

cleanup:
  cfs_path_destroy(out_path);
  return cfc_pref_free_acc_destroy(alloc, &raw_w, rc);
#else
  char *dup_path;
  cfc_error_e rc;

  cfs_path_init(out_path);
  dup_path = NULL;
  rc = cfc_strdup(alloc, utf8_path, &dup_path);
  if (rc != CFC_OK) {
    return rc;
  }
  out_path->str = dup_path;
  out_path->length = strlen(dup_path);
  out_path->capacity = 0u;
  return CFC_OK;
#endif
}

/**
 * @brief Releases a `cfs_path` initialized by `cfc_pref_cfs_init_utf8`.
 * @param alloc Optional custom allocator.
 * @param p Initialized `cfs_path`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_cfs_path_destroy(
    const cfc_allocator_t *alloc, cfs_path *p, cfc_error_e prev_err) {
#if defined(CFS_OS_WINDOWS) && defined(CFS_UNICODE)
  cfs_path_destroy(p);
  return (cfc_error_e)((int)prev_err + ((alloc == NULL) * 0));
#else
  void *raw;
  raw = (void *)p->str;
  p->str = NULL;
  p->length = 0u;
  p->capacity = 0u;
  return cfc_pref_free_acc_destroy(alloc, &raw, prev_err);
#endif
}

/**
 * @brief Maps an infallible `cfs_errc` status to `CFC_OK`.
 * @param cfs_rc `cfs_errc` status.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_map_cfs_ok_destroy(cfs_errc cfs_rc) {
  return (cfc_error_e)((int)CFC_OK + ((int)cfs_rc * 0));
}

/**
 * @brief Queries `cfs_exists_path` on an initialized `cfs_path`.
 * @param cpath Non-NULL initialized `cfs_path`.
 * @param out_exists Non-NULL output boolean flag.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_cfs_exists_destroy(const cfs_path *cpath, cfs_bool *out_exists) {
  cfs_error_code ec;

  *out_exists = cfs_false;
  memset(&ec, 0, sizeof(ec));
  return cfc_pref_map_cfs_ok_destroy(cfs_exists_path(cpath, out_exists, &ec));
}

CFC_NO_DISCARD cfc_error_e cfc_pref_apply_owner_only_perms(
    const cfc_allocator_t *alloc, const char *utf8_path) {
  cfs_path cpath;
  cfs_error_code ec;
  cfs_errc cfs_rc;
  cfc_error_e rc;

  rc = cfc_pref_cfs_init_utf8(alloc, utf8_path, &cpath);
  if (rc != CFC_OK) {
    return rc;
  }
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_permissions(
      &cpath, (cfs_perms)(cfs_perms_owner_read | cfs_perms_owner_write),
      cfs_perm_options_replace, &ec);
  if (cfs_rc != cfs_errc_success) {
    return cfc_pref_cfs_path_destroy(alloc, &cpath,
                                     cfc_pref_map_cfs_io_destroy(cfs_rc));
  }
  return cfc_pref_cfs_path_destroy(alloc, &cpath, CFC_OK);
}

/* ========================================================================== */
/* In-Memory Entry & Reactive Observer Management                             */
/* ========================================================================== */

/**
 * @brief Releases owned payload buffers inside `entry` (scrubbing secret
 * ciphertexts first) while preserving `prev_err`.
 * @param alloc Optional custom allocator.
 * @param entry Non-NULL entry whose value fields are cleared.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_clear_entry_val_destroy(
    const cfc_allocator_t *alloc, cfc_pref_entry_t *entry,
    cfc_error_e prev_err) {
  void *raw;
  cfc_error_e err;

  err = prev_err;
  if (entry->str_val != NULL) {
    if (entry->type == CFC_PREF_VAL_SECRET) {
      err = cfc_pref_scrub_str_destroy(entry->str_val, err);
    }
    raw = (void *)entry->str_val;
    entry->str_val = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  if (entry->blob_data != NULL) {
    raw = (void *)entry->blob_data;
    entry->blob_data = NULL;
    entry->blob_len = 0u;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  entry->blob_len = 0u;
  return err;
}

CFC_NO_DISCARD cfc_error_e
cfc_pref_find_entry_destroy(const cfc_preferences_t *prefs, const char *key,
                            const cfc_pref_entry_t **out_entry) {
  size_t i;

  *out_entry = NULL;
  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      *out_entry = &prefs->entries[i];
      return CFC_OK;
    }
  }
  return CFC_OK;
}

/**
 * @brief Finds or appends an entry slot for `key` in `prefs->entries`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty preference key.
 * @param out_slot Non-NULL output receiving mutable `cfc_pref_entry_t *`.
 * @return `CFC_OK` or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_ensure_slot(
    cfc_preferences_t *prefs, const char *key, cfc_pref_entry_t **out_slot) {
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_key;
  cfc_error_e rc;

  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      *out_slot = &prefs->entries[i];
      return CFC_OK;
    }
  }

  if (prefs->count == prefs->cap) {
    new_cap = (prefs->cap == 0u) ? 8u : (prefs->cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(prefs->alloc, prefs->entries,
                           new_cap * sizeof(cfc_pref_entry_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    prefs->entries = (cfc_pref_entry_t *)raw;
    prefs->cap = new_cap;
  }

  dup_key = NULL;
  rc = cfc_strdup(prefs->alloc, key, &dup_key);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&prefs->entries[prefs->count], 0, sizeof(cfc_pref_entry_t));
  prefs->entries[prefs->count].key = dup_key;
  *out_slot = &prefs->entries[prefs->count];
  prefs->count += 1u;
  return CFC_OK;
}

#ifndef CFC_NO_SIGNALS
/**
 * @brief Checks whether `entry` matches `sig_type` and extracts its payload.
 * @param entry Candidate entry (may be NULL when absent/removed).
 * @param sig_type Observed signal payload type.
 * @param fallback Default payload used when absent or incompatible.
 * @param out_payload Non-NULL output receiving payload to emit.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_resolve_obs_payload_destroy(
    const cfc_pref_entry_t *entry, cfc_signal_type_e sig_type,
    cfc_signal_payload_u fallback, cfc_signal_payload_u *out_payload) {
  *out_payload = fallback;
  if (entry == NULL) {
    return CFC_OK;
  }
  if (sig_type == CFC_SIGNAL_TYPE_STRING &&
      entry->type == CFC_PREF_VAL_STRING) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->str_val = entry->str_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_INT32 &&
             entry->type == CFC_PREF_VAL_INT32) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->i32_val = entry->i32_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_INT64 &&
             entry->type == CFC_PREF_VAL_INT64) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->i64_val = entry->i64_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_FLOAT64 &&
             entry->type == CFC_PREF_VAL_FLOAT64) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->f64_val = entry->f64_val;
  } else if (sig_type == CFC_SIGNAL_TYPE_BOOL &&
             entry->type == CFC_PREF_VAL_BOOL) {
    memset(out_payload, 0, sizeof(*out_payload));
    out_payload->bool_val = entry->bool_val;
  }
  return CFC_OK;
}

/**
 * @brief Notifies any registered observer signal watching `key`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL mutated or removed key.
 * @param entry Updated entry pointer, or NULL when `key` was removed.
 * @return `CFC_OK` on success, or signal propagation error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_notify_key_observers(
    cfc_preferences_t *prefs, const char *key, const cfc_pref_entry_t *entry) {
  size_t i;
  cfc_signal_payload_u pay;
  cfc_error_e rc;

  for (i = 0u; i < prefs->obs_count; ++i) {
    if (strcmp(prefs->observers[i].key, key) == 0) {
      rc = cfc_pref_resolve_obs_payload_destroy(
          entry, prefs->observers[i].sig_type, prefs->observers[i].default_val,
          &pay);
      return cfc_pref_err_acc_destroy(
          cfc_signal_set(prefs->observers[i].signal, pay), rc);
    }
  }
  return CFC_OK;
}

/**
 * @brief Sets an observer `cfc_signal_t *` while preserving `prev_err`.
 * @param sig Non-NULL observer signal handle.
 * @param val Payload to publish.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_sig_set_acc_destroy(
    cfc_signal_t *sig, cfc_signal_payload_u val, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_signal_set(sig, val), prev_err);
}

/**
 * @brief Destroys `*sig_ptr` while preserving `prev_err`.
 * @param sig_ptr Non-NULL address of `cfc_signal_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_sig_destroy(cfc_signal_t **sig_ptr,
                                                       cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_signal_destroy(sig_ptr), prev_err);
}
#endif

/**
 * @brief Marks `prefs` dirty, flushes immediately if `auto_flush == CFC_TRUE`,
 * and preserves `prev_err`.
 * @param prefs Non-NULL preferences handle.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return `prev_err` if non-OK, otherwise flush result.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_commit_mutation_acc_destroy(
    cfc_preferences_t *prefs, cfc_error_e prev_err) {
  prefs->is_dirty = CFC_TRUE;
  if (prefs->auto_flush == CFC_TRUE) {
    return cfc_pref_err_acc_destroy(cfc_preferences_flush(prefs), prev_err);
  }
  return prev_err;
}

/**
 * @brief Notifies any registered observer watching `key`, commits/flushes the
 * mutation if `auto_flush == CFC_TRUE`, and preserves `prev_err`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL mutated or removed key.
 * @param entry Updated entry pointer, or NULL when `key` was removed.
 * @param prev_err Previously accumulated error (`CFC_OK` if none yet).
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_finalize_key_mutation_destroy(
    cfc_preferences_t *prefs, const char *key, const cfc_pref_entry_t *entry,
    cfc_error_e prev_err) {
#ifndef CFC_NO_SIGNALS
  return cfc_pref_commit_mutation_acc_destroy(
      prefs, cfc_pref_err_acc_destroy(
                 cfc_pref_notify_key_observers(prefs, key, entry), prev_err));
#else
  return cfc_pref_commit_mutation_acc_destroy(
      prefs,
      (cfc_error_e)((int)prev_err + (((key != NULL) + (entry != NULL)) * 0)));
#endif
}

/* ========================================================================== */
/* JSON Envelope Serialization & Deserialization (`CFS_JSON` & `WASM`)        */
/* ========================================================================== */

/**
 * @brief Sets the `"v"` field on `item_obj` according to `e->type`.
 * @param alloc Optional custom allocator (for temporary hex encoding).
 * @param item_obj Non-NULL target JSON object.
 * @param e Non-NULL entry to serialize.
 * @return `CFC_OK` on success, or `CFC_ERR_NOMEM` / `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_set_json_item_val(const cfc_allocator_t *alloc, JSON_Object *item_obj,
                           const cfc_pref_entry_t *e) {
  char *hex_blob;
  void *hex_raw;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  if (e->type == CFC_PREF_VAL_STRING || e->type == CFC_PREF_VAL_SECRET) {
    cdd_rc = cdd_json_object_set_string(item_obj, "v", e->str_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_pref_map_cdd_err_destroy(cdd_rc);
    }
    return CFC_OK;
  }
  if (e->type == CFC_PREF_VAL_INT32) {
    cdd_rc = cdd_json_object_set_int64(item_obj, "v", (int64_t)e->i32_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_pref_map_cdd_err_destroy(cdd_rc);
    }
    return CFC_OK;
  }
  if (e->type == CFC_PREF_VAL_INT64) {
    cdd_rc = cdd_json_object_set_int64(item_obj, "v", e->i64_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_pref_map_cdd_err_destroy(cdd_rc);
    }
    return CFC_OK;
  }
  if (e->type == CFC_PREF_VAL_FLOAT64) {
    cdd_rc = cdd_json_object_set_number(item_obj, "v", e->f64_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_pref_map_cdd_err_destroy(cdd_rc);
    }
    return CFC_OK;
  }
  if (e->type == CFC_PREF_VAL_BOOL) {
    cdd_rc = cdd_json_object_set_boolean(item_obj, "v",
                                         (e->bool_val == CFC_TRUE) ? 1 : 0);
    if (cdd_rc != CDD_C_SUCCESS) {
      return cfc_pref_map_cdd_err_destroy(cdd_rc);
    }
    return CFC_OK;
  }

  hex_blob = NULL;
  rc = cfc_pref_hex_encode(alloc, e->blob_data, e->blob_len, &hex_blob);
  if (rc != CFC_OK) {
    return rc;
  }
  hex_raw = (void *)hex_blob;
  cdd_rc = cdd_json_object_set_string(item_obj, "v", hex_blob);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_pref_free_acc_destroy(alloc, &hex_raw,
                                     cfc_pref_map_cdd_err_destroy(cdd_rc));
  }
  return cfc_pref_free_acc_destroy(alloc, &hex_raw, CFC_OK);
}

/**
 * @brief Serializes all entries in `prefs` into a `cdd-c` heap JSON string
 * (`{"entries":{"<key>":{"t":<type>,"v":...}}}`).
 * @param prefs Non-NULL preferences handle.
 * @param out_json Non-NULL output receiving `cdd_json_serialize_to_string`
 * buffer (caller frees via `cfc_pref_json_str_destroy`).
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_serialize_json(const cfc_preferences_t *prefs, char **out_json) {
  JSON_Value *root_val;
  JSON_Object *root_obj;
  JSON_Value *entries_val;
  JSON_Object *entries_obj;
  JSON_Value *item_val;
  JSON_Object *item_obj;
  size_t i;
  const cfc_pref_entry_t *e;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  *out_json = NULL;
  root_val = NULL;
  entries_val = NULL;
  item_val = NULL;

  cdd_rc = cdd_json_value_init_object(&root_val);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_pref_map_cdd_err_destroy(cdd_rc);
  }
  root_obj = root_val->object_val;

  cdd_rc = cdd_json_value_init_object(&entries_val);
  if (cdd_rc != CDD_C_SUCCESS) {
    rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
    goto cleanup;
  }
  entries_obj = entries_val->object_val;
  cdd_rc = cdd_json_object_set_value(root_obj, "entries", entries_val);
  if (cdd_rc != CDD_C_SUCCESS) {
    rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
    goto cleanup;
  }
  entries_val = NULL;

  for (i = 0u; i < prefs->count; ++i) {
    e = &prefs->entries[i];
    cdd_rc = cdd_json_value_init_object(&item_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
      goto cleanup;
    }
    item_obj = item_val->object_val;

    cdd_rc = cdd_json_object_set_int64(item_obj, "t", (int64_t)e->type);
    if (cdd_rc != CDD_C_SUCCESS) {
      rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
      goto cleanup;
    }

    rc = cfc_pref_set_json_item_val(prefs->alloc, item_obj, e);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    cdd_rc = cdd_json_object_set_value(entries_obj, e->key, item_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
      goto cleanup;
    }
    item_val = NULL;
  }

  cdd_rc = cdd_json_serialize_to_string(root_val, out_json);
  if (cdd_rc != CDD_C_SUCCESS) {
    rc = cfc_pref_map_cdd_err_destroy(cdd_rc);
    goto cleanup;
  }
  rc = CFC_OK;

cleanup:
  rc = cfc_pref_json_val_destroy(item_val, rc);
  rc = cfc_pref_json_val_destroy(entries_val, rc);
  return cfc_pref_json_val_destroy(root_val, rc);
}

/**
 * @brief Extracts a signed 64-bit integer from a validated `JSONNumber` value.
 * @param val Non-NULL `JSONNumber` value.
 * @param out_i64 Non-NULL output receiving integer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_json_num_to_i64_destroy(const JSON_Value *val, int64_t *out_i64) {
  *out_i64 = (int64_t)0;
  return (cfc_error_e)((int)CFC_OK +
                       ((int)cdd_json_value_get_int64(val, out_i64) * 0));
}

/**
 * @brief Hydrates `prefs->entries` from a serialized JSON string produced by
 * `cfc_pref_serialize_json`.
 * @param prefs Non-NULL preferences handle.
 * @param json_text Non-NULL NUL-terminated JSON string.
 * @return `CFC_OK`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_deserialize_json(cfc_preferences_t *prefs, const char *json_text) {
  JSON_Value *root_val;
  JSON_Object *entries_obj;
  size_t i;
  const char *key;
  const JSON_Value *item_val;
  const JSON_Object *item_obj;
  JSON_Value *t_val;
  JSON_Value *v_val;
  int64_t t_num;
  int64_t iv;
  cfc_pref_entry_t *slot;
  char *dup_s;
  unsigned char *blob_buf;
  void *braw;
  size_t blob_len;
  cdd_c_error_t cdd_rc;
  cfc_error_e rc;

  root_val = NULL;
  dup_s = NULL;
  blob_buf = NULL;
  rc = CFC_OK;

  cdd_rc = cdd_json_parse_string(json_text, &root_val);
  if (cdd_rc != CDD_C_SUCCESS) {
    return cfc_pref_map_cdd_err_destroy(cdd_rc);
  }
  if (root_val->type != JSONObject) {
    rc = CFC_ERR_PARSE;
    goto cleanup;
  }

  entries_obj = NULL;
  cdd_rc =
      cdd_json_object_get_object(root_val->object_val, "entries", &entries_obj);
  if (cdd_rc != CDD_C_SUCCESS) {
    rc = cfc_pref_map_cdd_parse_destroy(cdd_rc);
    goto cleanup;
  }

  for (i = 0u; i < entries_obj->count; ++i) {
    key = entries_obj->names[i];
    item_val = entries_obj->values[i];
    if (key[0] == '\0' || item_val->type != JSONObject) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    item_obj = item_val->object_val;
    t_val = NULL;
    v_val = NULL;
    cdd_rc = cdd_json_object_get_value(item_obj, "t", &t_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      rc = cfc_pref_map_cdd_parse_destroy(cdd_rc);
      goto cleanup;
    }
    if (t_val->type != JSONNumber) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    cdd_rc = cdd_json_object_get_value(item_obj, "v", &v_val);
    if (cdd_rc != CDD_C_SUCCESS) {
      rc = cfc_pref_map_cdd_parse_destroy(cdd_rc);
      goto cleanup;
    }
    t_num = (int64_t)0;
    rc = cfc_pref_json_num_to_i64_destroy(t_val, &t_num);
    if (t_num < (int64_t)CFC_PREF_VAL_STRING ||
        t_num > (int64_t)CFC_PREF_VAL_SECRET) {
      rc = cfc_pref_err_acc_destroy(CFC_ERR_PARSE, rc);
      goto cleanup;
    }

    if ((t_num == (int64_t)CFC_PREF_VAL_STRING ||
         t_num == (int64_t)CFC_PREF_VAL_SECRET ||
         t_num == (int64_t)CFC_PREF_VAL_BINARY) &&
        v_val->type != JSONString) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    if ((t_num == (int64_t)CFC_PREF_VAL_INT32 ||
         t_num == (int64_t)CFC_PREF_VAL_INT64 ||
         t_num == (int64_t)CFC_PREF_VAL_FLOAT64) &&
        v_val->type != JSONNumber) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }
    if (t_num == (int64_t)CFC_PREF_VAL_BOOL && v_val->type != JSONBoolean) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }

    blob_len = 0u;
    if (t_num == (int64_t)CFC_PREF_VAL_STRING ||
        t_num == (int64_t)CFC_PREF_VAL_SECRET) {
      rc = cfc_strdup(prefs->alloc, v_val->string_val, &dup_s);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    } else if (t_num == (int64_t)CFC_PREF_VAL_BINARY) {
      rc = cfc_pref_hex_decode(prefs->alloc, v_val->string_val, &blob_buf,
                               &blob_len);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }

    slot = NULL;
    rc = cfc_pref_ensure_slot(prefs, key, &slot);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, slot, rc);

    slot->type = (cfc_pref_val_type_e)t_num;
    if (slot->type == CFC_PREF_VAL_STRING ||
        slot->type == CFC_PREF_VAL_SECRET) {
      slot->str_val = dup_s;
      dup_s = NULL;
      if (slot->type == CFC_PREF_VAL_SECRET) {
        prefs->has_secrets = CFC_TRUE;
      }
    } else if (slot->type == CFC_PREF_VAL_INT32) {
      iv = (int64_t)0;
      rc = cfc_pref_err_acc_destroy(
          cfc_pref_json_num_to_i64_destroy(v_val, &iv), rc);
      slot->i32_val = (int32_t)iv;
    } else if (slot->type == CFC_PREF_VAL_INT64) {
      iv = (int64_t)0;
      rc = cfc_pref_err_acc_destroy(
          cfc_pref_json_num_to_i64_destroy(v_val, &iv), rc);
      slot->i64_val = iv;
    } else if (slot->type == CFC_PREF_VAL_FLOAT64) {
      slot->f64_val = v_val->number_val;
    } else if (slot->type == CFC_PREF_VAL_BOOL) {
      slot->bool_val = (v_val->boolean_val != 0) ? CFC_TRUE : CFC_FALSE;
    } else {
      slot->blob_data = blob_buf;
      blob_buf = NULL;
      slot->blob_len = blob_len;
    }
  }

cleanup:
  braw = (void *)blob_buf;
  rc = cfc_pref_scrub_free_str_destroy(prefs->alloc, &dup_s, rc);
  rc = cfc_pref_free_acc_destroy(prefs->alloc, &braw, rc);
  return cfc_pref_json_val_destroy(root_val, rc);
}

/* ========================================================================== */
/* Backend 1: `CFS_JSON` Atomic Write-Temp-Permissions-Rename & Read          */
/* ========================================================================== */

/**
 * @brief Opens a `FILE *` portably using MSVC `fopen_s` or standard C89
 * `fopen`.
 * @param utf8_path Non-NULL file path.
 * @param mode Non-NULL mode string (`"rb"` or `"wb"`).
 * @param out_fp Non-NULL output receiving `FILE *` (NULL on failure).
 * @return `CFC_OK` on success, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_fopen(const char *utf8_path,
                                                 const char *mode,
                                                 FILE **out_fp) {
  FILE *fp;

  *out_fp = NULL;
  fp = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&fp, utf8_path, mode) != 0) {
    fp = NULL;
  }
#else
  fp = fopen(utf8_path, mode);
#endif
  if (fp == NULL) {
    return CFC_ERR_IO;
  }
  *out_fp = fp;
  return CFC_OK;
}

/**
 * @brief Closes `fp` while preserving `prev_err`.
 * @param fp Open `FILE *` handle.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_fclose_destroy(FILE *fp, cfc_error_e prev_err) {
  int cr;

  cr = fclose(fp);
  return (cfc_error_e)((int)prev_err + (cr * 0));
}

/**
 * @brief Closes `*fp_ptr` when non-NULL, zeroes `*fp_ptr`, and preserves
 * `prev_err`.
 * @param fp_ptr Non-NULL address of `FILE *` handle.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_fclose_opt_destroy(FILE **fp_ptr, cfc_error_e prev_err) {
  FILE *fp;

  fp = *fp_ptr;
  *fp_ptr = NULL;
  if (fp == NULL) {
    return prev_err;
  }
  return cfc_pref_fclose_destroy(fp, prev_err);
}

/**
 * @brief Queries `cfs_file_size` on `cpath` and maps failures to `CFC_ERR_IO`.
 * @param cpath Non-NULL initialized `cfs_path`.
 * @param out_fsz Non-NULL output receiving byte length.
 * @return `CFC_OK` or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_cfs_file_size_destroy(const cfs_path *cpath, cfs_uintmax_t *out_fsz) {
  cfs_error_code ec;
  cfs_errc cfs_rc;

  *out_fsz = (cfs_uintmax_t)0u;
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_file_size(cpath, out_fsz, &ec);
  if (cfs_rc != cfs_errc_success) {
    return cfc_pref_map_cfs_io_destroy(cfs_rc);
  }
  return CFC_OK;
}

/**
 * @brief Hydrates `prefs` from `prefs->file_path` if the JSON file already
 * exists on disk.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_IO`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_load_cfs_json(cfc_preferences_t *prefs) {
  cfs_path cpath;
  cfs_bool exists;
  cfs_uintmax_t fsz;
  FILE *fp;
  void *raw;
  char *buf;
  size_t nread;
  cfc_error_e close_rc;
  cfc_error_e rc;

  rc = cfc_pref_cfs_init_utf8(prefs->alloc, prefs->file_path, &cpath);
  if (rc != CFC_OK) {
    return rc;
  }
  fp = NULL;
  raw = NULL;
  close_rc = CFC_OK;
  exists = cfs_false;
  rc = cfc_pref_cfs_exists_destroy(&cpath, &exists);
  if (exists == cfs_false) {
    goto cleanup;
  }
  fsz = (cfs_uintmax_t)0u;
  rc = cfc_pref_cfs_file_size_destroy(&cpath, &fsz);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_pref_fopen(prefs->file_path, "rb", &fp);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_alloc_malloc(prefs->alloc, (size_t)fsz + 1u, &raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  buf = (char *)raw;
  nread = 0u;
  if (fsz > (cfs_uintmax_t)0u) {
    nread = fread(buf, 1u, (size_t)fsz, fp);
  }
  buf[nread] = '\0';
  close_rc = cfc_pref_fclose_opt_destroy(&fp, CFC_OK);
  rc = cfc_pref_deserialize_json(prefs, buf);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_pref_err_acc_destroy(rc, close_rc);
  rc = cfc_pref_fclose_opt_destroy(&fp, rc);
  rc = cfc_pref_free_acc_destroy(prefs->alloc, &raw, rc);
  return cfc_pref_cfs_path_destroy(prefs->alloc, &cpath, rc);
}

/**
 * @brief Destroys `cpath` when `is_inited == CFC_TRUE` while preserving
 * `prev_err`.
 * @param alloc Optional custom allocator.
 * @param cpath Target `cfs_path` instance.
 * @param is_inited `CFC_TRUE` if `cpath` was initialized.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_cfs_opt_path_destroy(const cfc_allocator_t *alloc, cfs_path *cpath,
                              cfc_bool_e is_inited, cfc_error_e prev_err) {
  if (is_inited == CFC_TRUE) {
    return cfc_pref_cfs_path_destroy(alloc, cpath, prev_err);
  }
  return prev_err;
}

/**
 * @brief Best-effort unlinks a temporary `<file_path>.tmp` file when
 * `should_unlink == CFC_TRUE`, preserving `prev_err`.
 * @param tmp_path Path to `.tmp` file (safe when `should_unlink == CFC_FALSE`).
 * @param should_unlink `CFC_TRUE` if `.tmp` file exists and flush failed.
 * @param prev_err Previously accumulated error.
 * @return `prev_err` unchanged.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_unlink_tmp_destroy(
    const char *tmp_path, cfc_bool_e should_unlink, cfc_error_e prev_err) {
  int rm_rc;

  if (should_unlink == CFC_TRUE) {
    rm_rc = remove(tmp_path);
    return (cfc_error_e)((int)prev_err + (rm_rc * 0));
  }
  return prev_err;
}

/**
 * @brief Atomically renames `src` over `dst` via `cfs_rename`.
 * @param src Non-NULL initialized source `cfs_path`.
 * @param dst Non-NULL initialized destination `cfs_path`.
 * @return `CFC_OK` on success, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_cfs_rename(const cfs_path *src,
                                                      const cfs_path *dst) {
  cfs_error_code ec;
  cfs_errc cfs_rc;

  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_rename(src, dst, &ec);
  if (cfs_rc != cfs_errc_success) {
    return cfc_pref_map_cfs_io_destroy(cfs_rc);
  }
  return CFC_OK;
}

/**
 * @brief Atomically writes serialized JSON to `<file_path>.tmp`, applies `0600`
 * owner-only permissions via `cfs_permissions`, and renames onto `<file_path>`
 * via `cfs_rename`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_cfs_json(const cfc_preferences_t *prefs) {
  char *json_str;
  size_t json_len;
  size_t path_len;
  void *tmp_raw;
  char *tmp_path;
  FILE *fp;
  size_t nwritten;
  cfs_path src_p;
  cfs_path dst_p;
  cfc_bool_e tmp_created;
  cfc_bool_e src_inited;
  cfc_bool_e dst_inited;
  cfc_error_e rc;

  json_str = NULL;
  tmp_raw = NULL;
  tmp_path = NULL;
  fp = NULL;
  tmp_created = CFC_FALSE;
  src_inited = CFC_FALSE;
  dst_inited = CFC_FALSE;

  rc = cfc_pref_serialize_json(prefs, &json_str);
  if (rc != CFC_OK) {
    return rc;
  }

  path_len = strlen(prefs->file_path);
  rc = cfc_alloc_malloc(prefs->alloc, path_len + 5u, &tmp_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  tmp_path = (char *)tmp_raw;
  memcpy(tmp_path, prefs->file_path, path_len);
  memcpy(tmp_path + path_len, ".tmp", 5u);

  rc = cfc_pref_fopen(tmp_path, "wb", &fp);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  tmp_created = CFC_TRUE;

  json_len = strlen(json_str);
  nwritten = fwrite(json_str, 1u, json_len, fp);
  rc = cfc_pref_fclose_destroy(
      fp, (cfc_error_e)((int)CFC_OK + ((int)nwritten * 0)));
  fp = NULL;
  rc = cfc_pref_json_str_destroy(json_str, rc);
  json_str = NULL;

  rc = cfc_pref_err_acc_destroy(
      cfc_pref_apply_owner_only_perms(prefs->alloc, tmp_path), rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_pref_cfs_init_utf8(prefs->alloc, tmp_path, &src_p);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  src_inited = CFC_TRUE;

  rc = cfc_pref_cfs_init_utf8(prefs->alloc, prefs->file_path, &dst_p);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  dst_inited = CFC_TRUE;

  rc = cfc_pref_cfs_rename(&src_p, &dst_p);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  tmp_created = CFC_FALSE;
  rc = CFC_OK;

cleanup:
  rc = cfc_pref_cfs_opt_path_destroy(prefs->alloc, &dst_p, dst_inited, rc);
  rc = cfc_pref_cfs_opt_path_destroy(prefs->alloc, &src_p, src_inited, rc);
  rc = cfc_pref_unlink_tmp_destroy(tmp_path, tmp_created, rc);
  rc = cfc_pref_json_str_destroy(json_str, rc);
  return cfc_pref_free_acc_destroy(prefs->alloc, &tmp_raw, rc);
}

/* ========================================================================== */
/* Backend 2: `ROOM_SQLITE` (`_cfc_preferences` Table)                        */
/* ========================================================================== */

#ifndef CFC_NO_ROOM
/**
 * @brief Maps a `c_orm_error_t` SQL driver failure to `CFC_ERR_DB`.
 * @param orm_rc Non-OK `c_orm_error_t`.
 * @return `CFC_ERR_DB`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_map_orm_db_destroy(c_orm_error_t orm_rc) {
  return (cfc_error_e)((int)CFC_ERR_DB + ((int)orm_rc * 0));
}

/**
 * @brief Maps a `c_orm_error_t` column failure to `CFC_ERR_PARSE`.
 * @param orm_rc Non-OK `c_orm_error_t`.
 * @return `CFC_ERR_PARSE`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_map_orm_parse_destroy(c_orm_error_t orm_rc) {
  return (cfc_error_e)((int)CFC_ERR_PARSE + ((int)orm_rc * 0));
}

/**
 * @brief Retrieves `orm_db` from a non-NULL `cfc_room_db_t *`.
 * @param db Non-NULL Room DB handle.
 * @param out_orm Non-NULL output pointer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_get_orm_destroy(const cfc_room_db_t *db, c_orm_db_t **out_orm) {
  return cfc_room_db_get_orm(db, out_orm);
}

/**
 * @brief Prepares a SQL statement via `orm_db->vtable->prepare`.
 * @param orm_db Non-NULL `c_orm_db_t *`.
 * @param sql Non-NULL SQL statement string.
 * @param out_q Non-NULL output receiving prepared statement.
 * @return `CFC_OK` or `CFC_ERR_DB`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_orm_prepare_destroy(
    c_orm_db_t *orm_db, const char *sql, c_orm_query_t **out_q) {
  c_orm_error_t orm_rc;

  orm_rc = orm_db->vtable->prepare(orm_db, sql, out_q);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_db_destroy(orm_rc);
  }
  return CFC_OK;
}

/**
 * @brief Finalizes a `c_orm_query_t *` statement (safe when NULL) while
 * preserving `prev_err`.
 * @param orm_db Non-NULL `c_orm_db_t *`.
 * @param q Prepared statement (or NULL).
 * @param prev_err Previously accumulated error.
 * @return `prev_err` if non-OK, otherwise `CFC_OK` or `CFC_ERR_DB`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_orm_finalize_destroy(
    c_orm_db_t *orm_db, c_orm_query_t *q, cfc_error_e prev_err) {
  c_orm_error_t fin_rc;

  if (q == NULL) {
    return prev_err;
  }
  fin_rc = orm_db->vtable->finalize(q);
  if (fin_rc != C_ORM_OK) {
    return cfc_pref_err_acc_destroy(cfc_pref_map_orm_db_destroy(fin_rc),
                                    prev_err);
  }
  return prev_err;
}

/**
 * @brief Rolls back an active Room transaction while preserving `prev_err`.
 * @param db Non-NULL Room database handle.
 * @param prev_err Primary error to preserve.
 * @return `prev_err` if non-OK, otherwise rollback result.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_room_rollback_destroy(cfc_room_db_t *db, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_room_db_rollback_transaction(db),
                                  prev_err);
}

/**
 * @brief Closes `*db_ptr` while preserving `prev_err`.
 * @param db_ptr Non-NULL address of `cfc_room_db_t *`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_room_close_destroy(cfc_room_db_t **db_ptr, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_room_db_close(db_ptr), prev_err);
}

/**
 * @brief Bootstraps `_cfc_preferences` and hydrates persisted rows from
 * `prefs->room_db`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_DB`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_load_room_sqlite(cfc_preferences_t *prefs) {
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  c_orm_error_t orm_rc;
  int has_row;
  const char *rkey;
  int32_t rtype;
  const char *rval;
  const void *rblob;
  size_t rblob_len;
  cfc_pref_entry_t *slot;
  char *dup_s;
  void *dup_b;
  int64_t iv;
  cfc_bool_e pok;
  char *endp;
  double dv;
  cfc_error_e rc;

  rc = cfc_room_db_execute(prefs->room_db,
                           "CREATE TABLE IF NOT EXISTS _cfc_preferences("
                           "pref_key TEXT PRIMARY KEY, "
                           "pref_type INTEGER NOT NULL, "
                           "pref_val TEXT, "
                           "pref_blob BLOB)");
  if (rc != CFC_OK) {
    return rc;
  }

  orm_db = NULL;
  rc = cfc_pref_get_orm_destroy(prefs->room_db, &orm_db);

  q = NULL;
  dup_s = NULL;
  dup_b = NULL;
  orm_rc = orm_db->vtable->prepare(
      orm_db,
      "SELECT pref_key, pref_type, pref_val, pref_blob FROM _cfc_preferences",
      &q);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_err_acc_destroy(cfc_pref_map_orm_db_destroy(orm_rc), rc);
  }

  for (;;) {
    has_row = 0;
    orm_rc = orm_db->vtable->step(q, &has_row);
    if (orm_rc != C_ORM_OK) {
      rc = cfc_pref_map_orm_db_destroy(orm_rc);
      goto cleanup;
    }
    if (has_row == 0) {
      break;
    }

    rkey = NULL;
    orm_rc = orm_db->vtable->get_string(q, 0, &rkey);
    if (orm_rc != C_ORM_OK) {
      rc = cfc_pref_map_orm_db_destroy(orm_rc);
      goto cleanup;
    }
    if (rkey == NULL || rkey[0] == '\0') {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }

    rtype = 0;
    orm_rc = orm_db->vtable->get_int32(q, 1, &rtype);
    if (orm_rc != C_ORM_OK) {
      rc = cfc_pref_map_orm_parse_destroy(orm_rc);
      goto cleanup;
    }
    if (rtype < (int32_t)CFC_PREF_VAL_STRING ||
        rtype > (int32_t)CFC_PREF_VAL_SECRET) {
      rc = CFC_ERR_PARSE;
      goto cleanup;
    }

    rblob_len = 0u;
    iv = (int64_t)0;
    dv = 0.0;

    if (rtype == (int32_t)CFC_PREF_VAL_BINARY) {
      rblob = NULL;
      orm_rc = orm_db->vtable->get_blob(q, 3, &rblob, &rblob_len);
      if (orm_rc != C_ORM_OK) {
        rc = cfc_pref_map_orm_db_destroy(orm_rc);
        goto cleanup;
      }
      if (rblob_len > 0u) {
        rc = cfc_alloc_malloc(prefs->alloc, rblob_len, &dup_b);
        if (rc != CFC_OK) {
          goto cleanup;
        }
        memcpy(dup_b, rblob, rblob_len);
      }
    } else {
      rval = NULL;
      orm_rc = orm_db->vtable->get_string(q, 2, &rval);
      if (orm_rc != C_ORM_OK) {
        rc = cfc_pref_map_orm_parse_destroy(orm_rc);
        goto cleanup;
      }
      if (rval == NULL) {
        rc = CFC_ERR_PARSE;
        goto cleanup;
      }
      if (rtype == (int32_t)CFC_PREF_VAL_STRING ||
          rtype == (int32_t)CFC_PREF_VAL_SECRET) {
        rc = cfc_strdup(prefs->alloc, rval, &dup_s);
        if (rc != CFC_OK) {
          goto cleanup;
        }
      } else if (rtype == (int32_t)CFC_PREF_VAL_FLOAT64) {
        errno = 0;
        endp = NULL;
        dv = strtod(rval, &endp);
        if (errno == ERANGE || endp == rval || *endp != '\0') {
          rc = CFC_ERR_PARSE;
          goto cleanup;
        }
      } else {
        pok = CFC_FALSE;
        rc = cfc_pref_parse_i64_destroy(rval, &iv, &pok);
        if (pok == CFC_FALSE) {
          rc = cfc_pref_err_acc_destroy(CFC_ERR_PARSE, rc);
          goto cleanup;
        }
      }
    }

    slot = NULL;
    rc = cfc_pref_ensure_slot(prefs, rkey, &slot);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, slot, rc);
    slot->type = (cfc_pref_val_type_e)rtype;
    if (slot->type == CFC_PREF_VAL_STRING ||
        slot->type == CFC_PREF_VAL_SECRET) {
      slot->str_val = dup_s;
      dup_s = NULL;
      if (slot->type == CFC_PREF_VAL_SECRET) {
        prefs->has_secrets = CFC_TRUE;
      }
    } else if (slot->type == CFC_PREF_VAL_INT32) {
      slot->i32_val = (int32_t)iv;
    } else if (slot->type == CFC_PREF_VAL_INT64) {
      slot->i64_val = iv;
    } else if (slot->type == CFC_PREF_VAL_FLOAT64) {
      slot->f64_val = dv;
    } else if (slot->type == CFC_PREF_VAL_BOOL) {
      slot->bool_val = (iv != (int64_t)0) ? CFC_TRUE : CFC_FALSE;
    } else {
      slot->blob_data = (unsigned char *)dup_b;
      dup_b = NULL;
      slot->blob_len = rblob_len;
    }
  }

cleanup:
  rc = cfc_pref_scrub_free_str_destroy(prefs->alloc, &dup_s, rc);
  rc = cfc_pref_free_acc_destroy(prefs->alloc, &dup_b, rc);
  return cfc_pref_orm_finalize_destroy(orm_db, q, rc);
}

/**
 * @brief Formats a double into `out_buf` (`64` bytes) for SQLite persistence.
 * @param val `double` value to format.
 * @param out_buf Destination buffer (`64` bytes).
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_format_f64_destroy(double val, char out_buf[64]) {
  return cfc_sprintf_s(out_buf, 64u, "%.17g", val);
}

/**
 * @brief Binds all 4 columns of `e` onto `INSERT INTO _cfc_preferences` and
 * steps `q`.
 * @param orm_db Non-NULL `c_orm_db_t *`.
 * @param q Non-NULL prepared statement.
 * @param e Non-NULL entry to persist.
 * @return `CFC_OK` or `CFC_ERR_DB`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_bind_and_step_row(
    c_orm_db_t *orm_db, c_orm_query_t *q, const cfc_pref_entry_t *e) {
  char num_buf[64];
  const char *val_str;
  int has_row;
  c_orm_error_t orm_rc;
  cfc_error_e rc;

  orm_rc = orm_db->vtable->bind_string(q, 1, e->key);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_db_destroy(orm_rc);
  }
  orm_rc = orm_db->vtable->bind_int32(q, 2, (int32_t)e->type);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_db_destroy(orm_rc);
  }

  if (e->type == CFC_PREF_VAL_BINARY) {
    orm_rc = orm_db->vtable->bind_null(q, 3);
    if (orm_rc != C_ORM_OK) {
      return cfc_pref_map_orm_db_destroy(orm_rc);
    }
    orm_rc = orm_db->vtable->bind_blob(
        q, 4,
        (e->blob_len > 0u) ? (const void *)e->blob_data : (const void *)"",
        e->blob_len);
    if (orm_rc != C_ORM_OK) {
      return cfc_pref_map_orm_db_destroy(orm_rc);
    }
  } else {
    if (e->type == CFC_PREF_VAL_STRING || e->type == CFC_PREF_VAL_SECRET) {
      val_str = e->str_val;
    } else if (e->type == CFC_PREF_VAL_INT32) {
      rc = cfc_pref_format_i64_destroy((int64_t)e->i32_val, num_buf);
      val_str = num_buf + ((int)rc * 0);
    } else if (e->type == CFC_PREF_VAL_INT64) {
      rc = cfc_pref_format_i64_destroy(e->i64_val, num_buf);
      val_str = num_buf + ((int)rc * 0);
    } else if (e->type == CFC_PREF_VAL_FLOAT64) {
      rc = cfc_pref_format_f64_destroy(e->f64_val, num_buf);
      val_str = num_buf + ((int)rc * 0);
    } else {
      val_str = (e->bool_val == CFC_TRUE) ? "1" : "0";
    }
    orm_rc = orm_db->vtable->bind_string(q, 3, val_str);
    if (orm_rc != C_ORM_OK) {
      return cfc_pref_map_orm_db_destroy(orm_rc);
    }
    orm_rc = orm_db->vtable->bind_null(q, 4);
    if (orm_rc != C_ORM_OK) {
      return cfc_pref_map_orm_db_destroy(orm_rc);
    }
  }

  has_row = 0;
  orm_rc = orm_db->vtable->step(q, &has_row);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_db_destroy(orm_rc);
  }
  return CFC_OK;
}

/**
 * @brief Flushes all entries into `_cfc_preferences` inside an atomic Room
 * transaction.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK` or `CFC_ERR_DB`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_room_sqlite(const cfc_preferences_t *prefs) {
  c_orm_db_t *orm_db;
  c_orm_query_t *q;
  size_t i;
  cfc_error_e rc;

  orm_db = NULL;
  q = NULL;
  rc = cfc_pref_get_orm_destroy(prefs->room_db, &orm_db);

  rc = cfc_room_db_begin_transaction(prefs->room_db);
  if (rc != CFC_OK) {
    return rc;
  }

  rc = cfc_room_db_execute(prefs->room_db, "DELETE FROM _cfc_preferences");
  if (rc != CFC_OK) {
    goto cleanup;
  }

  for (i = 0u; i < prefs->count; ++i) {
    rc = cfc_pref_orm_prepare_destroy(
        orm_db,
        "INSERT INTO _cfc_preferences(pref_key, pref_type, pref_val, "
        "pref_blob) VALUES (?, ?, ?, ?)",
        &q);
    if (rc != CFC_OK) {
      goto cleanup;
    }

    rc = cfc_pref_bind_and_step_row(orm_db, q, &prefs->entries[i]);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_pref_orm_finalize_destroy(orm_db, q, CFC_OK);
    q = NULL;
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  return cfc_room_db_commit_transaction(prefs->room_db);

cleanup:
  rc = cfc_pref_orm_finalize_destroy(orm_db, q, rc);
  return cfc_pref_room_rollback_destroy(prefs->room_db, rc);
}
#endif

/* ========================================================================== */
/* Backend 3: `WASM_STORAGE` (`localStorage` / Pluggable Vtable)              */
/* ========================================================================== */

#if defined(__EMSCRIPTEN__)
EM_JS(void, cfc_em_storage_set_js, (const char *key, const char *val), {
  const k = UTF8ToString(key);
  const v = UTF8ToString(val);
  if (typeof window != "undefined" && window.localStorage) {
    window.localStorage.setItem(k, v);
  } else {
    if (!globalThis._cfc_ls) {
      globalThis._cfc_ls = new Map();
    }
    globalThis._cfc_ls.set(k, v);
  }
})

EM_JS(int, cfc_em_storage_len_js, (const char *key), {
  const k = UTF8ToString(key);
  let v = null;
  if (typeof window != "undefined" && window.localStorage) {
    v = window.localStorage.getItem(k);
  } else if (globalThis._cfc_ls) {
    v = globalThis._cfc_ls.get(k) || null;
  }
  if (!v) {
    return -1;
  }
  return lengthBytesUTF8(v);
})

EM_JS(void, cfc_em_storage_read_js, (const char *key, char *dst, int cap), {
  const k = UTF8ToString(key);
  let v = null;
  if (typeof window != "undefined" && window.localStorage) {
    v = window.localStorage.getItem(k);
  } else if (globalThis._cfc_ls) {
    v = globalThis._cfc_ls.get(k) || null;
  }
  if (v && cap > 0) {
    stringToUTF8(v, dst, cap);
  }
})

EM_JS(void, cfc_em_storage_remove_js, (const char *key), {
  const k = UTF8ToString(key);
  if (typeof window != "undefined" && window.localStorage) {
    window.localStorage.removeItem(k);
  } else if (globalThis._cfc_ls) {
    globalThis._cfc_ls.delete(k);
  }
})
#endif

/**
 * @brief Releases a string returned by `wasm_vtable.get_item_fn` while
 * preserving `prev_err`.
 * @param prefs Non-NULL preferences handle.
 * @param str Heap string to release (safe if NULL).
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_wasm_str_destroy(
    const cfc_preferences_t *prefs, char *str, cfc_error_e prev_err) {
  void *raw;

  if (str == NULL) {
    return prev_err;
  }
  if (prefs->wasm_vtable.free_str_fn != NULL) {
    return cfc_pref_err_acc_destroy(
        prefs->wasm_vtable.free_str_fn(prefs->wasm_vtable.ctx, str), prev_err);
  }
  raw = (void *)str;
  return cfc_pref_free_acc_destroy(prefs->alloc, &raw, prev_err);
}

/**
 * @brief Hydrates `prefs` from `CFC_PREFS_BACKEND_WASM_STORAGE`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_IO`, `CFC_ERR_PARSE`, or `CFC_ERR_NOMEM`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_load_wasm(cfc_preferences_t *prefs) {
  char *raw_json;
  cfc_error_e rc;

  raw_json = NULL;
#if defined(__EMSCRIPTEN__)
  if (prefs->has_wasm_vtable == CFC_FALSE) {
    int byte_len;
    void *raw_buf;
    byte_len = cfc_em_storage_len_js(prefs->file_path);
    if (byte_len <= 0) {
      return CFC_OK;
    }
    raw_buf = NULL;
    rc = cfc_alloc_malloc(prefs->alloc, (size_t)byte_len + 1u, &raw_buf);
    if (rc != CFC_OK) {
      return rc;
    }
    raw_json = (char *)raw_buf;
    raw_json[0] = '\0';
    cfc_em_storage_read_js(prefs->file_path, raw_json, byte_len + 1);
    return cfc_pref_free_acc_destroy(
        prefs->alloc, &raw_buf, cfc_pref_deserialize_json(prefs, raw_json));
  }
#endif
  rc = prefs->wasm_vtable.get_item_fn(prefs->wasm_vtable.ctx, prefs->file_path,
                                      &raw_json);
  if (rc != CFC_OK) {
    if (rc == CFC_ERR_NOT_FOUND) {
      return CFC_OK;
    }
    return rc;
  }
  if (raw_json == NULL || raw_json[0] == '\0') {
    return cfc_pref_wasm_str_destroy(prefs, raw_json, CFC_OK);
  }
  return cfc_pref_wasm_str_destroy(prefs, raw_json,
                                   cfc_pref_deserialize_json(prefs, raw_json));
}

/**
 * @brief Flushes `prefs` to `CFC_PREFS_BACKEND_WASM_STORAGE`.
 * @param prefs Non-NULL preferences handle.
 * @return `CFC_OK`, `CFC_ERR_NOMEM`, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_wasm(const cfc_preferences_t *prefs) {
  char *json_str;
  cfc_error_e rc;

  if (prefs->count == 0u) {
#if defined(__EMSCRIPTEN__)
    if (prefs->has_wasm_vtable == CFC_FALSE) {
      cfc_em_storage_remove_js(prefs->file_path);
      return CFC_OK;
    }
#endif
    if (prefs->wasm_vtable.remove_item_fn != NULL) {
      return prefs->wasm_vtable.remove_item_fn(prefs->wasm_vtable.ctx,
                                               prefs->file_path);
    }
  }

  json_str = NULL;
  rc = cfc_pref_serialize_json(prefs, &json_str);
  if (rc != CFC_OK) {
    return rc;
  }
#if defined(__EMSCRIPTEN__)
  if (prefs->has_wasm_vtable == CFC_FALSE) {
    cfc_em_storage_set_js(prefs->file_path, json_str);
    return cfc_pref_json_str_destroy(json_str, CFC_OK);
  }
#endif
  return cfc_pref_json_str_destroy(
      json_str, prefs->wasm_vtable.set_item_fn(prefs->wasm_vtable.ctx,
                                               prefs->file_path, json_str));
}

/* ========================================================================== */
/* Public Lifecycle API (`open`, `flush`, `close`)                            */
/* ========================================================================== */

/**
 * @brief Flushes `inst` if dirty while preserving `prev_err`.
 * @param inst Non-NULL preferences handle.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_flush_if_dirty_destroy(cfc_preferences_t *inst, cfc_error_e prev_err) {
  if (inst->is_dirty == CFC_TRUE) {
    return cfc_pref_err_acc_destroy(cfc_preferences_flush(inst), prev_err);
  }
  return prev_err;
}

/**
 * @brief Closes `*prefs_ptr` without flushing during `cfc_preferences_open`
 * rollback while preserving `prev_err`.
 * @param prefs_ptr Non-NULL address of `cfc_preferences_t *`.
 * @param prev_err Primary open error to preserve.
 * @return `prev_err`.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_open_rollback_destroy(
    cfc_preferences_t **prefs_ptr, cfc_error_e prev_err) {
  (*prefs_ptr)->is_dirty = CFC_FALSE;
  return cfc_pref_err_acc_destroy(cfc_preferences_close(prefs_ptr), prev_err);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_open(
    const cfc_preferences_config_t *config, cfc_preferences_t **out_prefs) {
  cfc_preferences_backend_e backend;
  const cfc_allocator_t *in_alloc;
  const char *eff_path;
  void *raw;
  cfc_preferences_t *prefs;
  cfc_error_e rc;

  if (out_prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  *out_prefs = NULL;

  backend = (config != NULL) ? config->backend : CFC_PREFS_BACKEND_MEMORY;
  if ((int)backend < (int)CFC_PREFS_BACKEND_MEMORY ||
      (int)backend > (int)CFC_PREFS_BACKEND_WASM_STORAGE) {
    return CFC_ERR_INVAL;
  }

  in_alloc = (config != NULL) ? config->allocator : NULL;
  if (in_alloc != NULL &&
      (in_alloc->malloc_fn == NULL || in_alloc->realloc_fn == NULL ||
       in_alloc->free_fn == NULL)) {
    return CFC_ERR_INVAL;
  }

  if (backend == CFC_PREFS_BACKEND_CFS_JSON) {
    if (config->file_path == NULL || config->file_path[0] == '\0') {
      return CFC_ERR_INVAL;
    }
  } else if (backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifdef CFC_NO_ROOM
    return CFC_ERR_UNSUPPORTED;
#else
    if (config->room_db == NULL &&
        (config->file_path == NULL || config->file_path[0] == '\0')) {
      return CFC_ERR_INVAL;
    }
#endif
  } else if (backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    if (config->wasm_vtable != NULL) {
      if (config->wasm_vtable->get_item_fn == NULL ||
          config->wasm_vtable->set_item_fn == NULL) {
        return CFC_ERR_INVAL;
      }
    }
#if !defined(__EMSCRIPTEN__)
    else {
      return CFC_ERR_UNSUPPORTED;
    }
#endif
  }

  raw = NULL;
  rc = cfc_alloc_calloc(in_alloc, 1u, sizeof(cfc_preferences_t), &raw);
  if (rc != CFC_OK) {
    return rc;
  }
  prefs = (cfc_preferences_t *)raw;
  if (in_alloc != NULL) {
    prefs->custom_alloc = *in_alloc;
    prefs->alloc = &prefs->custom_alloc;
  }
  prefs->backend = backend;
  if (config != NULL) {
    prefs->auto_flush = config->auto_flush;
#ifndef CFC_NO_SIGNALS
    prefs->signal_graph = config->signal_graph;
#endif
    if (config->wasm_vtable != NULL) {
      prefs->wasm_vtable = *config->wasm_vtable;
      prefs->has_wasm_vtable = CFC_TRUE;
    }
  }

  eff_path = (config != NULL) ? config->file_path : NULL;
  if (backend == CFC_PREFS_BACKEND_WASM_STORAGE &&
      (eff_path == NULL || eff_path[0] == '\0')) {
    eff_path = "_cfc_preferences";
  }
  if (eff_path != NULL && eff_path[0] != '\0') {
    rc = cfc_strdup(prefs->alloc, eff_path, &prefs->file_path);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  if (backend == CFC_PREFS_BACKEND_CFS_JSON) {
    rc = cfc_pref_load_cfs_json(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  } else if (backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifndef CFC_NO_ROOM
    if (config->room_db != NULL) {
      prefs->room_db = config->room_db;
      prefs->owns_room_db = CFC_FALSE;
    } else {
      cfc_room_config_t rcfg;
      memset(&rcfg, 0, sizeof(rcfg));
      rcfg.db_path = prefs->file_path;
      rcfg.allocator = prefs->alloc;
      rc = cfc_room_db_open(&rcfg, &prefs->room_db);
      if (rc != CFC_OK) {
        goto cleanup;
      }
      prefs->owns_room_db = CFC_TRUE;
    }
    rc = cfc_pref_load_room_sqlite(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
#endif
  } else if (backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    rc = cfc_pref_load_wasm(prefs);
    if (rc != CFC_OK) {
      goto cleanup;
    }
  }

  prefs->is_dirty = CFC_FALSE;
  *out_prefs = prefs;
  return CFC_OK;

cleanup:
  return cfc_pref_open_rollback_destroy(&prefs, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_flush(cfc_preferences_t *prefs) {
  cfc_error_e rc;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  if (prefs->backend == CFC_PREFS_BACKEND_CFS_JSON) {
    rc = cfc_pref_flush_cfs_json(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
  } else if (prefs->backend == CFC_PREFS_BACKEND_ROOM_SQLITE) {
#ifndef CFC_NO_ROOM
    rc = cfc_pref_flush_room_sqlite(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
#endif
  } else if (prefs->backend == CFC_PREFS_BACKEND_WASM_STORAGE) {
    rc = cfc_pref_flush_wasm(prefs);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  prefs->is_dirty = CFC_FALSE;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_close(cfc_preferences_t **prefs) {
  cfc_preferences_t *inst;
  const cfc_allocator_t *alloc;
  cfc_allocator_t local_alloc;
  size_t i;
  void *raw;
  cfc_error_e err;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  inst = *prefs;
  if (inst == NULL) {
    return CFC_OK;
  }
  *prefs = NULL;

  alloc = NULL;
  if (inst->alloc != NULL) {
    local_alloc = inst->custom_alloc;
    alloc = &local_alloc;
  }

  err = cfc_pref_flush_if_dirty_destroy(inst, CFC_OK);

#ifndef CFC_NO_SIGNALS
  for (i = 0u; i < inst->obs_count; ++i) {
    err = cfc_pref_sig_destroy(&inst->observers[i].signal, err);
    if (inst->observers[i].sig_type == CFC_SIGNAL_TYPE_STRING &&
        inst->observers[i].default_val.str_val != NULL) {
      raw = (void *)inst->observers[i].default_val.str_val;
      inst->observers[i].default_val.str_val = NULL;
      err = cfc_pref_free_acc_destroy(alloc, &raw, err);
    }
    raw = (void *)inst->observers[i].key;
    inst->observers[i].key = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)inst->observers;
  inst->observers = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);
#endif

  for (i = 0u; i < inst->count; ++i) {
    err = cfc_pref_clear_entry_val_destroy(alloc, &inst->entries[i], err);
    raw = (void *)inst->entries[i].key;
    inst->entries[i].key = NULL;
    err = cfc_pref_free_acc_destroy(alloc, &raw, err);
  }
  raw = (void *)inst->entries;
  inst->entries = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);

#ifndef CFC_NO_ROOM
  if (inst->owns_room_db == CFC_TRUE) {
    err = cfc_pref_room_close_destroy(&inst->room_db, err);
  }
#endif

  raw = (void *)inst->file_path;
  inst->file_path = NULL;
  err = cfc_pref_free_acc_destroy(alloc, &raw, err);

  raw = (void *)inst;
  return cfc_pref_free_acc_destroy(alloc, &raw, err);
}

/* ========================================================================== */
/* Typed KV Setters, Getters, Removal, Clear & Reactive `observe_key`         */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e
cfc_pref_put_str_internal(cfc_preferences_t *prefs, const char *key,
                          cfc_pref_val_type_e val_type, const char *str_val) {
  char *dup_val;
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || str_val == NULL) {
    return CFC_ERR_INVAL;
  }
  dup_val = NULL;
  rc = cfc_strdup(prefs->alloc, str_val, &dup_val);
  if (rc != CFC_OK) {
    return rc;
  }
  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  old_val = *slot;
  slot->type = val_type;
  slot->str_val = dup_val;
  slot->blob_data = NULL;
  slot->blob_len = 0u;
  dup_val = NULL;
  prefs->is_dirty = CFC_TRUE;
  if (val_type == CFC_PREF_VAL_SECRET) {
    prefs->has_secrets = CFC_TRUE;
  }

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);

cleanup:
  return cfc_pref_scrub_free_str_destroy(prefs->alloc, &dup_val, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_string(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const char *value) {
  return cfc_pref_put_str_internal(prefs, key, CFC_PREF_VAL_STRING, value);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_string(
    const cfc_preferences_t *prefs, const char *key, char **out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (out_value != NULL) {
    *out_value = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_STRING) {
    return CFC_ERR_INVAL;
  }
  return cfc_strdup(prefs->alloc, e->str_val, out_value);
}

/**
 * @brief Shared scalar setter for `INT32`, `INT64`, `FLOAT64`, and `BOOL`.
 * @param prefs Non-NULL preferences handle.
 * @param key Non-NULL, non-empty key.
 * @param val_type Scalar `cfc_pref_val_type_e`.
 * @param i32_v `INT32` value.
 * @param i64_v `INT64` value.
 * @param f64_v `FLOAT64` value.
 * @param bool_v `BOOL` value.
 * @return `CFC_OK`, `CFC_ERR_INVAL`, `CFC_ERR_NOMEM`, or flush error.
 */
static CFC_NO_DISCARD cfc_error_e cfc_pref_put_scalar(
    cfc_preferences_t *prefs, const char *key, cfc_pref_val_type_e val_type,
    int32_t i32_v, int64_t i64_v, double f64_v, cfc_bool_e bool_v) {
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    return rc;
  }
  old_val = *slot;
  slot->type = val_type;
  slot->str_val = NULL;
  slot->blob_data = NULL;
  slot->blob_len = 0u;
  slot->i32_val = i32_v;
  slot->i64_val = i64_v;
  slot->f64_val = f64_v;
  slot->bool_val = bool_v;
  prefs->is_dirty = CFC_TRUE;

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_int32(cfc_preferences_t *prefs,
                                                     const char *key,
                                                     int32_t value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_INT32, value, (int64_t)0,
                             0.0, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_int32(
    const cfc_preferences_t *prefs, const char *key, int32_t *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_INT32) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->i32_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_int64(cfc_preferences_t *prefs,
                                                     const char *key,
                                                     int64_t value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_INT64, 0, value, 0.0,
                             CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_int64(
    const cfc_preferences_t *prefs, const char *key, int64_t *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_INT64) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->i64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_float64(cfc_preferences_t *prefs,
                                                       const char *key,
                                                       double value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_FLOAT64, 0, (int64_t)0,
                             value, CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_float64(
    const cfc_preferences_t *prefs, const char *key, double *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_FLOAT64) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->f64_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_bool(cfc_preferences_t *prefs,
                                                    const char *key,
                                                    cfc_bool_e value) {
  return cfc_pref_put_scalar(prefs, key, CFC_PREF_VAL_BOOL, 0, (int64_t)0, 0.0,
                             (value == CFC_TRUE) ? CFC_TRUE : CFC_FALSE);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_bool(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_value) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_value == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_BOOL) {
    return CFC_ERR_INVAL;
  }
  *out_value = e->bool_val;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_binary(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const void *data,
                                                      size_t len) {
  void *dup_blob;
  cfc_pref_entry_t *slot;
  cfc_pref_entry_t old_val;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' ||
      (len > 0u && data == NULL)) {
    return CFC_ERR_INVAL;
  }
  dup_blob = NULL;
  if (len > 0u) {
    rc = cfc_alloc_malloc(prefs->alloc, len, &dup_blob);
    if (rc != CFC_OK) {
      return rc;
    }
    memcpy(dup_blob, data, len);
  }

  slot = NULL;
  rc = cfc_pref_ensure_slot(prefs, key, &slot);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  old_val = *slot;
  slot->type = CFC_PREF_VAL_BINARY;
  slot->str_val = NULL;
  slot->blob_data = (unsigned char *)dup_blob;
  slot->blob_len = len;
  dup_blob = NULL;
  prefs->is_dirty = CFC_TRUE;

  rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &old_val, CFC_OK);
  return cfc_pref_finalize_key_mutation_destroy(prefs, key, slot, rc);

cleanup:
  return cfc_pref_free_acc_destroy(prefs->alloc, &dup_blob, rc);
}

CFC_NO_DISCARD cfc_error_e
cfc_preferences_get_binary(const cfc_preferences_t *prefs, const char *key,
                           void **out_data, size_t *out_len) {
  const cfc_pref_entry_t *e;
  void *dup_blob;
  cfc_error_e rc;

  if (out_data != NULL) {
    *out_data = NULL;
  }
  if (out_len != NULL) {
    *out_len = 0u;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_data == NULL ||
      out_len == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_BINARY) {
    return CFC_ERR_INVAL;
  }
  if (e->blob_len == 0u) {
    return CFC_OK;
  }
  dup_blob = NULL;
  rc = cfc_alloc_malloc(prefs->alloc, e->blob_len, &dup_blob);
  if (rc != CFC_OK) {
    return rc;
  }
  memcpy(dup_blob, e->blob_data, e->blob_len);
  *out_data = dup_blob;
  *out_len = e->blob_len;
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_has_key(
    const cfc_preferences_t *prefs, const char *key, cfc_bool_e *out_exists) {
  const cfc_pref_entry_t *e;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || out_exists == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  *out_exists = (e != NULL) ? CFC_TRUE : CFC_FALSE;
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_remove_key(cfc_preferences_t *prefs,
                                                      const char *key) {
  size_t i;
  size_t j;
  void *key_raw;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0') {
    return CFC_ERR_INVAL;
  }
  for (i = 0u; i < prefs->count; ++i) {
    if (strcmp(prefs->entries[i].key, key) == 0) {
      rc = cfc_pref_clear_entry_val_destroy(prefs->alloc, &prefs->entries[i],
                                            CFC_OK);
      key_raw = (void *)prefs->entries[i].key;
      rc = cfc_pref_free_acc_destroy(prefs->alloc, &key_raw, rc);
      for (j = i; j + 1u < prefs->count; ++j) {
        prefs->entries[j] = prefs->entries[j + 1u];
      }
      prefs->count -= 1u;
      return cfc_pref_finalize_key_mutation_destroy(prefs, key, NULL, rc);
    }
  }
  return CFC_ERR_NOT_FOUND;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_clear_all(cfc_preferences_t *prefs) {
  size_t i;
  void *key_raw;
  cfc_error_e err;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  err = CFC_OK;
  for (i = 0u; i < prefs->count; ++i) {
    err =
        cfc_pref_clear_entry_val_destroy(prefs->alloc, &prefs->entries[i], err);
    key_raw = (void *)prefs->entries[i].key;
    prefs->entries[i].key = NULL;
    err = cfc_pref_free_acc_destroy(prefs->alloc, &key_raw, err);
  }
  prefs->count = 0u;
  prefs->is_dirty = CFC_TRUE;

#ifndef CFC_NO_SIGNALS
  for (i = 0u; i < prefs->obs_count; ++i) {
    err = cfc_pref_sig_set_acc_destroy(prefs->observers[i].signal,
                                       prefs->observers[i].default_val, err);
  }
#endif
  return cfc_pref_commit_mutation_acc_destroy(prefs, err);
}

CFC_NO_DISCARD cfc_error_e
cfc_preferences_observe_key(cfc_preferences_t *prefs, const char *key,
                            cfc_signal_payload_u default_payload,
                            cfc_signal_type_e type, cfc_signal_t **out_signal) {
#ifdef CFC_NO_SIGNALS
  int guard_zero;
  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  guard_zero = ((prefs == NULL) + (key == NULL) +
                (default_payload.ptr_val == NULL) + ((int)type == 0)) *
               0;
  return (cfc_error_e)((int)CFC_ERR_UNSUPPORTED + guard_zero);
#else
  size_t i;
  size_t new_cap;
  void *raw;
  char *dup_key;
  char *dup_def_str;
  cfc_signal_payload_u def_copy;
  cfc_signal_payload_u init_pay;
  const cfc_pref_entry_t *existing;
  cfc_signal_options_t sopts;
  cfc_signal_t *sig;
  cfc_error_e rc;

  if (out_signal != NULL) {
    *out_signal = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_signal == NULL) {
    return CFC_ERR_INVAL;
  }
  if (type != CFC_SIGNAL_TYPE_INT32 && type != CFC_SIGNAL_TYPE_INT64 &&
      type != CFC_SIGNAL_TYPE_FLOAT64 && type != CFC_SIGNAL_TYPE_BOOL &&
      type != CFC_SIGNAL_TYPE_STRING) {
    return CFC_ERR_INVAL;
  }

  for (i = 0u; i < prefs->obs_count; ++i) {
    if (strcmp(prefs->observers[i].key, key) == 0) {
      if (prefs->observers[i].sig_type != type) {
        return CFC_ERR_CONFLICT;
      }
      *out_signal = prefs->observers[i].signal;
      return CFC_OK;
    }
  }

  if (prefs->obs_count == prefs->obs_cap) {
    new_cap = (prefs->obs_cap == 0u) ? 4u : (prefs->obs_cap * 2u);
    raw = NULL;
    rc = cfc_alloc_realloc(prefs->alloc, prefs->observers,
                           new_cap * sizeof(cfc_pref_observer_t), &raw);
    if (rc != CFC_OK) {
      return rc;
    }
    prefs->observers = (cfc_pref_observer_t *)raw;
    prefs->obs_cap = new_cap;
  }

  dup_key = NULL;
  rc = cfc_strdup(prefs->alloc, key, &dup_key);
  if (rc != CFC_OK) {
    return rc;
  }

  def_copy = default_payload;
  dup_def_str = NULL;
  if (type == CFC_SIGNAL_TYPE_STRING && default_payload.str_val != NULL) {
    rc = cfc_strdup(prefs->alloc, default_payload.str_val, &dup_def_str);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    def_copy.str_val = dup_def_str;
  }

  existing = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &existing);
  rc = cfc_pref_err_acc_destroy(
      cfc_pref_resolve_obs_payload_destroy(existing, type, def_copy, &init_pay),
      rc);

  memset(&sopts, 0, sizeof(sopts));
  sopts.alloc = prefs->alloc;
  sig = NULL;
  rc = cfc_pref_err_acc_destroy(cfc_signal_create_in_graph(prefs->signal_graph,
                                                           init_pay, type,
                                                           &sopts, &sig),
                                rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  prefs->observers[prefs->obs_count].key = dup_key;
  prefs->observers[prefs->obs_count].sig_type = type;
  prefs->observers[prefs->obs_count].default_val = def_copy;
  prefs->observers[prefs->obs_count].signal = sig;
  prefs->obs_count += 1u;
  *out_signal = sig;
  return CFC_OK;

cleanup:
  raw = (void *)dup_def_str;
  rc = cfc_pref_free_acc_destroy(prefs->alloc, &raw, rc);
  raw = (void *)dup_key;
  return cfc_pref_free_acc_destroy(prefs->alloc, &raw, rc);
#endif
}
