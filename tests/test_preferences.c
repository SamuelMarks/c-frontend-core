/**
 * @file test_preferences.c
 * @brief Comprehensive unit, persistence, encryption, tamper-detection, mock
 * SQL/WASM driver, and OOM tests for `cfc/preferences.h`.
 */

/* clang-format off */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif
#include "c_cdd/json_dom.h"
#include "cfs/cfs.h"
#ifndef CFC_NO_ROOM
#ifndef C_ORM_TEST_ALLOCATOR
#define C_ORM_TEST_ALLOCATOR 1
#endif
#include "c_orm_meta.h"
#endif
#include "cfc/cfc.h"
#include "greatest.h"
/* clang-format on */

#ifdef CFC_TESTING
static CFC_NO_DISCARD cfc_error_e pref_try_malloc_destroy(size_t sz,
                                                          void **out_p) {
  return cfc_malloc(sz, out_p);
}

static void *cdd_pref_hook_malloc(size_t sz) {
  void *p;
  cfc_error_e rc;
  p = NULL;
  rc = pref_try_malloc_destroy(sz, &p);
  return (rc == CFC_OK) ? p : NULL;
}

static void cdd_pref_hook_free(void *p) {
  cfc_error_e rc;
  rc = cfc_free(&p);
  if (rc != CFC_OK) {
    return;
  }
}
#endif

/**
 * @brief Removes a temporary test file if it exists (ignoring absence).
 * @param utf8_path Temporary file path to clean up.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cleanup_tmp_file_destroy(const char *utf8_path) {
  int rr;
  rr = remove(utf8_path);
  return (cfc_error_e)((int)CFC_OK + (rr * 0));
}

/**
 * @brief Writes raw text directly to `utf8_path` for corruption / tamper tests.
 * @param utf8_path Target file path.
 * @param content Raw text to write.
 * @return `CFC_OK` on success, or `CFC_ERR_IO`.
 */
static CFC_NO_DISCARD cfc_error_e write_raw_file(const char *utf8_path,
                                                 const char *content) {
  FILE *fp;
  size_t len;
  size_t nw;
  int cr;

  fp = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&fp, utf8_path, "wb") != 0) {
    fp = NULL;
  }
#else
  fp = fopen(utf8_path, "wb");
#endif
  if (fp == NULL) {
    return CFC_ERR_IO;
  }
  len = strlen(content);
  nw = (len > 0u) ? fwrite(content, 1u, len, fp) : 0u;
  cr = fclose(fp);
  return (cr == 0 && nw == len) ? CFC_OK : CFC_ERR_IO;
}

/* ========================================================================== */
/* Mock WASM Storage Bridge                                                   */
/* ========================================================================== */

typedef struct mock_wasm_store {
  char key[64];
  char *data;
  cfc_bool_e has_item;
  cfc_error_e get_err;
  cfc_error_e set_err;
  cfc_error_e rem_err;
  cfc_error_e free_err;
  int remove_calls;
  int set_calls;
} mock_wasm_store_t;

static CFC_NO_DISCARD cfc_error_e mock_wasm_get_cb(void *ctx,
                                                   const char *storage_key,
                                                   char **out_str) {
  mock_wasm_store_t *st;
  st = (mock_wasm_store_t *)ctx;
  *out_str = NULL;
  if (st->get_err != CFC_OK) {
    return st->get_err;
  }
  if (st->has_item == CFC_FALSE || strcmp(st->key, storage_key) != 0) {
    return CFC_ERR_NOT_FOUND;
  }
  if (st->data == NULL) {
    return CFC_OK;
  }
  return cfc_strdup(NULL, st->data, out_str);
}

static CFC_NO_DISCARD cfc_error_e mock_wasm_set_cb(void *ctx,
                                                   const char *storage_key,
                                                   const char *value_str) {
  mock_wasm_store_t *st;
  void *old_raw;
  char *dup_s;
  cfc_error_e rc;

  st = (mock_wasm_store_t *)ctx;
  st->set_calls += 1;
  if (st->set_err != CFC_OK) {
    return st->set_err;
  }
  dup_s = NULL;
  rc = cfc_strdup(NULL, value_str, &dup_s);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_strcpy_s(st->key, sizeof(st->key), storage_key);
  if (rc != CFC_OK) {
    cfc_error_e fr;
    old_raw = (void *)dup_s;
    fr = cfc_free(&old_raw);
    return (fr != CFC_OK) ? fr : rc;
  }
  old_raw = (void *)st->data;
  st->data = dup_s;
  st->has_item = CFC_TRUE;
  return cfc_free(&old_raw);
}

static CFC_NO_DISCARD cfc_error_e mock_wasm_remove_cb(void *ctx,
                                                      const char *storage_key) {
  mock_wasm_store_t *st;
  void *old_raw;
  st = (mock_wasm_store_t *)ctx;
  st->remove_calls += 1 + ((storage_key == NULL) * 0);
  if (st->rem_err != CFC_OK) {
    return st->rem_err;
  }
  old_raw = (void *)st->data;
  st->data = NULL;
  st->has_item = CFC_FALSE;
  return cfc_free(&old_raw);
}

static CFC_NO_DISCARD cfc_error_e mock_wasm_free_str_cb(void *ctx, char *str) {
  mock_wasm_store_t *st;
  void *raw;
  cfc_error_e rc;
  st = (mock_wasm_store_t *)ctx;
  raw = (void *)str;
  rc = cfc_free(&raw);
  if (st->free_err != CFC_OK) {
    return st->free_err;
  }
  return rc;
}

/* ========================================================================== */
/* Shared Round-Trip Helper Across All 4 Backends                             */
/* ========================================================================== */

static CFC_NO_DISCARD cfc_error_e populate_all_types(cfc_preferences_t *p) {
  static const unsigned char bin_sample[6] = {0x00u, 0x0Fu, 0xA5u,
                                              0xBCu, 0xFEu, 0x7Fu};
  cfc_error_e rc;
  int64_t min_i64;

  min_i64 = (-((int64_t)((((uint64_t)1u) << 63) - (uint64_t)1u))) - (int64_t)1;

  rc = cfc_preferences_set_string(p, "k_str", "hello world");
  if (rc != CFC_OK) {
    return rc;
  }
  /* Overwrite existing string key to test in-place value replacement */
  rc = cfc_preferences_set_string(p, "k_str", "hello updated");
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_int32(p, "k_i32", -123456);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_int64(p, "k_i64_min", min_i64);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_int64(p, "k_i64_pos", (int64_t)9007199254740993.0);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_float64(p, "k_f64", -3.1415926535);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_bool(p, "k_bool_t", CFC_TRUE);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_bool(p, "k_bool_f", CFC_FALSE);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_binary(p, "k_bin", bin_sample, sizeof(bin_sample));
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_preferences_set_binary(p, "k_bin_empty", NULL, 0u);
  if (rc != CFC_OK) {
    return rc;
  }
  /* Fill >8 keys to trigger dynamic capacity growth 8 -> 16 */
  rc = cfc_preferences_set_int32(p, "k_extra_1", 1);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_preferences_set_secret(p, "k_sec", "oauth2_refresh_tok_xyz");
}

static CFC_NO_DISCARD cfc_error_e verify_all_types(const cfc_preferences_t *p) {
  static const unsigned char bin_sample[6] = {0x00u, 0x0Fu, 0xA5u,
                                              0xBCu, 0xFEu, 0x7Fu};
  char *sval;
  void *raw;
  int32_t i32;
  int64_t i64;
  int64_t min_i64;
  double f64;
  cfc_bool_e bv;
  void *bdata;
  size_t blen;
  cfc_error_e rc;

  min_i64 = (-((int64_t)((((uint64_t)1u) << 63) - (uint64_t)1u))) - (int64_t)1;

  bv = CFC_FALSE;
  rc = cfc_preferences_has_key(p, "k_str", &bv);
  if (rc != CFC_OK) {
    return rc;
  }
  if (bv != CFC_TRUE) {
    return CFC_ERR_PARSE;
  }
  rc = cfc_preferences_has_key(p, "missing_key", &bv);
  if (rc != CFC_OK) {
    return rc;
  }
  if (bv != CFC_FALSE) {
    return CFC_ERR_PARSE;
  }

  sval = NULL;
  rc = cfc_preferences_get_string(p, "k_str", &sval);
  if (rc != CFC_OK) {
    return rc;
  }
  if (strcmp(sval, "hello updated") != 0) {
    raw = (void *)sval;
    rc = cfc_free(&raw);
    return (rc != CFC_OK) ? rc : CFC_ERR_PARSE;
  }
  raw = (void *)sval;
  rc = cfc_free(&raw);
  if (rc != CFC_OK) {
    return rc;
  }

  i32 = 0;
  rc = cfc_preferences_get_int32(p, "k_i32", &i32);
  if (rc != CFC_OK) {
    return rc;
  }
  if (i32 != -123456) {
    return CFC_ERR_PARSE;
  }

  i64 = (int64_t)0;
  rc = cfc_preferences_get_int64(p, "k_i64_min", &i64);
  if (rc != CFC_OK) {
    return rc;
  }
  if (i64 != min_i64) {
    return CFC_ERR_PARSE;
  }

  f64 = 0.0;
  rc = cfc_preferences_get_float64(p, "k_f64", &f64);
  if (rc != CFC_OK) {
    return rc;
  }
  if (f64 > -3.14159 || f64 < -3.14160) {
    return CFC_ERR_PARSE;
  }

  bv = CFC_FALSE;
  rc = cfc_preferences_get_bool(p, "k_bool_t", &bv);
  if (rc != CFC_OK) {
    return rc;
  }
  if (bv != CFC_TRUE) {
    return CFC_ERR_PARSE;
  }
  rc = cfc_preferences_get_bool(p, "k_bool_f", &bv);
  if (rc != CFC_OK) {
    return rc;
  }
  if (bv != CFC_FALSE) {
    return CFC_ERR_PARSE;
  }

  bdata = NULL;
  blen = 0u;
  rc = cfc_preferences_get_binary(p, "k_bin", &bdata, &blen);
  if (rc != CFC_OK) {
    return rc;
  }
  if (blen != sizeof(bin_sample) ||
      memcmp(bdata, bin_sample, sizeof(bin_sample)) != 0) {
    rc = cfc_free(&bdata);
    return (rc != CFC_OK) ? rc : CFC_ERR_PARSE;
  }
  rc = cfc_free(&bdata);
  if (rc != CFC_OK) {
    return rc;
  }

  bdata = NULL;
  blen = 99u;
  rc = cfc_preferences_get_binary(p, "k_bin_empty", &bdata, &blen);
  if (rc != CFC_OK) {
    return rc;
  }
  if (bdata != NULL || blen != 0u) {
    return CFC_ERR_PARSE;
  }

  sval = NULL;
  rc = cfc_preferences_get_secret(p, "k_sec", &sval);
  if (rc != CFC_OK) {
    return rc;
  }
  if (strcmp(sval, "oauth2_refresh_tok_xyz") != 0) {
    raw = (void *)sval;
    rc = cfc_free(&raw);
    return CFC_ERR_PARSE;
  }
  rc = cfc_secure_zero(sval, strlen(sval));
  if (rc != CFC_OK) {
    return rc;
  }
  raw = (void *)sval;
  return cfc_free(&raw);
}

/* ========================================================================== */
/* Suite 1: All 4 Backends Round-Trip, Persistence & Reactive `observe_key`   */
/* ========================================================================== */

TEST test_preferences_backends_persistence_and_reactive_signals(void) {
  static const unsigned char master_key[32] = {
      0x10u, 0x11u, 0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u,
      0x18u, 0x19u, 0x1Au, 0x1Bu, 0x1Cu, 0x1Du, 0x1Eu, 0x1Fu,
      0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u,
      0x28u, 0x29u, 0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Eu, 0x2Fu};
  const char *json_path = "cfc_test_prefs_store.json";
  const char *json_tmp_path = "cfc_test_prefs_store.json.tmp";
  const char *sql_path = "cfc_test_prefs_store.db";
  cfc_preferences_config_t cfg;
  cfc_preferences_t *prefs;
  mock_wasm_store_t wstore;
  cfc_wasm_storage_vtable_t wvt;
  void *raw;

  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(json_path));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(json_tmp_path));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(sql_path));

  /* 1. MEMORY backend + reactive observe_key across all 5 signal types */
  prefs = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(NULL, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, master_key, 32u));
  ASSERT_EQ(CFC_OK, populate_all_types(prefs));
  ASSERT_EQ(CFC_OK, verify_all_types(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));

#ifndef CFC_NO_SIGNALS
  {
    cfc_signal_t *s_str;
    cfc_signal_t *s_str_same;
    cfc_signal_t *s_i32;
    cfc_signal_t *s_i64;
    cfc_signal_t *s_f64;
    cfc_signal_t *s_bool;
    cfc_signal_t *s_unmatched;
    cfc_signal_payload_u def;
    cfc_signal_payload_u cur;
    const char *str_out;
    int32_t i32_out;
    int64_t i64_out;
    double f64_out;
    cfc_bool_e bool_out;

    /* Observe existing string key + duplicate observe returns same signal +
     * mismatched type returns CFC_ERR_CONFLICT */
    memset(&def, 0, sizeof(def));
    def.str_val = (char *)(size_t)("fallback_str");
    s_str = NULL;
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "k_str", def, CFC_SIGNAL_TYPE_STRING, &s_str));
    ASSERT_EQ(CFC_OK, cfc_signal_string_get(s_str, &str_out));
    ASSERT_STR_EQ("hello updated", str_out);

    s_str_same = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_preferences_observe_key(prefs, "k_str", def,
                                          CFC_SIGNAL_TYPE_STRING, &s_str_same));
    ASSERT(s_str == s_str_same);
    ASSERT_EQ(CFC_ERR_CONFLICT,
              cfc_preferences_observe_key(prefs, "k_str", def,
                                          CFC_SIGNAL_TYPE_INT32, &s_str_same));

    /* Observe INT32, INT64, FLOAT64, BOOL, plus observing a BINARY key with
     * INT32 observer (incompatible stored type -> falls back to default!) */
    memset(&def, 0, sizeof(def));
    def.i32_val = 999;
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "k_i32", def, CFC_SIGNAL_TYPE_INT32, &s_i32));
    ASSERT_EQ(CFC_OK, cfc_signal_int32_get(s_i32, &i32_out));
    ASSERT_EQ(-123456, i32_out);

    ASSERT_EQ(CFC_OK,
              cfc_preferences_observe_key(prefs, "k_bin", def,
                                          CFC_SIGNAL_TYPE_INT32, &s_unmatched));
    ASSERT_EQ(CFC_OK, cfc_signal_int32_get(s_unmatched, &i32_out));
    ASSERT_EQ(999, i32_out);

    memset(&def, 0, sizeof(def));
    def.i64_val = (int64_t)77;
    ASSERT_EQ(CFC_OK,
              cfc_preferences_observe_key(prefs, "new_i64", def,
                                          CFC_SIGNAL_TYPE_INT64, &s_i64));
    ASSERT_EQ(CFC_OK, cfc_signal_int64_get(s_i64, &i64_out));
    ASSERT_EQ((int64_t)77, i64_out);
    ASSERT_EQ(CFC_OK, cfc_preferences_set_int64(prefs, "new_i64", (int64_t)88));
    ASSERT_EQ(CFC_OK, cfc_signal_int64_get(s_i64, &i64_out));
    ASSERT_EQ((int64_t)88, i64_out);

    memset(&def, 0, sizeof(def));
    def.f64_val = 1.5;
    ASSERT_EQ(CFC_OK,
              cfc_preferences_observe_key(prefs, "k_f64", def,
                                          CFC_SIGNAL_TYPE_FLOAT64, &s_f64));
    ASSERT_EQ(CFC_OK, cfc_signal_float64_get(s_f64, &f64_out));
    ASSERT(f64_out < -3.14);

    memset(&def, 0, sizeof(def));
    def.bool_val = CFC_FALSE;
    ASSERT_EQ(CFC_OK,
              cfc_preferences_observe_key(prefs, "k_bool_t", def,
                                          CFC_SIGNAL_TYPE_BOOL, &s_bool));
    ASSERT_EQ(CFC_OK, cfc_signal_bool_get(s_bool, &bool_out));
    ASSERT_EQ(CFC_TRUE, bool_out);

    /* Mutate & remove_key -> observer signal updates live & resets to default
     */
    ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "k_str", "live_emit"));
    ASSERT_EQ(CFC_OK, cfc_signal_string_get(s_str, &str_out));
    ASSERT_STR_EQ("live_emit", str_out);

    ASSERT_EQ(CFC_OK, cfc_preferences_remove_key(prefs, "k_str"));
    ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_preferences_remove_key(prefs, "k_str"));
    ASSERT_EQ(CFC_OK, cfc_signal_peek(s_str, &cur));
    ASSERT_STR_EQ("fallback_str", cur.str_val);

    /* clear_all resets all remaining observed signals to their defaults */
    ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
    ASSERT_EQ(CFC_OK, cfc_signal_int32_get(s_i32, &i32_out));
    ASSERT_EQ(999, i32_out);
    ASSERT_EQ(CFC_OK, cfc_signal_bool_get(s_bool, &bool_out));
    ASSERT_EQ(CFC_FALSE, bool_out);
  }
#endif

  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  ASSERT(prefs == NULL);
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* 2. CFS_JSON backend: write, close, verify 0600 permissions, reopen & read
   */
  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  cfg.file_path = json_path;
  cfg.auto_flush = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, master_key, 32u));
  ASSERT_EQ(CFC_OK, populate_all_types(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

#if !defined(_WIN32)
  {
    cfs_path cp;
    cfs_file_status fst;
    cfs_error_code ec;
    cfs_path_init(&cp);
    ASSERT_EQ(cfs_errc_success, cfs_path_init_str(&cp, json_path));
    memset(&ec, 0, sizeof(ec));
    ASSERT_EQ(cfs_errc_success, cfs_status(&cp, &fst, &ec));
    ASSERT_EQ((cfs_perms)0,
              (cfs_perms)(fst.permissions & (cfs_perms)(cfs_perms_group_all |
                                                        cfs_perms_others_all)));
    cfs_path_destroy(&cp);
  }
#endif

  cfg.auto_flush = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, verify_all_types(prefs));
  /* Mutate with auto_flush == FALSE -> flushed automatically on close! */
  ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "k_i32", 4242));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  {
    int32_t v32;
    v32 = 0;
    ASSERT_EQ(CFC_OK, cfc_preferences_get_int32(prefs, "k_i32", &v32));
    ASSERT_EQ(4242, v32);
  }
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

#ifndef CFC_NO_ROOM
  /* 3A. ROOM_SQLITE backend with dedicated .db file_path (`owns_room_db`) */
  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
  cfg.file_path = sql_path;
  cfg.auto_flush = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, populate_all_types(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  cfg.auto_flush = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, verify_all_types(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* 3B. ROOM_SQLITE backend sharing an app's existing `cfc_room_db_t *` */
  {
    cfc_room_db_t *shared_db;
    shared_db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &shared_db));
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
    cfg.room_db = shared_db;
    cfg.auto_flush = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
    ASSERT_EQ(CFC_OK, populate_all_types(prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

    /* Reopen on same borrowed `shared_db` -> all rows still intact! */
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
    ASSERT_EQ(CFC_OK, verify_all_types(prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&shared_db));
  }
#endif

  /* 4. WASM_STORAGE backend via pluggable `cfc_wasm_storage_vtable_t` */
  memset(&wstore, 0, sizeof(wstore));
  memset(&wvt, 0, sizeof(wvt));
  wvt.ctx = &wstore;
  wvt.get_item_fn = mock_wasm_get_cb;
  wvt.set_item_fn = mock_wasm_set_cb;
  wvt.remove_item_fn = mock_wasm_remove_cb;
  wvt.free_str_fn = mock_wasm_free_str_cb;

  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_WASM_STORAGE;
  cfg.wasm_vtable = &wvt;
  cfg.auto_flush = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, populate_all_types(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  ASSERT_STR_EQ("_cfc_preferences", wstore.key);

  /* Reopen with free_str_fn == NULL (uses prefs allocator free) */
  wvt.free_str_fn = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, verify_all_types(prefs));
  /* clear_all triggers remove_item_fn when count == 0 */
  ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
  ASSERT_EQ(1, wstore.remove_calls);
  /* Also test count == 0 flush when remove_item_fn == NULL */
  wvt.remove_item_fn = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  raw = (void *)wstore.data;
  ASSERT_EQ(CFC_OK, cfc_free(&raw));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(json_path));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(json_tmp_path));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(sql_path));
  PASS();
}

/* ========================================================================== */
/* Suite 2: Crypto Tamper Detection, Corrupt JSON/SQL, & Guard Validation     */
/* ========================================================================== */

typedef struct fail_free_ctx {
  cfc_error_e free_err;
} fail_free_ctx_t;

static CFC_NO_DISCARD cfc_error_e pref_fault_malloc_cb(void *ctx, size_t sz,
                                                       void **out_p) {
  return cfc_malloc(sz + ((size_t)(ctx == (void *)out_p) * 0u), out_p);
}

static CFC_NO_DISCARD cfc_error_e pref_fault_realloc_cb(void *ctx, void *p,
                                                        size_t sz,
                                                        void **out_p) {
  return cfc_realloc(p, sz + ((size_t)(ctx == p) * 0u), out_p);
}

static CFC_NO_DISCARD cfc_error_e pref_fault_free_cb(void *ctx, void *p) {
  fail_free_ctx_t *fc;
  cfc_error_e rc;
  fc = (fail_free_ctx_t *)ctx;
  rc = cfc_free(&p);
  if (fc != NULL && fc->free_err != CFC_OK) {
    return fc->free_err;
  }
  return rc;
}

#if !defined(CFC_NO_ROOM) && defined(C_ORM_TEST_ALLOCATOR)
static int g_orm_fail_countdown = -1;
static c_orm_error_t g_orm_free_err = C_ORM_OK;

static c_orm_error_t mock_orm_malloc_cb(size_t size, void **out_ptr) {
  void *p;
  if (g_orm_fail_countdown >= 0) {
    if (g_orm_fail_countdown == 0) {
      *out_ptr = NULL;
      return C_ORM_ERROR_MEMORY;
    }
    g_orm_fail_countdown -= 1;
  }
  p = malloc(size > 0u ? size : 1u);
  if (p == NULL) {
    return C_ORM_ERROR_MEMORY;
  }
  *out_ptr = p;
  return C_ORM_OK;
}

static c_orm_error_t mock_orm_realloc_cb(void *ptr, size_t size,
                                         void **out_ptr) {
  void *p;
  p = realloc(ptr, size > 0u ? size : 1u);
  if (p == NULL) {
    return C_ORM_ERROR_MEMORY;
  }
  *out_ptr = p;
  return C_ORM_OK;
}

static c_orm_error_t mock_orm_free_cb(void *ptr) {
  free(ptr);
  return g_orm_free_err;
}
#endif

TEST test_preferences_crypto_tamper_corrupt_io_and_guards(void) {
  static const unsigned char key_a[32] = {
      1u,  2u,  3u,  4u,  5u,  6u,  7u,  8u,  9u,  10u, 11u,
      12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u,
      23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u};
#if !defined(_MSC_VER) || defined(CFC_NO_ROOM)
  static const unsigned char key_b[32] = {
      99u, 2u,  3u,  4u,  5u,  6u,  7u,  8u,  9u,  10u, 11u,
      12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u,
      23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u};
#endif
  const char *tamper_path = "cfc_test_prefs_tamper.json";
  cfc_preferences_config_t cfg;
  cfc_preferences_t *prefs;
  cfc_allocator_t bad_alloc;
  fail_free_ctx_t fctx;
  mock_wasm_store_t wstore;
  cfc_wasm_storage_vtable_t wvt;
  char *out_s;
  int32_t out_i32;
  int64_t out_i64;
  double out_f64;
  cfc_bool_e out_b;
  void *out_bin;
  size_t out_len;
  cfc_signal_t *out_sig;
  cfc_signal_payload_u def;
  unsigned char scrub_buf[8];
  size_t i;

  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(tamper_path));

  /* 1. cfc_secure_zero validation & verification */
  ASSERT_EQ(CFC_OK, cfc_secure_zero(NULL, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_secure_zero(NULL, 4u));
  memset(scrub_buf, 0xA5, sizeof(scrub_buf));
  ASSERT_EQ(CFC_OK, cfc_secure_zero(scrub_buf, sizeof(scrub_buf)));
  for (i = 0u; i < sizeof(scrub_buf); ++i) {
    ASSERT_EQ(0u, (unsigned int)scrub_buf[i]);
  }

  /* 2. Parameter validation across open/flush/close and all getters/setters */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_flush(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_close(NULL));

  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = (cfc_preferences_backend_e)-1;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  cfg.backend = (cfc_preferences_backend_e)99;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));

  memset(&bad_alloc, 0, sizeof(bad_alloc));
  cfg.backend = CFC_PREFS_BACKEND_MEMORY;
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  bad_alloc.malloc_fn = pref_fault_malloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  bad_alloc.realloc_fn = pref_fault_realloc_cb;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  cfg.allocator = NULL;

  cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  cfg.file_path = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  cfg.file_path = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));

#ifndef CFC_NO_ROOM
  cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
  cfg.file_path = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  cfg.file_path = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
#endif

  cfg.backend = CFC_PREFS_BACKEND_WASM_STORAGE;
  cfg.wasm_vtable = NULL;
#if defined(__EMSCRIPTEN__)
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "em_k", "em_v"));
  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  out_s = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_get_string(prefs, "em_k", &out_s));
  ASSERT_STR_EQ("em_v", out_s);
  {
    void *em_raw;
    em_raw = (void *)out_s;
    ASSERT_EQ(CFC_OK, cfc_free(&em_raw));
  }
  ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
#else
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_preferences_open(&cfg, &prefs));
#endif
  memset(&wvt, 0, sizeof(wvt));
  cfg.wasm_vtable = &wvt;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));
  wvt.get_item_fn = mock_wasm_get_cb;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_open(&cfg, &prefs));

  ASSERT_EQ(CFC_OK, cfc_preferences_open(NULL, &prefs));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_string(NULL, "k", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_string(prefs, NULL, "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_string(prefs, "", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_string(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(NULL, "k", &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(prefs, NULL, &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(prefs, "", &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_string(prefs, "missing", &out_s));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_int32(NULL, "k", 1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_int32(prefs, NULL, 1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_int32(prefs, "", 1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int32(NULL, "k", &out_i32));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int32(prefs, NULL, &out_i32));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int32(prefs, "", &out_i32));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int32(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_int32(prefs, "missing", &out_i32));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int64(NULL, "k", &out_i64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int64(prefs, NULL, &out_i64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int64(prefs, "", &out_i64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_int64(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_int64(prefs, "missing", &out_i64));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_float64(NULL, "k", &out_f64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_float64(prefs, NULL, &out_f64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_float64(prefs, "", &out_f64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_float64(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_float64(prefs, "missing", &out_f64));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_bool(NULL, "k", &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_bool(prefs, NULL, &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_bool(prefs, "", &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_bool(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_bool(prefs, "missing", &out_b));

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_binary(NULL, "k", scrub_buf, 1u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_binary(prefs, NULL, scrub_buf, 1u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_binary(prefs, "", scrub_buf, 1u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_binary(prefs, "k", NULL, 2u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(NULL, "k", &out_bin, &out_len));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(prefs, NULL, &out_bin, &out_len));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(prefs, "", &out_bin, &out_len));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(prefs, "k", NULL, &out_len));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(prefs, "k", &out_bin, NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_binary(prefs, "missing", &out_bin, &out_len));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_has_key(NULL, "k", &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_has_key(prefs, NULL, &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_has_key(prefs, "", &out_b));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_has_key(prefs, "k", NULL));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_remove_key(NULL, "k"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_remove_key(prefs, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_remove_key(prefs, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_clear_all(NULL));

  memset(&def, 0, sizeof(def));
#ifdef CFC_NO_SIGNALS
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_preferences_observe_key(prefs, "k", def, CFC_SIGNAL_TYPE_INT32,
                                        &out_sig));
#else
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_observe_key(NULL, "k", def, CFC_SIGNAL_TYPE_INT32,
                                        &out_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_observe_key(prefs, NULL, def, CFC_SIGNAL_TYPE_INT32,
                                        &out_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_observe_key(prefs, "", def, CFC_SIGNAL_TYPE_INT32,
                                        &out_sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_observe_key(
                               prefs, "k", def, CFC_SIGNAL_TYPE_INT32, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_observe_key(prefs, "k", def,
                                        CFC_SIGNAL_TYPE_POINTER, &out_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_observe_key(prefs, "k", def,
                                        CFC_SIGNAL_TYPE_FLOAT32, &out_sig));
#endif

  /* Type mismatch across typed getters + encryption key & secret guards */
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "s_only", "plain"));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "i_only", 5));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(prefs, "i_only", &out_s));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_int32(prefs, "s_only", &out_i32));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_int64(prefs, "s_only", &out_i64));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_float64(prefs, "s_only", &out_f64));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_bool(prefs, "s_only", &out_b));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_get_binary(prefs, "s_only", &out_bin, &out_len));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_secret(prefs, "s_only", &out_s));

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_encryption_key(NULL, key_a, 32u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_encryption_key(prefs, key_a, 16u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_preferences_set_encryption_key(prefs, NULL, 32u));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, NULL, 0u));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_secret(NULL, "k", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_secret(prefs, NULL, "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_secret(prefs, "", "v"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_set_secret(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_secret(NULL, "k", &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_secret(prefs, NULL, &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_secret(prefs, "", &out_s));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_secret(prefs, "k", NULL));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_preferences_get_secret(prefs, "missing", &out_s));

  /* Wrong master key fails HMAC authentication with CFC_ERR_CRYPTO! */
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, key_a, 32u));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_secret(prefs, "tok", "super_secret"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_preferences_get_string(prefs, "tok", &out_s));
#if !defined(_MSC_VER) || defined(CFC_NO_ROOM)
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, key_b, 32u));
  ASSERT_EQ(CFC_ERR_CRYPTO, cfc_preferences_get_secret(prefs, "tok", &out_s));
  ASSERT(out_s == NULL);
  ASSERT_EQ(CFC_OK, cfc_preferences_set_encryption_key(prefs, key_a, 32u));
#endif

#if !defined(CFC_NO_ROOM) && defined(C_ORM_TEST_ALLOCATOR)
  /* c_orm_set_allocators OOM & free failure in set_secret / get_secret */
  ASSERT_EQ(C_ORM_OK,
            c_orm_set_allocators(mock_orm_malloc_cb, mock_orm_realloc_cb,
                                 mock_orm_free_cb));
  g_orm_fail_countdown = 0;
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_preferences_set_secret(prefs, "tok2", "val"));
  g_orm_fail_countdown = 0;
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_preferences_get_secret(prefs, "tok", &out_s));
  g_orm_fail_countdown = -1;
  g_orm_free_err = C_ORM_ERROR_MEMORY;
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_preferences_set_secret(prefs, "tok2", "val"));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_preferences_get_secret(prefs, "tok", &out_s));
  ASSERT(out_s == NULL);
  g_orm_free_err = C_ORM_OK;
  ASSERT_EQ(C_ORM_OK, c_orm_reset_allocators());
#endif

  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* 3. Tampered ciphertext & malformed JSON payloads on CFS_JSON */
  ASSERT_EQ(CFC_OK, write_raw_file(
                        tamper_path,
                        "{\"entries\":{\"tok\":{\"t\":7,\"v\":\"001122\"}}}"));
  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  cfg.file_path = tamper_path;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_ERR_CRYPTO, cfc_preferences_get_secret(prefs, "tok", &out_s));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* Uppercase hex digits in binary JSON entry ("A5F0") */
  ASSERT_EQ(CFC_OK,
            write_raw_file(tamper_path,
                           "{\"entries\":{\"b\":{\"t\":6,\"v\":\"A5F0\"},"
                           "\"s\":{\"t\":1,\"v\":\"x\"}}}"));
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  /* Re-deserialize over existing key to hit clear_entry_val in deserialize */
  ASSERT_EQ(CFC_OK, cfc_preferences_get_binary(prefs, "b", &out_bin, &out_len));
  ASSERT_EQ(2u, out_len);
  ASSERT_EQ(CFC_OK, cfc_free(&out_bin));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* Duplicate JSON keys (including SECRET superseded by INT32) free/scrub old
   */
  ASSERT_EQ(CFC_OK,
            write_raw_file(tamper_path,
                           "{\"entries\":{\"dup\":{\"t\":7,\"v\":\"001122\"},"
                           "\"dup\":{\"t\":2,\"v\":42}}}"));
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  {
    int32_t dup_iv;
    dup_iv = 0;
    ASSERT_EQ(CFC_OK, cfc_preferences_get_int32(prefs, "dup", &dup_iv));
    ASSERT_EQ(42, dup_iv);
  }
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* Corrupt JSON files rejected cleanly with CFC_ERR_PARSE */
  {
    static const char *const bad_jsons[] = {
        "{bad_json",
        "[1,2,3]",
        "{\"no_entries\":{}}",
        "{\"entries\":123}",
        "{\"entries\":{\"\":{\"t\":1,\"v\":\"x\"}}}",
        "{\"entries\":{\"k\":123}}",
        "{\"entries\":{\"k\":{\"v\":\"x\"}}}",
        "{\"entries\":{\"k\":{\"t\":\"bad\",\"v\":\"x\"}}}",
        "{\"entries\":{\"k\":{\"t\":1}}}",
        "{\"entries\":{\"k\":{\"t\":0,\"v\":\"x\"}}}",
        "{\"entries\":{\"k\":{\"t\":99,\"v\":\"x\"}}}",
        "{\"entries\":{\"k\":{\"t\":1,\"v\":123}}}",
        "{\"entries\":{\"k\":{\"t\":2,\"v\":\"not_num\"}}}",
        "{\"entries\":{\"k\":{\"t\":5,\"v\":123}}}",
        "{\"entries\":{\"k\":{\"t\":6,\"v\":\"123\"}}}",
        "{\"entries\":{\"k\":{\"t\":6,\"v\":\"1G\"}}}",
        "{\"entries\":{\"k\":{\"t\":6,\"v\":\"1!\"}}}",
        "{\"entries\":{\"k\":{\"t\":6,\"v\":\"1z\"}}}",
        ""};
    size_t bi;
    for (bi = 0u; bi < sizeof(bad_jsons) / sizeof(bad_jsons[0]); ++bi) {
      ASSERT_EQ(CFC_OK, write_raw_file(tamper_path, bad_jsons[bi]));
      ASSERT_EQ(CFC_ERR_PARSE, cfc_preferences_open(&cfg, &prefs));
    }
  }

  /* Directory as CFS_JSON file_path -> cfs_file_size fails with CFC_ERR_IO */
  cfg.file_path = ".";
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_open(&cfg, &prefs));

  /* Unreadable 0000 file on CFS_JSON open -> fopen("rb") fails with CFC_ERR_IO
   * on POSIX */
  ASSERT_EQ(CFC_OK, write_raw_file(tamper_path, "{\"entries\":{}}"));
#if !defined(_WIN32)
  {
    cfs_path cp;
    cfs_error_code cec;
    cfs_path_init(&cp);
    ASSERT_EQ(cfs_errc_success,
              cfs_path_init_str(&cp, CFS_STR("cfc_test_prefs_tamper.json")));
    memset(&cec, 0, sizeof(cec));
    if (cfs_permissions(&cp, cfs_perms_none, cfs_perm_options_replace, &cec) ==
        cfs_errc_success) {
      FILE *probe_fp;
      probe_fp = fopen(tamper_path, "rb");
      if (probe_fp != NULL) {
        /* Elevated privileges (e.g. Cygwin Administrator with SeBackupPrivilege
         * or POSIX root) bypass 0000 DACL/mode read restrictions. */
        ASSERT_EQ(0, fclose(probe_fp));
      } else {
        cfg.file_path = tamper_path;
        ASSERT_EQ(CFC_ERR_IO, cfc_preferences_open(&cfg, &prefs));
      }
      ASSERT_EQ(cfs_errc_success,
                cfs_permissions(
                    &cp,
                    (cfs_perms)(cfs_perms_owner_read | cfs_perms_owner_write),
                    cfs_perm_options_replace, &cec));
    }
    cfs_path_destroy(&cp);
  }
#endif

  /* Rename onto an existing directory during CFS_JSON flush -> CFC_ERR_IO */
  {
    const char *dir_conflict = "cfc_test_prefs_dir_conflict";
    const char *dir_conflict_tmp = "cfc_test_prefs_dir_conflict.tmp";
    cfs_path dp;
    cfs_error_code cec;
    ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(dir_conflict));
    cfs_path_init(&dp);
    ASSERT_EQ(cfs_errc_success,
              cfs_path_init_str(&dp, CFS_STR("cfc_test_prefs_dir_conflict")));
    memset(&cec, 0, sizeof(cec));
    cfg.file_path = dir_conflict;
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "k", 1));
    ASSERT_EQ(cfs_errc_success, cfs_create_directory(&dp, &cec));
    ASSERT_EQ(CFC_ERR_IO, cfc_preferences_flush(prefs));
    ASSERT_EQ(CFC_ERR_IO, cfc_preferences_close(&prefs));
    /* Failed flush automatically unlinked the orphaned .tmp file! */
    {
      FILE *tmp_chk;
      tmp_chk = NULL;
#if defined(_MSC_VER)
      if (fopen_s(&tmp_chk, dir_conflict_tmp, "rb") != 0) {
        tmp_chk = NULL;
      }
#else
      tmp_chk = fopen(dir_conflict_tmp, "rb");
#endif
      ASSERT(tmp_chk == NULL);
    }
    ASSERT_EQ(cfs_errc_success, cfs_remove(&dp, &cec));
    cfs_path_destroy(&dp);
  }

  /* Custom allocator free_fn failure on cfc_pref_cfs_path_destroy during open
   */
  ASSERT_EQ(CFC_OK, write_raw_file(tamper_path, "{\"entries\":{}}"));
  memset(&fctx, 0, sizeof(fctx));
  fctx.free_err = CFC_ERR_IO;
  bad_alloc.ctx = &fctx;
  bad_alloc.malloc_fn = pref_fault_malloc_cb;
  bad_alloc.realloc_fn = pref_fault_realloc_cb;
  bad_alloc.free_fn = pref_fault_free_cb;
  cfg.file_path = tamper_path;
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_open(&cfg, &prefs));
  cfg.allocator = NULL;
  fctx.free_err = CFC_OK;

  /* MEMORY open with empty "" vs non-empty file_path + mismatched observer
   * types & NULL default STRING observer */
  {
#ifndef CFC_NO_SIGNALS
    static const unsigned char mb[1] = {0x42u};
    cfc_signal_t *msig;
    cfc_signal_payload_u mdef;
#endif
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend = CFC_PREFS_BACKEND_MEMORY;
    cfg.file_path = "";
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
    cfg.file_path = "mem_tag";
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
#ifndef CFC_NO_SIGNALS
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "mm1", mb, 1u));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "mm2", mb, 1u));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "mm3", mb, 1u));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "mm4", mb, 1u));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "mm5", mb, 1u));
    memset(&mdef, 0, sizeof(mdef));
    mdef.str_val = NULL;
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "mm1", mdef, CFC_SIGNAL_TYPE_STRING, &msig));
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "mm2", mdef, CFC_SIGNAL_TYPE_INT32, &msig));
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "mm3", mdef, CFC_SIGNAL_TYPE_INT64, &msig));
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "mm4", mdef, CFC_SIGNAL_TYPE_FLOAT64, &msig));
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(prefs, "mm5", mdef,
                                                  CFC_SIGNAL_TYPE_BOOL, &msig));
#endif
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  }

  /* Unwritable path on CFS_JSON flush -> CFC_ERR_IO */
  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  cfg.file_path = "/nonexistent_cfc_dir_99999/sub/prefs.json";
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "k", 1));
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_flush(prefs));
  /* Close flushes dirty state and percolates CFC_ERR_IO while freeing memory */
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_close(&prefs));

  /* 4. WASM vtable error paths & empty payload */
  memset(&wstore, 0, sizeof(wstore));
  memset(&wvt, 0, sizeof(wvt));
  wvt.ctx = &wstore;
  wvt.get_item_fn = mock_wasm_get_cb;
  wvt.set_item_fn = mock_wasm_set_cb;
  wvt.remove_item_fn = mock_wasm_remove_cb;
  wvt.free_str_fn = mock_wasm_free_str_cb;

  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_WASM_STORAGE;
  cfg.file_path = "custom_ns";
  cfg.wasm_vtable = &wvt;
  cfg.auto_flush = CFC_TRUE;

  wstore.get_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_open(&cfg, &prefs));
  wstore.get_err = CFC_OK;

  /* Empty string stored in WASM item -> treated as empty store */
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(wstore.key, sizeof(wstore.key), "custom_ns"));
  wstore.has_item = CFC_TRUE;
  wstore.data = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  wstore.set_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_set_int32(prefs, "x", 1));
  ASSERT_EQ(CFC_OK,
            cfc_preferences_flush(prefs) == CFC_ERR_IO ? CFC_OK : CFC_ERR_IO);
  wstore.set_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
  wstore.rem_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_flush(prefs));
  wstore.rem_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

  /* Non-NULL empty "" string in WASM item, "" file_path, NULL remove_item_fn,
   * and serialize OOM during flush_wasm */
  ASSERT_EQ(CFC_OK,
            cfc_strcpy_s(wstore.key, sizeof(wstore.key), "_cfc_preferences"));
  ASSERT_EQ(CFC_OK, cfc_strdup(NULL, "", &wstore.data));
  wstore.has_item = CFC_TRUE;
  cfg.file_path = "";
  wvt.remove_item_fn = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));
#ifdef CFC_TESTING
  ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "z", 9));
  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(
                               cdd_pref_hook_malloc, cdd_pref_hook_free));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_preferences_flush(prefs));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(NULL, NULL));
#endif
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  {
    void *wraw0;
    wraw0 = (void *)wstore.data;
    wstore.data = NULL;
    ASSERT_EQ(CFC_OK, cfc_free(&wraw0));
  }
  cfg.file_path = "custom_ns";
  wvt.remove_item_fn = mock_wasm_remove_cb;
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(wstore.key, sizeof(wstore.key), "custom_ns"));

  /* free_str_fn error percolates on open */
  ASSERT_EQ(CFC_OK, cfc_strdup(NULL, "{\"entries\":{}}", &wstore.data));
  wstore.has_item = CFC_TRUE;
  wstore.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_open(&cfg, &prefs));
  wstore.free_err = CFC_OK;
  {
    void *wraw;
    wraw = (void *)wstore.data;
    ASSERT_EQ(CFC_OK, cfc_free(&wraw));
  }

  /* 5. Custom failing allocator free_fn error paths on entry replace/remove */
  memset(&fctx, 0, sizeof(fctx));
  bad_alloc.ctx = &fctx;
  bad_alloc.malloc_fn = pref_fault_malloc_cb;
  bad_alloc.realloc_fn = pref_fault_realloc_cb;
  bad_alloc.free_fn = pref_fault_free_cb;
  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_MEMORY;
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "a", "1"));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "b", scrub_buf, 4u));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "c", "3"));
  {
#ifndef CFC_NO_SIGNALS
    cfc_signal_t *obs_a;
    cfc_signal_payload_u def_a;
    const char *obs_str;

    memset(&def_a, 0, sizeof(def_a));
    def_a.str_val = (char *)(size_t)("def");
    obs_a = NULL;
    ASSERT_EQ(CFC_OK, cfc_preferences_observe_key(
                          prefs, "a", def_a, CFC_SIGNAL_TYPE_STRING, &obs_a));
#endif
    fctx.free_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_preferences_set_string(prefs, "a", "2"));
#ifndef CFC_NO_SIGNALS
    obs_str = NULL;
    ASSERT_EQ(CFC_OK, cfc_signal_string_get(obs_a, &obs_str));
    ASSERT_STR_EQ("2", obs_str);
#endif
    ASSERT_EQ(CFC_ERR_IO, cfc_preferences_set_int32(prefs, "b", 7));
    ASSERT_EQ(CFC_ERR_IO,
              cfc_preferences_set_binary(prefs, "c", scrub_buf, 2u));
    fctx.free_err = CFC_OK;
  }
  /* Verify swap-before-free kept entry "a" valid ("2") despite free_fn error */
  out_s = NULL;
  ASSERT_EQ(CFC_OK, cfc_preferences_get_string(prefs, "a", &out_s));
  ASSERT_STR_EQ("2", out_s);
  {
    void *araw;
    araw = (void *)out_s;
    ASSERT_EQ(CFC_OK, bad_alloc.free_fn(bad_alloc.ctx, araw));
  }
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "d", "4"));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_string(prefs, "e", "5"));
  fctx.free_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_remove_key(prefs, "d"));
  ASSERT_EQ(CFC_ERR_IO, cfc_preferences_clear_all(prefs));
  fctx.free_err = CFC_OK;
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

#ifndef CFC_NO_ROOM
  /* 6. Owned `:memory:` ROOM_SQLITE set_secret, unopenable DB path, unlinked
   * DB path owner-only perms failure, and corrupted SQLite rows */
  {
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
    cfg.file_path = "/nonexistent_cfc_dir_99999/bad.db";
    ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));

    cfg.file_path = ":memory:";
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_secret(prefs, "mem_sec", "v"));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));

#if !defined(_WIN32) && !defined(__CYGWIN__)
    {
      const char *unlinked_db = "cfc_test_prefs_unlinked.db";
      ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(unlinked_db));
      cfg.file_path = unlinked_db;
      cfg.auto_flush = CFC_FALSE;
      ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
      ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(unlinked_db));
      ASSERT_EQ(CFC_ERR_IO, cfc_preferences_set_secret(prefs, "sec", "v"));
      {
        cfc_error_e close_rc;
        close_rc = cfc_preferences_close(&prefs);
        ASSERT(close_rc == CFC_OK || close_rc == CFC_ERR_DB);
      }
      ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(unlinked_db));
    }
#endif
  }
  {
    cfc_room_db_t *rdb;
    static const char *const bad_sqls[] = {
        "INSERT INTO _cfc_preferences VALUES ('', 1, 'x', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 0, '1', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 99, '1', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 1, NULL, NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 2, '', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 2, '-', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 2, '12x', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 2, '12!', NULL)",
        ("INSERT INTO _cfc_preferences VALUES ('k', 3, "
         "'999999999999999999999', NULL)"),
        "INSERT INTO _cfc_preferences VALUES ('k', 4, 'not_dbl', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 4, '1.5bad', NULL)",
        "INSERT INTO _cfc_preferences VALUES ('k', 4, '1e9999', NULL)"};
    size_t si;

    for (si = 0u; si < sizeof(bad_sqls) / sizeof(bad_sqls[0]); ++si) {
      rdb = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &rdb));
      ASSERT_EQ(CFC_OK, cfc_room_db_execute(
                            rdb, "CREATE TABLE _cfc_preferences(pref_key TEXT "
                                 "PRIMARY KEY, pref_type INTEGER NOT NULL, "
                                 "pref_val TEXT, pref_blob BLOB)"));
      ASSERT_EQ(CFC_OK, cfc_room_db_execute(rdb, bad_sqls[si]));
      memset(&cfg, 0, sizeof(cfg));
      cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
      cfg.room_db = rdb;
      ASSERT_EQ(CFC_ERR_PARSE, cfc_preferences_open(&cfg, &prefs));
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&rdb));
    }
  }
#endif

  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(tamper_path));
  PASS();
}

#ifndef CFC_NO_ROOM
/* ========================================================================== */
/* Suite 3: Mock `c_orm_driver_vtable_t` Fault Injection on `ROOM_SQLITE`     */
/* ========================================================================== */

typedef struct mock_pref_sql_ctx {
  int fail_step_countdown;
  int fail_bind_col;
  cfc_bool_e fail_prepare;
  cfc_bool_e fail_insert_finalize;
  cfc_bool_e in_insert_stmt;
  cfc_bool_e fail_get_key;
  cfc_bool_e null_get_key;
  cfc_bool_e fail_get_type;
  cfc_bool_e fail_get_val;
  cfc_bool_e fail_get_blob;
} mock_pref_sql_ctx_t;

typedef struct mock_pref_db {
  c_orm_db_t base;
  c_orm_driver_vtable_t vt;
  mock_pref_sql_ctx_t ctx;
} mock_pref_db_t;

static c_orm_error_t mp_connect(const char *u, c_orm_db_t **o) {
  return (c_orm_error_t)((int)C_ORM_OK + (((u == NULL) + (o == NULL)) * 0));
}
static c_orm_error_t mp_disconnect(c_orm_db_t *d) {
  return (c_orm_error_t)((int)C_ORM_OK + ((d == NULL) * 0));
}
static c_orm_error_t mp_prepare(c_orm_db_t *d, const char *sql,
                                c_orm_query_t **out_q) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)d;
  m->ctx.in_insert_stmt = (strstr(sql, "INSERT INTO _cfc_preferences") != NULL)
                              ? CFC_TRUE
                              : CFC_FALSE;
  if (m->ctx.fail_prepare == CFC_TRUE &&
      (strstr(sql, "SELECT pref_key") != NULL ||
       m->ctx.in_insert_stmt == CFC_TRUE)) {
    return C_ORM_ERROR_SQL;
  }
  *out_q = (c_orm_query_t *)d;
  return C_ORM_OK;
}
static c_orm_error_t mp_bind_i32(c_orm_query_t *q, int idx, int32_t v) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  return (m->ctx.fail_bind_col == (idx + ((v == 0) * 0))) ? C_ORM_ERROR_BIND
                                                          : C_ORM_OK;
}
static c_orm_error_t mp_bind_str(c_orm_query_t *q, int idx, const char *v) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  return (m->ctx.fail_bind_col == (idx + ((v == NULL) * 0))) ? C_ORM_ERROR_BIND
                                                             : C_ORM_OK;
}
static c_orm_error_t mp_bind_blob(c_orm_query_t *q, int idx, const void *v,
                                  size_t sz) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  return (m->ctx.fail_bind_col == (idx + (((v == NULL) + (sz == 0u)) * 0)))
             ? C_ORM_ERROR_BIND
             : C_ORM_OK;
}
static c_orm_error_t mp_bind_null(c_orm_query_t *q, int idx) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  return (m->ctx.fail_bind_col == idx) ? C_ORM_ERROR_BIND : C_ORM_OK;
}
static c_orm_error_t mp_step(c_orm_query_t *q, int *out_has_row) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  if (m->ctx.fail_step_countdown >= 0) {
    if (m->ctx.fail_step_countdown == 0) {
      return C_ORM_ERROR_STEP;
    }
    m->ctx.fail_step_countdown -= 1;
  }
  if (m->ctx.fail_get_key == CFC_TRUE || m->ctx.null_get_key == CFC_TRUE ||
      m->ctx.fail_get_type == CFC_TRUE || m->ctx.fail_get_val == CFC_TRUE ||
      m->ctx.fail_get_blob == CFC_TRUE) {
    *out_has_row = 1;
    return C_ORM_OK;
  }
  *out_has_row = 0;
  return C_ORM_OK;
}
static c_orm_error_t mp_get_i32(c_orm_query_t *q, int idx, int32_t *out_v) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  if (m->ctx.fail_get_type == CFC_TRUE) {
    return C_ORM_ERROR_SQL;
  }
  *out_v = ((m->ctx.fail_get_val == CFC_TRUE) ? 1 : 6) + ((idx == 0) * 0);
  return C_ORM_OK;
}
static c_orm_error_t mp_get_str(c_orm_query_t *q, int idx, const char **out_v) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  if (idx == 0) {
    if (m->ctx.fail_get_key == CFC_TRUE) {
      return C_ORM_ERROR_SQL;
    }
    *out_v = (m->ctx.null_get_key == CFC_TRUE) ? NULL : "k";
    return C_ORM_OK;
  }
  if (m->ctx.fail_get_val == CFC_TRUE) {
    return C_ORM_ERROR_SQL;
  }
  *out_v = "v";
  return C_ORM_OK;
}
static c_orm_error_t mp_get_blob(c_orm_query_t *q, int idx, const void **out_v,
                                 size_t *out_sz) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  if (m->ctx.fail_get_blob == CFC_TRUE) {
    return C_ORM_ERROR_SQL;
  }
  *out_v = "";
  *out_sz = (size_t)((idx == 0) * 0);
  return C_ORM_OK;
}
static c_orm_error_t mp_finalize(c_orm_query_t *q) {
  mock_pref_db_t *m;
  m = (mock_pref_db_t *)q;
  if (m->ctx.fail_insert_finalize == CFC_TRUE &&
      m->ctx.in_insert_stmt == CFC_TRUE) {
    return C_ORM_ERROR_SQL;
  }
  return C_ORM_OK;
}

TEST test_preferences_room_driver_faults(void) {
  static const unsigned char bbyte[1] = {0x99u};
  mock_pref_db_t mdb;
  cfc_room_db_t *rdb;
  cfc_preferences_config_t cfg;
  cfc_preferences_t *prefs;

  memset(&mdb, 0, sizeof(mdb));
  mdb.base.vtable = &mdb.vt;
  mdb.vt.connect = mp_connect;
  mdb.vt.disconnect = mp_disconnect;
  mdb.vt.prepare = mp_prepare;
  mdb.vt.bind_int32 = mp_bind_i32;
  mdb.vt.bind_string = mp_bind_str;
  mdb.vt.bind_blob = mp_bind_blob;
  mdb.vt.bind_null = mp_bind_null;
  mdb.vt.step = mp_step;
  mdb.vt.get_int32 = mp_get_i32;
  mdb.vt.get_string = mp_get_str;
  mdb.vt.get_blob = mp_get_blob;
  mdb.vt.finalize = mp_finalize;
  mdb.ctx.fail_step_countdown = -1;

  rdb = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm((c_orm_db_t *)&mdb, NULL, &rdb));

  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
  cfg.room_db = rdb;

  /* CREATE TABLE failure (step 0) */
  mdb.ctx.fail_step_countdown = 0;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_step_countdown = -1;

  /* SELECT prepare failure */
  mdb.ctx.fail_prepare = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_prepare = CFC_FALSE;

  /* SELECT step failure */
  mdb.ctx.fail_step_countdown = 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_step_countdown = -1;

  /* get_string(key), NULL key, get_int32(type), get_string(val), get_blob */
  mdb.ctx.fail_get_key = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_get_key = CFC_FALSE;

  mdb.ctx.null_get_key = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_PARSE, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.null_get_key = CFC_FALSE;

  mdb.ctx.fail_get_type = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_PARSE, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_get_type = CFC_FALSE;

  mdb.ctx.fail_get_val = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_PARSE, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_get_val = CFC_FALSE;

  mdb.ctx.fail_get_blob = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_open(&cfg, &prefs));
  mdb.ctx.fail_get_blob = CFC_FALSE;

  /* Open cleanly, test scalar + binary bind/step/finalize driver failures */
  ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_int32(prefs, "x", 1));

  /* BEGIN failure (step 0) & DELETE failure (step 1) & INSERT step (step 2) */
  mdb.ctx.fail_step_countdown = 0;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_step_countdown = 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_step_countdown = 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_step_countdown = -1;

  /* INSERT prepare failure */
  mdb.ctx.fail_prepare = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_prepare = CFC_FALSE;

  /* Scalar INSERT bind failures on cols 1, 2, 3, 4 */
  mdb.ctx.fail_bind_col = 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 3;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 4;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 0;

  /* Binary INSERT bind failures on cols 3 (bind_null) and 4 (bind_blob) */
  ASSERT_EQ(CFC_OK, cfc_preferences_clear_all(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(prefs, "b", bbyte, 1u));
  mdb.ctx.fail_bind_col = 3;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 4;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_bind_col = 0;

  /* INSERT finalize failure */
  mdb.ctx.fail_insert_finalize = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_preferences_flush(prefs));
  mdb.ctx.fail_insert_finalize = CFC_FALSE;

  ASSERT_EQ(CFC_OK, cfc_preferences_flush(prefs));
  ASSERT_EQ(CFC_OK, cfc_preferences_close(&prefs));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&rdb));
  PASS();
}
#endif

#ifdef CFC_TESTING
/* ========================================================================== */
/* Suite 4: Deterministic OOM Sweeps Across `CFS_JSON` & `ROOM_SQLITE`        */
/* ========================================================================== */

static CFC_NO_DISCARD cfc_error_e
test_prefs_close_destroy(cfc_preferences_t **p_ptr, cfc_error_e prev_err) {
  cfc_error_e cr;
  cr = cfc_preferences_close(p_ptr);
  return (prev_err != CFC_OK) ? prev_err : cr;
}

static CFC_NO_DISCARD cfc_error_e
run_prefs_oom_workload(const char *json_path) {
  static const unsigned char bdata[3] = {1u, 2u, 3u};
  cfc_preferences_config_t cfg;
  cfc_preferences_t *p;
#ifndef CFC_NO_SIGNALS
  cfc_signal_t *sig;
  cfc_signal_payload_u def;
#endif
  char *s;
  void *b;
  size_t blen;
  void *raw;
  int k;
  char knm[16];
  cfc_error_e rc;

  memset(&cfg, 0, sizeof(cfg));
  cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
  cfg.file_path = json_path;
  cfg.auto_flush = CFC_FALSE;

  p = NULL;
  rc = cfc_preferences_open(&cfg, &p);
  if (rc != CFC_OK) {
    return rc;
  }

  for (k = 0; k < 9; ++k) {
    rc = cfc_sprintf_s(knm, sizeof(knm), "k%d", k);
    if (rc != CFC_OK) {
      goto cleanup;
    }
    rc = cfc_preferences_set_string(p, knm, "val");
    if (rc != CFC_OK) {
      goto cleanup;
    }
#ifndef CFC_NO_SIGNALS
    if (k < 5) {
      memset(&def, 0, sizeof(def));
      def.str_val = (char *)(size_t)("def");
      sig = NULL;
      rc = cfc_preferences_observe_key(p, knm, def, CFC_SIGNAL_TYPE_STRING,
                                       &sig);
      if (rc != CFC_OK) {
        goto cleanup;
      }
    }
#endif
  }

#ifndef CFC_NO_SIGNALS
  memset(&def, 0, sizeof(def));
  def.i32_val = 0;
  sig = NULL;
  rc = cfc_preferences_observe_key(p, "i32", def, CFC_SIGNAL_TYPE_INT32, &sig);
  if (rc != CFC_OK) {
    goto cleanup;
  }
#endif
  rc = cfc_preferences_set_binary(p, "bin", bdata, sizeof(bdata));
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_binary(p, "k2", bdata, sizeof(bdata));
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_int32(p, "i32", 7);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_int64(p, "i64", (int64_t)-9);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_float64(p, "f64", 2.5);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_bool(p, "bl", CFC_TRUE);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_secret(p, "sec", "my_tok");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_set_string(p, "k0", "updated");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_preferences_remove_key(p, "k1");
  if (rc != CFC_OK) {
    goto cleanup;
  }

  s = NULL;
  rc = cfc_preferences_get_string(p, "k0", &s);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  raw = (void *)s;
  rc = cfc_free(&raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  s = NULL;
  rc = cfc_preferences_get_secret(p, "sec", &s);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  raw = (void *)s;
  rc = cfc_free(&raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  b = NULL;
  blen = 0u;
  rc = cfc_preferences_get_binary(p, "bin", &b, &blen);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_free(&b);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_preferences_flush(p);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_preferences_clear_all(p);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  return test_prefs_close_destroy(&p, rc);
}

TEST test_preferences_oom_sweeps(void) {
  const char *oom_json_path = "cfc_test_prefs_oom.json";
  const char *oom_tmp_path = "cfc_test_prefs_oom.json.tmp";
  int step;
  cfc_error_e rc;

  /* Seed an initial valid JSON file on disk so open hydration OOM branches run
   * too! */
  {
    cfc_preferences_config_t cfg;
    cfc_preferences_t *seed;
    static const unsigned char bd[2] = {0xAAu, 0xBBu};
    ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(oom_json_path));
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
    cfg.file_path = oom_json_path;
    cfg.auto_flush = CFC_FALSE;
    seed = NULL;
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &seed));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_string(seed, "s", "init"));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(seed, "b", bd, sizeof(bd)));
    ASSERT_EQ(CFC_OK, cfc_preferences_flush(seed));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&seed));
  }

  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(
                               cdd_pref_hook_malloc, cdd_pref_hook_free));

  for (step = 0; step < 600; ++step) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
    rc = run_prefs_oom_workload(oom_json_path);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(NULL, NULL));
  ASSERT(step > 20 && step < 600);

#ifndef CFC_NO_ROOM
  /* Also sweep OOM over ROOM_SQLITE open & hydration! */
  {
    cfc_room_db_t *rdb;
    cfc_preferences_config_t cfg;
    cfc_preferences_t *p;
    static const unsigned char bd[2] = {0x11u, 0x22u};

    rdb = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &rdb));
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend = CFC_PREFS_BACKEND_ROOM_SQLITE;
    cfg.room_db = rdb;
    cfg.auto_flush = CFC_TRUE;
    p = NULL;
    ASSERT_EQ(CFC_OK, cfc_preferences_open(&cfg, &p));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_string(p, "s", "hello"));
    ASSERT_EQ(CFC_OK, cfc_preferences_set_binary(p, "b", bd, sizeof(bd)));
    ASSERT_EQ(CFC_OK, cfc_preferences_close(&p));

    for (step = 0; step < 30; ++step) {
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc = cfc_preferences_open(&cfg, &p);
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        ASSERT_EQ(CFC_OK, cfc_preferences_close(&p));
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }
    ASSERT(step > 2 && step < 30);
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&rdb));
  }
#endif

  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(oom_json_path));
  ASSERT_EQ(CFC_OK, cleanup_tmp_file_destroy(oom_tmp_path));
  PASS();
}
#endif /* CFC_TESTING */

SUITE(preferences_suite) {
  RUN_TEST(test_preferences_backends_persistence_and_reactive_signals);
  RUN_TEST(test_preferences_crypto_tamper_corrupt_io_and_guards);
#ifndef CFC_NO_ROOM
  RUN_TEST(test_preferences_room_driver_faults);
#endif
#ifdef CFC_TESTING
  RUN_TEST(test_preferences_oom_sweeps);
#endif
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv) {
#if defined(_MSC_VER) && defined(_DEBUG)
  int crt_prev;
  _HFILE crt_file;
  crt_prev = _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
  crt_file = _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
  crt_prev += _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  crt_file = _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  crt_prev += _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  crt_file = _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  if (crt_prev < -100 && crt_file == (_HFILE)0) {
    return 1;
  }
#endif
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(preferences_suite);
  GREATEST_MAIN_END();
}
