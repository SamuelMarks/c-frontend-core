/**
 * @file preferences_backends.c
 * @brief Persistence backends and JSON/hex codecs for `cfc_preferences_t`
 * (`CFS_JSON` atomic temp-write + `0600` + `cfs_rename`, `ROOM_SQLITE`
 * `_cfc_preferences` table, and `WASM_STORAGE` `localStorage` / vtable).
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
/* Cross-Enum Translators & Portable Hex / Integer Conversions                */
/* ========================================================================== */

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

CFC_NO_DISCARD cfc_error_e cfc_pref_load_cfs_json(cfc_preferences_t *prefs) {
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

CFC_NO_DISCARD cfc_error_e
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

CFC_NO_DISCARD cfc_error_e cfc_pref_load_room_sqlite(cfc_preferences_t *prefs) {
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

CFC_NO_DISCARD cfc_error_e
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

CFC_NO_DISCARD cfc_error_e cfc_pref_load_wasm(cfc_preferences_t *prefs) {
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

CFC_NO_DISCARD cfc_error_e cfc_pref_flush_wasm(const cfc_preferences_t *prefs) {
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
