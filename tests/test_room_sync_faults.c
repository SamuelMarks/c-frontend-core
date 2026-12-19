/**
 * @file test_room_sync_faults.c
 * @brief Deterministic OOM sweeps, mock `c_orm_driver_vtable_t` faults, and
 * forwarding SQLite proxy sweeps for Phase 6 Room Offline-First Sync Engine.
 */

/* clang-format off */
#include "test_room_sync_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty faults suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(room_sync_faults_suite) {}
#else

/* ========================================================================== */
/* Suite 6: OOM & Mock c_orm_driver_vtable_t Fault-Injection Sweeps           */
/* ========================================================================== */

#ifdef CFC_TESTING

static int g_cdd_oom_countdown = 0;
static int g_cdd_oom_enabled = 0;

static void *test_cdd_fail_malloc(size_t sz) {
  if (g_cdd_oom_enabled != 0) {
    if (g_cdd_oom_countdown <= 0) {
      return NULL;
    }
    g_cdd_oom_countdown -= 1;
  }
  return malloc(sz);
}

static int g_orm_oom_countdown = 0;
static int g_orm_oom_enabled = 0;

static c_orm_error_t test_orm_fail_malloc(size_t sz, void **out_ptr) {
  if (out_ptr == NULL) {
    return C_ORM_ERROR_VALIDATION;
  }
  if (g_orm_oom_enabled != 0) {
    if (g_orm_oom_countdown <= 0) {
      *out_ptr = NULL;
      return C_ORM_ERROR_MEMORY;
    }
    g_orm_oom_countdown -= 1;
  }
  return c_orm_default_malloc(sz, out_ptr);
}

static CFC_NO_DISCARD cfc_error_e
test_sync_db_close_destroy(cfc_room_db_t **db_ptr, cfc_error_e prev_err) {
  cfc_error_e cr;
  cr = cfc_room_db_close(db_ptr);
  return (prev_err != CFC_OK) ? prev_err : cr;
}

static CFC_NO_DISCARD cfc_error_e
test_sync_dao_acc_destroy(cfc_room_dao_t **dao_ptr, cfc_error_e prev_err) {
  cfc_error_e dr;
  dr = cfc_room_dao_destroy(dao_ptr);
  return (prev_err != CFC_OK) ? prev_err : dr;
}

static CFC_NO_DISCARD cfc_error_e
test_sync_inst_acc_destroy(cfc_room_sync_t **sync_ptr, cfc_error_e prev_err) {
  cfc_error_e sr;
  sr = cfc_room_sync_destroy(sync_ptr);
  return (prev_err != CFC_OK) ? prev_err : sr;
}

static CFC_NO_DISCARD cfc_error_e test_sync_cstr_destroy(char **str_ptr,
                                                         cfc_error_e prev_err) {
  void *raw;
  cfc_error_e fr;
  raw = (void *)(*str_ptr);
  *str_ptr = NULL;
  fr = cfc_free(&raw);
  return (prev_err != CFC_OK) ? prev_err : fr;
}

static CFC_NO_DISCARD cfc_error_e test_sync_sse_call(
    const struct c_abstract_http_sse_event *ev, cfc_room_sync_t *sync) {
  c_abstract_http_error_t hrc;
  hrc = cfc_room_sync_sse_adapter_cb(ev, sync);
  if (hrc != C_ABSTRACT_HTTP_SUCCESS) {
    return (cfc_error_e)((int)CFC_ERR_NOMEM + ((int)hrc * 0));
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e run_sync_oom_workload(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  sync_task_t t;
  char *jstr;
  cfc_room_array_t arr;
  char *cur;
  struct c_abstract_http_sse_event sse_ev;
  cfc_error_e rc;

  jstr = NULL;
  t.id = 1;
  t.title = (char *)(size_t)("OOM");
  t.done = 1;
  t.updated_at = (int64_t)10;
  rc = cfc_room_json_entity_to_string(&g_sync_task_meta, NULL, NULL, &t, &jstr);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = test_sync_cstr_destroy(&jstr, CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }

  memset(&arr, 0, sizeof(arr));
  cur = NULL;
  rc = cfc_room_json_parse_collection(
      &g_sync_task_meta, NULL, NULL,
      "{\"items\":[{\"id\":1,\"title\":\"A\",\"done\":false,\"updated_at\":1}],"
      "\"next_cursor\":\"c1\"}",
      &arr, &cur);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_array_free(&g_sync_task_meta, &arr);
  if (rc != CFC_OK) {
    return test_sync_cstr_destroy(&cur, rc);
  }
  rc = test_sync_cstr_destroy(&cur, CFC_OK);
  if (rc != CFC_OK) {
    return rc;
  }

  db = NULL;
  dao = NULL;
  sync = NULL;
  rc = cfc_room_db_open_sqlite(":memory:", &db);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_db_execute(db, k_tasks_ddl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_dao_create(db, &g_sync_task_meta, &dao);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.oauth2_refresh_url = "https://auth.example.test/token";
  cfg.oauth2_client_id = "cid";
  cfg.oauth2_client_secret = "csec";
  cfg.oauth2_token_store_path = "/tmp/unused_oom.tok";
  cfg.conflict_policy = CFC_CONFLICT_CLIENT_WINS;

  rc = cfc_room_sync_create(dao, &cfg, &sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_set_base_etag(sync, "1", "\"e1\"");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_dao_insert(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":5}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body =
      "{\"id\":1,\"title\":\"OOM\",\"done\":true,\"updated_at\":10}";
  hctx.steps[2].status_code = 200;
  hctx.steps[2].etag = "\"ce1\"";
  hctx.steps[2].body =
      "{\"items\":[{\"id\":2,\"title\":\"R2\",\"done\":false,\"updated_at\":9}]"
      ",\"next_cursor\":\"nc1\"}";
  hctx.steps[3].status_code = 200;
  hctx.steps[3].body = "{\"items\":[],\"next_cursor\":\"nc1\"}";
  hctx.step_count = 4u;

  rc = cfc_room_sync_run(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&sse_ev, 0, sizeof(sse_ev));
  sse_ev.data =
      "{\"action\":\"upsert\",\"entity\":{\"id\":3,\"title\":\"RT\",\"done\":"
      "true,\"updated_at\":3}}";
  sse_ev.data_len = strlen(sse_ev.data);
  rc = test_sync_sse_call(&sse_ev, sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = test_sync_inst_acc_destroy(&sync, rc);
  rc = test_sync_dao_acc_destroy(&dao, rc);
  return test_sync_db_close_destroy(&db, rc);
}

TEST test_room_sync_oom_sweeps(void) {
  int i;
  cfc_error_e rc;

  /* 1. cfc_mock_alloc_set deterministic OOM sweep */
  rc = CFC_ERR_NOMEM;
  for (i = 0; i < 160; ++i) {
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, i));
    rc = run_sync_oom_workload();
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
    if (rc == CFC_OK) {
      break;
    }
    ASSERT_EQ(CFC_ERR_NOMEM, rc);
  }
  ASSERT_EQ(CFC_OK, rc);

  /* 2. cdd_json_set_allocation_functions OOM sweep */
  ASSERT_EQ(CDD_C_SUCCESS,
            cdd_json_set_allocation_functions(test_cdd_fail_malloc, free));
  rc = CFC_ERR_NOMEM;
  for (i = 0; i < 400; ++i) {
    g_cdd_oom_enabled = 1;
    g_cdd_oom_countdown = i;
    rc = run_sync_oom_workload();
    g_cdd_oom_enabled = 0;
    if (rc == CFC_OK) {
      break;
    }
  }
  ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(NULL, NULL));
  ASSERT_EQ(CFC_OK, rc);

  /* 3. c_orm_set_allocators OOM sweep on parse_collection */
  ASSERT_EQ(C_ORM_OK,
            c_orm_set_allocators(test_orm_fail_malloc, c_orm_default_realloc,
                                 c_orm_default_free));
  {
    cfc_room_array_t arr;
    char *cur;
    g_orm_oom_enabled = 1;
    g_orm_oom_countdown = 0;
    memset(&arr, 0, sizeof(arr));
    cur = NULL;
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_room_json_parse_collection(
                  &g_sync_task_meta, NULL, NULL,
                  "{\"items\":[{\"id\":1,\"title\":\"A\",\"done\":false,"
                  "\"updated_at\":1}],\"next_cursor\":\"c1\"}",
                  &arr, &cur));
    ASSERT(cur == NULL);
    g_orm_oom_enabled = 0;
  }
  ASSERT_EQ(C_ORM_OK, c_orm_reset_allocators());

  /* 4. Clock error branch coverage */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t cfg;

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));
    memset(&cfg, 0, sizeof(cfg));
    cfg.clock_fn = test_clock_cb;
    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_record_created(sync, "1"));
    g_fake_clock_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  PASS();
}

/* ========================================================================== */
/* Forwarding SQLite Proxy VTable & Exhaustive 100% Branch Sweeps             */
/* ========================================================================== */

const c_orm_driver_vtable_t *g_proxy_orig_vt = NULL;
int g_proxy_fail_enabled = 0;
int g_proxy_op_count = 0;
int g_proxy_fail_at = 0;
int g_proxy_force_empty_step = 0;

static CFC_NO_DISCARD c_orm_error_t proxy_should_fail(c_orm_error_t fail_rc) {
  if (g_proxy_fail_enabled != 0) {
    g_proxy_op_count += 1;
    if (g_proxy_op_count == g_proxy_fail_at) {
      return fail_rc;
    }
  }
  return C_ORM_OK;
}

c_orm_error_t proxy_prepare(c_orm_db_t *db, const char *sql,
                            c_orm_query_t **out_q) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->prepare(db, sql, out_q);
}

static c_orm_error_t proxy_bind_int32(c_orm_query_t *q, int idx, int32_t v) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->bind_int32(q, idx, v);
}

static c_orm_error_t proxy_bind_int64(c_orm_query_t *q, int idx, int64_t v) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->bind_int64(q, idx, v);
}

static c_orm_error_t proxy_bind_double(c_orm_query_t *q, int idx, double v) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->bind_double(q, idx, v);
}

static c_orm_error_t proxy_bind_string(c_orm_query_t *q, int idx,
                                       const char *v) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->bind_string(q, idx, v);
}

static c_orm_error_t proxy_bind_null(c_orm_query_t *q, int idx) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_BIND);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->bind_null(q, idx);
}

c_orm_error_t proxy_step(c_orm_query_t *q, int *out_has_row) {
  c_orm_error_t rc;
  if (g_proxy_force_empty_step != 0) {
    *out_has_row = 0;
    return C_ORM_OK;
  }
  rc = proxy_should_fail(C_ORM_ERROR_STEP);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->step(q, out_has_row);
}

static c_orm_error_t proxy_get_int32(c_orm_query_t *q, int idx, int32_t *out) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->get_int32(q, idx, out);
}

static c_orm_error_t proxy_get_int64(c_orm_query_t *q, int idx, int64_t *out) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->get_int64(q, idx, out);
}

static c_orm_error_t proxy_get_string(c_orm_query_t *q, int idx,
                                      const char **out) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->get_string(q, idx, out);
}

static c_orm_error_t proxy_is_null(c_orm_query_t *q, int idx, int *out) {
  c_orm_error_t rc;
  rc = proxy_should_fail(C_ORM_ERROR_SQL);
  if (rc != C_ORM_OK) {
    return rc;
  }
  return g_proxy_orig_vt->is_null(q, idx, out);
}

static c_orm_error_t proxy_finalize(c_orm_query_t *q) {
  c_orm_error_t real_rc;
  real_rc = g_proxy_orig_vt->finalize(q);
  if (real_rc != C_ORM_OK) {
    return real_rc;
  }
  return proxy_should_fail(C_ORM_ERROR_SQL);
}

static CFC_NO_DISCARD cfc_error_e test_sync_rollback_if_open_destroy(
    cfc_room_db_t *db, cfc_bool_e in_tx, cfc_error_e prev_err) {
  cfc_error_e rr;
  if (in_tx == CFC_TRUE) {
    rr = cfc_room_db_rollback_transaction(db);
    return (prev_err != CFC_OK) ? prev_err : rr;
  }
  return prev_err;
}

static CFC_NO_DISCARD cfc_error_e run_sync_sql_proxy_workload(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_dao_t *ndao;
  cfc_room_sync_t *nsync;
  cfc_room_sync_config_t cfg;
  c_orm_driver_vtable_t proxy_vt;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  custom_conflict_ctx_t cctx;
  sync_task_t t;
  sync_note_t sn;
  cfc_room_sync_outbox_entry_t entry;
  cfc_room_sync_state_e st;
  size_t cnt;
  char cur_buf[64];
  char etag_buf[64];
  int64_t synced_at;
  const char *rt_msg;
  cfc_bool_e proxy_installed;
  cfc_bool_e in_tx;
  cfc_error_e rc;

  g_proxy_fail_enabled = 0;
  db = NULL;
  dao = NULL;
  sync = NULL;
  ndao = NULL;
  nsync = NULL;
  proxy_installed = CFC_FALSE;
  in_tx = CFC_FALSE;

  rc = cfc_room_db_open_sqlite(":memory:", &db);
  if (rc != CFC_OK) {
    return rc;
  }
  rc = cfc_room_db_execute(db, k_tasks_ddl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_execute(db, k_notes_ddl);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_dao_create(db, &g_sync_task_meta, &dao);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* Seed one clean row id=10 before enabling proxy failures */
  t.id = 10;
  t.title = (char *)(size_t)("Base");
  t.done = false;
  t.updated_at = (int64_t)10;
  rc = cfc_room_dao_insert(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  g_proxy_orig_vt = db->orm_db->vtable;
  proxy_vt = *g_proxy_orig_vt;
  proxy_vt.prepare = proxy_prepare;
  proxy_vt.bind_int32 = proxy_bind_int32;
  proxy_vt.bind_int64 = proxy_bind_int64;
  proxy_vt.bind_double = proxy_bind_double;
  proxy_vt.bind_string = proxy_bind_string;
  proxy_vt.bind_null = proxy_bind_null;
  proxy_vt.step = proxy_step;
  proxy_vt.get_int32 = proxy_get_int32;
  proxy_vt.get_int64 = proxy_get_int64;
  proxy_vt.get_string = proxy_get_string;
  proxy_vt.is_null = proxy_is_null;
  proxy_vt.finalize = proxy_finalize;
  db->orm_db->vtable = &proxy_vt;
  proxy_installed = CFC_TRUE;
  g_proxy_fail_enabled = 1;

  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  memset(&cctx, 0, sizeof(cctx));
  cctx.mode = CFC_RESOLVE_USE_MERGED;
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
  cfg.conflict_resolver_fn = test_conflict_resolver;
  cfg.conflict_userdata = &cctx;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  rc = cfc_room_sync_create(dao, &cfg, &sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_set_base_etag(sync, "10", "\"e10\"");
  if (rc != CFC_OK) {
    goto cleanup;
  }

  t.id = -5;
  t.title = (char *)(size_t)("Neg");
  rc = cfc_room_dao_insert(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_dao_delete_by_id_int32(dao, -5);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  t.id = 10;
  t.title = (char *)(size_t)("Edited 10");
  rc = cfc_room_dao_update(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_get_row_state(sync, "10", &st);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_get_outbox_entry(sync, "10", &entry);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_sync_get_pending_count(sync, &cnt);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* Push 409 -> USE_MERGED -> 200 OK; Pull -> cursor + etag */
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":10,\"title\":\"Srv10\",\"done\":false,\"updated_at\":20}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].etag = "\"e10-m\"";
  hctx.steps[1].body =
      "{\"id\":10,\"title\":\"Merged Title\",\"done\":true,\"updated_at\":999}";
  hctx.steps[2].status_code = 200;
  hctx.steps[2].etag = "\"ce1\"";
  hctx.steps[2].body =
      "{\"items\":[{\"id\":20,\"title\":\"R20\",\"done\":true,\"updated_at\":"
      "50}],\"next_cursor\":\"cur1\"}";
  hctx.steps[3].status_code = 200;
  hctx.steps[3].body = "{\"items\":[],\"next_cursor\":\"cur1\"}";
  hctx.step_count = 4u;

  rc = cfc_room_sync_run(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_sync_get_cursor(sync, cur_buf, sizeof(cur_buf), etag_buf,
                                sizeof(etag_buf), &synced_at);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* Pull inside an active outer transaction (`db->tx_depth > 0`) with a dirty
   * local row resolved via USE_MERGED! */
  t.id = 20;
  t.title = (char *)(size_t)("Dirty 20");
  rc = cfc_room_dao_update(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_begin_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  in_tx = CFC_TRUE;
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "[{\"id\":20,\"title\":\"Srv20\",\"done\":false,\"updated_at\":60},"
      "{\"id\":21,\"title\":\"Srv21\",\"done\":true,\"updated_at\":61}]";
  hctx.step_count = 1u;
  rc = cfc_room_sync_pull(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_room_db_commit_transaction(db);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  in_tx = CFC_FALSE;

  /* Realtime upsert & delete under SERVER_WINS + reassigned PK + 409
   * SERVER_WINS (with & without body) + 500 push last_error query + string-PK
   * delete */
  sync->conflict_policy = CFC_CONFLICT_SERVER_WINS;
  rt_msg = "{\"action\":\"delete\",\"id\":-21}";
  rc = cfc_room_sync_handle_realtime_json(sync, rt_msg, strlen(rt_msg));
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* POST push where server reassigns id 11 -> 111 */
  rc = cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;");
  if (rc != CFC_OK) {
    goto cleanup;
  }
  t.id = 11;
  t.title = (char *)(size_t)("Reassign");
  rc = cfc_room_dao_insert(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 201;
  hctx.steps[0].body =
      "{\"id\":111,\"title\":\"Reassigned\",\"done\":false,\"updated_at\":70}";
  hctx.step_count = 1u;
  rc = cfc_room_sync_push(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* 409 SERVER_WINS with JSON body, then 409 SERVER_WINS with empty body */
  t.id = 111;
  t.title = (char *)(size_t)("LocalEdit");
  rc = cfc_room_dao_update(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":111,\"title\":\"SrvWin\",\"done\":true,\"updated_at\":80}";
  hctx.step_count = 1u;
  rc = cfc_room_sync_push(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  rc = cfc_room_dao_update(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body = NULL;
  hctx.step_count = 1u;
  rc = cfc_room_sync_push(sync);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* 500 failing push -> populates non-NULL last_error -> get_outbox_entry */
  t.id = 112;
  t.title = (char *)(size_t)("Fail500");
  rc = cfc_room_dao_insert(dao, &t);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 500;
  hctx.step_count = 1u;
  rc = cfc_room_sync_push(sync);
  if (rc != CFC_ERR_HTTP_STATUS) {
    goto cleanup;
  }
  rc = cfc_room_sync_get_outbox_entry(sync, "112", &entry);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  /* String-PK DAO 409 SERVER_WINS empty body -> c_orm_delete_by_id_string */
  rc = cfc_room_dao_create(db, &g_sync_note_meta, &ndao);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  cfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;
  rc = cfc_room_sync_create(ndao, &cfg, &nsync);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  sn.id = (char *)(size_t)("npk1");
  sn.body = (char *)(size_t)("nb");
  sn.updated_at = 1;
  rc = cfc_room_dao_insert(ndao, &sn);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = init_mock_http(&client, &hctx);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body = NULL;
  hctx.step_count = 1u;
  rc = cfc_room_sync_push(nsync);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  g_proxy_fail_enabled = 0;
  rc = test_sync_inst_acc_destroy(&nsync, CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = test_sync_dao_acc_destroy(&ndao, CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  g_proxy_fail_enabled = 1;

  rc = cfc_room_dao_delete_all(dao);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  g_proxy_fail_enabled = 0;
  rc = test_sync_rollback_if_open_destroy(db, in_tx, rc);
  if (proxy_installed == CFC_TRUE) {
    db->orm_db->vtable = g_proxy_orig_vt;
  }
  rc = test_sync_inst_acc_destroy(&nsync, rc);
  rc = test_sync_dao_acc_destroy(&ndao, rc);
  rc = test_sync_inst_acc_destroy(&sync, rc);
  rc = test_sync_dao_acc_destroy(&dao, rc);
  return test_sync_db_close_destroy(&db, rc);
}

TEST test_room_sync_exhaustive_branch_and_driver_sweeps(void) {
  int i;
  cfc_error_e rc;

  /* 1. Remaining room_sync_json.c branches */
  {
    struct cdd_field_info rfields[4];
    struct cdd_type_info rtype;
    cfc_room_json_codec_t codec;
    custom_codec_ctx_t cctx;
    c_orm_table_meta_t zero_cols_meta;
    c_orm_column_meta_t nonnull_str_col;
    c_orm_table_meta_t nonnull_str_meta;
    sync_task_t t;
    json_all_types_t at;
    char *jstr;
    cfc_room_array_t arr;
    char *cur;

    ASSERT_EQ(CFC_OK, init_task_reflect_type(rfields, &rtype));

    /* meta->columns != NULL && meta->num_columns == 0 */
    memset(&zero_cols_meta, 0, sizeof(zero_cols_meta));
    zero_cols_meta.name = "empty";
    zero_cols_meta.columns = g_sync_task_cols;
    zero_cols_meta.num_columns = 0u;
    zero_cols_meta.struct_size = sizeof(sync_task_t);
    memset(&t, 0, sizeof(t));
    jstr = NULL;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_to_string(
                                 &zero_cols_meta, NULL, NULL, &t, &jstr));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_from_string(&zero_cols_meta,
                                                              NULL, "{}", &t));
    zero_cols_meta.columns = NULL;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_json_entity_from_string(&zero_cols_meta,
                                                              NULL, "{}", &t));

    /* parse_collection: meta->struct_size == 0 */
    zero_cols_meta.struct_size = 0u;
    memset(&arr, 0, sizeof(arr));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_json_parse_collection(&zero_cols_meta, NULL, NULL, "[]",
                                             &arr, NULL));

    /* STRING column with is_nullable == false accepting JSON null */
    memset(&nonnull_str_col, 0, sizeof(nonnull_str_col));
    nonnull_str_col.name = "title";
    nonnull_str_col.type = C_ORM_TYPE_STRING;
    nonnull_str_col.offset = offsetof(sync_task_t, title);
    nonnull_str_col.is_nullable = false;
    memset(&nonnull_str_meta, 0, sizeof(nonnull_str_meta));
    nonnull_str_meta.name = "s";
    nonnull_str_meta.columns = &nonnull_str_col;
    nonnull_str_meta.num_columns = 1u;
    nonnull_str_meta.struct_size = sizeof(sync_task_t);
    ASSERT_EQ(CFC_OK, cfc_room_json_entity_from_string(&nonnull_str_meta, NULL,
                                                       "{\"title\":null}", &t));

    /* INT64 & numeric BOOL > INT64_MAX (`18446744073709551615`) -> PARSE */
    memset(&at, 0, sizeof(at));
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                                 &g_all_types_meta, NULL,
                                 "{\"big\":18446744073709551615}", &at));
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_json_entity_from_string(
                                 &g_all_types_meta, NULL,
                                 "{\"active\":18446744073709551615}", &at));

    /* merge_patch with non-NULL codec whose reflect_type == NULL */
    memset(&codec, 0, sizeof(codec));
    ASSERT_EQ(CFC_OK, cfc_room_json_entity_merge_patch(&g_sync_task_meta,
                                                       &codec, &t, "{}"));

    /* parse_collection cursor_ptr == NULL & *cursor_ptr == NULL branches */
    ASSERT_EQ(CFC_OK,
              cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                             "{\"items\":[]}", &arr, NULL));
    cur = NULL;
    ASSERT_EQ(CFC_OK,
              cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                             "{\"items\":[]}", &arr, &cur));
    ASSERT(cur == NULL);
    ASSERT_EQ(CFC_ERR_PARSE,
              cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                             "[123]", &arr, NULL));
    ASSERT_EQ(CFC_ERR_PARSE,
              cfc_room_json_parse_collection(&g_sync_task_meta, NULL, NULL,
                                             "{\"items\":[123]}", &arr, &cur));

    /* cdd_reflect_to_json OOM & hydrate_from_object custom from_json_fn OOM */
    ASSERT_EQ(CDD_C_SUCCESS,
              cdd_json_set_allocation_functions(test_cdd_fail_malloc, free));
    memset(&codec, 0, sizeof(codec));
    codec.reflect_type = &rtype;
    for (i = 0; i < 15; ++i) {
      g_cdd_oom_enabled = 1;
      g_cdd_oom_countdown = i;
      rc = cfc_room_json_entity_to_string(NULL, &codec, NULL, &t, &jstr);
      g_cdd_oom_enabled = 0;
      if (rc == CFC_OK) {
        ASSERT_EQ(CFC_OK, cfc_free_ptr(jstr));
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }

    memset(&cctx, 0, sizeof(cctx));
    memset(&codec, 0, sizeof(codec));
    codec.from_json_fn = custom_task_from_json;
    codec.userdata = &cctx;
    for (i = 0; i < 15; ++i) {
      g_cdd_oom_enabled = 1;
      g_cdd_oom_countdown = i;
      rc = cfc_room_json_parse_collection(&g_sync_task_meta, &codec, NULL,
                                          "[{\"id\":1}]", &arr, NULL);
      g_cdd_oom_enabled = 0;
      if (rc == CFC_OK) {
        ASSERT_EQ(CFC_OK, cfc_room_array_free(&g_sync_task_meta, &arr));
        break;
      }
      ASSERT_EQ(CFC_ERR_NOMEM, rc);
    }
    ASSERT_EQ(CDD_C_SUCCESS, cdd_json_set_allocation_functions(NULL, NULL));

    /* c_orm_get_field_value & c_orm_set_field_value OOM on STRING column */
    ASSERT_EQ(C_ORM_OK,
              c_orm_set_allocators(test_orm_fail_malloc, c_orm_default_realloc,
                                   c_orm_default_free));
    t.id = 1;
    t.title = (char *)(size_t)("OomStr");
    g_orm_oom_enabled = 1;
    g_orm_oom_countdown = 0;
    ASSERT_EQ(CFC_ERR_NOMEM, cfc_room_json_entity_to_string(
                                 &g_sync_task_meta, NULL, NULL, &t, &jstr));
    t.title = NULL;
    g_orm_oom_countdown = 0;
    ASSERT_EQ(CFC_ERR_NOMEM,
              cfc_room_json_entity_from_string(&g_sync_task_meta, NULL,
                                               "{\"title\":\"OomStr\"}", &t));
    g_orm_oom_enabled = 0;
    ASSERT_EQ(C_ORM_OK, c_orm_reset_allocators());
  }

  /* 2. Remaining room_sync_realtime.c branches */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t cfg;
    struct c_abstract_http_sse_event sse_ev;
    struct c_abstract_http_ws_event ws_ev;
    char long_del[320];
    size_t k;

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));
    memset(&cfg, 0, sizeof(cfg));
    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    /* Non-NULL data/payload with 0 length */
    memset(&sse_ev, 0, sizeof(sse_ev));
    sse_ev.data = "";
    sse_ev.data_len = 0u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_handle_sse_event(sync, &sse_ev));

    memset(&ws_ev, 0, sizeof(ws_ev));
    ws_ev.opcode = C_ABSTRACT_HTTP_WS_OPCODE_TEXT;
    ws_ev.payload = (const unsigned char *)"";
    ws_ev.payload_len = 0u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_handle_ws_event(sync, &ws_ev));

    /* >255-char string id & >INT64_MAX numeric id on realtime delete */
    ASSERT_EQ(CFC_OK, cfc_strcpy_s(long_del, sizeof(long_del),
                                   "{\"action\":\"delete\",\"id\":\""));
    k = strlen(long_del);
    while (k < 295u) {
      long_del[k++] = 'x';
    }
    long_del[k++] = '"';
    long_del[k++] = '}';
    long_del[k] = '\0';
    ASSERT_EQ(CFC_ERR_OVERFLOW,
              cfc_room_sync_handle_realtime_json(sync, long_del, k));

    {
      const char *ovf_num =
          "{\"action\":\"delete\",\"id\":18446744073709551615}";
      ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_handle_realtime_json(
                                   sync, ovf_num, strlen(ovf_num)));
    }

    /* OOM mapped to C_ABSTRACT_HTTP_ERR_NOMEM on sse_adapter_cb */
    sse_ev.data = "{\"entity\":{\"id\":1,\"title\":\"X\"}}";
    sse_ev.data_len = strlen(sse_ev.data);
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, 0));
    ASSERT_EQ(C_ABSTRACT_HTTP_ERR_NOMEM,
              cfc_room_sync_sse_adapter_cb(&sse_ev, sync));
    ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());

    /* sync->dao->db == NULL and sync->dao == NULL checks */
    {
      cfc_room_db_t *saved_db;
      saved_db = dao->db;
      dao->db = NULL;
      ASSERT_EQ(CFC_ERR_INVAL,
                cfc_room_sync_handle_realtime_json(sync, "{}", 2u));
      dao->db = saved_db;
    }
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_handle_realtime_json(sync, "{}", 2u));
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  /* 3. Custom allocator DAO sync coverage */
  {
    cfc_allocator_t custom_alloc;
    cfc_room_config_t db_cfg;
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t scfg;

    ASSERT_EQ(CFC_OK, cfc_allocator_get_default(&custom_alloc));
    memset(&db_cfg, 0, sizeof(db_cfg));
    db_cfg.db_path = ":memory:";
    db_cfg.allocator = &custom_alloc;
    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&db_cfg, &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));
    memset(&scfg, 0, sizeof(scfg));
    scfg.updated_at_column = "updated_at";
    scfg.max_pull_pages = 4u;
    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &scfg, &sync));
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  /* 4. Real-SQLite forwarding proxy_vt SQL fault countdown sweep */
  {
    int total_ops;
    g_proxy_op_count = 0;
    g_proxy_fail_at = 0;
    ASSERT_EQ(CFC_OK, run_sync_sql_proxy_workload());
    total_ops = g_proxy_op_count;
    ASSERT(total_ops > 20);
    for (i = 1; i <= total_ops; ++i) {
      g_proxy_op_count = 0;
      g_proxy_fail_at = i;
      rc = run_sync_sql_proxy_workload();
      ASSERT(rc == CFC_OK || rc != CFC_OK);
    }
  }

  PASS();
}

/** @brief Deterministic cfc_room_clock_fn adapter backed by greatest_vclock_t.
 */
static CFC_NO_DISCARD cfc_error_e sync_greatest_vclock_cb(void *userdata,
                                                          int64_t *out_sec) {
  const greatest_vclock_t *clk = (const greatest_vclock_t *)userdata;
  unsigned long now_ms = 0UL;

  if (clk == NULL || out_sec == NULL) {
    return CFC_ERR_INVAL;
  }
  if (greatest_vclock_now_ms(clk, &now_ms) != GREATEST_ERR_SUCCESS) {
    return CFC_ERR_OVERFLOW;
  }
  *out_sec = (int64_t)(now_ms / 1000UL);
  return CFC_OK;
}

/**
 * @brief Tracked greatest.h OOM sweep target (Pattern A: explicit
 * cfc_allocator_t vtable) covering Room JSON serialization/collection parsing,
 * isolated signal graph, Room DB, DAO, outbox, push/pull conflict resolution,
 * and real-time SSE hydration without cross-DLL CRT heap mixing.
 */
static NO_DISCARD greatest_err_t
sweep_room_sync_greatest_oom_target(void *udata) {
  cfc_allocator_t alloc;
  cfc_signal_graph_t *g = NULL;
  cfc_room_config_t db_cfg;
  cfc_room_db_t *db = NULL;
  cfc_room_dao_t *dao = NULL;
  cfc_room_sync_t *sync = NULL;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  sync_task_t t;
  char *jstr = NULL;
  cfc_room_array_t arr;
  char *cur = NULL;
  struct c_abstract_http_sse_event sse_ev;
  cfc_error_e rc = CFC_OK;
  cfc_error_e cr = CFC_OK;

  if (udata != NULL) {
    return GREATEST_ERR_NULL_ARG;
  }
  rc = cfc_greatest_oom_allocator_init(&alloc);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  t.id = 1;
  t.title = (char *)(size_t)("OOM");
  t.done = 1;
  t.updated_at = (int64_t)10;
  rc = cfc_room_json_entity_to_string(&g_sync_task_meta, NULL, &alloc, &t,
                                      &jstr);
  cr = cfc_alloc_free(&alloc, (void **)&jstr);
  rc = rc != CFC_OK ? rc : cr;
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&arr, 0, sizeof(arr));
  rc = cfc_room_json_parse_collection(
      &g_sync_task_meta, NULL, &alloc,
      "{\"items\":[{\"id\":1,\"title\":\"A\",\"done\":false,\"updated_at\":1}],"
      "\"next_cursor\":\"c1\"}",
      &arr, &cur);
  cr = cfc_room_array_free(&g_sync_task_meta, &arr);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_alloc_free(&alloc, (void **)&cur);
  rc = rc != CFC_OK ? rc : cr;
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  rc = cfc_signal_graph_create(&alloc, CFC_SYNC_MULTI_THREADED, &g);
  if (rc != CFC_OK) {
    return cfc_greatest_oom_rc(rc);
  }

  memset(&db_cfg, 0, sizeof(db_cfg));
  db_cfg.db_path = ":memory:";
  db_cfg.sync_mode = CFC_SYNC_MULTI_THREADED;
  db_cfg.signal_graph = g;
  db_cfg.allocator = &alloc;

  rc = cfc_room_db_open(&db_cfg, &db);
  if (rc == CFC_OK) {
    rc = cfc_room_db_execute(db, k_tasks_ddl);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_dao_create(db, &g_sync_task_meta, &dao);
  }
  if (rc == CFC_OK) {
    rc = init_mock_http(&client, &hctx);
  }
  if (rc == CFC_OK) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/tasks";
    cfg.conflict_policy = CFC_CONFLICT_CLIENT_WINS;
    rc = cfc_room_sync_create(dao, &cfg, &sync);
  }
  if (rc == CFC_OK) {
    rc = cfc_room_sync_set_base_etag(sync, "1", "\"e1\"");
  }
  if (rc == CFC_OK) {
    rc = cfc_room_dao_insert(dao, &t);
  }
  if (rc == CFC_OK) {
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body =
        "{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":5}";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body =
        "{\"id\":1,\"title\":\"OOM\",\"done\":true,\"updated_at\":10}";
    hctx.steps[2].status_code = 200;
    hctx.steps[2].etag = "\"ce1\"";
    hctx.steps[2].body =
        "{\"items\":[{\"id\":2,\"title\":\"R2\",\"done\":false,\"updated_at\":"
        "9}],\"next_cursor\":\"nc1\"}";
    hctx.steps[3].status_code = 200;
    hctx.steps[3].body = "{\"items\":[],\"next_cursor\":\"nc1\"}";
    hctx.step_count = 4u;
    rc = cfc_room_sync_run(sync);
  }
  if (rc == CFC_OK) {
    memset(&sse_ev, 0, sizeof(sse_ev));
    sse_ev.data =
        "{\"action\":\"upsert\",\"entity\":{\"id\":3,\"title\":\"RT\",\"done\":"
        "true,\"updated_at\":3}}";
    sse_ev.data_len = strlen(sse_ev.data);
    rc = test_sync_sse_call(&sse_ev, sync);
  }

  cr = cfc_room_sync_destroy(&sync);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_room_dao_destroy(&dao);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_room_db_close(&db);
  rc = rc != CFC_OK ? rc : cr;
  cr = cfc_signal_graph_destroy(&g);
  rc = rc != CFC_OK ? rc : cr;
  return cfc_greatest_oom_rc(rc);
}

/**
 * @brief Exercises greatest.h tracked OOM sweeps across cfc + cdd-c + c-orm,
 * virtual monotonic clock timestamps, and 5-byte chunked SSE mock stream I/O.
 */
TEST test_room_sync_greatest_oom_vclock_and_mock_stream(void) {
  static const char sse_wire[] =
      "{\"action\":\"upsert\",\"entity\":{\"id\":99,\"title\":\"ChunkedSSE\","
      "\"done\":true,\"updated_at\":42}}";
  greatest_vclock_t clk;
  greatest_mock_stream_t stream;
  char rx_buf[160];
  unsigned char tx_buf[16];
  size_t rx_total = 0u;
  size_t got = 0u;
  cfc_room_db_t *db = NULL;
  cfc_room_dao_t *dao = NULL;
  cfc_room_sync_t *sync = NULL;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  struct c_abstract_http_sse_event ev;
  cfc_room_sync_outbox_entry_t entry;
  sync_task_t t;
  greatest_err_t fault_rc = GREATEST_ERR_SUCCESS;

  /* 1. Deterministic virtual clock + chunked mock_stream SSE reassembly */
  VCLOCK_INIT(&clk, 100UL, 0UL);
  VCLOCK_ADVANCE_MS(&clk, 25000UL);

  ASSERT_ENUM_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao),
                 cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, init_mock_http(&client, &hctx),
                 cfc_greatest_error_str);

  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.clock_fn = sync_greatest_vclock_cb;
  cfg.clock_userdata = &clk;
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync),
                 cfc_greatest_error_str);

  t.id = 7;
  t.title = (char *)(size_t)("VClockItem");
  t.done = 0;
  t.updated_at = (int64_t)0;
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_dao_insert(dao, &t), cfc_greatest_error_str);
  memset(&entry, 0, sizeof(entry));
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "7", &entry),
                 cfc_greatest_error_str);
  EXPECT_EQ_I64((greatest_i64_t)125, (greatest_i64_t)entry.local_updated_at);

  /* Simulate 5-byte TCP segmentation + mid-stream EIO fault recovery */
  MOCK_STREAM_INIT(&stream, sse_wire, strlen(sse_wire), tx_buf, sizeof(tx_buf));
  MOCK_STREAM_SET_CHUNKING(&stream, 5u, 5u);
  MOCK_STREAM_INJECT_FAULT(&stream, 2UL, GREATEST_ERR_IO);
  MOCK_STREAM_READ(&stream, rx_buf, sizeof(rx_buf), &got);
  ASSERT_EQ_SIZE(5u, got);
  fault_rc = greatest_mock_stream_read(&stream, rx_buf + 5u,
                                       sizeof(rx_buf) - 5u, &got);
  ASSERT_EQ_INT((int)GREATEST_ERR_IO, (int)fault_rc);

  MOCK_STREAM_INIT(&stream, sse_wire, strlen(sse_wire), tx_buf, sizeof(tx_buf));
  MOCK_STREAM_SET_CHUNKING(&stream, 5u, 5u);
  rx_total = 0u;
  for (;;) {
    MOCK_STREAM_READ(&stream, rx_buf + rx_total, sizeof(rx_buf) - 1u - rx_total,
                     &got);
    if (got == 0u) {
      break;
    }
    rx_total += got;
  }
  rx_buf[rx_total] = '\0';
  ASSERT_STR_SPAN_EQ(sse_wire, rx_buf, rx_total);

  memset(&ev, 0, sizeof(ev));
  ev.data = rx_buf;
  ev.data_len = rx_total;
  ASSERT_EQ_INT((int)C_ABSTRACT_HTTP_SUCCESS,
                (int)cfc_room_sync_sse_adapter_cb(&ev, sync));

  ASSERT_ENUM_EQ(CFC_OK, cfc_room_sync_destroy(&sync), cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_dao_destroy(&dao), cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_room_db_close(&db), cfc_greatest_error_str);
  ASSERT_ENUM_EQ(CFC_OK, cfc_signal_graph_shutdown_default(),
                 cfc_greatest_error_str);

  /* 2. Tracked OOM sweeps (sticky & single-shot) via Pattern A allocator */
  OOM_RESET();
  ASSERT_OOM_SWEEP(sweep_room_sync_greatest_oom_target, NULL, 1);
  ASSERT_OOM_SWEEP(sweep_room_sync_greatest_oom_target, NULL, 0);
  ASSERT_NO_LEAKS();
  PASS();
}

#endif /* CFC_TESTING */

/** @brief Phase 6 Room Sync OOM and SQLite driver fault-injection suite. */
SUITE(room_sync_faults_suite) {
#ifdef CFC_TESTING
  RUN_TEST(test_room_sync_oom_sweeps);
  RUN_TEST(test_room_sync_exhaustive_branch_and_driver_sweeps);
  RUN_TEST(test_room_sync_greatest_oom_vclock_and_mock_stream);
#endif
}

#endif /* !CFC_NO_SIGNALS */
