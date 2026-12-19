/**
 * @file test_room_core_faults.c
 * @brief Mock `c_orm_driver_vtable_t` faults, mutex faults, deterministic OOM
 * sweeps, exhaustive branch sweeps, and async UI post-commit tests for Phase 5
 * (`cfc/room.h`).
 */

/* clang-format off */
#include "test_room_core_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty fault suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(room_core_faults_suite) {}
#else

/* ========================================================================== */
/* Suite 4: Mock c_orm_driver_vtable_t, Mutex Faults & OOM Countdown Sweep    */
/* ========================================================================== */

/**
 * @brief Programmable mock c-orm driver context for driver fault injection.
 */
typedef struct mock_orm_ctx {
  /** @brief 1-based prepare call to fail (0 = never). */
  int fail_prepare_at;
  /** @brief Custom error code returned when prepare fails (0 =
   * C_ORM_ERROR_SQL). */
  c_orm_error_t prepare_err;
  /** @brief Prepare call counter. */
  int prepare_calls;
  /** @brief Fail bind_string when non-zero. */
  int fail_bind_str;
  /** @brief 1-based step call to fail (0 = never). */
  int fail_step_at;
  /** @brief Step call counter. */
  int step_calls;
  /** @brief Return has_row from step. */
  int step_has_row;
  /** @brief If > 0, return has_row=1 this many times then decrement to 0. */
  int step_rows_countdown;
  /** @brief Reset value assigned to step_rows_countdown on each prepare. */
  int step_rows_per_prepare;
  /** @brief Optional override returned for column 1 in get_string. */
  const char *custom_col_name;
  /** @brief Optional override returned for column 0 in get_string. */
  const char *custom_col_type;
  /** @brief Fail get_int32 when non-zero. */
  int fail_get_i32;
  /** @brief Value returned by get_int32. */
  int32_t i32_val;
  /** @brief Fail get_int64 when non-zero. */
  int fail_get_i64;
  /** @brief Value returned by get_int64. */
  int64_t i64_val;
  /** @brief 1-based get_string call to fail (0 = never). */
  int fail_get_str_at;
  /** @brief get_string call counter. */
  int get_str_calls;
  /** @brief 1-based finalize call to fail (0 = never). */
  int fail_finalize_at;
  /** @brief Finalize call counter. */
  int finalize_calls;
  /** @brief Fail disconnect when non-zero. */
  int fail_disconnect;
} mock_orm_ctx_t;

static mock_orm_ctx_t g_mock_orm;
static int g_dummy_stmt;

/**
 * @brief Mock disconnect callback.
 * @param db Mock c_orm_db_t.
 * @return C_ORM_OK or C_ORM_ERROR_IO.
 */
static c_orm_error_t mock_orm_disconnect(c_orm_db_t *db) {
  return (db != NULL && g_mock_orm.fail_disconnect != 0) ? C_ORM_ERROR_IO
                                                         : C_ORM_OK;
}

/**
 * @brief Mock prepare callback.
 * @param db Mock c_orm_db_t.
 * @param sql SQL string.
 * @param out_query Output statement handle.
 * @return C_ORM_OK or C_ORM_ERROR_SQL.
 */
static c_orm_error_t mock_orm_prepare(c_orm_db_t *db, const char *sql,
                                      c_orm_query_t **out_query) {
  g_mock_orm.prepare_calls += 1;
  if (db == NULL || sql == NULL ||
      (g_mock_orm.fail_prepare_at > 0 &&
       g_mock_orm.prepare_calls == g_mock_orm.fail_prepare_at)) {
    return (g_mock_orm.prepare_err != C_ORM_OK) ? g_mock_orm.prepare_err
                                                : C_ORM_ERROR_SQL;
  }
  if (g_mock_orm.step_rows_per_prepare > 0) {
    g_mock_orm.step_rows_countdown = g_mock_orm.step_rows_per_prepare;
  }
  *out_query = (c_orm_query_t *)(void *)&g_dummy_stmt;
  return C_ORM_OK;
}

/**
 * @brief Mock bind_string callback.
 * @param q Statement handle.
 * @param idx Parameter index.
 * @param val String value.
 * @return C_ORM_OK or C_ORM_ERROR_BIND.
 */
static c_orm_error_t mock_orm_bind_string(c_orm_query_t *q, int idx,
                                          const char *val) {
  if (q == NULL || idx <= 0 || val == NULL || g_mock_orm.fail_bind_str != 0) {
    return C_ORM_ERROR_BIND;
  }
  return C_ORM_OK;
}

/**
 * @brief Mock step callback.
 * @param q Statement handle.
 * @param out_has_row Output row flag.
 * @return C_ORM_OK or C_ORM_ERROR_STEP.
 */
static c_orm_error_t mock_orm_step(c_orm_query_t *q, int *out_has_row) {
  g_mock_orm.step_calls += 1;
  if (q == NULL || (g_mock_orm.fail_step_at > 0 &&
                    g_mock_orm.step_calls == g_mock_orm.fail_step_at)) {
    return C_ORM_ERROR_STEP;
  }
  if (g_mock_orm.step_rows_countdown > 0) {
    g_mock_orm.step_rows_countdown -= 1;
    *out_has_row = 1;
    return C_ORM_OK;
  }
  *out_has_row = g_mock_orm.step_has_row;
  return C_ORM_OK;
}

/**
 * @brief Mock get_int32 callback.
 * @param q Statement handle.
 * @param idx Column index.
 * @param out_val Output int32.
 * @return C_ORM_OK or C_ORM_ERROR_SQL.
 */
static c_orm_error_t mock_orm_get_int32(c_orm_query_t *q, int idx,
                                        int32_t *out_val) {
  if (q == NULL || idx < 0 || g_mock_orm.fail_get_i32 != 0) {
    return C_ORM_ERROR_SQL;
  }
  *out_val = g_mock_orm.i32_val;
  return C_ORM_OK;
}

/**
 * @brief Mock get_int64 callback.
 * @param q Statement handle.
 * @param idx Column index.
 * @param out_val Output int64.
 * @return C_ORM_OK or C_ORM_ERROR_SQL.
 */
static c_orm_error_t mock_orm_get_int64(c_orm_query_t *q, int idx,
                                        int64_t *out_val) {
  if (q == NULL || idx < 0 || g_mock_orm.fail_get_i64 != 0) {
    return C_ORM_ERROR_SQL;
  }
  *out_val = g_mock_orm.i64_val;
  return C_ORM_OK;
}

/**
 * @brief Mock get_string callback.
 * @param q Statement handle.
 * @param idx Column index.
 * @param out_val Output string.
 * @return C_ORM_OK or C_ORM_ERROR_SQL.
 */
static c_orm_error_t mock_orm_get_string(c_orm_query_t *q, int idx,
                                         const char **out_val) {
  g_mock_orm.get_str_calls += 1;
  if (q == NULL || (g_mock_orm.fail_get_str_at > 0 &&
                    g_mock_orm.get_str_calls == g_mock_orm.fail_get_str_at)) {
    return C_ORM_ERROR_SQL;
  }
  if (idx == 0) {
    *out_val = (g_mock_orm.custom_col_type != NULL) ? g_mock_orm.custom_col_type
                                                    : "table";
  } else if (idx == 1) {
    *out_val = (g_mock_orm.custom_col_name != NULL) ? g_mock_orm.custom_col_name
                                                    : "users";
  } else {
    *out_val = "CREATE TABLE users (id INT)";
  }
  return C_ORM_OK;
}

/**
 * @brief Mock finalize callback.
 * @param q Statement handle.
 * @return C_ORM_OK or C_ORM_ERROR_SQL.
 */
static c_orm_error_t mock_orm_finalize(c_orm_query_t *q) {
  g_mock_orm.finalize_calls += 1;
  if (q == NULL || (g_mock_orm.fail_finalize_at > 0 &&
                    g_mock_orm.finalize_calls == g_mock_orm.fail_finalize_at)) {
    return C_ORM_ERROR_SQL;
  }
  return C_ORM_OK;
}

/** @brief Tests mock c_orm_driver_vtable_t error branches on wrap_orm,
 * transactions, schema version, count, export/import, and disconnect. */
TEST test_room_mock_orm_driver_faults(void) {
  c_orm_driver_vtable_t vt;
  c_orm_db_t mock_db;
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  uint32_t ver;
  size_t cnt;
  const char *tmp_src = "cfc_mock_import_src.tmp";

  ASSERT_EQ(CFC_OK, room_write_temp_file(tmp_src, "dummy"));

  memset(&vt, 0, sizeof(vt));
  vt.disconnect = mock_orm_disconnect;
  vt.prepare = mock_orm_prepare;
  vt.bind_string = mock_orm_bind_string;
  vt.step = mock_orm_step;
  vt.get_int32 = mock_orm_get_int32;
  vt.get_int64 = mock_orm_get_int64;
  vt.get_string = mock_orm_get_string;
  vt.finalize = mock_orm_finalize;

  memset(&mock_db, 0, sizeof(mock_db));
  mock_db.vtable = &vt;

  /* 1. WAL & FK pragma failure on wrap_orm */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.fail_prepare_at = 1;
  memset(&cfg, 0, sizeof(cfg));
  cfg.enable_wal = CFC_TRUE;
  db = NULL;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.fail_prepare_at = 1;
  memset(&cfg, 0, sizeof(cfg));
  cfg.enable_foreign_keys = CFC_TRUE;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  /* 2. Wrap with NULL config & test get_schema_version / count / tx / export /
   * import driver faults */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(&mock_db, NULL, &db));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &dao));

  /* get_schema_version driver faults */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_prepare_at = 0;

  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 2;
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_step_at = 0;
  g_mock_orm.fail_finalize_at = 0;

  g_mock_orm.step_has_row = 1;
  g_mock_orm.fail_get_i32 = 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_finalize_at = 0;
  g_mock_orm.fail_get_i32 = 0;
  g_mock_orm.i32_val = -5;
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(0u, ver);
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_get_schema_version(db, &ver));
  g_mock_orm.fail_finalize_at = 0;
  g_mock_orm.step_has_row = 0;

  /* dao_count driver faults */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_prepare_at = 0;

  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 1;
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_step_at = 0;
  g_mock_orm.fail_finalize_at = 0;

  /* has_row == 0 on dao_count */
  g_mock_orm.step_has_row = 0;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dao, &cnt));
  ASSERT_EQ(0u, cnt);

  g_mock_orm.step_has_row = 1;
  g_mock_orm.fail_get_i64 = 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_finalize_at = 0;
  g_mock_orm.fail_get_i64 = 0;
  g_mock_orm.i64_val = (int64_t)-1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dao, &cnt));
  ASSERT_EQ(0u, cnt);
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_count(dao, &cnt));
  g_mock_orm.fail_finalize_at = 0;
  g_mock_orm.step_has_row = 0;

  /* Transaction & savepoint driver faults */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_begin_transaction(db));
  g_mock_orm.fail_prepare_at = 0;

  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  /* Savepoint create fail */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_begin_transaction(db));
  g_mock_orm.fail_prepare_at = 0;

  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  /* Savepoint release fail on commit */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_commit_transaction(db));
  /* Savepoint rollback fail */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_rollback_transaction(db));
  /* Savepoint release fail after rollback */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 2;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_rollback_transaction(db));
  g_mock_orm.fail_prepare_at = 0;
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));

  /* Outer commit & rollback fail */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_commit_transaction(db));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_rollback_transaction(db));
  g_mock_orm.fail_prepare_at = 0;
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));

  /* export_file bind_string / step / finalize driver faults */
  g_mock_orm.fail_bind_str = 1;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_db_export_file(db, "cfc_mock_export_out.tmp"));
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_db_export_file(db, "cfc_mock_export_out.tmp"));
  g_mock_orm.fail_finalize_at = 0;
  g_mock_orm.fail_bind_str = 0;

  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_export_file(db, "cfc_mock_export_out.tmp"));
  g_mock_orm.fail_step_at = 0;
  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_export_file(db, "cfc_mock_export_out.tmp"));
  g_mock_orm.fail_finalize_at = 0;

  /* import_file collect_schema_items driver faults */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_import_file(db, tmp_src));
  g_mock_orm.fail_prepare_at = 0;

  g_mock_orm.fail_step_at = g_mock_orm.step_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_import_file(db, tmp_src));
  g_mock_orm.fail_step_at = 0;

  g_mock_orm.fail_finalize_at = g_mock_orm.finalize_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_import_file(db, tmp_src));
  g_mock_orm.fail_finalize_at = 0;

  /* Attach fail & post-attach collect fail */
  g_mock_orm.fail_bind_str = 1;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_import_file(db, tmp_src));
  g_mock_orm.fail_bind_str = 0;

  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 3;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_import_file(db, tmp_src));
  g_mock_orm.fail_prepare_at = 0;

  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  /* Disconnect error percolates on close */
  g_mock_orm.fail_disconnect = 1;
  ASSERT_EQ(CFC_ERR_IO, cfc_room_db_close(&db));
  g_mock_orm.fail_disconnect = 0;

  /* Also test NULL disconnect function pointer in vtable */
  vt.disconnect = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(&mock_db, NULL, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(tmp_src));
  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy("cfc_mock_export_out.tmp"));
  PASS();
}

/** @brief Tests deterministic mutex fault injection and OOM countdown sweeps
 * across Room DB, InvalidationTracker, and DAO operations. */
TEST test_room_mutex_and_oom_faults(void) {
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_signal_t *sig;
  room_user_t u;
  const char *watch_u[1];
  uint64_t sub_id;
  const char *snap_path = "cfc_oom_snap.sqlite";
  int n;
  cfc_error_e rc;

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(snap_path));
  watch_u[0] = "users";

#if !defined(CFC_SINGLE_THREADED)
  /* Mutex init/lock/unlock/free fault injection in MULTI_THREADED mode */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;

  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0));
  db = NULL;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_users_ddl));

  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_rollback_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC,
            cfc_room_invalidation_register_table(db, "users", NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_invalidation_notify_tables(db, watch_u, 1u));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC,
            cfc_room_invalidation_subscribe(db, watch_u, 1u, room_test_obs_cb,
                                            NULL, &sub_id));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_invalidation_unsubscribe(db, 1u));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC,
            cfc_room_invalidation_get_table_signal(db, "users", &sig));
  /* dao_create registers meta (lock 1) then links DAO (lock 2) */
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 1));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_dao_create(db, &g_room_user_meta, &dao));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 1));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_dao_create(db, &g_room_user_meta, &dao));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &dao));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

  /* Post-commit mutex_unlock failure still flushes committed tx invalidation */
  {
    cfc_room_db_t *db_disp;
    cfc_room_config_t dcfg;
    room_ui_ctx_t uctx;
    room_obs_log_t olog;

    memset(&uctx, 0, sizeof(uctx));
    uctx.reset_mock_mutex = 1;
    memset(&dcfg, 0, sizeof(dcfg));
    dcfg.db_path = ":memory:";
    dcfg.sync_mode = CFC_SYNC_MULTI_THREADED;
    dcfg.ui_dispatcher.dispatch_fn = room_test_dispatch_fn;
    dcfg.ui_dispatcher.ui_ctx = &uctx;
    db_disp = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&dcfg, &db_disp));

    memset(&olog, 0, sizeof(olog));
    sub_id = 0u;
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db_disp, watch_u, 1u,
                                                      room_test_obs_cb, &olog,
                                                      &sub_id));
    ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db_disp));
    ASSERT_EQ(CFC_OK,
              cfc_room_invalidation_notify_tables(db_disp, watch_u, 1u));
    ASSERT_EQ(0, olog.calls);
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0));
    ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_commit_transaction(db_disp));
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
    ASSERT_EQ(1, olog.calls);
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_unsubscribe(db_disp, sub_id));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db_disp));
  }

  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_FREE, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_close(&db));
  ASSERT(db != NULL);
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  ASSERT(db == NULL);
#endif

  /* OOM countdown sweep across open -> dao_create -> observe -> tx -> import */
  /* First prepare a valid snapshot file for OOM import testing */
  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_users_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &dao));
  memset(&u, 0, sizeof(u));
  u.id = 1;
  u.name = (char *)"OomUser";
  u.age = 25;
  u.version = 1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_db_export_file(db, snap_path));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  for (n = 0; n < 45; ++n) {
    cfc_signal_graph_t *g;
    room_obs_log_t olog;

    g = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &g));
    memset(&olog, 0, sizeof(olog));
    memset(&cfg, 0, sizeof(cfg));
    cfg.db_path = ":memory:";
    cfg.signal_graph = g;

    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, n));
    db = NULL;
    dao = NULL;
    rc = cfc_room_db_open(&cfg, &db);
    if (rc == CFC_OK) {
      rc = cfc_room_db_execute(db, g_users_ddl);
    }
    if (rc == CFC_OK) {
      rc = cfc_room_invalidation_get_table_signal(db, "users", &sig);
    }
    if (rc == CFC_OK) {
      rc = cfc_room_invalidation_subscribe(db, watch_u, 1u, room_test_obs_cb,
                                           &olog, &sub_id);
    }
    if (rc == CFC_OK) {
      rc = cfc_room_dao_create(db, &g_room_user_meta, &dao);
    }
    if (rc == CFC_OK) {
      rc =
          cfc_room_dao_observe_by_id_int32(dao, 1, room_user_entity_dtor, &sig);
    }
    if (rc == CFC_OK) {
      rc = cfc_room_dao_observe_all(dao, room_user_array_dtor, &sig);
    }
    if (rc == CFC_OK) {
      rc = cfc_room_db_begin_transaction(db);
      if (rc == CFC_OK) {
        rc = cfc_room_dao_insert(dao, &u);
        if (rc == CFC_OK) {
          rc = cfc_room_db_commit_transaction(db);
        } else {
          cfc_error_e rb;
          rb = cfc_room_db_rollback_transaction(db);
          ASSERT_EQ(CFC_OK, rb);
        }
      }
    }
    if (rc == CFC_OK) {
      rc = cfc_room_db_import_file(db, snap_path);
    }
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    if (dao != NULL) {
      ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    }
    if (db != NULL) {
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
    ASSERT_EQ(CFC_OK, cfc_signal_graph_destroy(&g));
  }

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(snap_path));
  PASS();
}

/**
 * @brief Effect callback that reads a watched INT64 signal and optionally fails
 * on updates (`runs > 1`) to test signal propagation error percolation.
 * @param userdata Pointer to room_effect_state_t.
 * @return CFC_OK on initial run, CFC_ERR_IO on update run.
 */
static CFC_NO_DISCARD cfc_error_e room_failing_ver_effect_fn(void *userdata) {
  room_effect_state_t *st;
  cfc_error_e rc;
  st = (room_effect_state_t *)userdata;
  st->runs += 1;
  rc = cfc_signal_int64_get(st->ver_sig, &st->last_ver);
  if (rc != CFC_OK) {
    return rc;
  }
  return (st->runs > 1) ? CFC_ERR_IO : CFC_OK;
}

/** @brief Exhaustively sweeps remaining mock-driver, OOM, and mutex branches
 * across room_db.c, room_invalidation.c, and room_dao.c for 100.0% branch
 * coverage. */
TEST test_room_exhaustive_branch_sweeps(void) {
  c_orm_driver_vtable_t vt;
  c_orm_db_t mock_db;
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *user_dao;
  cfc_room_dao_t *kv_dao;
  cfc_room_dao_t *long_dao;
  cfc_signal_t *sig;
  cfc_signal_t *arr_sig;
  cfc_effect_t *fail_eff;
  room_effect_state_t eff_st;
  room_user_t u;
  cfc_room_array_t arr;
  cfc_bool_e ex;
  size_t cnt;
  const char *fields[1];
  const char *watch_two[2];
  room_obs_log_t obs_st;
  uint64_t sub_id;
  c_orm_migration_t migs[2];
  const c_orm_table_meta_t *reg_tables[1];
  c_orm_table_meta_t long_meta;
  char long_name[280];
  char tbl_name[32];
  const char *tmp_src = "cfc_sweep_src.tmp";
  const char *nonempty_dir = "cfc_nonempty_export_dir";
  const char *nonempty_child = "cfc_nonempty_export_dir/child.txt";
  const char *mig_dir = "cfc_sweep_mig_dir";
  const char *mig_file = "cfc_sweep_mig_dir/001_a.sql";
  cfs_path cdir;
  cfs_error_code ec;
  cfs_size_t removed_cnt;
  cfs_errc cfs_rc;
  int k;
  size_t i;
  cfc_error_e rc;

  memset(long_name, 'x', 265u);
  long_name[265] = '\0';
  long_meta = g_room_user_meta;
  long_meta.name = long_name;

  ASSERT_EQ(CFC_OK, room_write_temp_file(tmp_src, "snap"));

  memset(&vt, 0, sizeof(vt));
  vt.disconnect = mock_orm_disconnect;
  vt.prepare = mock_orm_prepare;
  vt.bind_string = mock_orm_bind_string;
  vt.step = mock_orm_step;
  vt.get_int32 = mock_orm_get_int32;
  vt.get_int64 = mock_orm_get_int64;
  vt.get_string = mock_orm_get_string;
  vt.finalize = mock_orm_finalize;

  memset(&mock_db, 0, sizeof(mock_db));
  mock_db.vtable = &vt;

  /* 1. room_dao.c: NULL ptr_val in default_array_destructor + dao_create OOM on
   * register_meta + long_name count overflow + every DAO CRUD driver failure */
  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_counters_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_counter_meta, &user_dao));
  arr_sig = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_observe_all(user_dao, NULL, &arr_sig));
  /* Setting NULL triggers default_array_destructor(non-NULL), and dao_destroy
   * triggers default_array_destructor(NULL)! */
  ASSERT_EQ(CFC_OK, cfc_signal_ptr_set(arr_sig, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));

  /* OOM on register_meta inside dao_create for an unregistered table */
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

  /* Long table name overflow on dao_count */
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &long_meta, &long_dao));
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_dao_count(long_dao, &cnt));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&long_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Mock driver failures across all 15 remaining DAO methods + observed query
   * initial/refresh driver failures */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(&mock_db, NULL, &db));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));

  memset(&u, 0, sizeof(u));
  u.id = 1;
  u.name = (char *)"A";
  u.age = 10;
  u.version = 1;
  fields[0] = "age";
  memset(&arr, 0, sizeof(arr));

  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_insert_batch(user_dao, &u, 1u, 0u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_upsert(user_dao, &u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_upsert_batch(user_dao, &u, 1u, 0u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_update(user_dao, &u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_update_partial(user_dao, &u, fields, 1u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_delete(user_dao, &u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_delete_by_id_int32(user_dao, 1));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_delete_by_id_string(kv_dao, "k"));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_delete_all(user_dao));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB,
            cfc_room_dao_find_one_by_string(user_dao, "name", "A", &u));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_find_all(user_dao, &arr));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_find_paginated(user_dao, 5u, 0u, &arr));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB,
            cfc_room_dao_select_raw(user_dao, "SELECT * FROM users", &arr));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_exists_int32(user_dao, 1, &ex));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_exists_string(kv_dao, "k", &ex));

  /* observe_by_id_int32 & observe_all initial query fail + on_invalidate query
   * fail */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_dao_observe_by_id_int32(
                            user_dao, 1, room_user_entity_dtor, &sig));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB,
            cfc_room_dao_observe_all(user_dao, room_user_array_dtor, &arr_sig));

  g_mock_orm.fail_prepare_at = 0;
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_observe_all(user_dao, room_user_array_dtor, &arr_sig));
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_invalidation_notify_table(db, "users"));
  g_mock_orm.fail_prepare_at = 0;

  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&kv_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* 2. room_db.c: wrap_orm invalid config + wrap_orm OOM & mutex-init fail
   * (disconnect_on_fail == CFC_FALSE) + 2-digit schema version (12) + version
   * parsing with '-' (< '0') and descending version numbers */
  memset(&cfg, 0, sizeof(cfg));
  cfg.sync_mode = (cfc_sync_mode_e)99;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  memset(&cfg, 0, sizeof(cfg));
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

#if !defined(CFC_SINGLE_THREADED)
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_INIT, 0));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
#endif

  /* Schema version 12 without migrations or target_schema_ddl, then reopen at
   * 12 with target_schema_ddl (db_version == 12 != 0), then upgrade 12 -> 15
   * with 2 migrations ("014-a", "010-b" testing '< 0' char '-' and descending
   * parsed_ver <= max_mig_ver!) */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.schema_version = 12u;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_orm(db, NULL));
  {
    c_orm_db_t *inner_orm;
    cfc_room_db_t *wrapped2;
    inner_orm = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_get_orm(db, &inner_orm));
    cfg.target_schema_ddl = g_counters_ddl;
    wrapped2 = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(inner_orm, &cfg, &wrapped2));
    /* Detach inner_orm cleanly by closing wrapped2 after nulling? Wait:
     * wrap_orm disconnects on close if vtable->disconnect != NULL! Instead test
     * on mock_db! */
    wrapped2->orm_db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&wrapped2));
  }
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  memset(migs, 0, sizeof(migs));
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[0].version, sizeof(migs[0].version),
                                 "014-first"));
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[0].name, sizeof(migs[0].name), "m14"));
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[0].hash, sizeof(migs[0].hash), "h14"));
  migs[0].up_sql = (char *)g_users_ddl;
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[1].version, sizeof(migs[1].version),
                                 "-010-second"));
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[1].name, sizeof(migs[1].name), "m10"));
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(migs[1].hash, sizeof(migs[1].hash), "h10"));
  migs[1].up_sql = (char *)g_kv_ddl;

  /* Mock driver sweep over configure_and_migrate + destructive_reset +
   * write_master_version */
  reg_tables[0] = &g_room_user_meta;
  for (k = 1; k <= 14; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_has_row = 1;
    g_mock_orm.i32_val =
        20; /* db_version=20 > schema_version=15 -> downgrade */
    g_mock_orm.fail_prepare_at = k;
    memset(&cfg, 0, sizeof(cfg));
    cfg.schema_version = 15u;
    cfg.migrations = migs;
    cfg.migration_count = 2u;
    cfg.registered_tables = reg_tables;
    cfg.registered_table_count = 1u;
    cfg.fallback_to_destructive_migration = CFC_TRUE;
    cfg.enable_foreign_keys = CFC_TRUE;
    rc = cfc_room_db_wrap_orm(&mock_db, &cfg, &db);
    if (rc == CFC_OK) {
      db->orm_db = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
  }

  /* Destructive reset with target_schema_ddl failing, mig_count == 0, and
   * long_meta > 255 chars failing quote_ident */
  for (k = 4; k <= 8; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_has_row = 1;
    g_mock_orm.i32_val = 20;
    g_mock_orm.fail_prepare_at = k;
    memset(&cfg, 0, sizeof(cfg));
    cfg.schema_version = 15u;
    cfg.target_schema_ddl = g_users_ddl;
    cfg.registered_tables = reg_tables;
    cfg.registered_table_count = 1u;
    cfg.fallback_to_destructive_migration = CFC_TRUE;
    cfg.enable_foreign_keys = CFC_TRUE;
    rc = cfc_room_db_wrap_orm(&mock_db, &cfg, &db);
    if (rc == CFC_OK) {
      db->orm_db = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
  }

  /* Destructive reset with neither target_schema_ddl nor migrations */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.step_has_row = 1;
  g_mock_orm.i32_val = 20;
  memset(&cfg, 0, sizeof(cfg));
  cfg.schema_version = 15u;
  cfg.fallback_to_destructive_migration = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));
  db->orm_db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Destructive reset failure on real wrapped SQLite connection restores
   * PRAGMA foreign_keys = ON before returning error! */
  {
    cfc_room_db_t *outer_db;
    cfc_room_db_t *bad_wrap;
    c_orm_db_t *raw_orm;
    c_orm_query_t *fk_q;
    int fk_has_row;
    int32_t fk_val;

    memset(&cfg, 0, sizeof(cfg));
    cfg.db_path = ":memory:";
    cfg.schema_version = 20u;
    cfg.enable_foreign_keys = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &outer_db));
    raw_orm = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_get_orm(outer_db, &raw_orm));

    memset(&cfg, 0, sizeof(cfg));
    cfg.schema_version = 15u;
    cfg.fallback_to_destructive_migration = CFC_TRUE;
    cfg.enable_foreign_keys = CFC_TRUE;
    cfg.target_schema_ddl = "CREATE TABLE broken_syntax (";
    bad_wrap = NULL;
    ASSERT_EQ(CFC_ERR_DB, cfc_room_db_wrap_orm(raw_orm, &cfg, &bad_wrap));
    ASSERT(bad_wrap == NULL);

    fk_q = NULL;
    ASSERT_EQ(C_ORM_OK,
              raw_orm->vtable->prepare(raw_orm, "PRAGMA foreign_keys", &fk_q));
    fk_has_row = 0;
    ASSERT_EQ(C_ORM_OK, raw_orm->vtable->step(fk_q, &fk_has_row));
    ASSERT(fk_has_row != 0);
    fk_val = 0;
    ASSERT_EQ(C_ORM_OK, raw_orm->vtable->get_int32(fk_q, 0, &fk_val));
    ASSERT_EQ(1, fk_val);
    ASSERT_EQ(C_ORM_OK, raw_orm->vtable->finalize(fk_q));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&outer_db));
  }

  /* Destructive reset with >255-char registered table name */
  reg_tables[0] = &long_meta;
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.step_has_row = 1;
  g_mock_orm.i32_val = 20;
  cfg.registered_tables = reg_tables;
  cfg.registered_table_count = 1u;
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  /* Schema version == 0 with succeeding migrations (covers schema_version == 0
   * branches at lines 481, 527, and 559 of room_db.c!) */
  migs[0].up_sql = (char *)g_users_ddl;
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.schema_version = 0u;
  cfg.migrations = migs;
  cfg.migration_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Schema version == 0 with target_schema_ddl only (covers target_schema_ddl
   * branch at line 482 of room_db.c!) */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.schema_version = 0u;
  cfg.target_schema_ddl = g_counters_ddl;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Destructive reset without migrations + write_master_version DELETE & INSERT
   * failures (k = 1..10) */
  reg_tables[0] = &g_room_user_meta;
  for (k = 1; k <= 10; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_has_row = 1;
    g_mock_orm.i32_val = 20;
    g_mock_orm.fail_prepare_at = k;
    memset(&cfg, 0, sizeof(cfg));
    cfg.schema_version = 15u;
    cfg.registered_tables = reg_tables;
    cfg.registered_table_count = 1u;
    cfg.fallback_to_destructive_migration = CFC_TRUE;
    cfg.enable_foreign_keys = CFC_TRUE;
    rc = cfc_room_db_wrap_orm(&mock_db, &cfg, &db);
    if (rc == CFC_OK) {
      db->orm_db = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
  }

  /* Migration with schema_version == 0 + C_ORM_ERROR_MEMORY at every prepare
   * inside c_orm_migrate_all */
  for (k = 1; k <= 12; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.fail_prepare_at = k;
    g_mock_orm.prepare_err = C_ORM_ERROR_MEMORY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.migrations = migs;
    cfg.migration_count = 1u;
    cfg.fallback_to_destructive_migration = CFC_TRUE;
    rc = cfc_room_db_wrap_orm(&mock_db, &cfg, &db);
    if (rc == CFC_OK) {
      db->orm_db = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
  }

  /* Upgrade gap 12 -> 15 with migs max_mig_ver == 14 < 15 on real SQLite */
  {
    const char *gap_db = "cfc_gap_12_15.sqlite";
    ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(gap_db));
    memset(&cfg, 0, sizeof(cfg));
    cfg.db_path = gap_db;
    cfg.schema_version = 12u;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

    cfg.schema_version = 15u;
    cfg.migrations = migs;
    cfg.migration_count = 2u;
    cfg.fallback_to_destructive_migration = CFC_FALSE;
    ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_open(&cfg, &db));
    ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(gap_db));
  }

  /* OOM sweep on register_meta inside configure_and_migrate */
  reg_tables[0] = &g_room_user_meta;
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  memset(&cfg, 0, sizeof(cfg));
  cfg.registered_tables = reg_tables;
  cfg.registered_table_count = 1u;
  for (k = 0; k <= 4; ++k) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_db_wrap_orm(&mock_db, &cfg, &db);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      db->orm_db = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    }
  }

  cfs_path_init(&cdir);
  cfs_rc = cfs_path_init_str(&cdir, CFS_STR("cfc_sweep_mig_dir"));
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_create_directories(&cdir, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  ASSERT_EQ(CFC_OK,
            room_write_temp_file(
                mig_file,
                "-- UP\nCREATE TABLE t (id INT);\n-- DOWN\nDROP TABLE t;\n"));

  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.fail_prepare_at = 1;
  memset(&cfg, 0, sizeof(cfg));
  cfg.schema_version = 1u;
  cfg.migrations_dir = mig_dir;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  removed_cnt = 0u;
  cfs_rc = cfs_remove_all(&cdir, &removed_cnt, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  cfs_path_destroy(&cdir);

  /* 3. export_file & import_file: OOM on cfs_init_utf8, non-empty directory
   * cfs_remove failure, exec_one_str_param prepare failure, >8 schema items
   * realloc, get_string col 0/1/2 failures, long table name overflow, and
   * epilogue DETACH / FK ON failures! */
  cfs_path_init(&cdir);
  cfs_rc = cfs_path_init_str(&cdir, CFS_STR("cfc_nonempty_export_dir"));
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_create_directories(&cdir, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  ASSERT_EQ(CFC_OK, room_write_temp_file(nonempty_child, "x"));

  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  memset(&cfg, 0, sizeof(cfg));
  cfg.enable_foreign_keys = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_room_db_wrap_orm(&mock_db, &cfg, &db));

  /* OOM on export_file & import_file path init */
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_db_export_file(db, "out.db"));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_db_import_file(db, tmp_src));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

  /* Non-empty directory fails cfs_remove on export_file */
  ASSERT(cfc_room_db_export_file(db, nonempty_dir) != CFC_OK);

  /* exec_one_str_param prepare fail on export_file */
  g_mock_orm.fail_prepare_at = g_mock_orm.prepare_calls + 1;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_export_file(db, "cfc_uncreated_exp.tmp"));
  g_mock_orm.fail_prepare_at = 0;

  /* import_file mock sweeps with 9 rows per query (tests cap 0 -> 8 -> 16 and
   * epilogue DETACH + PRAGMA foreign_keys = ON!) */
  for (k = 1; k <= 38; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_rows_per_prepare = 9;
    g_mock_orm.fail_prepare_at = k;
    rc = cfc_room_db_import_file(db, tmp_src);
    ASSERT(rc == CFC_OK || rc == CFC_ERR_DB);
  }

  /* get_string failure at col 0, col 1, and col 2 (in src_items where
   * has_sql_col == CFC_TRUE) */
  for (k = 1; k <= 5; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_rows_per_prepare = 1;
    g_mock_orm.fail_get_str_at = k;
    ASSERT_EQ(CFC_ERR_DB, cfc_room_db_import_file(db, tmp_src));
  }

  /* OOM sweep inside import_file with 9 rows (hits realloc & strdup OOMs) */
  for (k = 1; k <= 35; ++k) {
    memset(&g_mock_orm, 0, sizeof(g_mock_orm));
    g_mock_orm.step_rows_per_prepare = 9;
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_db_import_file(db, tmp_src);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT(rc == CFC_OK || rc == CFC_ERR_NOMEM);
  }

  /* Long >255-char table name in existing_items (1st query) & src_items (2nd
   * query) + non-table type ("index") in src_items */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.step_rows_per_prepare = 1;
  g_mock_orm.custom_col_name = long_name;
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_db_import_file(db, tmp_src));

  /* 0 rows in existing_items, 1 row with long_name in src_items */
  memset(&g_mock_orm, 0, sizeof(g_mock_orm));
  g_mock_orm.custom_col_name = long_name;
  /* Trick: step_rows_per_prepare = 0 for existing_items? Use custom_col_type =
   * "index" first to cover strcmp(type, "table") != 0 in src_items! */
  g_mock_orm.step_rows_per_prepare = 1;
  g_mock_orm.custom_col_name = "idx_u";
  g_mock_orm.custom_col_type = "index";
  ASSERT_EQ(CFC_OK, cfc_room_db_import_file(db, tmp_src));

  db->orm_db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Real SQLite snapshot with >255-char table name to hit quote_ident overflow
   * specifically inside src_items (when dst_db has 0 existing tables!) */
  {
    const char *long_snap = "cfc_long_tbl_snap.sqlite";
    char create_long[340];
    cfc_room_db_t *ldb1;
    cfc_room_db_t *ldb2;

    ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(long_snap));
    memcpy(create_long, "CREATE TABLE \"", 14u);
    memcpy(create_long + 14u, long_name, 265u);
    memcpy(create_long + 279u, "\" (id INT);", 12u);

    ldb1 = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &ldb1));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(ldb1, create_long));
    ASSERT_EQ(CFC_OK, cfc_room_db_export_file(ldb1, long_snap));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&ldb1));

    ldb2 = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &ldb2));
    ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_db_import_file(ldb2, long_snap));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&ldb2));
    ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(long_snap));
  }

  removed_cnt = 0u;
  cfs_rc = cfs_remove_all(&cdir, &removed_cnt, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  cfs_path_destroy(&cdir);
  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(tmp_src));

  /* 4. room_invalidation.c + room_db.c + room_dao.c: remaining OOM & mutex
   * countdown branches */
  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  /* >64 tables inside tx OOM on tx_dirty_stack realloc */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  for (i = 0u; i < 64u; ++i) {
    ASSERT_EQ(CFC_OK, cfc_sprintf_s(tbl_name, sizeof(tbl_name),
                                    "t_" CFC_SIZE_FMT, CFC_CAST_SIZE(i)));
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, tbl_name, NULL));
  }
  /* Next table (65th) reallocs tables (alloc 0) then reallocs tx_dirty_stack[0]
   * (alloc 1 -> FAIL!), then test tx_push realloc OOM + clean recovery! */
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
  ASSERT_EQ(CFC_ERR_NOMEM,
            cfc_room_invalidation_register_table(db, "t_64", NULL));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_stmt_fin_acc_destroy(NULL, NULL, CFC_OK));

  /* Effect propagation failure during cfc_signal_int64_set in flush_ui_task */
  sig = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "t_0", &sig));
  memset(&eff_st, 0, sizeof(eff_st));
  eff_st.ver_sig = sig;
  fail_eff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(room_failing_ver_effect_fn, NULL, &eff_st,
                                      NULL, NULL, &fail_eff));
  ASSERT_EQ(CFC_ERR_IO, cfc_room_invalidation_notify_table(db, "t_0"));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&fail_eff));

  /* subscribe validation: table_names[0] == "" vs NULL */
  watch_two[0] = "";
  watch_two[1] = "t_0";
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_subscribe(db, watch_two, 2u, room_test_obs_cb,
                                            NULL, &sub_id));

  /* OOM sweep on notify_tables (new table name), subscribe (>4 observers),
   * tx_commit, and notify_all */
  memset(&obs_st, 0, sizeof(obs_st));
  watch_two[0] = "t_0";
  watch_two[1] = "t_1";
  for (i = 0u; i < 4u; ++i) {
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db, watch_two, 2u,
                                                      room_test_obs_cb, &obs_st,
                                                      &sub_id));
  }
  for (k = 0; k < 6; ++k) {
    const char *new_tbl[1];
    new_tbl[0] = (k == 0) ? "brand_new_1" : "brand_new_2";
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_invalidation_subscribe(db, new_tbl, 1u, room_test_obs_cb,
                                         &obs_st, &sub_id);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT(rc == CFC_OK || rc == CFC_ERR_NOMEM);
  }
  for (k = 0; k < 6; ++k) {
    const char *new_tbl[1];
    /* First test already-registered "t_0" at every k (k=1 hits bits_raw OOM!),
     * then also test unregistered "notify_new_a" at k=1 (hits ensure_slot OOM!)
     */
    new_tbl[0] = "t_0";
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_invalidation_notify_tables(db, new_tbl, 1u);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT(rc == CFC_OK || rc == CFC_ERR_NOMEM);
  }
  {
    const char *unreg_tbl[1];
    unreg_tbl[0] = "notify_new_a";
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 1));
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_room_invalidation_notify_tables(db, unreg_tbl, 1u));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
  }
  for (k = 0; k < 5; ++k) {
    ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_table(db, "t_0"));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_db_commit_transaction(db);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT(rc == CFC_OK || rc == CFC_ERR_NOMEM);
  }
  for (k = 0; k < 4; ++k) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, k));
    rc = cfc_room_invalidation_notify_all(db);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    ASSERT(rc == CFC_OK || rc == CFC_ERR_NOMEM);
  }
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

#if !defined(CFC_SINGLE_THREADED)
  /* Multi-threaded mutex lock & unlock countdown sweep across register,
   * notify_tables, notify_all, tx_commit, run_in_transaction, flush_ui_task,
   * signal_batch_begin, and 2nd DAO creation unlock fail */
  {
    cfc_signal_graph_t *mt_graph;
    cfc_signal_t *mt_live_users;
    room_user_t mt_u;
    room_tx_ctx_t tx_st;
    cfc_error_e br;

    mt_graph = NULL;
    ASSERT_EQ(CFC_OK, cfc_signal_graph_create(NULL, CFC_SYNC_MULTI_THREADED,
                                              &mt_graph));
    memset(&cfg, 0, sizeof(cfg));
    cfg.db_path = ":memory:";
    cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
    cfg.signal_graph = mt_graph;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_users_ddl));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_kv_ddl));

    /* 1st DAO succeeds, 2nd DAO fails unlock -> hits db->dao_head != NULL! */
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 1));
    ASSERT_EQ(CFC_ERR_SYNC, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

    /* run_in_transaction failing on begin_transaction */
    tx_st.dao = user_dao;
    tx_st.id = 1;
    tx_st.return_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 0));
    ASSERT_EQ(CFC_ERR_SYNC,
              cfc_room_db_run_in_transaction(db, room_test_tx_cb, &tx_st));
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

    /* register_table unlock fail */
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, 0));
    ASSERT_EQ(CFC_ERR_SYNC,
              cfc_room_invalidation_register_table(db, "users", NULL));
    ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());

    watch_two[0] = "users";
    ASSERT_EQ(CFC_OK,
              cfc_room_invalidation_get_table_signal(db, "users", &sig));
    memset(&obs_st, 0, sizeof(obs_st));
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db, watch_two, 1u,
                                                      room_test_obs_cb, &obs_st,
                                                      &sub_id));

    memset(&mt_u, 0, sizeof(mt_u));
    mt_u.id = 1;
    mt_u.name = (char *)"Ada";
    mt_u.age = 36;
    mt_u.version = 1;
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(user_dao, &mt_u));
    mt_live_users = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_observe_all(user_dao, room_user_array_dtor,
                                               &mt_live_users));

    /* Lock & unlock countdowns during notify_tables (covers notify_tables
     * unlock, flush_ui_task lock/unlock, signal_batch_begin lock,
     * is_sub_active lock, and observed_on_invalidate set_adopt lock fail!) */
    for (k = 0; k < 10; ++k) {
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, k));
      rc = cfc_room_invalidation_notify_tables(db, watch_two, 1u);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      ASSERT(rc == CFC_OK || rc == CFC_ERR_SYNC);
      do {
        br = cfc_signal_batch_end(mt_graph);
      } while (br == CFC_OK);
      ASSERT_EQ(CFC_ERR_EMPTY_STACK, br);
    }
    for (k = 0; k < 9; ++k) {
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, k));
      rc = cfc_room_invalidation_notify_tables(db, watch_two, 1u);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      ASSERT(rc == CFC_OK || rc == CFC_ERR_SYNC);
    }
    ASSERT_EQ(CFC_OK, cfc_room_dao_unobserve(user_dao, mt_live_users));

    /* Lock & unlock countdowns during notify_all */
    for (k = 0; k < 3; ++k) {
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, k));
      rc = cfc_room_invalidation_notify_all(db);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      ASSERT(rc == CFC_OK || rc == CFC_ERR_SYNC);
    }
    for (k = 0; k < 3; ++k) {
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, k));
      rc = cfc_room_invalidation_notify_all(db);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      ASSERT(rc == CFC_OK || rc == CFC_ERR_SYNC);
    }

    /* Lock & unlock countdowns during commit_transaction (dirty tx) */
    for (k = 0; k < 4; ++k) {
      ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
      ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_table(db, "users"));
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, k));
      rc = cfc_room_db_commit_transaction(db);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      if (rc != CFC_OK) {
        size_t d;
        d = 0u;
        ASSERT_EQ(CFC_OK, cfc_room_db_get_tx_depth(db, &d));
        if (d > 0u) {
          ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));
        }
      }
    }
    for (k = 0; k < 4; ++k) {
      ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
      ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_table(db, "users"));
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_UNLOCK, k));
      rc = cfc_room_db_commit_transaction(db);
      ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
      ASSERT(rc == CFC_OK || rc == CFC_ERR_SYNC);
    }

    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
    ASSERT_EQ(CFC_OK, cfc_signal_graph_destroy(&mt_graph));
  }
#endif

  PASS();
}

/* ========================================================================== */
/* Test Runner                                                                */
/* ========================================================================== */

/** @brief Async UI queue storing deferred task + arg for out-of-frame drain. */
typedef struct room_async_ui_queue {
  /** @brief Deferred UI task callback. */
  cfc_dispatch_task_fn fn;
  /** @brief Deferred UI task argument. */
  void *arg;
  /** @brief Optional dispatch error to inject. */
  cfc_error_e post_err;
} room_async_ui_queue_t;

/** @brief Queues `(task_fn, task_arg)` without running it synchronously. */
static CFC_NO_DISCARD cfc_error_e room_async_ui_post_cb(
    cfc_dispatch_task_fn task_fn, void *task_arg, void *ui_ctx) {
  room_async_ui_queue_t *q;
  q = (room_async_ui_queue_t *)ui_ctx;
  if (q->post_err != CFC_OK) {
    return q->post_err;
  }
  q->fn = task_fn;
  q->arg = task_arg;
  return CFC_OK;
}

/** @brief Transaction callback marking `"t_0"` dirty and succeeding. */
static CFC_NO_DISCARD cfc_error_e room_dirty_tx_ok_cb(cfc_room_db_t *db,
                                                      void *userdata) {
  return cfc_room_invalidation_notify_table(db, (const char *)userdata);
}

/**
 * @brief Verifies deferred async `ui_dispatcher` flush after stack return,
 * concurrent table registration growing `table_count` beyond `ctx->word_count`,
 * and `run_in_transaction` post-commit flush failure without spurious rollback.
 */
TEST test_room_async_ui_dispatch_and_tx_post_commit(void) {
  room_async_ui_queue_t uiq;
  cfc_room_config_t cfg;
  room_test_alloc_ctx_t actx;
  cfc_allocator_t custom_alloc;
  cfc_room_db_t *db;
  cfc_signal_t *sig0;
  int64_t ver;
  size_t i;
  char tbl[24];
  room_effect_state_t eff_st;
  cfc_effect_t *fail_eff;

  memset(&uiq, 0, sizeof(uiq));
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  cfg.ui_dispatcher.ui_ctx = &uiq;
  cfg.ui_dispatcher.dispatch_fn = room_async_ui_post_cb;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  sig0 = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "t_0", &sig0));

#ifdef CFC_TESTING
  /* OOM allocating heap flush context & dispatch_fn error both clean up bits */
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 2));
  ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_invalidation_notify_table(db, "t_0"));
  ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
#endif
  uiq.post_err = CFC_ERR_SYNC;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_invalidation_notify_table(db, "t_0"));
  uiq.post_err = CFC_OK;
#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  /* Mutex lock failure inside cfc_room_hctx_release_destroy (lock #1) */
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_set(CFC_MOCK_MUTEX_OP_LOCK, 1));
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_invalidation_notify_table(db, "t_0"));
  ASSERT_EQ(CFC_OK, cfc_mock_mutex_fail_reset());
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
#endif

  /* Queue async flush with word_count == 1, then grow table_count to 65 BEFORE
   * draining the UI queue on a fresh stack frame! */
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_table(db, "t_0"));
  ASSERT(uiq.fn != NULL);
  for (i = 1u; i <= 64u; ++i) {
    ASSERT_EQ(CFC_OK, cfc_sprintf_s(tbl, sizeof(tbl), "t_" CFC_SIZE_FMT,
                                    CFC_CAST_SIZE(i)));
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, tbl, NULL));
  }
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ver = (int64_t)0;
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(sig0, &ver));
#if defined(CFC_TESTING) && !defined(CFC_SINGLE_THREADED)
  ASSERT_EQ((int64_t)2, ver);
#else
  ASSERT_EQ((int64_t)1, ver);
#endif

  /* Post-commit flush error in run_in_transaction (tx_depth already back to 0)
   */
  db->ui_dispatcher.dispatch_fn = NULL;
  memset(&eff_st, 0, sizeof(eff_st));
  eff_st.ver_sig = sig0;
  fail_eff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create(room_failing_ver_effect_fn, NULL, &eff_st,
                                      NULL, NULL, &fail_eff));
  ASSERT_EQ(CFC_ERR_IO, cfc_room_db_run_in_transaction(db, room_dirty_tx_ok_cb,
                                                       (void *)"t_0"));
  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&fail_eff));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Also exercise async ui_dispatcher with custom_alloc != NULL */
  memset(&actx, 0, sizeof(actx));
  custom_alloc.ctx = &actx;
  custom_alloc.malloc_fn = room_custom_malloc;
  custom_alloc.realloc_fn = room_custom_realloc;
  custom_alloc.free_fn = room_custom_free;
  cfg.allocator = &custom_alloc;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, "t_0", NULL));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_table(db, "t_0"));
  ASSERT_EQ(CFC_OK, uiq.fn(uiq.arg));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

/**
 * @brief Tracked greatest.h OOM sweep target over Room DB open, table signal
 * registration, nested savepoint transactions, and DAO CRUD with zero leaks.
 */
static NO_DISCARD greatest_err_t
sweep_room_core_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_signal_graph_t *g = NULL;
  cfc_room_config_t cfg;
  cfc_room_db_t *db = NULL;
  cfc_room_dao_t *dao = NULL;
  cfc_signal_t *tsig = NULL;
  room_user_t u;
  const char *name_str = udata != NULL ? (const char *)udata : "RoomOOM";
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }
  rc = cfc_signal_graph_create(&alloc, CFC_SYNC_MULTI_THREADED, &g);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  cfg.signal_graph = g;
  cfg.allocator = &alloc;

  rc = cfc_room_db_open(&cfg, &db);
  if (rc == CFC_OK) {
    rc = cfc_room_db_execute(db, g_users_ddl);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_invalidation_get_table_signal(db, "users", &tsig);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_dao_create(db, &g_room_user_meta, &dao);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_db_begin_transaction(db);
    if (rc == CFC_OK) {
      rc = cfc_room_db_begin_transaction(db);
      if (rc == CFC_OK) {
        memset(&u, 0, sizeof(u));
        u.id = 1;
        u.name = (char *)(size_t)name_str;
        u.age = 31;
        u.version = 1;
        rc = cfc_room_dao_insert(dao, &u);
        if (rc == CFC_OK) {
          rc = cfc_room_db_commit_transaction(db);
        } else {
          cr = cfc_room_db_rollback_transaction(db);
          rc = cr != CFC_OK ? cr : rc;
        }
      }
      if (rc == CFC_OK) {
        rc = cfc_room_db_commit_transaction(db);
      } else {
        cr = cfc_room_db_rollback_transaction(db);
        rc = cr != CFC_OK ? cr : rc;
      }
    }
  }

  cr = cfc_room_dao_destroy(&dao);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_room_db_close(&db);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_graph_destroy(&g);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/** @brief Exhaustive sticky & single-shot greatest.h OOM sweeps for Room. */
TEST test_room_core_greatest_oom_sweeps(void) {
  static char label[] = "Ada";
  ASSERT_OOM_SWEEP(sweep_room_core_greatest_oom_target, label, 1);
  ASSERT_OOM_SWEEP(sweep_room_core_greatest_oom_target, label, 0);
  PASS();
}

/** @brief Room core fault-injection and branch-coverage suite. */
SUITE(room_core_faults_suite) {
  RUN_TEST(test_room_mock_orm_driver_faults);
  RUN_TEST(test_room_mutex_and_oom_faults);
  RUN_TEST(test_room_exhaustive_branch_sweeps);
  RUN_TEST(test_room_async_ui_dispatch_and_tx_post_commit);
  RUN_TEST(test_room_core_greatest_oom_sweeps);
}
#endif /* !CFC_NO_SIGNALS */
