/**
 * @file test_preferences_faults.c
 * @brief Mock `c_orm_driver_vtable_t` SQL fault-injection and deterministic OOM
 * sweeps for `cfc/preferences.h`.
 */

/* clang-format off */
#include <string.h>
#include "c_cdd/json_dom.h"
#include "test_preferences_common.h"
/* clang-format on */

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

/** @brief Tracked greatest.h OOM sweep target over run_prefs_oom_workload. */
static NO_DISCARD greatest_err_t sweep_prefs_greatest_oom_target(void *udata) {
  const char *jpath = udata != NULL ? (const char *)udata : "PRF_OOM1.JSN";
  cfc_error_e rc = run_prefs_oom_workload(jpath);
  cfc_error_e sr = cfc_signal_graph_shutdown_default();
  if (rc == CFC_OK && sr != CFC_OK) {
    rc = sr;
  }
  return cfc_greatest_oom_rc(rc);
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

  /* Leak-verified greatest.h tracked OOM sweep over Preferences + cdd-c JSON */
  {
    static char fat_json_path[] = "PRF_OOM1.JSN";
    static const char fat_tmp_path[] = "PRF_OOM1.JSN.tmp";
    cfc_preferences_config_t scfg;
    cfc_preferences_t *seed_p = NULL;
    static const unsigned char sblob[2] = {0xCCu, 0xDDu};

    ASSERT_ENUM_EQ(CFC_OK, cleanup_tmp_file_destroy(fat_json_path),
                   cfc_greatest_error_str);
    memset(&scfg, 0, sizeof(scfg));
    scfg.backend = CFC_PREFS_BACKEND_CFS_JSON;
    scfg.file_path = fat_json_path;
    scfg.auto_flush = CFC_FALSE;
    ASSERT_ENUM_EQ(CFC_OK, cfc_preferences_open(&scfg, &seed_p),
                   cfc_greatest_error_str);
    ASSERT_ENUM_EQ(CFC_OK, cfc_preferences_set_string(seed_p, "s", "init"),
                   cfc_greatest_error_str);
    ASSERT_ENUM_EQ(
        CFC_OK, cfc_preferences_set_binary(seed_p, "b", sblob, sizeof(sblob)),
        cfc_greatest_error_str);
    ASSERT_ENUM_EQ(CFC_OK, cfc_preferences_flush(seed_p),
                   cfc_greatest_error_str);
    ASSERT_ENUM_EQ(CFC_OK, cfc_preferences_close(&seed_p),
                   cfc_greatest_error_str);

    ASSERT_ENUM_EQ(CFC_OK, cfc_signal_graph_shutdown_default(),
                   cfc_greatest_error_str);
    OOM_RESET();
    TRY(cfc_greatest_oom_install_default());
    DEFER(cfc_greatest_oom_uninstall_defer_cb, NULL);
    TRY(cfc_greatest_cdd_oom_install());
    DEFER(cfc_greatest_cdd_oom_uninstall_defer_cb, NULL);

    ASSERT_OOM_SWEEP(sweep_prefs_greatest_oom_target, fat_json_path, 1);
    ASSERT_NO_LEAKS();
    TRY(cfc_greatest_cdd_oom_uninstall());
    TRY(cfc_greatest_oom_uninstall_default());
    ASSERT_ENUM_EQ(CFC_OK, cleanup_tmp_file_destroy(fat_json_path),
                   cfc_greatest_error_str);
    ASSERT_ENUM_EQ(CFC_OK, cleanup_tmp_file_destroy(fat_tmp_path),
                   cfc_greatest_error_str);
  }
  PASS();
}
#endif /* CFC_TESTING */

SUITE(preferences_faults_suite) {
#ifndef CFC_NO_ROOM
  RUN_TEST(test_preferences_room_driver_faults);
#endif
#ifdef CFC_TESTING
  RUN_TEST(test_preferences_oom_sweeps);
#endif
}
