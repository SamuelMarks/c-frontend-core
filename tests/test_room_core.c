/**
 * @file test_room_core.c
 * @brief Exhaustive greatest.h unit, migration, nested savepoint,
 * InvalidationTracker, DAO CRUD, live observed query, snapshot export/import,
 * mock c_orm_driver_vtable_t, mutex fault, and OOM branch tests for Phase 5.
 */

/* clang-format off */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "greatest.h"
#include "c_orm_api.h"
#include "c_orm_inline_macros.h"
#include "c_orm_sqlite.h"
#include "cfs/cfs.h"
#include "cfc/cfc.h"
#include "../src/room_internal.h"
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

/**
 * @brief Integer-PK user test entity with string column and optimistic version.
 */
typedef struct room_user {
  /** @brief Integer primary key. */
  int32_t id;
  /** @brief Heap/borrowed user display name. */
  char *name;
  /** @brief User age in years. */
  int32_t age;
  /** @brief Optimistic concurrency version counter. */
  int32_t version;
} room_user_t;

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

static const c_orm_table_meta_t g_room_user_meta = C_ORM_DEFINE_MODEL(
    "users", g_room_user_cols, 4u, sizeof(room_user_t),
    "SELECT id, name, age, version FROM users ORDER BY id ASC",
    "SELECT id, name, age, version FROM users WHERE id = ?",
    "INSERT INTO users (id, name, age, version) VALUES (?, ?, ?, ?)",
    "UPDATE users SET id = ?, name = ?, age = ?, version = ? WHERE id = ?",
    "DELETE FROM users WHERE id = ?",
    "SELECT id, name, age, version FROM users WHERE id = ?", false, 0u, 0u,
    NULL, 0u);

/**
 * @brief String-PK key-value test entity.
 */
typedef struct room_kv {
  /** @brief String primary key. */
  char *id;
  /** @brief String payload value. */
  char *val;
} room_kv_t;

static const c_orm_column_meta_t g_room_kv_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_STRING, offsetof(room_kv_t, id), true,
                        false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("val", C_ORM_TYPE_STRING, offsetof(room_kv_t, val),
                        false, true, NULL, false, false)};

static const c_orm_table_meta_t g_room_kv_meta = C_ORM_DEFINE_MODEL(
    "kv_items", g_room_kv_cols, 2u, sizeof(room_kv_t),
    "SELECT id, val FROM kv_items ORDER BY id ASC",
    "SELECT id, val FROM kv_items WHERE id = ?",
    "INSERT INTO kv_items (id, val) VALUES (?, ?)",
    "UPDATE kv_items SET id = ?, val = ? WHERE id = ?",
    "DELETE FROM kv_items WHERE id = ?",
    "SELECT id, val FROM kv_items WHERE id = ?", false, 0u, 0u, NULL, 0u);

/**
 * @brief Flat scalar struct entity (no owned heap columns) for default signal
 * destructor coverage.
 */
typedef struct room_counter {
  /** @brief Integer primary key. */
  int32_t id;
  /** @brief Integer counter value. */
  int32_t tally;
} room_counter_t;

static const c_orm_column_meta_t g_room_counter_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT32, offsetof(room_counter_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("tally", C_ORM_TYPE_INT32,
                        offsetof(room_counter_t, tally), false, false, NULL,
                        false, false)};

static const c_orm_table_meta_t g_room_counter_meta = C_ORM_DEFINE_MODEL(
    "counters", g_room_counter_cols, 2u, sizeof(room_counter_t),
    "SELECT id, tally FROM counters ORDER BY id ASC",
    "SELECT id, tally FROM counters WHERE id = ?",
    "INSERT INTO counters (id, tally) VALUES (?, ?)",
    "UPDATE counters SET id = ?, tally = ? WHERE id = ?",
    "DELETE FROM counters WHERE id = ?",
    "SELECT id, tally FROM counters WHERE id = ?", false, 0u, 0u, NULL, 0u);

static const char *g_users_ddl =
    "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, age INTEGER NOT "
    "NULL, version INTEGER NOT NULL);";

static const char *g_kv_ddl =
    "CREATE TABLE kv_items (id TEXT PRIMARY KEY, val TEXT);";

static const char *g_counters_ddl =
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
static CFC_NO_DISCARD cfc_error_e
room_user_entity_dtor(cfc_signal_payload_u val) {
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
static CFC_NO_DISCARD cfc_error_e
room_user_array_dtor(cfc_signal_payload_u val) {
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
 * @brief Custom test allocator state.
 */
typedef struct room_test_alloc_ctx {
  /** @brief Count of malloc calls. */
  int malloc_count;
  /** @brief Count of realloc calls. */
  int realloc_count;
  /** @brief Count of free calls. */
  int free_count;
} room_test_alloc_ctx_t;

/**
 * @brief Custom malloc wrapper forwarding to stdlib malloc.
 * @param ctx Pointer to room_test_alloc_ctx_t.
 * @param size Byte count.
 * @param out_ptr Output pointer.
 * @return CFC_OK or CFC_ERR_NOMEM.
 */
static CFC_NO_DISCARD cfc_error_e room_custom_malloc(void *ctx, size_t size,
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
static CFC_NO_DISCARD cfc_error_e room_custom_realloc(void *ctx, void *ptr,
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
static CFC_NO_DISCARD cfc_error_e room_custom_free(void *ctx, void *ptr) {
  room_test_alloc_ctx_t *st;
  st = (room_test_alloc_ctx_t *)ctx;
  st->free_count += 1;
  free(ptr);
  return CFC_OK;
}

/**
 * @brief Observer tracking state for InvalidationTracker tests.
 */
typedef struct room_obs_log {
  /** @brief Number of callback invocations. */
  int calls;
  /** @brief Total matched table names across invocations. */
  size_t matched_total;
  /** @brief Copy of last first invalidated table name. */
  char last_first[64];
  /** @brief Optional subscription ID to unsubscribe when invoked. */
  uint64_t unsub_other_id;
  /** @brief Error code to return from callback. */
  cfc_error_e return_err;
} room_obs_log_t;

/**
 * @brief InvalidationTracker test callback recording invocations and optionally
 * unsubscribing a sibling observer or returning an error.
 * @param db Owning Room database.
 * @param invalidated_tables Invalidated table names.
 * @param num_tables Number of invalidated tables.
 * @param userdata Pointer to room_obs_log_t.
 * @return Configured return_err.
 */
static CFC_NO_DISCARD cfc_error_e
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
 * @brief UI dispatcher tracking context.
 */
typedef struct room_ui_ctx {
  /** @brief Count of dispatched tasks. */
  int dispatch_calls;
  /** @brief When non-zero, fail dispatch before running task. */
  int fail_dispatch;
  /** @brief When non-zero, reset mock mutex fault prior to running task. */
  int reset_mock_mutex;
} room_ui_ctx_t;

/**
 * @brief Test UI dispatcher callback.
 * @param task Task function.
 * @param task_arg Task argument.
 * @param ui_ctx Pointer to room_ui_ctx_t.
 * @return CFC_ERR_SYNC if fail_dispatch != 0, else task result.
 */
static CFC_NO_DISCARD cfc_error_e
room_test_dispatch_fn(cfc_dispatch_task_fn task, void *task_arg, void *ui_ctx) {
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
 * @brief Transaction body test state.
 */
typedef struct room_tx_ctx {
  /** @brief DAO to insert into inside transaction. */
  cfc_room_dao_t *dao;
  /** @brief ID to insert. */
  int32_t id;
  /** @brief Error code to return after inserting. */
  cfc_error_e return_err;
} room_tx_ctx_t;

/**
 * @brief Transaction callback inserting a user and returning return_err.
 * @param db Active Room DB.
 * @param userdata Pointer to room_tx_ctx_t.
 * @return Configured return_err.
 */
static CFC_NO_DISCARD cfc_error_e room_test_tx_cb(cfc_room_db_t *db,
                                                  void *userdata) {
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
 * @brief Reactive effect counter state for signal observation tests.
 */
typedef struct room_effect_state {
  /** @brief Watched INT64 version signal (optional). */
  cfc_signal_t *ver_sig;
  /** @brief Last observed INT64 version. */
  int64_t last_ver;
  /** @brief Number of effect executions. */
  int runs;
} room_effect_state_t;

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
static CFC_NO_DISCARD cfc_error_e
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
static CFC_NO_DISCARD cfc_error_e room_write_temp_file(const char *utf8_path,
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

/** @brief Room core test suite definition. */
SUITE(room_core_suite) {
  RUN_TEST(test_room_helpers_and_validation);
  RUN_TEST(test_room_migrations_and_destructive_fallback);
  RUN_TEST(test_room_transactions_and_invalidation);
  RUN_TEST(test_room_dao_crud_and_live_observed_queries);
  RUN_TEST(test_room_snapshot_export_and_import);
  RUN_TEST(test_room_mock_orm_driver_faults);
  RUN_TEST(test_room_mutex_and_oom_faults);
  RUN_TEST(test_room_exhaustive_branch_sweeps);
  RUN_TEST(test_room_async_ui_dispatch_and_tx_post_commit);
}
#endif

GREATEST_MAIN_DEFS();

/**
 * @brief Main test runner entry point.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return 0 on all tests passing, non-zero otherwise.
 */
int main(int argc, char **argv) {
  GREATEST_MAIN_BEGIN();
  RUN_SUITE(room_core_suite);
  GREATEST_MAIN_END();
}
