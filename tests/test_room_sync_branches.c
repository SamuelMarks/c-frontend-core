/**
 * @file test_room_sync_branches.c
 * @brief Final 100% branch-coverage and cleanup / transaction-rollback
 * regression tests for Phase 6 Room Offline-First Sync Engine.
 */

/* clang-format off */
#include "test_room_sync_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty branches suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(room_sync_branches_suite) {}
#else

#ifdef CFC_TESTING

/** @briefINT64-PK entity with STRING `updated_at` column for PK & timestamp
 * fallback branch coverage. */
typedef struct sync_i64_item {
  int64_t id;
  char *updated_at;
} sync_i64_item_t;

static const c_orm_column_meta_t g_sync_i64_cols[] = {
    C_ORM_DEFINE_COLUMN("id", C_ORM_TYPE_INT64, offsetof(sync_i64_item_t, id),
                        true, false, NULL, false, false),
    C_ORM_DEFINE_COLUMN("updated_at", C_ORM_TYPE_STRING,
                        offsetof(sync_i64_item_t, updated_at), false, true,
                        NULL, false, false)};

static const c_orm_table_meta_t g_sync_i64_meta = C_ORM_DEFINE_MODEL(
    "i64_items", g_sync_i64_cols, 2u, sizeof(sync_i64_item_t),
    "SELECT id, updated_at FROM i64_items ORDER BY id ASC",
    "SELECT id, updated_at FROM i64_items WHERE id = ?",
    "INSERT INTO i64_items (id, updated_at) VALUES (?, ?)",
    "UPDATE i64_items SET id = ?, updated_at = ? WHERE id = ?",
    "DELETE FROM i64_items WHERE id = ?",
    "SELECT id, updated_at FROM i64_items WHERE id = ?", false, 0u, 0u, NULL,
    0u);

static const char *k_i64_items_ddl =
    "CREATE TABLE i64_items (id INTEGER PRIMARY KEY, updated_at TEXT);";

typedef struct syncing_fail_effect_ctx {
  cfc_signal_t *sig;
  int runs;
} syncing_fail_effect_ctx_t;

static CFC_NO_DISCARD cfc_error_e syncing_fail_effect_cb(void *userdata) {
  syncing_fail_effect_ctx_t *ectx;
  cfc_bool_e val;
  cfc_error_e rc;

  ectx = (syncing_fail_effect_ctx_t *)userdata;
  ectx->runs += 1;
  val = CFC_FALSE;
  rc = cfc_signal_bool_get(ectx->sig, &val);
  if (rc != CFC_OK) {
    return rc;
  }
  return (ectx->runs > 1 && val == CFC_TRUE) ? CFC_ERR_SYNC : CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e tbl_ver_fail_effect_cb(void *userdata) {
  syncing_fail_effect_ctx_t *ectx;
  int64_t ver;
  cfc_error_e rc;

  ectx = (syncing_fail_effect_ctx_t *)userdata;
  ectx->runs += 1;
  ver = (int64_t)0;
  rc = cfc_signal_int64_get(ectx->sig, &ver);
  if (rc != CFC_OK) {
    return rc;
  }
  return (ectx->runs > 1) ? CFC_ERR_SYNC : CFC_OK;
}

TEST test_room_sync_final_100_percent_branches(void) {
  /* 1. Direct cfc_room_sync_extract_pk_text & format_i64 edge cases */
  {
    char buf[32];
    char tiny[2];
    sync_task_t t;
    sync_i64_item_t it64;
    sync_note_t n;
    struct fixed_pk_row {
      char code[8];
    } fpk;
    double dbl_pk;
    c_orm_column_meta_t col;
    c_orm_table_meta_t meta;

    memset(&t, 0, sizeof(t));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&g_sync_task_meta, &t, NULL, 16u));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&g_sync_task_meta, &t, buf, 0u));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&g_sync_task_meta, NULL, buf, 16u));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_extract_pk_text(NULL, &t, buf, 16u));

    memset(&meta, 0, sizeof(meta));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&meta, &t, buf, 16u));
    meta.columns = g_sync_task_cols;
    meta.num_columns = 0u;
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&meta, &t, buf, 16u));

    t.id = -123;
    ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_sync_extract_pk_text(
                                    &g_sync_task_meta, &t, tiny, sizeof(tiny)));

    it64.id = (int64_t)987654;
    it64.updated_at = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_extract_pk_text(&g_sync_i64_meta, &it64,
                                                    buf, sizeof(buf)));
    ASSERT_STR_EQ("987654", buf);

    memset(&n, 0, sizeof(n));
    n.id = NULL;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_extract_pk_text(
                                 &g_sync_note_meta, &n, buf, sizeof(buf)));
    n.id = (char *)(size_t)("");
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_extract_pk_text(
                                 &g_sync_note_meta, &n, buf, sizeof(buf)));

    memset(&col, 0, sizeof(col));
    col.name = "code";
    col.type = C_ORM_TYPE_CHAR_FIXED;
    col.offset = 0u;
    col.fixed_length = 7u;
    col.is_pk = true;
    memset(&meta, 0, sizeof(meta));
    meta.name = "fpk";
    meta.columns = &col;
    meta.num_columns = 1u;
    meta.struct_size = sizeof(fpk);
    memset(&fpk, 0, sizeof(fpk));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_extract_pk_text(&meta, &fpk, buf, sizeof(buf)));
    ASSERT_EQ(CFC_OK, cfc_strcpy_s(fpk.code, sizeof(fpk.code), "NZ"));
    ASSERT_EQ(CFC_OK,
              cfc_room_sync_extract_pk_text(&meta, &fpk, buf, sizeof(buf)));
    ASSERT_STR_EQ("NZ", buf);

    col.type = C_ORM_TYPE_DOUBLE;
    meta.struct_size = sizeof(double);
    dbl_pk = 1.0;
    ASSERT_EQ(CFC_ERR_UNSUPPORTED,
              cfc_room_sync_extract_pk_text(&meta, &dbl_pk, buf, sizeof(buf)));
  }

  /* 2. INT64 PK DAO: load_local_by_pk (find_one_by_string), delete_local_raw
   * (delete_by_id_string), STRING updated_at fallback, missing updated_at col,
   * default clock (`clock_fn == NULL`), and LOCAL_DELETED LWW conflict! */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t cfg;
    struct HttpClient client;
    mock_http_ctx_t hctx;
    sync_i64_item_t it;

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_i64_items_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_i64_meta, &dao));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/i64";
    cfg.conflict_policy = CFC_CONFLICT_LAST_WRITE_WINS;
    cfg.updated_at_column = ""; /* defaults to "updated_at" (STRING col!) */
    cfg.clock_fn = NULL;        /* covers c_orm_oauth2_get_current_timestamp! */

    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    it.id = (int64_t)55;
    it.updated_at = (char *)(size_t)("2026-01-01");
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &it));

    /* Push 409 on INT64 PK -> LWW compares fallback local_updated_at (> 0) vs 0
     * -> CLIENT_WINS -> retry 200 */
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body = "{\"id\":55,\"updated_at\":\"2026-02-02\"}";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body = "   \t\r\n  {\"id\":55,\"updated_at\":\"2026-01-01\"}";
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    /* Push 409 with SERVER_WINS & empty body on INT64 PK -> delete_by_id_string
     */
    sync->conflict_policy = CFC_CONFLICT_SERVER_WINS;
    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &it));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body = "   "; /* whitespace-only non-JSON body */
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    /* Missing updated_at_column name ("no_such_col") + LOCAL_DELETED LWW */
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    cfg.conflict_policy = CFC_CONFLICT_LAST_WRITE_WINS;
    cfg.updated_at_column = "no_such_col";
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_deleted(sync, "77"));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body = "{\"id\":77,\"updated_at\":\"x\"}";
    hctx.steps[1].status_code = 404; /* retry DELETE 404 treated as 2xx! */
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  /* 3. Outbox, Cursor, Signal Getters, Empty delete_all & Invalid PKs */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_dao_t *ndao;
    cfc_room_sync_t *sync;
    cfc_room_sync_t *nsync;
    cfc_room_sync_config_t cfg;
    struct HttpClient client;
    mock_http_ctx_t hctx;
    cfc_room_sync_outbox_entry_t entry;
    cfc_room_sync_state_e st;
    cfc_signal_t *sig;
    sync_note_t bad_note;
    char huge_etag[160];

    sig = NULL;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_is_syncing_signal(NULL, &sig));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_get_pending_dirty_count_signal(NULL, &sig));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_get_last_sync_error_signal(NULL, &sig));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_outbox_entry(NULL, "1", &entry));

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_notes_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

    /* dao->db == NULL rejected on create & dao_sync */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&cfg, 0, sizeof(cfg));
    {
      cfc_room_db_t *saved_db;
      saved_db = dao->db;
      dao->db = NULL;
      sync = NULL;
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_create(dao, &cfg, &sync));
      ASSERT_EQ(CFC_ERR_INVAL,
                cfc_room_dao_sync(dao, &client, "https://api.example.test/x"));
      dao->db = saved_db;
    }
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_sync(dao, &client, NULL));

    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/tasks";
    cfg.clock_fn = test_clock_cb;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    /* Empty table delete_all with attached sync + suppressed hooks */
    ASSERT_EQ(CFC_OK, cfc_room_dao_delete_all(dao));
    sync->suppress_outbox = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_room_dao_delete_all(dao));
    ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 1));
    sync->suppress_outbox = CFC_FALSE;
    ASSERT_EQ(CFC_OK, cfc_room_sync_on_dao_pk_deleted(dao, ""));

    /* Null pk_text on get_outbox_entry, record_created, set_base_etag */
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_get_outbox_entry(sync, NULL, &entry));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_record_created(sync, NULL));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_set_base_etag(sync, NULL, "e"));
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_row_state(NULL, "1", &st));

    /* set_base_etag: nonexistent + NULL/"", clock fail, clean + NULL/"" */
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", NULL));
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", ""));
    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_set_base_etag(sync, "404", "\"e\""));
    g_fake_clock_err = CFC_OK;

    memset(huge_etag, 'E', sizeof(huge_etag) - 1u);
    huge_etag[sizeof(huge_etag) - 1u] = '\0';
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", huge_etag));
    ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "404", &entry));
    ASSERT_EQ(sizeof(entry.base_etag) - 1u, strlen(entry.base_etag));
    /* Clearing base_etag on a CLEAN row deletes the outbox row! */
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", NULL));
    ASSERT_EQ(CFC_ERR_NOT_FOUND,
              cfc_room_sync_get_outbox_entry(sync, "404", &entry));
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", "\"e\""));
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "404", ""));
    ASSERT_EQ(CFC_ERR_NOT_FOUND,
              cfc_room_sync_get_outbox_entry(sync, "404", &entry));

    /* Invalid non-integer pk_text in outbox & realtime delete on INT32 DAO */
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "not_int"));
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_push(sync));
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "12abc"));
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_push(sync));
    sync->conflict_policy = CFC_CONFLICT_SERVER_WINS;
    {
      const char *bad_del = "{\"action\":\"delete\",\"id\":\"not_int\"}";
      ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_handle_realtime_json(
                                   sync, bad_del, strlen(bad_del)));
    }
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));

    /* Pull empty [] with NULL cursor & NULL etag, then inspect get_cursor with
     * NULL optional outputs and SQL NULL cursor/etag columns! */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "[]";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
    {
      char cbuf[16];
      char ebuf[16];
      ASSERT_EQ(CFC_OK,
                cfc_room_sync_get_cursor(sync, NULL, 0u, NULL, 0u, NULL));
      ASSERT_EQ(CFC_OK, cfc_room_sync_get_cursor(sync, cbuf, sizeof(cbuf), ebuf,
                                                 sizeof(ebuf), NULL));
      ASSERT_STR_EQ("", cbuf);
      ASSERT_STR_EQ("", ebuf);
    }

    /* String-PK note DAO: empty id on insert, push 200 {}, pull [{}], realtime
     * upsert {} */
    ndao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_note_meta, &ndao));
    nsync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(ndao, &cfg, &nsync));
    memset(&bad_note, 0, sizeof(bad_note));
    bad_note.id = (char *)(size_t)("");
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_on_dao_entities(
                                 ndao, &bad_note, 1u, CFC_ROOM_MUT_CREATE));

    bad_note.id = (char *)(size_t)("n1");
    bad_note.body = (char *)(size_t)("ok");
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(ndao, &bad_note));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"body\":\"missing_id_in_200\"}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(nsync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "[{\"body\":\"missing_id_in_pull\"}]";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_pull(nsync));

    {
      const char *rt_bad = "{\"entity\":{\"body\":\"missing_id_rt\"}}";
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_realtime_json(
                                   nsync, rt_bad, strlen(rt_bad)));
    }

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&nsync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&ndao));
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  /* 4. OAuth2 edge cases, 6-item outbox realloc, mid-loop cancel, pull/push
   * malformed bodies, ETag/cursor buffer overflows, dao_sync & effect errors */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t cfg;
    struct HttpClient client;
    mock_http_ctx_t hctx;
    struct CmpProgressBinding prog;
    c_orm_oauth2_token_t tok;
    custom_conflict_ctx_t cctx;
    sync_task_t t;
    int k;
    char big_hdr[300];
    char big_cur_body[340];

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

    /* OAuth2: NULL/empty access_token, NULL/empty refresh_token, scopes,
     * special URL chars, NULL client_id/secret, NULL progress_binding,
     * created_at != 0, empty access_token in refresh JSON, clock error,
     * bad store_path, expires_in == 0, 401 retry transport error, HTTP 403 */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&tok, 0, sizeof(tok));
    memset(&cfg, 0, sizeof(cfg));
    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/tasks";
    cfg.oauth2_token = &tok;
    cfg.oauth2_refresh_url = "https://auth.example.test/token";
    cfg.clock_fn = test_clock_cb;

    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    /* access_token == NULL & refresh_token == NULL -> CFC_ERR_AUTH */
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));
    tok.access_token = (char *)(size_t)("");
    tok.refresh_token = (char *)(size_t)("");
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    /* Special chars in refresh_token + non-empty scopes + NULL client_id/secret
     */
    tok.access_token = NULL;
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("Az09-_.~ +/=", &tok.refresh_token));
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("read write", &tok.scopes));

    /* Refresh response: null res, status 199, empty access_token, clock err */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].return_null_res = CFC_TRUE;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 199;
    hctx.steps[0].body = "{}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"access_token\":\"\"}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"access_token\":\"ok_tok\",\"created_at\":555}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(sync));
    g_fake_clock_err = CFC_OK;

    /* Invalid token_store_path directory fails c_orm_store_token_secure_at;
     * also covers created_at != 0 & expires_in == 0! */
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    cfg.oauth2_token_store_path = "/nonexistent_cfc_dir_zzz/sub/tok.dat";
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body =
        "{\"access_token\":\"perm_tok\",\"refresh_token\":\"r2\","
        "\"expires_in\":0,\"created_at\":555}";
    hctx.step_count = 1u;
    ASSERT(cfc_room_sync_pull(sync) != CFC_OK);
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

    /* Now tok has expires_in == 0 and valid access_token! Test 401 -> refresh
     * -> retry transport error, and HTTP 403 Forbidden */
    cfg.oauth2_token_store_path = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 401;
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body =
        "{\"access_token\":\"perm_tok2\",\"refresh_token\":\"r3\"}";
    hctx.steps[2].transport_rc = C_ABSTRACT_HTTP_ERR_IO;
    hctx.step_count = 3u;
    ASSERT_EQ(CFC_ERR_NETWORK, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 403;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    /* Preflight clock error when expires_in > 0 */
    tok.expires_in = 60;
    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(sync));
    g_fake_clock_err = CFC_OK;

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.access_token));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.refresh_token));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.token_type));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.user_id));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.scopes));

    /* 6-item outbox realloc (0 -> 4 -> 8) + mid-push-loop check_cancel on 204
     * empty body + push 200 non-JSON & malformed JSON + push 409 malformed JSON
     */
    memset(&prog, 0, sizeof(prog));
    memset(&cctx, 0, sizeof(cctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/tasks";
    cfg.progress_binding = &prog;
    cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
    cfg.conflict_resolver_fn = test_conflict_resolver;
    cfg.conflict_userdata = &cctx;
    cfg.clock_fn = test_clock_cb;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    for (k = 1; k <= 6; ++k) {
      t.id = (int32_t)k;
      t.title = (char *)(size_t)("Bulk");
      t.done = false;
      t.updated_at = (int64_t)k;
      ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
    }
    /* Item 1 returns 204 No Content (no body -> cmp_integration doesn't abort
     * item 1!) and sets cancel_requested = 1 -> loop aborts at i == 1! */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.progress = &prog;
    hctx.steps[0].status_code = 204;
    hctx.steps[0].body = NULL;
    hctx.steps[0].trigger_cancel_after = CFC_TRUE;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_push(sync));
    prog.cancel_requested = 0;

    /* Item 2: 200 OK with plain non-JSON body ("ok"); Item 3: 200 OK with
     * malformed "{bad" -> CFC_ERR_PARSE */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "plain_ok";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body = "{bad_200_json";
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_push(sync));

    /* Item 3: 409 Conflict with malformed "{bad_409_json" -> CFC_ERR_PARSE */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body = "{bad_409_json";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_push(sync));

    /* Clear remaining dirty rows except orphan dirty row 999 (missing local row
     * during Pull!) and tombstone row 1 (LOCAL_DELETED during Pull!) and clean
     * etag row 2 */
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
    ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 1));
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "2", "\"e2\""));
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "999"));
    cctx.mode = CFC_RESOLVE_USE_SERVER;

    /* Pull: body != NULL with body_len == 0 (via empty string ""), malformed
     * JSON, clock error, huge ETag overflow, huge cursor overflow, max_pages=2
     */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{bad_pull";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_pull(sync));

    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "[]";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(sync));
    g_fake_clock_err = CFC_OK;

    memset(big_hdr, 'H', 200u);
    big_hdr[200u] = '\0';
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].etag = big_hdr;
    hctx.steps[0].body = "[]";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_sync_pull(sync));
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_cursor;"));

    ASSERT_EQ(CFC_OK, cfc_strcpy_s(big_cur_body, sizeof(big_cur_body),
                                   "{\"items\":[],\"next_cursor\":\""));
    {
      size_t p;
      p = strlen(big_cur_body);
      while (p < 320u) {
        big_cur_body[p++] = 'c';
      }
      big_cur_body[p++] = '"';
      big_cur_body[p++] = '}';
      big_cur_body[p] = '\0';
    }
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = big_cur_body;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_sync_pull(sync));
    ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_sync_pull(sync));
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_cursor;"));

    /* Pull hitting LOCAL_DELETED (1), CLEAN with ETag (2), and missing local
     * dirty row (999) + max_pull_pages=2 normal loop exit! */
    sync->max_pull_pages = 2u;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body =
        "{\"items\":[{\"id\":1,\"title\":\"T1\",\"done\":false,\"updated_at\":"
        "1},{\"id\":2,\"title\":\"T2\",\"done\":true,\"updated_at\":2},{\"id\":"
        "999,\"title\":\"T999\",\"done\":false,\"updated_at\":9}],"
        "\"next_cursor\":\"mc1\"}";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body = "{\"items\":[],\"next_cursor\":\"mc2\"}";
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));

    /* Realtime apply_remote_entity: UNRESOLVED, USE_CLIENT, and USE_MERGED */
    t.id = 2;
    t.title = (char *)(size_t)("DirtyRT");
    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    {
      const char *rt_up =
          "{\"entity\":{\"id\":2,\"title\":\"SrvRT\",\"done\":false,"
          "\"updated_at\":5}}";
      cctx.mode = CFC_RESOLVE_USE_CLIENT;
      ASSERT_EQ(CFC_OK,
                cfc_room_sync_handle_realtime_json(sync, rt_up, strlen(rt_up)));
      cctx.mode = CFC_RESOLVE_USE_MERGED;
      ASSERT_EQ(CFC_OK,
                cfc_room_sync_handle_realtime_json(sync, rt_up, strlen(rt_up)));
      cctx.mode = CFC_RESOLVE_UNRESOLVED;
      ASSERT_EQ(CFC_ERR_CONFLICT,
                cfc_room_sync_handle_realtime_json(sync, rt_up, strlen(rt_up)));
    }

    /* cfc_room_sync_run: push succeeds, pull fails + emit_syncing effect error
     * + cfc_room_dao_sync failure branches */
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 500;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_run(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 500;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS,
              cfc_room_dao_sync(dao, &client, "https://api.example.test/fail"));

    {
      syncing_fail_effect_ctx_t ectx;
      cfc_effect_t *eff;
      memset(&ectx, 0, sizeof(ectx));
      ASSERT_EQ(CFC_OK, cfc_room_sync_get_is_syncing_signal(sync, &ectx.sig));
      eff = NULL;
      ASSERT_EQ(CFC_OK, cfc_effect_create_in_graph(db->signal_graph,
                                                   syncing_fail_effect_cb, NULL,
                                                   &ectx, NULL, NULL, &eff));
      ASSERT_EQ(CFC_ERR_SYNC, cfc_room_sync_run(sync));
      ASSERT_EQ(CFC_OK, cfc_effect_destroy(&eff));
    }

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

    /* Standalone cfc_room_dao_sync failing on run & failing on no-PK DAO */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 500;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS,
              cfc_room_dao_sync(dao, &client, "https://api.example.test/fail"));

    {
      c_orm_column_meta_t npk_col;
      c_orm_table_meta_t npk_meta;
      cfc_room_dao_t *npk_dao;
      memset(&npk_col, 0, sizeof(npk_col));
      npk_col.name = "x";
      npk_col.type = C_ORM_TYPE_INT32;
      npk_col.is_pk = false;
      memset(&npk_meta, 0, sizeof(npk_meta));
      npk_meta.name = "npk";
      npk_meta.columns = &npk_col;
      npk_meta.num_columns = 1u;
      npk_meta.struct_size = sizeof(int32_t);
      npk_dao = NULL;
      ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &npk_meta, &npk_dao));
      ASSERT_EQ(
          CFC_ERR_INVAL,
          cfc_room_dao_sync(npk_dao, &client, "https://api.example.test/npk"));
      ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&npk_dao));
    }

    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  /* 5. Surgical remaining branch & OOM sweep closure */
  {
    cfc_room_db_t *db;
    cfc_room_dao_t *dao;
    cfc_room_sync_t *sync;
    cfc_room_sync_config_t cfg;
    struct HttpClient client;
    mock_http_ctx_t hctx;
    struct CmpProgressBinding prog;
    c_orm_oauth2_token_t tok;
    custom_conflict_ctx_t cctx;
    custom_codec_ctx_t jctx;
    sync_task_t t;
    cfc_room_sync_state_e st;
    size_t cnt;
    int step;
    cfc_error_e rc;

    db = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
    dao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&prog, 0, sizeof(prog));
    memset(&cctx, 0, sizeof(cctx));
    memset(&jctx, 0, sizeof(jctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.http_client = &client;
    cfg.collection_url = "https://api.example.test/v1/tasks";
    cfg.progress_binding = &prog;
    cfg.clock_fn = test_clock_cb;
    cfg.conflict_policy = CFC_CONFLICT_LAST_WRITE_WINS;
    cfg.json_codec.to_json_fn = custom_task_to_json;
    cfg.json_codec.userdata = &jctx;

    sync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    /* Signal getters with non-NULL sync and NULL out_signal */
    ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_get_is_syncing_signal(sync, NULL));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_get_pending_dirty_count_signal(sync, NULL));
    ASSERT_EQ(CFC_ERR_INVAL,
              cfc_room_sync_get_last_sync_error_signal(sync, NULL));

    /* sync->dao == NULL, sync->dao->db == NULL, http_client/url == NULL */
    {
      cfc_room_dao_t *saved_dao;
      cfc_room_db_t *saved_db;
      struct HttpClient *saved_hc;
      char *saved_url;

      saved_dao = sync->dao;
      sync->dao = NULL;
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(sync));
      sync->dao = saved_dao;

      saved_db = dao->db;
      dao->db = NULL;
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(sync));
      dao->db = saved_db;

      saved_hc = sync->http_client;
      sync->http_client = NULL;
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(sync));
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_pull(sync));
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_run(sync));
      sync->http_client = saved_hc;

      saved_url = sync->collection_url;
      sync->collection_url = NULL;
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_push(sync));
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_pull(sync));
      ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_run(sync));
      sync->collection_url = saved_url;
    }

    /* get_pending_count when driver step reports has_row == 0 */
    {
      c_orm_driver_vtable_t pvt;
      g_proxy_orig_vt = db->orm_db->vtable;
      pvt = *g_proxy_orig_vt;
      pvt.step = proxy_step;
      db->orm_db->vtable = &pvt;
      g_proxy_force_empty_step = 1;
      cnt = 99u;
      ASSERT_EQ(CFC_OK, cfc_room_sync_get_pending_count(sync, &cnt));
      ASSERT_EQ(0u, cnt);
      g_proxy_force_empty_step = 0;
      db->orm_db->vtable = g_proxy_orig_vt;
    }

    /* INT64 updated_at LWW conflict on g_sync_task_meta (557-559) */
    t.id = 1;
    t.title = (char *)(size_t)("LWW64");
    t.done = false;
    t.updated_at = (int64_t)100;
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body =
        "{\"id\":1,\"title\":\"Srv64\",\"done\":true,\"updated_at\":200}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    /* mark_row_clean: empty ETag "" (963) & clock fail with non-empty ETag
     * (966)
     * + extract_obj_body NULL body on 200 (2371) + 204 with JSON body (2579)
     * + push status 199 (2889) + pull status 199 (3422) */
    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].etag = "";
    hctx.steps[0].body = NULL;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 204;
    hctx.steps[0].etag = "\"v204\"";
    hctx.steps[0].body = "{\"id\":1}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_push(sync));
    g_fake_clock_err = CFC_OK;

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 199;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_push(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 199;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_pull(sync));

    /* 401 when oauth2_token == NULL -> CFC_ERR_AUTH (2265) */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 401;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    /* set_base_etag: update existing CLEAN row with new non-empty ETag (1109)
     */
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "500", "\"e500a\""));
    ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "500", "\"e500b\""));

    /* coalesce_outbox: clock error on delete of CLEAN row (1020), and
     * LOCAL_DELETED + record_created -> LOCAL_UPDATED (1038-1040) */
    g_fake_clock_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_record_deleted(sync, "500"));
    g_fake_clock_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_deleted(sync, "500"));
    ASSERT_EQ(CFC_OK, cfc_room_sync_record_created(sync, "500"));
    ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "500", &st));
    ASSERT_EQ(CFC_SYNC_LOCAL_UPDATED, st);
    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));

    /* collection_url = "/" on LOCAL_UPDATED push -> base_len == 0 (2301) */
    {
      char *saved_url;
      saved_url = sync->collection_url;
      sync->collection_url = (char *)(size_t)("/");
      ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
      ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
      hctx.steps[0].status_code = 200;
      hctx.steps[0].body = NULL;
      hctx.step_count = 1u;
      ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));
      sync->collection_url = saved_url;
    }

    /* Mid-loop cancel via clock countdown: 2-item push (3112-3117) & 2-page
     * pull (3397-3398) */
    t.id = 2;
    t.title = (char *)(size_t)("Two");
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
    t.id = 1;
    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    g_cancel_prog_on_clock = &prog;
    g_cancel_clock_countdown = 0; /* fires during item 0 mark_row_clean etag! */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].etag = "\"e1\"";
    hctx.steps[0].body = NULL;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_push(sync));
    prog.cancel_requested = 0;

    sync->max_pull_pages = 3u;
    g_cancel_prog_on_clock = &prog;
    g_cancel_clock_countdown = 0; /* fires during page 0 save_cursor now! */
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"items\":[],\"next_cursor\":\"c_mid\"}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_pull(sync));
    prog.cancel_requested = 0;

    /* Custom conflict resolver: retry 199 (2773), pull custom resolver error
     * (3202), and 409 SERVER_WINS empty body invalidation effect error (2711)
     */
    sync->conflict_policy = CFC_CONFLICT_CUSTOM;
    sync->conflict_resolver_fn = test_conflict_resolver;
    sync->conflict_userdata = &cctx;

    ASSERT_EQ(CFC_OK,
              cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
    ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
    cctx.mode = CFC_RESOLVE_USE_MERGED;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body =
        "{\"id\":1,\"title\":\"S\",\"done\":false,\"updated_at\":1}";
    hctx.steps[1].status_code = 199;
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_push(sync));

    /* Pull custom resolver returning force_err (3202-3204) */
    cctx.force_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body =
        "[{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":5}]";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(sync));
    cctx.force_err = CFC_OK;

    /* 409 SERVER_WINS empty body with failing table version signal effect
     * (2711-2715) */
    {
      syncing_fail_effect_ctx_t tectx;
      cfc_effect_t *teff;
      sync->conflict_policy = CFC_CONFLICT_SERVER_WINS;
      memset(&tectx, 0, sizeof(tectx));
      ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "tasks",
                                                               &tectx.sig));
      teff = NULL;
      ASSERT_EQ(CFC_OK, cfc_effect_create_in_graph(db->signal_graph,
                                                   tbl_ver_fail_effect_cb, NULL,
                                                   &tectx, NULL, NULL, &teff));
      ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
      hctx.steps[0].status_code = 409;
      hctx.steps[0].body = NULL;
      hctx.step_count = 1u;
      ASSERT_EQ(CFC_ERR_SYNC, cfc_room_sync_push(sync));
      ASSERT_EQ(CFC_OK, cfc_effect_destroy(&teff));
    }

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

    /* OAuth2: scopes = "" (1873, 1896), cancel in refresh_oauth2 (1989) &
     * send_once (2125), refresh transport err (2030), refresh 500 & 200 empty
     * body (2040), malformed refresh JSON (2055), preflight refresh + 401
     * (2265)
     */
    memset(&tok, 0, sizeof(tok));
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("r_tok", &tok.refresh_token));
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("", &tok.scopes));
    tok.expires_in = 60;
    tok.created_at = (int64_t)100;

    cfg.oauth2_token = &tok;
    cfg.oauth2_refresh_url = "https://auth.example.test/token";
    cfg.oauth2_client_id = "cid";
    cfg.oauth2_client_secret = "csec";
    cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
    cfg.conflict_resolver_fn = test_conflict_resolver;
    cfg.conflict_userdata = &cctx;
    cfg.json_codec.to_json_fn = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

    /* Cancel during preflight clock -> refresh_oauth2 check_cancel (1989) */
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("exp_tok", &tok.access_token));
    g_cancel_prog_on_clock = &prog;
    g_cancel_clock_countdown = 0;
    ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_pull(sync));
    prog.cancel_requested = 0;

    /* Cancel during refresh_oauth2 clock -> send_once check_cancel (2125) */
    g_cancel_prog_on_clock = &prog;
    g_cancel_clock_countdown = 1;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"access_token\":\"new_a\",\"expires_in\":60}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_pull(sync));
    prog.cancel_requested = 0;

    /* Refresh transport failure (2030), HTTP 500 (2040), HTTP 200 empty (2040),
     * malformed JSON (2055), and preflight refresh + 401 (2265) */
    tok.created_at = (int64_t)100;
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].transport_rc = C_ABSTRACT_HTTP_ERR_IO;
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_NETWORK, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 500;
    hctx.steps[0].body = "err";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{bad_oauth_json";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body = "{\"access_token\":\"fresh_401\",\"expires_in\":3600}";
    hctx.steps[1].status_code = 401;
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

    /* OOM countdown sweep over OAuth2 refresh + Bearer + LOCAL_UPDATED (409
     * USE_MERGED -> 2735!) + LOCAL_DELETED + dirty-row pull + dao_sync! */
    cctx.mode = CFC_RESOLVE_USE_MERGED;
    for (step = 0; step < 120; ++step) {
      ASSERT_EQ(CFC_OK,
                cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
      t.id = 2;
      t.title = (char *)(size_t)("UpdOom");
      t.done = false;
      t.updated_at = (int64_t)10;
      ASSERT_EQ(CFC_OK, cfc_room_dao_upsert(dao, &t));
      ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "2"));
      ASSERT_EQ(CFC_OK, cfc_room_sync_record_deleted(sync, "3"));

      tok.created_at = (int64_t)100;
      tok.expires_in = 60;
      ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
      hctx.steps[0].status_code = 200;
      hctx.steps[0].body = "{\"access_token\":\"oom_tok\",\"expires_in\":3600}";
      hctx.steps[1].status_code = 409;
      hctx.steps[1].body =
          "{\"id\":2,\"title\":\"Srv2\",\"done\":true,\"updated_at\":20}";
      hctx.steps[2].status_code = 200;
      hctx.steps[2].body =
          "{\"id\":2,\"title\":\"M2\",\"done\":true,\"updated_at\":999}";
      hctx.steps[3].status_code = 204;
      hctx.steps[3].body = NULL;
      hctx.steps[4].status_code = 200;
      hctx.steps[4].body =
          "[{\"id\":2,\"title\":\"Pull2\",\"done\":true,\"updated_at\":30}]";
      hctx.step_count = 5u;

      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc =
          cfc_room_dao_sync(dao, &client, "https://api.example.test/v1/tasks/");
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        break;
      }
    }

    for (step = 0; step < 60; ++step) {
      ASSERT_EQ(CFC_OK,
                cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
      t.id = 2;
      t.title = (char *)(size_t)("DirtyPullOom");
      ASSERT_EQ(CFC_OK, cfc_room_dao_upsert(dao, &t));
      ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "2"));
      ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
      hctx.steps[0].status_code = 200;
      hctx.steps[0].body =
          "[{\"id\":2,\"title\":\"Pull2\",\"done\":true,\"updated_at\":30}]";
      hctx.step_count = 1u;

      ASSERT_EQ(CFC_OK, cfc_mock_alloc_set(1, step));
      rc = cfc_room_sync_pull(sync);
      ASSERT_EQ(CFC_OK, cfc_mock_alloc_reset());
      if (rc == CFC_OK) {
        break;
      }
    }

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.access_token));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.refresh_token));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.token_type));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.user_id));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.scopes));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  }

  PASS();
}

/**
 * @brief Resolver callback returning `USE_MERGED` on PK `"1"` and `CFC_ERR_IO`
 * on PK `"2"` to verify mid-page pull rollback and `merged_box` zeroing.
 * @param sync Active sync engine.
 * @param pk_text Primary key text.
 * @param local_entity Local entity pointer.
 * @param server_entity Server entity pointer.
 * @param out_merged_entity Output merged entity buffer.
 * @param userdata Unused context.
 * @param out_resolution Output resolution enum.
 * @return `CFC_OK` for PK `"1"`, `CFC_ERR_IO` for PK `"2"`.
 */
static CFC_NO_DISCARD cfc_error_e midpage_fail_conflict_resolver(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution) {
  sync_task_t *mt;

  if (sync == NULL || local_entity == NULL || server_entity == NULL ||
      userdata != NULL) {
    /* allow optional pointers */
  }
  if (strcmp(pk_text, "2") == 0) {
    return CFC_ERR_IO;
  }
  *out_resolution = CFC_RESOLVE_USE_MERGED;
  mt = (sync_task_t *)out_merged_entity;
  mt->id = 1;
  mt->done = true;
  mt->updated_at = (int64_t)777;
  {
    c_orm_error_t orm_rc;
    orm_rc = c_orm_strdup("MergedRow1", &mt->title);
    return (orm_rc == C_ORM_OK) ? CFC_OK : CFC_ERR_NOMEM;
  }
}

/**
 * @brief Extended task entity carrying a reflected non-DB heap string field.
 */
typedef struct sync_ext_task {
  int32_t id;
  char *title;
  bool done;
  int64_t updated_at;
  char *extra_tag;
} sync_ext_task_t;

/** @brief Custom allocator fault context for Room Sync `free_fn` percolation.
 */
typedef struct sync_fault_alloc_ctx {
  cfc_error_e free_err;
} sync_fault_alloc_ctx_t;

static CFC_NO_DISCARD cfc_error_e sync_fault_malloc_cb(void *ctx, size_t size,
                                                       void **out_ptr) {
  void *p;
  if (ctx == NULL && size == 0u) {
    /* allow */
  }
  p = malloc(size > 0u ? size : 1u);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e sync_fault_realloc_cb(void *ctx, void *ptr,
                                                        size_t new_size,
                                                        void **out_ptr) {
  void *p;
  if (ctx == NULL && new_size == 0u) {
    /* allow */
  }
  p = realloc(ptr, new_size > 0u ? new_size : 1u);
  if (p == NULL) {
    return CFC_ERR_NOMEM;
  }
  *out_ptr = p;
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e sync_fault_free_cb(void *ctx, void *ptr) {
  sync_fault_alloc_ctx_t *fctx;
  fctx = (sync_fault_alloc_ctx_t *)ctx;
  free(ptr);
  if (fctx != NULL && fctx->free_err != CFC_OK) {
    return fctx->free_err;
  }
  return CFC_OK;
}

/** @brief Conflict resolver populating both DB and reflected `extra_tag`. */
static CFC_NO_DISCARD cfc_error_e ext_task_merge_resolver(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution) {
  if (pk_text == NULL || local_entity == NULL || server_entity == NULL ||
      userdata != NULL) {
    /* allow */
  }
  *out_resolution = CFC_RESOLVE_USE_MERGED;
  return cfc_room_json_entity_from_string(
      sync->dao->meta, &sync->json_codec,
      "{\"id\":1,\"title\":\"MergedExtTitle\",\"done\":true,"
      "\"updated_at\":999,\"extra_tag\":\"MergedExtTag\"}",
      out_merged_entity);
}

/** @brief State for pending_dirty_count_signal failing effect probe. */
typedef struct sync_pending_probe {
  cfc_signal_t *sig;
  int runs;
  int fail_at;
} sync_pending_probe_t;

static CFC_NO_DISCARD cfc_error_e sync_pending_fail_eff_cb(void *userdata) {
  sync_pending_probe_t *pr;
  int32_t v;
  cfc_error_e rc;

  pr = (sync_pending_probe_t *)userdata;
  v = 0;
  rc = cfc_signal_int32_get(pr->sig, &v);
  if (rc != CFC_OK) {
    return rc;
  }
  pr->runs += 1;
  if (pr->fail_at > 0 && pr->runs == pr->fail_at) {
    return CFC_ERR_IO;
  }
  return CFC_OK;
}

static CFC_NO_DISCARD cfc_error_e
sync_count_invalidation_cb(cfc_room_db_t *db, const char *const *tables,
                           size_t num_tables, void *userdata) {
  int *hits;
  if (db == NULL || tables == NULL || num_tables == 0u) {
    return CFC_ERR_INVAL;
  }
  hits = (int *)userdata;
  *hits += 1;
  return CFC_OK;
}

/**
 * @brief Regression tests for mid-object reflection cleanup, mid-page pull
 * transaction rollback, and `cfc_room_dao_delete_all` outbox rollback.
 */
TEST test_room_sync_cleanup_and_tx_rollback_regressions(void) {
  struct cdd_field_info rfields[4];
  struct cdd_type_info rtype;
  cfc_room_json_codec_t codec;
  c_orm_table_meta_t reflect_only_meta;
  sync_task_t dst;
  cfc_room_array_t arr;
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  sync_task_t t;
  sync_task_t loaded;
  cfc_room_sync_state_e st;
  size_t cnt;

  /* 1. Mid-object & mid-collection reflection deserialization rollback */
  ASSERT_EQ(CFC_OK, init_task_reflect_type(rfields, &rtype));
  memset(&codec, 0, sizeof(codec));
  codec.reflect_type = &rtype;

  memset(&reflect_only_meta, 0, sizeof(reflect_only_meta));
  reflect_only_meta.name = "tasks_ref";
  reflect_only_meta.struct_size = sizeof(sync_task_t);

  memset(&dst, 0, sizeof(dst));
  ASSERT_EQ(
      CFC_ERR_PARSE,
      cfc_room_json_entity_from_string(
          &reflect_only_meta, &codec,
          "{\"id\":1,\"title\":\"leaked_if_uncleaned\",\"done\":\"bad_bool\"}",
          &dst));
  ASSERT(dst.title == NULL);

  memset(&arr, 0, sizeof(arr));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_json_parse_collection(
                &reflect_only_meta, &codec, NULL,
                "[{\"id\":1,\"title\":\"elem0_str\",\"done\":true,"
                "\"updated_at\":10},"
                "{\"id\":2,\"title\":\"elem1_str\",\"done\":\"bad_bool\"}]",
                &arr, NULL));
  ASSERT(arr.data == NULL);
  ASSERT_EQ(0u, arr.length);

  /* 2. Mid-page pull failure rolls back earlier row upserts & outbox updates */
  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

  t.id = 1;
  t.title = (char *)(size_t)("Orig1");
  t.done = false;
  t.updated_at = (int64_t)10;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
  t.id = 2;
  t.title = (char *)(size_t)("Orig2");
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
  cfg.conflict_resolver_fn = midpage_fail_conflict_resolver;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  /* Mark rows 1 & 2 dirty (`LOCAL_CREATED` via update -> `LOCAL_UPDATED`) */
  t.id = 1;
  t.title = (char *)(size_t)("Dirty1");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
  t.id = 2;
  t.title = (char *)(size_t)("Dirty2");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));

  /* Pull page has: row 1 (USE_MERGED), row 3 (new row), row 2 (CFC_ERR_IO)! */
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "[{\"id\":1,\"title\":\"Srv1\",\"done\":false,\"updated_at\":20},"
      "{\"id\":3,\"title\":\"Srv3\",\"done\":true,\"updated_at\":30},"
      "{\"id\":2,\"title\":\"Srv2\",\"done\":false,\"updated_at\":25}]";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(sync));

  /* Row 1 must still have "Dirty1" (NOT "MergedRow1") and row 3 must NOT exist!
   */
  memset(&loaded, 0, sizeof(loaded));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Dirty1", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_dao_find_by_id_int32(dao, 3, &loaded));

  /* 3. cfc_room_dao_delete_all rolls back outbox tombstones if SQL delete fails
   */
  ASSERT_EQ(CFC_OK,
            cfc_room_db_execute(db, "DELETE FROM _cfc_room_sync_outbox;"));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);
  {
    c_orm_driver_vtable_t pvt;
    g_proxy_orig_vt = db->orm_db->vtable;
    pvt = *g_proxy_orig_vt;
    pvt.prepare = proxy_prepare;
    db->orm_db->vtable = &pvt;
    /* Op 1: BEGIN, Op 2: SELECT all, Op 3: SELECT outbox 1, Op 4: INSERT outbox
     * 1, Op 5: SELECT outbox 2, Op 6: INSERT outbox 2, Op 7: DELETE FROM tasks
     * -> fail Op 7! */
    g_proxy_op_count = 0;
    g_proxy_fail_at = 7;
    g_proxy_fail_enabled = 1;
    ASSERT(cfc_room_dao_delete_all(dao) != CFC_OK);
    g_proxy_fail_enabled = 0;
    db->orm_db->vtable = g_proxy_orig_vt;
  }
  cnt = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dao, &cnt));
  ASSERT_EQ(2u, cnt);
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));

  /* 4. Reflected non-DB field cleanup across pull, 2xx push, 409 push, & RT */
  {
    struct cdd_field_info efields[5];
    struct cdd_type_info etype;
    c_orm_table_meta_t ext_meta;
    cfc_room_db_t *edb;
    cfc_room_dao_t *edao;
    cfc_room_sync_t *esync;
    cfc_room_sync_config_t ecfg;
    sync_ext_task_t et;

    memset(efields, 0, sizeof(efields));
    ASSERT_EQ(CFC_OK, init_task_reflect_type(efields, &etype));
    efields[4].name = "extra_tag";
    efields[4].wire_name = "extra_tag";
    efields[4].de_wire_name = "extra_tag";
    efields[4].kind = CDD_FIELD_KIND_STRING;
    efields[4].offset = offsetof(sync_ext_task_t, extra_tag);
    efields[4].size = sizeof(char *);
    efields[4].is_pointer = 1;
    efields[4].is_nullable = 1;
    etype.size = sizeof(sync_ext_task_t);
    etype.n_fields = 5u;

    ext_meta = g_sync_task_meta;
    ext_meta.struct_size = sizeof(sync_ext_task_t);

    edb = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &edb));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(edb, k_tasks_ddl));
    edao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(edb, &ext_meta, &edao));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&ecfg, 0, sizeof(ecfg));
    ecfg.http_client = &client;
    ecfg.collection_url = "https://api.example.test/v1/tasks";
    ecfg.json_codec.reflect_type = &etype;
    ecfg.conflict_policy = CFC_CONFLICT_CUSTOM;
    ecfg.conflict_resolver_fn = ext_task_merge_resolver;
    ecfg.clock_fn = test_clock_cb;
    esync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(edao, &ecfg, &esync));

    memset(&et, 0, sizeof(et));
    et.id = 1;
    et.title = (char *)(size_t)("LocalExt1");
    et.updated_at = (int64_t)10;
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(edao, &et));

    hctx.steps[0].status_code = 200;
    hctx.steps[0].body =
        "{\"items\":["
        "{\"id\":1,\"title\":\"Srv1\",\"done\":false,\"updated_at\":20,"
        "\"extra_tag\":\"pull_reflected_1\"},"
        "{\"id\":2,\"title\":\"Srv2\",\"done\":true,\"updated_at\":30,"
        "\"extra_tag\":\"pull_reflected_2\"}],"
        "\"next_cursor\":null}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_pull(esync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 409;
    hctx.steps[0].body =
        "{\"id\":1,\"title\":\"ConflictSrv\",\"done\":false,\"updated_at\":40,"
        "\"extra_tag\":\"conflict_reflected\"}";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body =
        "{\"id\":1,\"title\":\"CanonSrv\",\"done\":true,\"updated_at\":50,"
        "\"extra_tag\":\"push200_reflected\"}";
    hctx.step_count = 2u;
    ASSERT_EQ(CFC_OK, cfc_room_sync_push(esync));

    {
      const char *rt_up = "{\"action\":\"upsert\",\"etag\":\"e3\",\"entity\":{"
                          "\"id\":3,\"title\":\"Rt3\",\"done\":true,"
                          "\"updated_at\":60,\"extra_tag\":\"rt_reflected\"}}";
      ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(esync, rt_up,
                                                           strlen(rt_up)));
    }

    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&esync));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&edao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&edb));
  }

  /* 5. Remote delete notifies InvalidationTracker even if pending signal fails,
   * and custom allocator free_fn errors percolate across push/pull/oauth2 */
  {
    sync_fault_alloc_ctx_t fctx;
    cfc_allocator_t bad_alloc;
    cfc_room_config_t db_cfg;
    cfc_room_db_t *fdb;
    cfc_room_dao_t *fdao;
    cfc_room_sync_t *fsync;
    cfc_room_sync_config_t fcfg;
    c_orm_oauth2_token_t tok;
    cfc_signal_t *pend_sig;
    sync_pending_probe_t probe;
    cfc_effect_t *peff;
    const char *watch_t[1];
    const char *rt_del;
    uint64_t sub_id;
    int obs_hits;

    memset(&fctx, 0, sizeof(fctx));
    bad_alloc.ctx = &fctx;
    bad_alloc.malloc_fn = sync_fault_malloc_cb;
    bad_alloc.realloc_fn = sync_fault_realloc_cb;
    bad_alloc.free_fn = sync_fault_free_cb;

    memset(&db_cfg, 0, sizeof(db_cfg));
    db_cfg.db_path = ":memory:";
    db_cfg.allocator = &bad_alloc;
    fdb = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_db_open(&db_cfg, &fdb));
    ASSERT_EQ(CFC_OK, cfc_room_db_execute(fdb, k_tasks_ddl));
    fdao = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_dao_create(fdb, &g_sync_task_meta, &fdao));

    memset(&tok, 0, sizeof(tok));
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("init_access", &tok.access_token));
    ASSERT_EQ(C_ORM_OK, c_orm_strdup("init_refresh", &tok.refresh_token));
    tok.expires_in = 3600;
    tok.created_at = 1000;

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.http_client = &client;
    fcfg.collection_url = "https://api.example.test/v1/tasks";
    fcfg.oauth2_token = &tok;
    fcfg.oauth2_refresh_url = "https://api.example.test/oauth/token";
    fcfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;
    fcfg.clock_fn = test_clock_cb;

    fsync = NULL;
    ASSERT_EQ(CFC_OK, cfc_room_sync_create(fdao, &fcfg, &fsync));

    memset(&t, 0, sizeof(t));
    t.id = 10;
    t.title = (char *)(size_t)("DelMe");
    t.updated_at = (int64_t)10;
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(fdao, &t));

    watch_t[0] = "tasks";
    obs_hits = 0;
    sub_id = 0u;
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_subscribe(
                          fdb, watch_t, 1u, sync_count_invalidation_cb,
                          &obs_hits, &sub_id));
    ASSERT_EQ(CFC_OK,
              cfc_room_sync_get_pending_dirty_count_signal(fsync, &pend_sig));
    memset(&probe, 0, sizeof(probe));
    probe.sig = pend_sig;
    probe.fail_at = 2;
    peff = NULL;
    ASSERT_EQ(CFC_OK, cfc_effect_create(sync_pending_fail_eff_cb, NULL, &probe,
                                        NULL, NULL, &peff));
    rt_del = "{\"action\":\"delete\",\"id\":10}";
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_handle_realtime_json(fsync, rt_del,
                                                             strlen(rt_del)));
    ASSERT_EQ(1, obs_hits);
    ASSERT_EQ(CFC_OK, cfc_effect_destroy(&peff));
    ASSERT_EQ(CFC_OK, cfc_room_invalidation_unsubscribe(fdb, sub_id));

    t.id = 11;
    t.title = (char *)(size_t)("PushFreeErr");
    ASSERT_EQ(CFC_OK, cfc_room_dao_insert(fdao, &t));
    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 401;
    hctx.steps[0].body = "{\"err\":\"expired\"}";
    hctx.steps[1].status_code = 200;
    hctx.steps[1].body =
        "{\"access_token\":\"new_acc\",\"refresh_token\":\"new_ref\","
        "\"expires_in\":3600}";
    hctx.steps[2].status_code = 200;
    hctx.steps[2].body =
        "{\"id\":11,\"title\":\"PushFreeErr\",\"done\":false,\"updated_at\":1}";
    hctx.step_count = 3u;

    fctx.free_err = CFC_ERR_IO;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_push(fsync));

    ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
    hctx.steps[0].status_code = 200;
    hctx.steps[0].body =
        "{\"items\":[{\"id\":12,\"title\":\"PullFreeErr\",\"done\":true,"
        "\"updated_at\":2}],\"next_cursor\":null}";
    hctx.step_count = 1u;
    ASSERT_EQ(CFC_ERR_IO, cfc_room_sync_pull(fsync));

    fctx.free_err = CFC_OK;
    ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&fsync));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.access_token));
    ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.refresh_token));
    ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&fdao));
    ASSERT_EQ(CFC_OK, cfc_room_db_close(&fdb));
  }

  PASS();
}

#endif /* CFC_TESTING */

/** @brief Phase 6 Room Sync branch-coverage and rollback regression suite. */
SUITE(room_sync_branches_suite) {
#ifdef CFC_TESTING
  RUN_TEST(test_room_sync_final_100_percent_branches);
  RUN_TEST(test_room_sync_cleanup_and_tx_rollback_regressions);
#endif
}

#endif /* !CFC_NO_SIGNALS */
