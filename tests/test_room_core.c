/**
 * @file test_room_core.c
 * @brief Core Room database lifecycle, migrations, nested savepoints,
 * `InvalidationTracker`, DAO CRUD, live observed queries, and snapshot
 * export/import unit tests for Phase 5 (`cfc/room.h`).
 */

/* clang-format off */
#define GREATEST_IMPLEMENTATION
#include "test_room_core_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Minimal observer callback for CFC_NO_SIGNALS Room verification. */
static CFC_NO_DISCARD cfc_error_e
test_nosig_room_obs(cfc_room_db_t *db, const char *const *invalidated_tables,
                    size_t num_tables, void *userdata) {
  int *hits;
  if (db == NULL || invalidated_tables == NULL) {
    return CFC_ERR_INVAL;
  }
  hits = (int *)userdata;
  *hits += (int)num_tables;
  return CFC_OK;
}

/** @brief Verifies Room DB, DAO CRUD, transactions, and CFC_ERR_UNSUPPORTED on
 * signal endpoints when built with CFC_ENABLE_SIGNALS=OFF. */
TEST test_room_without_signals(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_signal_t *sig;
  uint64_t sub_id;
  int hits;
  size_t cnt;
  const char *watch_t[1];
  int32_t row_id;
  c_orm_column_meta_t col;
  c_orm_table_meta_t meta;

  memset(&col, 0, sizeof(col));
  col.name = "id";
  col.type = C_ORM_TYPE_INT32;
  col.offset = 0u;
  col.is_pk = true;

  memset(&meta, 0, sizeof(meta));
  meta.name = "items";
  meta.columns = &col;
  meta.num_columns = 1u;
  meta.struct_size = sizeof(int32_t);
  meta.query_select_all = "SELECT id FROM items";
  meta.query_select_by_pk = "SELECT id FROM items WHERE id = ?";
  meta.query_insert = "INSERT INTO items (id) VALUES (?)";
  meta.query_update = "UPDATE items SET id = ? WHERE id = ?";
  meta.query_delete_by_pk = "DELETE FROM items WHERE id = ?";

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(
                        db, "CREATE TABLE items (id INTEGER PRIMARY KEY);"));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &meta, &dao));

  /* Signal endpoints return CFC_ERR_UNSUPPORTED cleanly */
  sig = NULL;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_get_table_signal(db, "items", NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_invalidation_get_table_signal(db, "items", &sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_observe_by_id_int32(dao, 1, NULL, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_dao_observe_by_id_int32(dao, 1, NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_observe_all(dao, NULL, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED, cfc_room_dao_observe_all(dao, NULL, &sig));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_unobserve(dao, NULL));
  ASSERT_EQ(CFC_ERR_UNSUPPORTED,
            cfc_room_dao_unobserve(dao, (cfc_signal_t *)(void *)&hits));

  /* Callback invalidation + nested transactions + CRUD work without signals */
  hits = 0;
  watch_t[0] = "items";
  sub_id = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(
                        db, watch_t, 1u, test_nosig_room_obs, &hits, &sub_id));
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  row_id = 7;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &row_id));
  ASSERT_EQ(0, hits);
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(1, hits);
  cnt = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dao, &cnt));
  ASSERT_EQ(1u, cnt);

  ASSERT_EQ(CFC_OK, cfc_room_invalidation_unsubscribe(db, sub_id));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

/** @brief Room core suite when built with CFC_ENABLE_SIGNALS=OFF. */
SUITE(room_core_suite) { RUN_TEST(test_room_without_signals); }
#else

/* ========================================================================== */
/* Test Entity Definitions & Metadata                                         */
/* ========================================================================== */

static const c_orm_column_meta_t g_room_user_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(room_user_t, id), true,
                        false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("name", C_ORM_TYPE_STRING, offsetof(room_user_t, name),
                        false, true, NULL, false, false),
    C_ORM_DEFINE_COLUMN("age", C_ORM_TYPE_INT32, offsetof(room_user_t, age),
                        false, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("version", C_ORM_TYPE_INT32,
                        offsetof(room_user_t, version), false, false, NULL,
                        false, false)};

const c_orm_table_meta_t g_room_user_meta = C_ORM_DEFINE_MODEL(
    "users", g_room_user_cols, 4u, sizeof(room_user_t),
    "SELECT id, name, age, version FROM users ORDER BY id ASC",
    "SELECT id, name, age, version FROM users WHERE id = ?",
    "INSERT INTO users (id, name, age, version) VALUES (?, ?, ?, ?)",
    "UPDATE users SET id = ?, name = ?, age = ?, version = ? WHERE id = ?",
    "DELETE FROM users WHERE id = ?",
    "SELECT id, name, age, version FROM users WHERE id = ?", false, 0u, 0u,
    NULL, 0u);

static const c_orm_column_meta_t g_room_kv_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_STRING, offsetof(room_kv_t, id), true,
                        false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("val", C_ORM_TYPE_STRING, offsetof(room_kv_t, val),
                        false, true, NULL, false, false)};

const c_orm_table_meta_t g_room_kv_meta = C_ORM_DEFINE_MODEL(
    "kv_items", g_room_kv_cols, 2u, sizeof(room_kv_t),
    "SELECT id, val FROM kv_items ORDER BY id ASC",
    "SELECT id, val FROM kv_items WHERE id = ?",
    "INSERT INTO kv_items (id, val) VALUES (?, ?)",
    "UPDATE kv_items SET id = ?, val = ? WHERE id = ?",
    "DELETE FROM kv_items WHERE id = ?",
    "SELECT id, val FROM kv_items WHERE id = ?", false, 0u, 0u, NULL, 0u);

static const c_orm_column_meta_t g_room_counter_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(room_counter_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("tally", C_ORM_TYPE_INT32,
                        offsetof(room_counter_t, tally), false, false, NULL,
                        false, false)};

const c_orm_table_meta_t g_room_counter_meta = C_ORM_DEFINE_MODEL(
    "counters", g_room_counter_cols, 2u, sizeof(room_counter_t),
    "SELECT id, tally FROM counters ORDER BY id ASC",
    "SELECT id, tally FROM counters WHERE id = ?",
    "INSERT INTO counters (id, tally) VALUES (?, ?)",
    "UPDATE counters SET id = ?, tally = ? WHERE id = ?",
    "DELETE FROM counters WHERE id = ?",
    "SELECT id, tally FROM counters WHERE id = ?", false, 0u, 0u, NULL, 0u);

const char *g_users_ddl =
    "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, age INTEGER NOT "
    "NULL, version INTEGER NOT NULL);";

const char *g_kv_ddl = "CREATE TABLE kv_items (id TEXT PRIMARY KEY, val TEXT);";

const char *g_counters_ddl =
    "CREATE TABLE counters (id INTEGER PRIMARY KEY, tally INTEGER NOT NULL);";

/* ========================================================================== */
/* Helpers, Custom Allocator, UI Dispatcher & Mock ORM VTable                 */
/* ========================================================================== */

/**
 * @brief Destructor callback releasing a single hydrated room_user_t * snapshot
 * emitted by cfc_room_dao_observe_by_id_int32.
 * @param val Signal payload containing room_user_t *.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD cfc_error_e room_user_entity_dtor(cfc_signal_payload_u val) {
  cfc_error_e rc;
  if (val.ptr_val == NULL) {
    return CFC_OK;
  }
  rc = cfc_room_entity_free_fields(&g_room_user_meta, val.ptr_val);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_free_ptr(val.ptr_val);
}

/**
 * @brief Destructor callback releasing a cfc_room_array_t * of room_user_t
 * emitted by cfc_room_dao_observe_all.
 * @param val Signal payload containing cfc_room_array_t *.
 * @return CFC_OK on success, or error code.
 */
CFC_NO_DISCARD cfc_error_e room_user_array_dtor(cfc_signal_payload_u val) {
  cfc_error_e rc;
  if (val.ptr_val == NULL) {
    return CFC_OK;
  }
  rc = cfc_room_array_free(&g_room_user_meta, val.ptr_val);
  if (rc != CFC_OK) {
    return rc;
  }
  return cfc_free_ptr(val.ptr_val);
}

/**
 * @brief Custom malloc wrapper forwarding to stdlib malloc.
 * @param ctx Pointer to room_test_alloc_ctx_t.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e room_custom_malloc(void *ctx, size_t size,
                                              void **out_ptr) {
  room_test_alloc_ctx_t *st;
  void *p;
  st = (room_test_alloc_ctx_t *)ctx;
  st->malloc_count += 1;
  p = malloc(size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Custom realloc wrapper forwarding to stdlib realloc.
 * @param ctx Pointer to room_test_alloc_ctx_t.
 * @param ptr Existing block.
 * @param new_size New byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
CFC_NO_DISCARD cfc_error_e room_custom_realloc(void *ctx, void *ptr,
                                               size_t new_size,
                                               void **out_ptr) {
  room_test_alloc_ctx_t *st;
  void *p;
  st = (room_test_alloc_ctx_t *)ctx;
  st->realloc_count += 1;
  p = realloc(ptr, new_size);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

/**
 * @brief Custom free wrapper forwarding to stdlib free.
 * @param ctx Pointer to room_test_alloc_ctx_t.
 * @param ptr Block to free.
 * @return CFC_OK always.
 */
CFC_NO_DISCARD cfc_error_e room_custom_free(void *ctx, void *ptr) {
  room_test_alloc_ctx_t *st;
  st = (room_test_alloc_ctx_t *)ctx;
  st->free_count += 1;
  free(ptr);
  return CFC_OK;
}

/**
 * @brief InvalidationTracker test callback recording invocations and optionally
 * unsubscribing a sibling observer or returning an error.
 * @param db Owning Room database.
 * @param invalidated_tables Invalidated table names.
 * @param num_tables Number of invalidated tables.
 * @param userdata Pointer to room_obs_log_t.
 * @return Configured return_err.
 */
CFC_NO_DISCARD cfc_error_e
room_test_obs_cb(cfc_room_db_t *db, const char *const *invalidated_tables,
                 size_t num_tables, void *userdata) {
  room_obs_log_t *log_st;
  cfc_error_e rc;

  log_st = (room_obs_log_t *)userdata;
  log_st->calls += 1;
  log_st->matched_total += num_tables;
  if (num_tables > 0u && invalidated_tables[0] != NULL) {
    rc = cfc_strcpy_s(log_st->last_first, sizeof(log_st->last_first),
                      invalidated_tables[0]);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  if (log_st->unsub_other_id != (uint64_t)0u) {
    uint64_t sid;
    sid = log_st->unsub_other_id;
    log_st->unsub_other_id = (uint64_t)0u;
    rc = cfc_room_invalidation_unsubscribe(db, sid);
    if (rc != CFC_OK) {
      return rc;
    }
  }
  return log_st->return_err;
}

/**
 * @brief Test UI dispatcher callback.
 * @param task Task function.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to room_ui_ctx_t.
 * @return CFC_ERR_SYNC if fail_dispatch != 0, else task result.
 */
CFC_NO_DISCARD cfc_error_e room_test_dispatch_fn(cfc_dispatch_task_fn task,
                                                 void *task_arg, void *ui_ctx) {
  room_ui_ctx_t *st;
  st = (room_ui_ctx_t *)ui_ctx;
  st->dispatch_calls += 1;
  if (st->reset_mock_mutex != 0) {
    cfc_error_e mrc;
    mrc = cfc_mock_mutex_fail_reset();
    if (mrc != CFC_OK) {
      return mrc;
    }
  }
  if (st->fail_dispatch != 0) {
    return CFC_ERR_SYNC;
  }
  return task(task_arg);
}

/**
 * @brief Transaction callback inserting a user and returning return_err.
 * @param db Active Room DB.
 * @param userdata Pointer to room_tx_ctx_t.
 * @return Configured return_err.
 */
CFC_NO_DISCARD cfc_error_e room_test_tx_cb(cfc_room_db_t *db, void *userdata) {
  room_tx_ctx_t *st;
  room_user_t u;
  size_t depth;
  cfc_error_e rc;

  st = (room_tx_ctx_t *)userdata;
  depth = 0u;
  rc = cfc_room_db_get_tx_depth(db, &depth);
  if (rc != CFC_OK) {
    return rc;
  }
  if (depth == 0u) {
    return CFC_ERR_INVAL;
  }
  memset(&u, 0, sizeof(u));
  u.id = st->id;
  u.name = (char *)"tx_user";
  u.age = 30;
  u.version = 1;
  rc = cfc_room_dao_insert(st->dao, &u);
  if (rc != CFC_OK) {
    return rc;
  }
  return st->return_err;
}

/**
 * @brief Effect callback reading ver_sig.
 * @param userdata Pointer to room_effect_state_t.
 * @return CFC_OK or signal read error.
 */
static CFC_NO_DISCARD cfc_error_e room_ver_effect_fn(void *userdata) {
  room_effect_state_t *st;
  cfc_error_e rc;
  st = (room_effect_state_t *)userdata;
  st->runs += 1;
  rc = cfc_signal_int64_get(st->ver_sig, &st->last_ver);
  if (rc != CFC_OK) {
    return rc;
  }
  return CFC_OK;
}

/**
 * @brief Removes a temporary file path if present (ignoring absence).
 * @param utf8_path File path to delete.
 * @return `CFC_OK` always.
 */
CFC_NO_DISCARD cfc_error_e
room_cleanup_temp_file_destroy(const char *utf8_path) {
  int rm_rc;
  rm_rc = remove(utf8_path);
  return (cfc_error_e)((int)CFC_OK + (rm_rc * 0));
}

/**
 * @brief Writes a UTF-8 text fixture file using MSVC Safe CRT fopen_s on
 * MSVC >= 2005 and standard C89 fopen elsewhere.
 * @param utf8_path Destination file path.
 * @param contents NUL-terminated contents to write.
 * @return CFC_OK on success, or CFC_ERR_IO on open/write/close failure.
 */
CFC_NO_DISCARD cfc_error_e room_write_temp_file(const char *utf8_path,
                                                const char *contents) {
  FILE *fp;
#if defined(_MSC_VER) && _MSC_VER >= 1400
  if (fopen_s(&fp, utf8_path, "wb") != 0 || fp == NULL) {
    return CFC_ERR_IO;
  }
#else
  fp = fopen(utf8_path, "wb");
  if (fp == NULL) {
    return CFC_ERR_IO;
  }
#endif
  if (fputs(contents, fp) < 0) {
    fclose(fp);
    return CFC_ERR_IO;
  }
  if (fclose(fp) != 0) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

/* ========================================================================== */
/* Suite 1: Arguments, Helpers, Pragmas, Migrations & Destructive Fallback    */
/* ========================================================================== */

/** @brief Tests internal helper edge cases and argument validation guards. */
TEST test_room_helpers_and_validation(void) {
  cfc_error_e rc;
  cfc_error_e scratch;
  char qbuf[16];
  cfc_room_db_t *db;
  cfc_room_config_t cfg;
  cfc_allocator_t bad_alloc;
  const c_orm_table_meta_t *bad_tables[1];
  c_orm_table_meta_t empty_name_meta;
  c_orm_db_t dummy_orm;
  c_orm_db_t *out_orm;
  uint32_t ver;
  size_t depth;

  ASSERT_EQ(CFC_ERR_IO, cfc_room_err_acc_destroy(CFC_OK, CFC_ERR_IO));
  ASSERT_EQ(CFC_ERR_IO, cfc_room_err_acc_destroy(CFC_ERR_IO, CFC_OK));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_orm_err_ex(C_ORM_ERROR_IO, NULL));
  scratch = CFC_OK;
  ASSERT_EQ(CFC_ERR_IO, cfc_room_orm_err_ex(C_ORM_ERROR_IO, &scratch));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_cfs_err_ex((int)cfs_errc_io_error, NULL));
  ASSERT_EQ(CFC_ERR_IO, cfc_room_cfs_err_ex((int)cfs_errc_io_error, &scratch));

  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_quote_ident("a", qbuf, 2u));
  ASSERT_EQ(CFC_OK, cfc_room_quote_ident("ab\"cd", qbuf, sizeof(qbuf)));
  ASSERT_STR_EQ("\"ab\"\"cd\"", qbuf);
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_quote_ident("a\"b", qbuf, 5u));
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_quote_ident("abcdef", qbuf, 6u));

  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_room_concat2_destroy("hello", "world", qbuf, 3u, CFC_OK));
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_room_concat2_destroy("hello", "world", qbuf, 8u, CFC_OK));
  ASSERT_EQ(CFC_OK, cfc_room_concat2_destroy("hello", " world", qbuf,
                                             sizeof(qbuf), CFC_OK));
  ASSERT_STR_EQ("hello world", qbuf);
  ASSERT_EQ(CFC_OK, cfc_room_fmt_u64_prefix_destroy("sp_", (uint64_t)0u, qbuf,
                                                    sizeof(qbuf), CFC_OK));
  ASSERT_STR_EQ("sp_0", qbuf);
  ASSERT_EQ(CFC_OK, cfc_room_fmt_u64_prefix_destroy("sp_", (uint64_t)42u, qbuf,
                                                    sizeof(qbuf), CFC_OK));
  ASSERT_STR_EQ("sp_42", qbuf);
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_fmt_u64_prefix_destroy(
                                  "sp_", (uint64_t)42u, qbuf, 4u, CFC_OK));

  db = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(NULL, &db));
  memset(&cfg, 0, sizeof(cfg));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  cfg.db_path = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open_sqlite(NULL, &db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open_sqlite("", &db));

  cfg.db_path = ":memory:";
  cfg.sync_mode = (cfc_sync_mode_e)99;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  cfg.sync_mode = CFC_SYNC_SINGLE_THREADED;

  memset(&bad_alloc, 0, sizeof(bad_alloc));
  cfg.allocator = &bad_alloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  bad_alloc.malloc_fn = room_custom_malloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  bad_alloc.realloc_fn = room_custom_realloc;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  cfg.allocator = NULL;

  cfg.migration_count = 1u;
  cfg.migrations = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  cfg.migration_count = 0u;

  cfg.migrations_dir = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  cfg.migrations_dir = NULL;

  cfg.registered_table_count = 1u;
  cfg.registered_tables = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));

  bad_tables[0] = NULL;
  cfg.registered_tables = bad_tables;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));

  memset(&empty_name_meta, 0, sizeof(empty_name_meta));
  bad_tables[0] = &empty_name_meta;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));
  empty_name_meta.name = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_open(&cfg, &db));

  memset(&dummy_orm, 0, sizeof(dummy_orm));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_wrap_orm(NULL, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_wrap_orm(NULL, NULL, &db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_wrap_orm(&dummy_orm, NULL, &db));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_close(NULL));
  rc = cfc_room_db_close(&db);
  ASSERT_EQ(CFC_OK, rc);

  out_orm = NULL;
  ver = 0u;
  depth = 0u;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_orm(NULL, &out_orm));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_schema_version(NULL, &ver));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_tx_depth(NULL, &depth));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_execute(NULL, "SELECT 1"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_begin_transaction(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_commit_transaction(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_rollback_transaction(NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_db_run_in_transaction(NULL, room_test_tx_cb, NULL));

  rc = cfc_room_db_open_sqlite(":memory:", &db);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_orm(db, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_orm(db, &out_orm));
  ASSERT(out_orm != NULL);
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_schema_version(db, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(0u, ver);
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_tx_depth(db, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_execute(db, NULL));
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_execute(db, "INVALID SQL SYNTAX HERE"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_run_in_transaction(db, NULL, NULL));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_ERR_EMPTY_STACK, cfc_room_db_rollback_transaction(db));
  rc = cfc_room_db_close(&db);
  ASSERT_EQ(CFC_OK, rc);
  ASSERT(db == NULL);

  /* Invalid SQLite directory path triggers c_orm_sqlite_connect error */
  rc = cfc_room_db_open_sqlite("/nonexistent_cfc_dir_xyz/sub/test.db", &db);
  ASSERT(rc != CFC_OK);
  PASS();
}

/** @brief Tests versioned migrations, upgrades, downgrades, directory load, and
 * destructive fallback on file-backed SQLite databases. */
TEST test_room_migrations_and_destructive_fallback(void) {
  const char *db_file = "cfc_test_room_mig.sqlite";
  const char *mig_dir = "cfc_test_mig_dir";
  const char *mig_file_path = "cfc_test_mig_dir/001_init.sql";
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_dao_t *user_dao;
  c_orm_migration_t migs[2];
  const c_orm_table_meta_t *reg_tables[2];
  room_user_t u;
  room_user_t fetched;
  uint32_t ver;
  size_t cnt;
  room_test_alloc_ctx_t alloc_st;
  cfc_allocator_t custom_alloc;
  cfs_path cdir;
  cfs_error_code ec;
  cfs_size_t removed_cnt;
  cfs_errc cfs_rc;
  cfc_error_e rc;

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(db_file));
  ASSERT_EQ(CFC_OK,
            room_cleanup_temp_file_destroy("cfc_test_room_mig.sqlite-wal"));
  ASSERT_EQ(CFC_OK,
            room_cleanup_temp_file_destroy("cfc_test_room_mig.sqlite-shm"));

  memset(&alloc_st, 0, sizeof(alloc_st));
  custom_alloc.ctx = &alloc_st;
  custom_alloc.malloc_fn = room_custom_malloc;
  custom_alloc.realloc_fn = room_custom_realloc;
  custom_alloc.free_fn = room_custom_free;

  reg_tables[0] = &g_room_user_meta;
  reg_tables[1] = &g_room_kv_meta;

  memset(migs, 0, sizeof(migs));
  rc = cfc_strcpy_s(migs[0].version, sizeof(migs[0].version), "001");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strcpy_s(migs[0].name, sizeof(migs[0].name), "create_users");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strcpy_s(migs[0].hash, sizeof(migs[0].hash), "h1");
  ASSERT_EQ(CFC_OK, rc);
  migs[0].up_sql = (char *)g_users_ddl;

  rc = cfc_strcpy_s(migs[1].version, sizeof(migs[1].version), "v2_kv");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strcpy_s(migs[1].name, sizeof(migs[1].name), "create_kv");
  ASSERT_EQ(CFC_OK, rc);
  rc = cfc_strcpy_s(migs[1].hash, sizeof(migs[1].hash), "h2");
  ASSERT_EQ(CFC_OK, rc);
  migs[1].up_sql = (char *)g_kv_ddl;

  /* 1. Open v1 with WAL, Foreign Keys, and custom allocator */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = db_file;
  cfg.schema_version = 1u;
  cfg.migrations = migs;
  cfg.migration_count = 1u;
  cfg.registered_tables = reg_tables;
  cfg.registered_table_count = 1u;
  cfg.enable_wal = CFC_TRUE;
  cfg.enable_foreign_keys = CFC_TRUE;
  cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  cfg.allocator = &custom_alloc;

  db = NULL;
  rc = cfc_room_db_open(&cfg, &db);
  ASSERT_EQ(CFC_OK, rc);
  ver = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(1u, ver);

  user_dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  memset(&u, 0, sizeof(u));
  u.id = 10;
  u.name = (char *)"Alice";
  u.age = 28;
  u.version = 1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(user_dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  ASSERT(alloc_st.malloc_count > 0);
  ASSERT_EQ(alloc_st.malloc_count, alloc_st.free_count);

  /* 2. Re-open at same version 1 (no-op migration) */
  cfg.allocator = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* 3. Upgrade v1 -> v2 with 2 migrations (preserves Alice!) */
  cfg.schema_version = 2u;
  cfg.migration_count = 2u;
  cfg.registered_table_count = 2u;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(2u, ver);
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  memset(&fetched, 0, sizeof(fetched));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(user_dao, 10, &fetched));
  ASSERT_STR_EQ("Alice", fetched.name);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_room_user_meta, &fetched));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* 4. Upgrade v2 -> v3 with partial migrations (only up to v2) and NO fallback
   * -> CFC_ERR_CONFLICT */
  cfg.schema_version = 3u;
  cfg.fallback_to_destructive_migration = CFC_FALSE;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_open(&cfg, &db));

  /* 5. Upgrade v2 -> v3 with 0 migrations and NO fallback -> CFC_ERR_CONFLICT
   */
  cfg.migrations = NULL;
  cfg.migration_count = 0u;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_open(&cfg, &db));

  /* 6. Upgrade v2 -> v3 with destructive fallback + target_schema_ddl */
  cfg.fallback_to_destructive_migration = CFC_TRUE;
  cfg.target_schema_ddl = g_users_ddl;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(3u, ver);
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  cnt = 99u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(user_dao, &cnt));
  ASSERT_EQ(0u, cnt);
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* 7. Downgrade v3 -> v2 without fallback -> CFC_ERR_CONFLICT; with fallback &
   * migrations (no target_schema_ddl) -> rebuilds via migrations! */
  cfg.schema_version = 2u;
  cfg.target_schema_ddl = NULL;
  cfg.migrations = migs;
  cfg.migration_count = 2u;
  cfg.fallback_to_destructive_migration = CFC_FALSE;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_open(&cfg, &db));

  cfg.fallback_to_destructive_migration = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_schema_version(db, &ver));
  ASSERT_EQ(2u, ver);
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(db_file));
  ASSERT_EQ(CFC_OK,
            room_cleanup_temp_file_destroy("cfc_test_room_mig.sqlite-wal"));
  ASSERT_EQ(CFC_OK,
            room_cleanup_temp_file_destroy("cfc_test_room_mig.sqlite-shm"));

  /* 8. Initial target_schema_ddl bootstrap on fresh :memory: DB + broken
   * migration SQL fallback */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.schema_version = 1u;
  cfg.target_schema_ddl = g_counters_ddl;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Non-numeric migration version string + bad SQL without/with fallback */
  rc = cfc_strcpy_s(migs[0].version, sizeof(migs[0].version), "alpha");
  ASSERT_EQ(CFC_OK, rc);
  migs[0].up_sql = (char *)"BROKEN SQL STATEMENT";
  cfg.migrations = migs;
  cfg.migration_count = 1u;
  cfg.fallback_to_destructive_migration = CFC_FALSE;
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_open(&cfg, &db));

  cfg.fallback_to_destructive_migration = CFC_TRUE;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* Target schema DDL failure */
  cfg.migrations = NULL;
  cfg.migration_count = 0u;
  cfg.target_schema_ddl = "BROKEN TARGET DDL";
  ASSERT_EQ(CFC_ERR_DB, cfc_room_db_open(&cfg, &db));

  /* 9. Directory-based migrations (missing dir vs real dir) */
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.migrations_dir = "nonexistent_cfc_migrations_dir_xyz";
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_db_open(&cfg, &db));

  cfs_path_init(&cdir);
  cfs_rc = cfs_path_init_str(&cdir, CFS_STR("cfc_test_mig_dir"));
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  memset(&ec, 0, sizeof(ec));
  cfs_rc = cfs_create_directories(&cdir, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);

  ASSERT_EQ(CFC_OK,
            room_write_temp_file(
                mig_file_path,
                "-- UP\nCREATE TABLE counters (id INTEGER PRIMARY KEY, tally "
                "INTEGER NOT NULL);\n-- DOWN\nDROP TABLE counters;\n"));

  cfg.migrations_dir = mig_dir;
  cfg.schema_version = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  removed_cnt = 0u;
  cfs_rc = cfs_remove_all(&cdir, &removed_cnt, &ec);
  ASSERT_EQ(cfs_errc_success, cfs_rc);
  cfs_path_destroy(&cdir);
  PASS();
}

/* ========================================================================== */
/* Suite 2: Nested Savepoints, >64 Tables Bitset, Signals & UI Dispatcher     */
/* ========================================================================== */

/** @brief Tests nested savepoints, rollback dirty-bit suppression, >64 tables,
 * table version signals, observer unsubscription during callback, and UI
 * dispatcher marshaling. */
TEST test_room_transactions_and_invalidation(void) {
  cfc_room_config_t cfg;
  cfc_room_db_t *db;
  cfc_room_invalidation_t *inv_ptr;
  cfc_room_dao_t *user_dao;
  cfc_room_dao_t *kv_dao;
  cfc_signal_graph_t *graph;
  cfc_signal_t *users_ver_sig;
  cfc_signal_t *kv_ver_sig;
  cfc_effect_t *ver_eff;
  room_effect_state_t eff_st;
  room_ui_ctx_t ui_st;
  room_obs_log_t obs_users;
  room_obs_log_t obs_kv;
  room_obs_log_t obs_multi;
  uint64_t sub_users;
  uint64_t sub_kv;
  uint64_t sub_multi;
  const char *watch_users[1];
  const char *watch_kv[1];
  const char *watch_both[2];
  const char *bad_names[2];
  room_user_t u;
  room_kv_t kv;
  room_tx_ctx_t tx_st;
  int64_t v_val;
  size_t slot;
  size_t tbl_cnt;
  size_t i;
  char dyn_name[32];
  const char *watch_wide[2];
  cfc_error_e rc;

  graph = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_signal_graph_create(NULL, CFC_SYNC_SINGLE_THREADED, &graph));

  memset(&ui_st, 0, sizeof(ui_st));
  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.signal_graph = graph;
  cfg.ui_dispatcher.dispatch_fn = room_test_dispatch_fn;
  cfg.ui_dispatcher.ui_ctx = &ui_st;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_users_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_kv_ddl));

  /* Invalidation argument validation checks */
  inv_ptr = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_invalidation(NULL, &inv_ptr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_get_invalidation(db, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_db_get_invalidation(db, &inv_ptr));
  ASSERT(inv_ptr != NULL);

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_register_table(NULL, "users", NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_register_table(db, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_register_table(db, "", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_register_meta(db, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_get_table_count(NULL, &tbl_cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_get_table_count(db, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_notify_table(NULL, "users"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_notify_table(db, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_notify_table(db, ""));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_notify_tables(NULL, watch_users, 1u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_notify_tables(db, NULL, 1u));
  watch_users[0] = "users";
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_tables(db, watch_users, 0u));
  bad_names[0] = "users";
  bad_names[1] = "";
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_notify_tables(db, bad_names, 2u));
  bad_names[1] = NULL;
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_notify_tables(db, bad_names, 2u));

  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_subscribe(db, watch_users, 1u,
                                            room_test_obs_cb, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_subscribe(NULL, watch_users,
                                                           1u, room_test_obs_cb,
                                                           NULL, &sub_users));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_subscribe(db, NULL, 1u, room_test_obs_cb,
                                            NULL, &sub_users));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_subscribe(db, watch_users, 0u,
                                                           room_test_obs_cb,
                                                           NULL, &sub_users));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_subscribe(
                               db, watch_users, 1u, NULL, NULL, &sub_users));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_subscribe(db, bad_names, 2u, room_test_obs_cb,
                                            NULL, &sub_users));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_unsubscribe(NULL, 1u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_unsubscribe(db, 0u));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_invalidation_unsubscribe(db, 999u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_get_table_signal(db, "users", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_invalidation_get_table_signal(
                               NULL, "users", &users_ver_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_get_table_signal(db, NULL, &users_ver_sig));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_invalidation_get_table_signal(db, "", &users_ver_sig));

  slot = 99u;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, "users", &slot));
  ASSERT_EQ(0u, slot);
  /* Duplicate registration returns same slot */
  slot = 99u;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, "users", &slot));
  ASSERT_EQ(0u, slot);

  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));

  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "users",
                                                           &users_ver_sig));
  /* Second lookup returns cached signal */
  ASSERT_EQ(CFC_OK,
            cfc_room_invalidation_get_table_signal(db, "users", &kv_ver_sig));
  ASSERT(users_ver_sig == kv_ver_sig);
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "kv_items",
                                                           &kv_ver_sig));

  memset(&eff_st, 0, sizeof(eff_st));
  eff_st.ver_sig = users_ver_sig;
  ver_eff = NULL;
  ASSERT_EQ(CFC_OK, cfc_effect_create_in_graph(graph, room_ver_effect_fn, NULL,
                                               &eff_st, NULL, NULL, &ver_eff));
  ASSERT_EQ(1, eff_st.runs);
  ASSERT_EQ((int64_t)0, eff_st.last_ver);

  memset(&obs_users, 0, sizeof(obs_users));
  memset(&obs_kv, 0, sizeof(obs_kv));
  memset(&obs_multi, 0, sizeof(obs_multi));
  watch_users[0] = "users";
  watch_kv[0] = "kv_items";
  watch_both[0] = "users";
  watch_both[1] = "kv_items";

  ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db, watch_users, 1u,
                                                    room_test_obs_cb,
                                                    &obs_users, &sub_users));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(
                        db, watch_kv, 1u, room_test_obs_cb, &obs_kv, &sub_kv));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db, watch_both, 2u,
                                                    room_test_obs_cb,
                                                    &obs_multi, &sub_multi));

  /* Read-only transaction commit triggers 0 dispatches */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(0, ui_st.dispatch_calls);

  /* Nested transaction: outer mutates users, inner mutates kv_items & rolls
   * back -> ONLY users fires on outer commit! */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  memset(&u, 0, sizeof(u));
  u.id = 1;
  u.name = (char *)"U1";
  u.age = 20;
  u.version = 1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(user_dao, &u));
  ASSERT_EQ(0, obs_users.calls);

  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  memset(&kv, 0, sizeof(kv));
  kv.id = (char *)"k1";
  kv.val = (char *)"v1";
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(kv_dao, &kv));
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));

  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(1, ui_st.dispatch_calls);
  ASSERT_EQ(1, obs_users.calls);
  ASSERT_EQ(0, obs_kv.calls);
  ASSERT_EQ(1, obs_multi.calls);
  ASSERT_EQ(1u, obs_multi.matched_total);
  ASSERT_EQ(2, eff_st.runs);
  ASSERT_EQ((int64_t)1, eff_st.last_ver);
  v_val = -1;
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(kv_ver_sig, &v_val));
  ASSERT_EQ((int64_t)0, v_val);

  /* Nested savepoint commit + outer commit coalesces BOTH into 1 flush! */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  u.id = 2;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(user_dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(kv_dao, &kv));
  /* Deep 6-level savepoint nesting to grow tx_dirty_stack > initial 4 cap */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(1, obs_users.calls);
  ASSERT_EQ(0, obs_kv.calls);
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(2, obs_users.calls);
  ASSERT_EQ(1, obs_kv.calls);
  ASSERT_EQ(2, obs_multi.calls);
  ASSERT_EQ(3u, obs_multi.matched_total);

  /* Outer rollback discards committed inner savepoint dirty bits */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  u.id = 3;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(user_dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(db));
  ASSERT_EQ(2, obs_users.calls);

  /* run_in_transaction commit & rollback */
  tx_st.dao = user_dao;
  tx_st.id = 4;
  tx_st.return_err = CFC_OK;
  ASSERT_EQ(CFC_OK,
            cfc_room_db_run_in_transaction(db, room_test_tx_cb, &tx_st));
  ASSERT_EQ(3, obs_users.calls);

  tx_st.id = 5;
  tx_st.return_err = CFC_ERR_VALIDATION;
  ASSERT_EQ(CFC_ERR_VALIDATION,
            cfc_room_db_run_in_transaction(db, room_test_tx_cb, &tx_st));
  ASSERT_EQ(3, obs_users.calls);

  /* Dynamic >64 tables registered WHILE inside an active transaction! */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(db));
  for (i = 0u; i < 75u; ++i) {
    rc = cfc_sprintf_s(dyn_name, sizeof(dyn_name), "dyn_tbl_" CFC_SIZE_FMT,
                       CFC_CAST_SIZE(i));
    ASSERT_EQ(CFC_OK, rc);
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_register_table(db, dyn_name, NULL));
  }
  tbl_cnt = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_count(db, &tbl_cnt));
  ASSERT(tbl_cnt >= 77u);

  watch_wide[0] = "dyn_tbl_0";
  watch_wide[1] = "dyn_tbl_72";
  memset(&obs_multi, 0, sizeof(obs_multi));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_unsubscribe(db, sub_multi));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(db, watch_wide, 2u,
                                                    room_test_obs_cb,
                                                    &obs_multi, &sub_multi));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_tables(db, watch_wide, 2u));
  ASSERT_EQ(CFC_OK, cfc_room_db_commit_transaction(db));
  ASSERT_EQ(1, obs_multi.calls);
  ASSERT_EQ(2u, obs_multi.matched_total);

  /* Cross-unsubscribe during notification callback + observer error */
  obs_users.unsub_other_id = sub_multi;
  watch_both[0] = "users";
  watch_both[1] = "dyn_tbl_72";
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_notify_tables(db, watch_both, 2u));
  ASSERT_EQ(1, obs_multi.calls);

  obs_users.return_err = CFC_ERR_IO;
  ASSERT_EQ(CFC_ERR_IO, cfc_room_invalidation_notify_table(db, "users"));
  obs_users.return_err = CFC_OK;

  /* UI dispatcher failure */
  ui_st.fail_dispatch = 1;
  ASSERT_EQ(CFC_ERR_SYNC, cfc_room_invalidation_notify_table(db, "users"));
  ui_st.fail_dispatch = 0;

  ASSERT_EQ(CFC_OK, cfc_effect_destroy(&ver_eff));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&kv_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  ASSERT_EQ(CFC_OK, cfc_signal_graph_destroy(&graph));
  PASS();
}

/* ========================================================================== */
/* Suite 3: Complete DAO CRUD, Live Observed Queries & Snapshot Export/Import */
/* ========================================================================== */

/** @brief Tests every DAO CRUD/batch/upsert/optimistic/query API and live
 * observe_by_id_int32 / observe_all reactive signals. */
TEST test_room_dao_crud_and_live_observed_queries(void) {
  cfc_room_db_t *db;
  cfc_room_db_t *got_db;
  const c_orm_table_meta_t *got_meta;
  cfc_room_dao_t *user_dao;
  cfc_room_dao_t *kv_dao;
  cfc_room_dao_t *cnt_dao;
  cfc_room_dao_t *extra_dao;
  c_orm_table_meta_t bad_meta;
  room_user_t u_batch[3];
  room_user_t u;
  room_user_t out_u;
  room_kv_t kv;
  room_kv_t out_kv;
  room_counter_t c;
  const char *partial_cols[1];
  cfc_room_array_t arr;
  cfc_bool_e ex;
  size_t cnt;
  cfc_signal_t *live_u1;
  cfc_signal_t *live_all_users;
  cfc_signal_t *live_c1;
  cfc_signal_t *live_all_cnt;
  cfc_signal_t *extra_obs[5];
  cfc_signal_payload_u pay;
  cfc_room_array_t *live_arr;
  size_t i;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_users_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_kv_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, g_counters_ddl));

  /* DAO validation & helper NULL checks */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_entity_free_fields(NULL, &u));
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_room_user_meta, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_array_free(NULL, &arr));
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_room_user_meta, NULL));
  memset(&arr, 0, sizeof(arr));
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_room_user_meta, &arr));

  user_dao = NULL;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_create(db, &g_room_user_meta, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_create(NULL, &g_room_user_meta, &user_dao));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_create(db, NULL, &user_dao));
  memset(&bad_meta, 0, sizeof(bad_meta));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_create(db, &bad_meta, &user_dao));
  bad_meta.name = "";
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_create(db, &bad_meta, &user_dao));
  bad_meta.name = "bad";
  bad_meta.struct_size = 0u;
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_create(db, &bad_meta, &user_dao));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_destroy(NULL));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));

  /* Create 4 DAOs to exercise doubly-linked list middle/head/tail removal */
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_user_meta, &user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_counter_meta, &cnt_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_counter_meta, &extra_dao));
  /* Destroy middle DAO (kv_dao) then recreate */
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&kv_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_room_kv_meta, &kv_dao));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_get_db(NULL, &got_db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_get_db(user_dao, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_dao_get_db(user_dao, &got_db));
  ASSERT(got_db == db);
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_get_meta(NULL, &got_meta));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_get_meta(user_dao, NULL));
  ASSERT_EQ(CFC_OK, cfc_room_dao_get_meta(user_dao, &got_meta));
  ASSERT(got_meta == &g_room_user_meta);

  /* DAO CRUD parameter validation */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_insert(NULL, &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_insert(user_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_insert_batch(NULL, u_batch, 1u, 0u));
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert_batch(user_dao, NULL, 0u, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_insert_batch(user_dao, NULL, 2u, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_upsert(NULL, &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_upsert(user_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_upsert_batch(NULL, u_batch, 1u, 0u));
  ASSERT_EQ(CFC_OK, cfc_room_dao_upsert_batch(user_dao, NULL, 0u, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_upsert_batch(user_dao, NULL, 2u, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update(NULL, &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update(user_dao, NULL));
  partial_cols[0] = "age";
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_update_partial(NULL, &u, partial_cols, 1u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_update_partial(user_dao, NULL, partial_cols, 1u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update_partial(user_dao, &u, NULL, 1u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_update_partial(user_dao, &u, partial_cols, 0u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update_optimistic(NULL, "version", &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update_optimistic(user_dao, NULL, &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_update_optimistic(user_dao, "", &u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_update_optimistic(user_dao, "version", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete(NULL, &u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete(user_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete_by_id_int32(NULL, 1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete_by_id_string(NULL, "k"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete_by_id_string(kv_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_delete_all(NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_by_id_int32(NULL, 1, &out_u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_by_id_int32(user_dao, 1, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_by_id_string(NULL, "k", &out_kv));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_by_id_string(kv_dao, NULL, &out_kv));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_by_id_string(kv_dao, "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_one_by_string(NULL, "name", "A", &out_u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_one_by_string(user_dao, NULL, "A", &out_u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_one_by_string(user_dao, "", "A", &out_u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_one_by_string(user_dao, "name", NULL, &out_u));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_find_one_by_string(user_dao, "name", "A", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_all(NULL, &arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_all(user_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_paginated(NULL, 2u, 0u, &arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_find_paginated(user_dao, 2u, 0u, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_select_raw(NULL, "SELECT 1", &arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_select_raw(user_dao, NULL, &arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_select_raw(user_dao, "", &arr));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_select_raw(user_dao, "SELECT 1", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_exists_int32(NULL, 1, &ex));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_exists_int32(user_dao, 1, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_exists_string(NULL, "k", &ex));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_exists_string(kv_dao, NULL, &ex));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_exists_string(kv_dao, "k", NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_count(NULL, &cnt));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_count(user_dao, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_observe_by_id_int32(user_dao, 1, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_observe_by_id_int32(NULL, 1, NULL, &live_u1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_observe_all(user_dao, NULL, NULL));
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_dao_observe_all(NULL, NULL, &live_all_users));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_unobserve(NULL, live_u1));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_unobserve(user_dao, NULL));

  /* Attach live observed signals BEFORE inserting rows! */
  live_u1 = NULL;
  live_all_users = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_observe_by_id_int32(
                        user_dao, 1, room_user_entity_dtor, &live_u1));
  ASSERT_EQ(CFC_OK, cfc_room_dao_observe_all(user_dao, room_user_array_dtor,
                                             &live_all_users));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_u1, &pay));
  ASSERT(pay.ptr_val == NULL);
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_all_users, &pay));
  live_arr = (cfc_room_array_t *)pay.ptr_val;
  ASSERT(live_arr != NULL);
  ASSERT_EQ(0u, live_arr->length);

  /* Flat struct default destructors + >4 observed queries growth */
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_observe_by_id_int32(cnt_dao, 1, NULL, &live_c1));
  ASSERT_EQ(CFC_OK, cfc_room_dao_observe_all(cnt_dao, NULL, &live_all_cnt));
  for (i = 0u; i < 5u; ++i) {
    ASSERT_EQ(CFC_OK, cfc_room_dao_observe_by_id_int32(
                          cnt_dao, (int32_t)(i + 10u), NULL, &extra_obs[i]));
  }
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_dao_unobserve(user_dao, live_c1));
  ASSERT_EQ(CFC_OK, cfc_room_dao_unobserve(cnt_dao, extra_obs[2]));

  c.id = 1;
  c.tally = 100;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(cnt_dao, &c));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_c1, &pay));
  ASSERT(pay.ptr_val != NULL);
  ASSERT_EQ(100, ((room_counter_t *)pay.ptr_val)->tally);
  c.tally = 250;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(cnt_dao, &c));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_c1, &pay));
  ASSERT_EQ(250, ((room_counter_t *)pay.ptr_val)->tally);
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete(cnt_dao, &c));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_c1, &pay));
  ASSERT(pay.ptr_val == NULL);

  /* Batch insert 3 users */
  memset(u_batch, 0, sizeof(u_batch));
  u_batch[0].id = 1;
  u_batch[0].name = (char *)"Ada";
  u_batch[0].age = 36;
  u_batch[0].version = 1;
  u_batch[1].id = 2;
  u_batch[1].name = (char *)"Grace";
  u_batch[1].age = 45;
  u_batch[1].version = 1;
  u_batch[2].id = 3;
  u_batch[2].name = (char *)"Margaret";
  u_batch[2].age = 33;
  u_batch[2].version = 1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert_batch(user_dao, u_batch, 3u, 2u));

  /* Duplicate PK insert fails */
  ASSERT(cfc_room_dao_insert(user_dao, &u_batch[0]) != CFC_OK);

  /* Live signals updated automatically! */
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_u1, &pay));
  ASSERT(pay.ptr_val != NULL);
  ASSERT_STR_EQ("Ada", ((room_user_t *)pay.ptr_val)->name);
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_all_users, &pay));
  ASSERT_EQ(3u, ((cfc_room_array_t *)pay.ptr_val)->length);

  /* Upsert & upsert_batch */
  u_batch[0].age = 37;
  ASSERT_EQ(CFC_OK, cfc_room_dao_upsert(user_dao, &u_batch[0]));
  u_batch[1].age = 46;
  u_batch[2].age = 34;
  ASSERT_EQ(CFC_OK, cfc_room_dao_upsert_batch(user_dao, &u_batch[1], 2u, 0u));

  /* Partial update & optimistic update */
  u = u_batch[0];
  u.age = 40;
  partial_cols[0] = "age";
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_update_partial(user_dao, &u, partial_cols, 1u));

  u.age = 41;
  u.version = 2;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update_optimistic(user_dao, "version", &u));
  /* Stale version 2 fails with CFC_ERR_CONFLICT */
  ASSERT_EQ(CFC_ERR_CONFLICT,
            cfc_room_dao_update_optimistic(user_dao, "version", &u));
  /* Invalid version column name fails with CFC_ERR_VALIDATION */
  ASSERT_EQ(CFC_ERR_VALIDATION,
            cfc_room_dao_update_optimistic(user_dao, "no_such_col", &u));

  /* Queries: exists, count, find_by_id, find_one_by_string, paginated, raw */
  ex = CFC_FALSE;
  ASSERT_EQ(CFC_OK, cfc_room_dao_exists_int32(user_dao, 1, &ex));
  ASSERT_EQ(CFC_TRUE, ex);
  ASSERT_EQ(CFC_OK, cfc_room_dao_exists_int32(user_dao, 999, &ex));
  ASSERT_EQ(CFC_FALSE, ex);
  cnt = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(user_dao, &cnt));
  ASSERT_EQ(3u, cnt);

  memset(&out_u, 0, sizeof(out_u));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_room_dao_find_by_id_int32(user_dao, 999, &out_u));
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_find_one_by_string(user_dao, "name", "Grace", &out_u));
  ASSERT_EQ(2, out_u.id);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_room_user_meta, &out_u));

  memset(&arr, 0, sizeof(arr));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_all(user_dao, &arr));
  ASSERT_EQ(3u, arr.length);
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_room_user_meta, &arr));

  ASSERT_EQ(CFC_OK, cfc_room_dao_find_paginated(user_dao, 2u, 1u, &arr));
  ASSERT_EQ(2u, arr.length);
  ASSERT_EQ(2, ((room_user_t *)arr.data)[0].id);
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_room_user_meta, &arr));

  ASSERT_EQ(CFC_OK,
            cfc_room_dao_select_raw(
                user_dao,
                "SELECT id, name, age, version FROM users WHERE age >= 40",
                &arr));
  ASSERT_EQ(2u, arr.length);
  ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_room_user_meta, &arr));

  /* Delete by id int32 & delete_all */
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(user_dao, 1));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_u1, &pay));
  ASSERT(pay.ptr_val == NULL);
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_all(user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(user_dao, &cnt));
  ASSERT_EQ(0u, cnt);

  /* String PK DAO operations */
  kv.id = (char *)"theme";
  kv.val = (char *)"dark";
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(kv_dao, &kv));
  ASSERT_EQ(CFC_OK, cfc_room_dao_exists_string(kv_dao, "theme", &ex));
  ASSERT_EQ(CFC_TRUE, ex);
  ASSERT_EQ(CFC_OK, cfc_room_dao_exists_string(kv_dao, "missing", &ex));
  ASSERT_EQ(CFC_FALSE, ex);
  memset(&out_kv, 0, sizeof(out_kv));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_string(kv_dao, "theme", &out_kv));
  ASSERT_STR_EQ("dark", out_kv.val);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_room_kv_meta, &out_kv));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_room_dao_find_by_id_string(kv_dao, "missing", &out_kv));
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_string(kv_dao, "theme"));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_room_dao_find_by_id_string(kv_dao, "theme", &out_kv));

  /* Close DB BEFORE destroying remaining DAOs to verify safe out-of-order
   * detachment */
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&extra_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_insert(user_dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&user_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&kv_dao));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&cnt_dao));
  PASS();
}

/** @brief Tests portable snapshot export_file and import_file across :memory:
 * databases including views, indexes, foreign keys, and live observer refresh.
 */
TEST test_room_snapshot_export_and_import(void) {
  const char *snap_path = "cfc_test_room_snapshot.sqlite";
  cfc_room_config_t cfg;
  cfc_room_db_t *src_db;
  cfc_room_db_t *dst_db;
  cfc_room_dao_t *src_dao;
  cfc_room_dao_t *dst_dao;
  cfc_signal_t *live_all;
  cfc_signal_payload_u pay;
  room_user_t u;
  size_t cnt;

  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(snap_path));

  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_export_file(NULL, snap_path));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_import_file(NULL, snap_path));

  memset(&cfg, 0, sizeof(cfg));
  cfg.db_path = ":memory:";
  cfg.enable_foreign_keys = CFC_TRUE;

  src_db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &src_db));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_export_file(src_db, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_export_file(src_db, ""));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_import_file(src_db, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_db_import_file(src_db, ""));
  ASSERT_EQ(CFC_ERR_NOT_FOUND,
            cfc_room_db_import_file(src_db, "nonexistent_cfc_snap_xyz.db"));

  /* Cannot export or import while inside an active transaction */
  ASSERT_EQ(CFC_OK, cfc_room_db_begin_transaction(src_db));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_export_file(src_db, snap_path));
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_db_import_file(src_db, snap_path));
  ASSERT_EQ(CFC_OK, cfc_room_db_rollback_transaction(src_db));

  ASSERT_EQ(CFC_OK, cfc_room_db_execute(src_db, g_users_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(
                        src_db, "CREATE INDEX idx_users_age ON users (age);"));
  ASSERT_EQ(CFC_OK,
            cfc_room_db_execute(
                src_db,
                "CREATE VIEW v_senior_users AS SELECT id FROM users WHERE age "
                ">= 30;"));
  /* Verify import_file handles >175-char table identifiers without buffer
   * truncation or overflow when building INSERT INTO main.<q> SELECT * FROM
   * _cfc_import_src.<q> */
  ASSERT_EQ(CFC_OK,
            cfc_room_db_execute(
                src_db,
                "CREATE TABLE "
                "long_snapshot_table_name_0123456789_0123456789_0123456789_"
                "0123456789_0123456789_0123456789_0123456789_0123456789_"
                "0123456789_0123456789_0123456789_0123456789_0123456789_"
                "0123456789_end (id INTEGER PRIMARY KEY);"));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(src_db, &g_room_user_meta, &src_dao));

  memset(&u, 0, sizeof(u));
  u.id = 7;
  u.name = (char *)"Linus";
  u.age = 54;
  u.version = 1;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(src_dao, &u));

  /* Export twice to test overwriting an existing destination file */
  ASSERT_EQ(CFC_OK, cfc_room_db_export_file(src_db, snap_path));
  u.id = 8;
  u.name = (char *)"Ken";
  u.age = 81;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(src_dao, &u));
  ASSERT_EQ(CFC_OK, cfc_room_db_export_file(src_db, snap_path));

  /* Open destination :memory: DB with pre-existing table & view to verify
   * clean drop + import + live observer refresh! */
  dst_db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &dst_db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(dst_db, g_users_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(dst_db, g_counters_ddl));
  ASSERT_EQ(CFC_OK,
            cfc_room_db_execute(
                dst_db, "CREATE VIEW v_old AS SELECT id FROM counters;"));
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(dst_db, &g_room_user_meta, &dst_dao));

  live_all = NULL;
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_observe_all(dst_dao, room_user_array_dtor, &live_all));
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_all, &pay));
  ASSERT_EQ(0u, ((cfc_room_array_t *)pay.ptr_val)->length);

  ASSERT_EQ(CFC_OK, cfc_room_db_import_file(dst_db, snap_path));
  cnt = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dst_dao, &cnt));
  ASSERT_EQ(2u, cnt);
  ASSERT_EQ(CFC_OK, cfc_signal_peek(live_all, &pay));
  ASSERT_EQ(2u, ((cfc_room_array_t *)pay.ptr_val)->length);

  /* Also test import into a DB with 0 tracked tables (notify_all empty path) */
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dst_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&dst_db));
  ASSERT_EQ(CFC_OK, cfc_room_db_open(&cfg, &dst_db));
  ASSERT_EQ(CFC_OK, cfc_room_db_import_file(dst_db, snap_path));

  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&src_dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&src_db));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&dst_db));
  ASSERT_EQ(CFC_OK, room_cleanup_temp_file_destroy(snap_path));
  PASS();
}

/** @brief Room core test suite definition. */
SUITE(room_core_suite) {
  RUN_TEST(test_room_helpers_and_validation);
  RUN_TEST(test_room_migrations_and_destructive_fallback);
  RUN_TEST(test_room_transactions_and_invalidation);
  RUN_TEST(test_room_dao_crud_and_live_observed_queries);
  RUN_TEST(test_room_snapshot_export_and_import);
}
#endif

SUITE_EXTERN(room_core_faults_suite);

/**
 * @brief Main test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 on all tests passing, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(room_core_suite);
  RUN_SUITE(room_core_faults_suite);
  GREATEST_MAIN_END();
}
