/**
 * @file test_room_sync_protocol.c
 * @brief HTTP push/pull/pagination/304, OAuth2 401 refresh, cancellation,
 * conflict resolution policies, and real-time SSE/WebSocket adapter tests for
 * Phase 6 Room Offline-First Sync Engine (`cfc/room_sync.h`).
 */

/* clang-format off */
#include "test_room_sync_common.h"
/* clang-format on */

#ifdef CFC_NO_SIGNALS
/** @brief Empty protocol suite when built with `CFC_ENABLE_SIGNALS=OFF`. */
SUITE(room_sync_protocol_suite) {}
#else

/* ========================================================================== */
/* Suite 3: HTTP Push, Pull, Pagination, 304, OAuth2 Refresh & Cancellation   */
/* ========================================================================== */

TEST test_room_sync_push_pull_pagination_and_304(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  sync_task_t t;
  sync_task_t loaded;
  cfc_room_sync_outbox_entry_t entry;
  cfc_signal_t *err_sig;
  int32_t err_val;
  char cur_buf[64];
  char etag_buf[64];
  char tiny_buf[2];
  int64_t synced_at;
  size_t count;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

  /* Seed clean rows id=2 (to update) and id=3 (to delete) */
  t.id = 2;
  t.title = (char *)(size_t)("Orig 2");
  t.done = 0;
  t.updated_at = (int64_t)100;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
  t.id = 3;
  t.title = (char *)(size_t)("Orig 3");
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  /* Trailing slash + query string tested separately; start with trailing slash
   */
  cfg.collection_url = "https://api.example.test/v1/tasks/";
  cfg.use_patch_for_updates = CFC_TRUE;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
  hctx.inspect_sync = sync;

  ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "2", "\"e2\""));
  ASSERT_EQ(CFC_OK, cfc_room_sync_set_base_etag(sync, "3", "\"e3\""));

  /* Offline mutations:
   * 1) Insert temporary local ID -1 (server will assign ID 101!)
   * 2) Update ID 2 (sent via HTTP_PATCH + If-Match: "e2")
   * 3) Delete ID 3 (sent via HTTP_DELETE + If-Match: "e3", server returns 404)
   * 4) Orphan outbox row "999" whose local row is missing (cleaned up) */
  t.id = -1;
  t.title = (char *)(size_t)("Offline New");
  t.done = 0;
  t.updated_at = (int64_t)200;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));

  t.id = 2;
  t.title = (char *)(size_t)("Edited 2");
  t.done = 1;
  t.updated_at = (int64_t)210;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));

  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 3));
  ASSERT_EQ(CFC_OK, cfc_room_sync_record_updated(sync, "999"));

  /* Script:
   * Step 0: POST -1 -> 201 Created with reassigned id=101, ETag "e101"
   * Step 1: PATCH 2 -> 204 No Content, ETag "e2-new"
   * Step 2: DELETE 3 -> 404 Not Found (already deleted on server)
   * Step 3: GET page 1 -> 200 envelope with next_cursor "p2", ETag "col-v1"
   * Step 4: GET page 2 (?since=p2) -> 200 envelope with next_cursor "p2" (end)
   */
  hctx.steps[0].status_code = 201;
  hctx.steps[0].etag = "\"e101\"";
  hctx.steps[0].body =
      "{\"id\":101,\"title\":\"Server Canonical\",\"done\":false,"
      "\"updated_at\":500}";

  hctx.steps[1].status_code = 204;
  hctx.steps[1].etag = "\"e2-new\"";
  hctx.steps[1].body = NULL;

  hctx.steps[2].status_code = 404;

  hctx.steps[3].status_code = 200;
  hctx.steps[3].etag = "\"col-v1\"";
  hctx.steps[3].body =
      "{\"items\":[{\"id\":201,\"title\":\"Remote 1\",\"done\":true,"
      "\"updated_at\":600}],\"next_cursor\":\"p2\"}";

  hctx.steps[4].status_code = 200;
  hctx.steps[4].etag = "\"col-v2\"";
  hctx.steps[4].body =
      "{\"items\":[{\"id\":202,\"title\":\"Remote 2\",\"done\":false,"
      "\"updated_at\":610}],\"next_cursor\":\"p2\"}";
  hctx.step_count = 5u;

  ASSERT_EQ(CFC_OK, cfc_room_sync_run(sync));
  ASSERT_EQ(5u, hctx.call_index);

  /* Verify is_syncing_signal was TRUE during requests and FALSE now */
  ASSERT_EQ(CFC_TRUE, hctx.recorded[0].was_syncing);
  {
    cfc_signal_t *is_sync_sig;
    cfc_bool_e is_sync_now;
    is_sync_sig = NULL;
    is_sync_now = CFC_TRUE;
    ASSERT_EQ(CFC_OK, cfc_room_sync_get_is_syncing_signal(sync, &is_sync_sig));
    ASSERT_EQ(CFC_OK, cfc_signal_bool_get(is_sync_sig, &is_sync_now));
    ASSERT_EQ(CFC_FALSE, is_sync_now);
  }

  /* Verify recorded HTTP verbs, URLs, and If-Match headers */
  ASSERT_EQ(HTTP_POST, hctx.recorded[0].method);
  ASSERT_STR_EQ("https://api.example.test/v1/tasks/", hctx.recorded[0].url);
  ASSERT_EQ(HTTP_PATCH, hctx.recorded[1].method);
  ASSERT_STR_EQ("https://api.example.test/v1/tasks/2", hctx.recorded[1].url);
  ASSERT_STR_EQ("\"e2\"", hctx.recorded[1].if_match);
  ASSERT_EQ(HTTP_DELETE, hctx.recorded[2].method);
  ASSERT_STR_EQ("https://api.example.test/v1/tasks/3", hctx.recorded[2].url);
  ASSERT_STR_EQ("\"e3\"", hctx.recorded[2].if_match);
  ASSERT_EQ(HTTP_GET, hctx.recorded[3].method);
  ASSERT_EQ(HTTP_GET, hctx.recorded[4].method);
  ASSERT_STR_EQ("https://api.example.test/v1/tasks/?since=p2",
                hctx.recorded[4].url);

  /* Temporary -1 deleted, canonical 101 + pulled 201 & 202 present */
  memset(&loaded, 0, sizeof(loaded));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_dao_find_by_id_int32(dao, -1, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 101, &loaded));
  ASSERT_STR_EQ("Server Canonical", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));

  count = 0u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_count(dao, &count));
  ASSERT_EQ(4u, count); /* 2, 101, 201, 202 */

  /* Verify persisted cursor & ETag + tiny buffer overflow check */
  ASSERT_EQ(CFC_OK,
            cfc_room_sync_get_cursor(sync, cur_buf, sizeof(cur_buf), etag_buf,
                                     sizeof(etag_buf), &synced_at));
  ASSERT_STR_EQ("p2", cur_buf);
  ASSERT_STR_EQ("\"col-v2\"", etag_buf);
  ASSERT_EQ(g_fake_clock_now, synced_at);
  ASSERT_EQ(CFC_ERR_OVERFLOW,
            cfc_room_sync_get_cursor(sync, tiny_buf, sizeof(tiny_buf), NULL, 0u,
                                     NULL));
  ASSERT_EQ(CFC_ERR_OVERFLOW, cfc_room_sync_get_cursor(sync, NULL, 0u, tiny_buf,
                                                       sizeof(tiny_buf), NULL));

  /* Next pull sends If-None-Match: "col-v2" and fast-paths HTTP 304! */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 304;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_STR_EQ("\"col-v2\"", hctx.recorded[0].if_none_match);

  /* Test push HTTP 500 & transport error recording retry_count & last_error */
  t.id = 2;
  t.title = (char *)(size_t)("Retry Me");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 500;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_run(sync));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "2", &entry));
  ASSERT_EQ(1, entry.retry_count);
  ASSERT(entry.last_error[0] != '\0');

  err_sig = NULL;
  err_val = 0;
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_last_sync_error_signal(sync, &err_sig));
  ASSERT_EQ(CFC_OK, cfc_signal_int32_get(err_sig, &err_val));
  ASSERT_EQ((int32_t)CFC_ERR_HTTP_STATUS, err_val);

  /* Transport failure (`return_null_res == CFC_TRUE` -> `CFC_ERR_NETWORK`) */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].return_null_res = CFC_TRUE;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_NETWORK, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_outbox_entry(sync, "2", &entry));
  ASSERT_EQ(2, entry.retry_count);

  /* Pull error branches: HTTP 503 and empty 200 body */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 503;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_pull(sync));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body = NULL;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_PARSE, cfc_room_sync_pull(sync));

  /* `cfc_room_dao_sync` with existing attached sync & query-param URL
   * (`&since=`)
   */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_sync(NULL, &client, "https://x"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_sync(dao, NULL, "https://x"));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_dao_sync(dao, &client, ""));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "{\"id\":2,\"title\":\"Retry Me\",\"done\":true,\"updated_at\":210}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = "[]";
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_OK,
            cfc_room_dao_sync(dao, &client,
                              "https://api.example.test/v1/tasks?team=core"));
  ASSERT_STR_EQ("https://api.example.test/v1/tasks?team=core&since=p2",
                hctx.recorded[1].url);

  /* Detach sync and verify standalone 1-call `cfc_room_dao_sync` */
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 304;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_dao_sync(dao, &client,
                                      "https://api.example.test/v1/tasks"));
  ASSERT(dao->sync == NULL);

  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

TEST test_room_sync_oauth2_refresh_and_cancellation(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  struct CmpProgressBinding prog;
  c_orm_oauth2_token_t tok;
  FILE *fp;
  char enc_buf[256];
  size_t enc_len;
  cfs_path path_obj;
  sync_task_t t;
  const cfs_char_t *sys_tmp;
  char tok_file[512];

  /* Prepare temp file path for secure token persistence */
  cfs_path_init(&path_obj);
  ASSERT_EQ(0, cfs_temp_directory_path(&path_obj, NULL));
  sys_tmp = NULL;
  ASSERT_EQ(0, cfs_path_c_str(&path_obj, &sys_tmp));
#if defined(CFS_UNICODE)
  {
    size_t k;
    for (k = 0u; sys_tmp[k] != 0 && k < 400u; ++k) {
      tok_file[k] = (char)sys_tmp[k];
    }
    tok_file[k] = '\0';
  }
#else
  ASSERT_EQ(CFC_OK, cfc_strcpy_s(tok_file, sizeof(tok_file), sys_tmp));
#endif
  cfs_path_destroy(&path_obj);
  ASSERT_EQ(CFC_OK, cfc_strcat_s(tok_file, sizeof(tok_file),
                                 "/cfc_test_oauth2_sync.tok"));

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

  /* Allocate initial expired OAuth2 token via c_orm_oauth2_token_parse_json */
  memset(&tok, 0, sizeof(tok));
  ASSERT_EQ(
      C_ORM_OK,
      c_orm_oauth2_token_parse_json(
          "{\"access_token\":\"old_acc\",\"refresh_token\":\"ref_1\","
          "\"token_type\":\"Bearer\",\"expires_in\":60,\"created_at\":100}",
          &tok));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  memset(&prog, 0, sizeof(prog));
  hctx.progress = &prog;

  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.oauth2_token = &tok;
  cfg.oauth2_refresh_url = "https://auth.example.test/oauth/token";
  cfg.oauth2_client_id = "cid_1";
  cfg.oauth2_client_secret = "csec_1";
  cfg.oauth2_token_store_path = tok_file;
  cfg.progress_binding = &prog;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  /* 1. Pre-flight expired token auto-refreshes (response omits refresh_token so
   * ref_1 is preserved!) and persists encrypted token to tok_file */
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "{\"access_token\":\"fresh_acc_1\",\"token_type\":\"Bearer\","
      "\"expires_in\":3600}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = "[]";
  hctx.step_count = 2u;

  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_EQ(2u, hctx.call_index);
  ASSERT_STR_EQ("https://auth.example.test/oauth/token", hctx.recorded[0].url);
  ASSERT(strstr(hctx.recorded[0].body, "grant_type=refresh_token") != NULL);
  ASSERT(strstr(hctx.recorded[0].body, "client_id=cid_1") != NULL);
  ASSERT_STR_EQ("Bearer fresh_acc_1", hctx.recorded[1].auth);
  ASSERT_STR_EQ("ref_1", tok.refresh_token);

  fp = NULL;
#if defined(_MSC_VER)
  if (fopen_s(&fp, tok_file, "rb") != 0) {
    fp = NULL;
  }
#else
  fp = fopen(tok_file, "rb");
#endif
  ASSERT(fp != NULL);
  memset(enc_buf, 0, sizeof(enc_buf));
  enc_len = fread(enc_buf, 1u, sizeof(enc_buf) - 1u, fp);
  ASSERT_EQ(0, fclose(fp));
  ASSERT(enc_len > 0u);
  ASSERT(strstr(enc_buf, "fresh_acc_1") == NULL);

  /* 2. Non-expired token receives HTTP 401 -> refreshes once -> retries 200! */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.progress = &prog;
  hctx.steps[0].status_code = 401;
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body =
      "{\"access_token\":\"fresh_acc_2\",\"refresh_token\":\"ref_2\","
      "\"token_type\":\"Bearer\",\"expires_in\":3600}";
  hctx.steps[2].status_code = 200;
  hctx.steps[2].body = "[]";
  hctx.step_count = 3u;

  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_EQ(3u, hctx.call_index);
  ASSERT_STR_EQ("Bearer fresh_acc_1", hctx.recorded[0].auth);
  ASSERT_STR_EQ("Bearer fresh_acc_2", hctx.recorded[2].auth);
  ASSERT_STR_EQ("ref_2", tok.refresh_token);

  /* 3. HTTP 401 followed by refresh failure (400 Bad Request) -> CFC_ERR_AUTH
   */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 401;
  hctx.steps[1].status_code = 400;
  hctx.steps[1].body = "{\"error\":\"invalid_grant\"}";
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

  /* 4. HTTP 401 followed by refresh returning empty/invalid JSON ->
   * CFC_ERR_AUTH */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 401;
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = NULL;
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 401;
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = "{}";
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

  /* 5. HTTP 401 followed by refresh success, but retry ALSO returns 401 ->
   * CFC_ERR_AUTH */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 401;
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = "{\"access_token\":\"still_401\",\"expires_in\":3600}";
  hctx.steps[2].status_code = 401;
  hctx.step_count = 3u;
  ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

  /* 6. Cooperative cancellation via CmpProgressBinding.cancel_requested */
  t.id = 50;
  t.title = (char *)(size_t)("Cancel Me");
  t.done = 0;
  t.updated_at = (int64_t)10;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
  t.id = 51;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));

  prog.cancel_requested = 1;
  ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_pull(sync));

  /* Mid-push cancellation after item 50 completes before item 51 starts */
  prog.cancel_requested = 0;
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.progress = &prog;
  hctx.steps[0].status_code = 201;
  hctx.steps[0].body =
      "{\"id\":50,\"title\":\"Cancel Me\",\"done\":false,\"updated_at\":10}";
  hctx.steps[0].trigger_cancel_after = CFC_TRUE;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_push(sync));

  /* Mid-pull cancellation after page 1 completes before page 2 starts */
  prog.cancel_requested = 0;
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.progress = &prog;
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body = "{\"items\":[],\"next_cursor\":\"next_p\"}";
  hctx.steps[0].trigger_cancel_after = CFC_TRUE;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_CANCELLED, cfc_room_sync_pull(sync));
  prog.cancel_requested = 0;

  /* 401 without refresh URL returns CFC_ERR_AUTH immediately */
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  cfg.oauth2_refresh_url = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 401;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_AUTH, cfc_room_sync_pull(sync));

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.access_token));
  ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.refresh_token));
  ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.token_type));
  ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.user_id));
  ASSERT_EQ(C_ORM_OK, c_orm_system_free(tok.scopes));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  {
    int rm_rc;
    rm_rc = remove(tok_file);
    ASSERT(rm_rc == 0 || rm_rc != 0);
  }
  PASS();
}

/* ========================================================================== */
/* Suite 4: All 4 Conflict Policies on Push (409/412) and Pull (Dirty Rows)   */
/* ========================================================================== */

CFC_NO_DISCARD cfc_error_e test_conflict_resolver(
    cfc_room_sync_t *sync, const char *pk_text, const void *local_entity,
    const void *server_entity, void *out_merged_entity, void *userdata,
    cfc_room_conflict_resolution_e *out_resolution) {
  custom_conflict_ctx_t *cctx;
  const sync_task_t *lt;
  const sync_task_t *st;
  sync_task_t *mt;

  if (sync == NULL || pk_text == NULL || out_merged_entity == NULL ||
      out_resolution == NULL) {
    return CFC_ERR_INVAL;
  }
  cctx = (custom_conflict_ctx_t *)userdata;
  if (cctx->force_err != CFC_OK) {
    return cctx->force_err;
  }
  *out_resolution = cctx->mode;
  if (cctx->mode == CFC_RESOLVE_USE_MERGED) {
    c_orm_error_t orm_rc;
    lt = (const sync_task_t *)local_entity;
    st = (const sync_task_t *)server_entity;
    mt = (sync_task_t *)out_merged_entity;
    mt->id = (st != NULL) ? st->id : ((lt != NULL) ? lt->id : 1);
    mt->done = 1;
    mt->updated_at = (int64_t)999;
    orm_rc = c_orm_strdup("Merged Title", &mt->title);
    return (orm_rc == C_ORM_OK) ? CFC_OK : CFC_ERR_NOMEM;
  }
  return CFC_OK;
}

TEST test_room_sync_all_conflict_policies(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_dao_t *ndao;
  cfc_room_sync_t *sync;
  cfc_room_sync_t *nsync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  custom_conflict_ctx_t cctx;
  sync_task_t t;
  sync_task_t loaded;
  sync_note_t n;
  sync_note_t nloaded;
  cfc_room_sync_state_e st;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_notes_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

  /* Seed clean row id=1 & id=2 */
  t.id = 1;
  t.title = (char *)(size_t)("Base 1");
  t.done = 0;
  t.updated_at = (int64_t)100;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
  t.id = 2;
  t.title = (char *)(size_t)("Base 2");
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));

  /* --- Policy 1: SERVER_WINS (Push 409 with body, Push 409 without body, Pull)
   */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.conflict_policy = CFC_CONFLICT_SERVER_WINS;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  t.id = 1;
  t.title = (char *)(size_t)("Client 1");
  t.updated_at = (int64_t)150;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));

  hctx.steps[0].status_code = 409;
  hctx.steps[0].etag = "\"srv-e1\"";
  hctx.steps[0].body =
      "{\"id\":1,\"title\":\"Server Wins 1\",\"done\":true,\"updated_at\":200}";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));

  memset(&loaded, 0, sizeof(loaded));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Server Wins 1", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  /* SERVER_WINS on 412 with empty body deletes local row & clears outbox */
  t.id = 2;
  t.title = (char *)(size_t)("Client 2");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 412;
  hctx.steps[0].body = NULL;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_dao_find_by_id_int32(dao, 2, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "2", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  /* SERVER_WINS on Pull against unpushed dirty local row 1 */
  t.id = 1;
  t.title = (char *)(size_t)("Dirty Local 1");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "[{\"id\":1,\"title\":\"Pulled Server 1\",\"done\":false,"
      "\"updated_at\":300}]";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Pulled Server 1", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

  /* --- Policy 2: CLIENT_WINS (Push 409 force-push + Pull retains dirty local)
   */
  cfg.conflict_policy = CFC_CONFLICT_CLIENT_WINS;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  t.id = 1;
  t.title = (char *)(size_t)("Client Force 1");
  t.updated_at = (int64_t)10;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));

  /* Pull while row 1 is dirty keeps "Client Force 1" and LOCAL_UPDATED! */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body = "[{\"id\":1,\"title\":\"Ignored Server\",\"done\":true,"
                       "\"updated_at\":999}]";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Client Force 1", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_UPDATED, st);

  /* Push hits 409 -> retries with X-Force-Overwrite: true -> 200 OK */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body = "{\"id\":1,\"title\":\"Ignored Server\",\"done\":true,"
                       "\"updated_at\":999}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body = "{\"id\":1,\"title\":\"Client Force 1\",\"done\":false,"
                       "\"updated_at\":10}";
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));
  ASSERT_STR_EQ("true", hctx.recorded[1].force_overwrite);
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CLEAN, st);

  /* Force-push retry failures (HTTP 500 and transport error) */
  t.title = (char *)(size_t)("Force Fail");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[1].status_code = 500;
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_push(sync));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[1].transport_rc = C_ABSTRACT_HTTP_ERR_IO;
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_NETWORK, cfc_room_sync_push(sync));

  /* Force-push HTTP_DELETE retry returning HTTP 500 (non-2xx, non-404) */
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 1));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[1].status_code = 500;
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_ERR_HTTP_STATUS, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(dao, &t));
  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));

  /* --- Policy 3: LAST_WRITE_WINS (INT64 tasks & INT32 notes timestamps) --- */
  ndao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_note_meta, &ndao));
  n.id = (char *)(size_t)("k1");
  n.body = (char *)(size_t)("Init");
  n.updated_at = 100;
  ASSERT_EQ(CFC_OK, cfc_room_dao_insert(ndao, &n));

  cfg.conflict_policy = CFC_CONFLICT_LAST_WRITE_WINS;
  nsync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(ndao, &cfg, &nsync));

  /* Server newer (500 > 200) -> SERVER_WINS */
  n.body = (char *)(size_t)("Local 200");
  n.updated_at = 200;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(ndao, &n));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":\"k1\",\"body\":\"Server 500\",\"updated_at\":500}";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(nsync));
  memset(&nloaded, 0, sizeof(nloaded));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_string(ndao, "k1", &nloaded));
  ASSERT_STR_EQ("Server 500", nloaded.body);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_note_meta, &nloaded));

  /* Client newer (800 >= 500) -> CLIENT_WINS force-push */
  n.body = (char *)(size_t)("Local 800");
  n.updated_at = 800;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(ndao, &n));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":\"k1\",\"body\":\"Server 500\",\"updated_at\":500}";
  hctx.steps[1].status_code = 204;
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(nsync));
  ASSERT_STR_EQ("true", hctx.recorded[1].force_overwrite);

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&nsync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&ndao));

  /* --- Policy 4: CFC_CONFLICT_CUSTOM (MERGED, UNRESOLVED, error, Pull MERGED)
   */
  memset(&cctx, 0, sizeof(cctx));
  cfg.conflict_policy = CFC_CONFLICT_CUSTOM;
  cfg.conflict_resolver_fn = test_conflict_resolver;
  cfg.conflict_userdata = &cctx;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  /* 4a. UNRESOLVED on Push 409 marks CFC_SYNC_CONFLICT and returns
   * CFC_ERR_CONFLICT */
  cctx.mode = CFC_RESOLVE_UNRESOLVED;
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":50}";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_sync_push(sync));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_CONFLICT, st);

  /* 4b. UNRESOLVED on Pull against dirty/conflict row returns CFC_ERR_CONFLICT
   */
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "[{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":50}]";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_CONFLICT, cfc_room_sync_pull(sync));

  /* 4c. USE_MERGED on Pull resolves CFC_SYNC_CONFLICT -> LOCAL_UPDATED & stores
   * merged entity queued for next push! */
  cctx.mode = CFC_RESOLVE_USE_MERGED;
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 200;
  hctx.steps[0].body =
      "[{\"id\":1,\"title\":\"Srv\",\"done\":false,\"updated_at\":50}]";
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_pull(sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Merged Title", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_sync_get_row_state(sync, "1", &st));
  ASSERT_EQ(CFC_SYNC_LOCAL_UPDATED, st);

  /* 4d. USE_MERGED on Push DELETE 409 converts HTTP_DELETE retry into HTTP_PUT!
   */
  ASSERT_EQ(CFC_OK, cfc_room_dao_delete_by_id_int32(dao, 1));
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.steps[0].body =
      "{\"id\":1,\"title\":\"Srv Kept\",\"done\":false,\"updated_at\":70}";
  hctx.steps[1].status_code = 200;
  hctx.steps[1].body =
      "{\"id\":1,\"title\":\"Merged Title\",\"done\":true,\"updated_at\":999}";
  hctx.step_count = 2u;
  ASSERT_EQ(CFC_OK, cfc_room_sync_push(sync));
  ASSERT_EQ(HTTP_DELETE, hctx.recorded[0].method);
  ASSERT_EQ(HTTP_PUT, hctx.recorded[1].method);
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 1, &loaded));
  ASSERT_STR_EQ("Merged Title", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));

  /* 4e. Custom resolver returning custom error code aborts cleanly */
  t.id = 1;
  t.title = (char *)(size_t)("Err");
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &t));
  cctx.force_err = CFC_ERR_VALIDATION;
  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 409;
  hctx.step_count = 1u;
  ASSERT_EQ(CFC_ERR_VALIDATION, cfc_room_sync_push(sync));

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

/* ========================================================================== */
/* Suite 5: Real-Time SSE & WebSocket Invalidation / Delta Adapters           */
/* ========================================================================== */

TEST test_room_sync_realtime_sse_and_ws(void) {
  cfc_room_db_t *db;
  cfc_room_dao_t *dao;
  cfc_room_sync_t *sync;
  cfc_room_sync_config_t cfg;
  struct HttpClient client;
  mock_http_ctx_t hctx;
  struct CmpProgressBinding prog;
  struct c_abstract_http_sse_event sse_ev;
  struct c_abstract_http_ws_event ws_ev;
  cfc_signal_t *tasks_ver_sig;
  cfc_signal_t *other_ver_sig;
  int64_t v_before;
  int64_t v_after;
  sync_task_t loaded;
  sync_task_t local_t;
  const char *msg;

  db = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_db_open_sqlite(":memory:", &db));
  ASSERT_EQ(CFC_OK, cfc_room_db_execute(db, k_tasks_ddl));
  dao = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_dao_create(db, &g_sync_task_meta, &dao));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  memset(&prog, 0, sizeof(prog));
  memset(&cfg, 0, sizeof(cfg));
  cfg.http_client = &client;
  cfg.collection_url = "https://api.example.test/v1/tasks";
  cfg.conflict_policy = CFC_CONFLICT_CLIENT_WINS;
  cfg.progress_binding = &prog;
  cfg.clock_fn = test_clock_cb;

  sync = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_sync_create(dao, &cfg, &sync));

  tasks_ver_sig = NULL;
  other_ver_sig = NULL;
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "tasks",
                                                           &tasks_ver_sig));
  ASSERT_EQ(CFC_OK, cfc_room_invalidation_get_table_signal(db, "audit",
                                                           &other_ver_sig));

  /* Parameter & parse error checks */
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_realtime_json(NULL, "{}", 2u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_realtime_json(sync, NULL, 2u));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_realtime_json(sync, "{}", 0u));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, "{bad", 4u));
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, "[1,2]", 5u));
  msg = "{\"action\":123}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"table\":123}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"table\":\"\"}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"action\":\"unknown_op\"}";
  ASSERT_EQ(CFC_ERR_INVAL,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));

  /* 1. Invalidate own table (default action when neither action nor entity) */
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(tasks_ver_sig, &v_before));
  msg = "{\"table\":\"tasks\"}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(tasks_ver_sig, &v_after));
  ASSERT_EQ(v_before + 1, v_after);

  /* 2. Other table: "invalidate" notifies that table; "delete" is ignored! */
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(other_ver_sig, &v_before));
  msg = "{\"table\":\"audit\",\"action\":\"invalidate\"}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  ASSERT_EQ(CFC_OK, cfc_signal_int64_get(other_ver_sig, &v_after));
  ASSERT_EQ(v_before + 1, v_after);

  msg = "{\"table\":\"audit\",\"action\":\"delete\",\"id\":1}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));

  /* 3. "upsert" action (explicit & implicit via "entity", with/without etag) */
  msg = "{\"action\":\"upsert\"}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"action\":\"upsert\",\"entity\":123}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"entity\":{\"id\":7,\"title\":\"RT\"},\"etag\":123}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));

  msg = "{\"entity\":{\"id\":7,\"title\":\"RT 7\",\"done\":true,"
        "\"updated_at\":77},\"etag\":\"\\\"rt7\\\"\"}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  memset(&loaded, 0, sizeof(loaded));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 7, &loaded));
  ASSERT_STR_EQ("RT 7", loaded.title);
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));

  msg = "{\"action\":\"upsert\",\"entity\":{\"id\":8,\"title\":\"RT 8\","
        "\"done\":false,\"updated_at\":88},\"etag\":null}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));

  /* 4. "delete" action: integer id, string pk, dirty-row CLIENT_WINS
   * protection, and parse errors */
  msg = "{\"action\":\"delete\"}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"action\":\"delete\",\"id\":\"\"}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  msg = "{\"action\":\"delete\",\"id\":true}";
  ASSERT_EQ(CFC_ERR_PARSE,
            cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));

  /* Dirty local row 7 is protected from remote delete under CLIENT_WINS! */
  local_t.id = 7;
  local_t.title = (char *)(size_t)("Local Dirty 7");
  local_t.done = 1;
  local_t.updated_at = (int64_t)90;
  ASSERT_EQ(CFC_OK, cfc_room_dao_update(dao, &local_t));
  msg = "{\"action\":\"delete\",\"id\":7}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  ASSERT_EQ(CFC_OK, cfc_room_dao_find_by_id_int32(dao, 7, &loaded));
  ASSERT_EQ(CFC_OK, cfc_room_entity_free_fields(&g_sync_task_meta, &loaded));

  /* Clean row 8 is deleted via string "pk" */
  msg = "{\"action\":\"delete\",\"pk\":\"8\"}";
  ASSERT_EQ(CFC_OK, cfc_room_sync_handle_realtime_json(sync, msg, strlen(msg)));
  ASSERT_EQ(CFC_ERR_NOT_FOUND, cfc_room_dao_find_by_id_int32(dao, 8, &loaded));

  /* 5. SSE & WebSocket event & callback adapters */
  memset(&sse_ev, 0, sizeof(sse_ev));
  memset(&ws_ev, 0, sizeof(ws_ev));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_sse_event(NULL, &sse_ev));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_sse_event(sync, NULL));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_ws_event(NULL, &ws_ev));
  ASSERT_EQ(CFC_ERR_INVAL, cfc_room_sync_handle_ws_event(sync, NULL));

  memset(&sse_ev, 0, sizeof(sse_ev));
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS,
            cfc_room_sync_sse_adapter_cb(&sse_ev, sync)); /* heartbeat no-op */
  ASSERT_EQ(C_ABSTRACT_HTTP_ERR_INVAL,
            cfc_room_sync_sse_adapter_cb(&sse_ev, NULL));

  sse_ev.data = "{bad";
  sse_ev.data_len = 4u;
  ASSERT_EQ(C_ABSTRACT_HTTP_ERR_SSE_PARSE,
            cfc_room_sync_sse_adapter_cb(&sse_ev, sync));

  /* SSE "pull" action: cancelled, network IO error, and success */
  sse_ev.data = "{\"action\":\"pull\"}";
  sse_ev.data_len = strlen(sse_ev.data);
  prog.cancel_requested = 1;
  ASSERT_EQ(C_ABSTRACT_HTTP_ERR_CANCELED,
            cfc_room_sync_sse_adapter_cb(&sse_ev, sync));
  prog.cancel_requested = 0;

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].transport_rc = C_ABSTRACT_HTTP_ERR_IO;
  hctx.step_count = 1u;
  ASSERT_EQ(C_ABSTRACT_HTTP_ERR_IO,
            cfc_room_sync_sse_adapter_cb(&sse_ev, sync));

  ASSERT_EQ(CFC_OK, init_mock_http(&client, &hctx));
  hctx.steps[0].status_code = 304;
  hctx.step_count = 1u;
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS,
            cfc_room_sync_sse_adapter_cb(&sse_ev, sync));

  /* WebSocket frames: PING ignored, empty TEXT ignored, bad TEXT -> WS_FRAMING,
   * valid TEXT -> SUCCESS */
  memset(&ws_ev, 0, sizeof(ws_ev));
  ws_ev.opcode = C_ABSTRACT_HTTP_WS_OPCODE_PING;
  ws_ev.payload = (const unsigned char *)"ping";
  ws_ev.payload_len = 4u;
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS, cfc_room_sync_ws_adapter_cb(&ws_ev, sync));

  ws_ev.opcode = C_ABSTRACT_HTTP_WS_OPCODE_TEXT;
  ws_ev.payload = NULL;
  ws_ev.payload_len = 0u;
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS, cfc_room_sync_ws_adapter_cb(&ws_ev, sync));

  ws_ev.payload = (const unsigned char *)"{bad";
  ws_ev.payload_len = 4u;
  ASSERT_EQ(C_ABSTRACT_HTTP_ERR_WS_FRAMING,
            cfc_room_sync_ws_adapter_cb(&ws_ev, sync));

  msg = "{\"action\":\"invalidate\"}";
  ws_ev.payload = (const unsigned char *)msg;
  ws_ev.payload_len = strlen(msg);
  ASSERT_EQ(C_ABSTRACT_HTTP_SUCCESS, cfc_room_sync_ws_adapter_cb(&ws_ev, sync));

  ASSERT_EQ(CFC_OK, cfc_room_sync_destroy(&sync));
  ASSERT_EQ(CFC_OK, cfc_room_dao_destroy(&dao));
  ASSERT_EQ(CFC_OK, cfc_room_db_close(&db));
  PASS();
}

/** @brief Phase 6 Room Sync HTTP protocol, conflict, and realtime suite. */
SUITE(room_sync_protocol_suite) {
  RUN_TEST(test_room_sync_push_pull_pagination_and_304);
  RUN_TEST(test_room_sync_oauth2_refresh_and_cancellation);
  RUN_TEST(test_room_sync_all_conflict_policies);
  RUN_TEST(test_room_sync_realtime_sse_and_ws);
}

#endif /* !CFC_NO_SIGNALS */
